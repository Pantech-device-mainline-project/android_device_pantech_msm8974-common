/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Handler;
import android.util.Log;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.concurrent.LinkedBlockingDeque;
import java.util.concurrent.TimeUnit;

/**
 * One playback of one service: the listener the JNI calls, the H.264 decoder
 * (MediaCodec on the Surface, on its own thread) and the PCM writer
 * (AudioTrack, on its own thread). A new session is made for every start, so
 * late callbacks of a stopped service never reach the next one.
 */
final class PlaybackSession implements TdmbNative.Listener {
    private static final String TAG = "DmbPlayback";

    /** A frame later than this against the clock is dropped. */
    private static final long LATE_US = 40_000;
    /** A frame up to this early is handed to the display with its time. */
    private static final long EARLY_US = 30_000;
    /** Further off than this, the timebases disagree: show at once. */
    private static final long OUT_OF_SYNC_US = 1_500_000;
    /** Never drop more than this many frames in a row. */
    private static final String MIME_HEVC = "video/hevc";
    private static final int MAX_CONSECUTIVE_DROPS = 6;
    /** The AUs the decoder may lag behind before the queue is flushed. */
    private static final int MAX_VIDEO_QUEUE = 90;
    /**
     * The PCM gathered before the audio (the master clock) starts, and again
     * after it ran dry: the tuner delivers the stream in bursts, and a track
     * that underruns stalls the clock and the video with it.
     */
    private static final long AUDIO_PREBUFFER_US = 400_000;
    /** How long the prebuffering may wait before it plays what it has. */
    private static final long AUDIO_PREBUFFER_MAX_NS = 1_500_000_000L;
    /** The PCM that may be queued, in us, before the oldest is dropped. */
    private static final long MAX_AUDIO_QUEUE_US = 1_500_000;

    /** Main thread callbacks for the UI. */
    interface Callback {
        /** The display size of the video (crop and pixel aspect applied). */
        void onVideoSize(PlaybackSession session, int width, int height);
        /** The first picture or the first sound: the service plays. */
        void onPlaying(PlaybackSession session);
        void onPlaybackError(PlaybackSession session, int code, String message);
    }

    private static final class VideoAu {
        final byte[] data;
        final long ptsUs;
        final boolean key;

        VideoAu(byte[] data, long ptsUs, boolean key) {
            this.data = data;
            this.ptsUs = ptsUs;
            this.key = key;
        }
    }

    private static final class VideoConfig {
        final String mime;
        final int width;
        final int height;
        final byte[] csd0;
        final byte[] csd1;      // null for HEVC

        VideoConfig(String mime, int width, int height, byte[] csd0, byte[] csd1) {
            this.mime = mime;
            this.width = width;
            this.height = height;
            this.csd0 = csd0;
            this.csd1 = csd1;
        }

        boolean sameAs(VideoConfig o) {
            return o != null && mime.equals(o.mime) && Arrays.equals(csd0, o.csd0)
                    && Arrays.equals(csd1, o.csd1);
        }
    }

    private static final class AudioConfig {
        final int sampleRate;
        final int channels;

        AudioConfig(int sampleRate, int channels) {
            this.sampleRate = sampleRate;
            this.channels = channels;
        }
    }

    private static final class Pcm {
        final byte[] data;
        final long ptsUs;

        Pcm(byte[] data, long ptsUs) {
            this.data = data;
            this.ptsUs = ptsUs;
        }
    }

    private final Handler mMainHandler;
    private final Callback mCallback;
    private final boolean mTv;
    private final AvClock mClock = new AvClock();

    private volatile boolean mRunning = true;
    private volatile boolean mPlayingReported;
    private volatile float mVolume = 1f;

    // Video, fed by the JNI thread, consumed by the video thread
    private final LinkedBlockingDeque<VideoAu> mVideoQueue = new LinkedBlockingDeque<>();
    private final Object mVideoLock = new Object();
    private VideoConfig mPendingConfig;     // guarded by mVideoLock
    private Surface mSurface;               // guarded by mVideoLock
    private boolean mSurfaceChanged;        // guarded by mVideoLock
    private final Thread mVideoThread;

    // Audio, fed by the JNI thread, consumed by the audio thread: Pcm and AudioConfig
    private final LinkedBlockingDeque<Object> mAudioQueue = new LinkedBlockingDeque<>();
    private long mQueuedAudioUs;            // guarded by mAudioQueue
    private int mQueuedRate = 48000;        // guarded by mAudioQueue
    private int mQueuedChannels = 2;        // guarded by mAudioQueue
    private final Thread mAudioThread;
    private volatile boolean mHevc;
    private volatile AudioTrack mTrack;

    PlaybackSession(boolean tv, Surface surface, Handler mainHandler, Callback callback) {
        mTv = tv;
        mSurface = surface;
        mMainHandler = mainHandler;
        mCallback = callback;
        mVideoThread = new Thread(this::videoLoop, "DmbVideo");
        mAudioThread = new Thread(this::audioLoop, "DmbAudio");
        mVideoThread.start();
        mAudioThread.start();
    }

    boolean isTv() {
        return mTv;
    }

    /** The Surface was (re)created or destroyed (null). */
    void setSurface(Surface surface) {
        synchronized (mVideoLock) {
            if (mSurface == surface) {
                return;
            }
            mSurface = surface;
            mSurfaceChanged = true;
        }
    }

    /** 0..1, for the audio focus ducking. */
    void setVolume(float volume) {
        mVolume = volume;
        AudioTrack t = mTrack;
        if (t != null) {
            try {
                t.setVolume(volume);
            } catch (IllegalStateException ignored) {
            }
        }
    }

    /** Stops the threads and frees the codec and the track. Call after TdmbNative.stop(). */
    void release() {
        mRunning = false;
        mVideoThread.interrupt();
        mAudioThread.interrupt();
        try {
            mVideoThread.join(1000);
            mAudioThread.join(1000);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        mVideoQueue.clear();
        mAudioQueue.clear();
    }

    // ---- TdmbNative.Listener, on the JNI thread: copy and queue only ----

    @Override
    public void onVideoFormat(String mime, int width, int height, byte[] csd0, byte[] csd1) {
        if (!mRunning || mime == null || csd0 == null) {
            return;
        }
        boolean hevc = MIME_HEVC.equals(mime);
        if (!hevc && csd1 == null) {
            return;
        }
        mHevc = hevc;
        VideoConfig config = new VideoConfig(mime, width, height, annexB(csd0),
                csd1 != null ? annexB(csd1) : null);
        synchronized (mVideoLock) {
            mPendingConfig = config;
        }
        Log.i(TAG, "Video format " + mime + " " + width + "x" + height + " csd "
                + csd0.length + " + " + (csd1 != null ? csd1.length : 0));
    }

    @Override
    public void onVideoFrame(byte[] data, int length, long ptsUs, boolean keyFrame) {
        if (!mRunning || data == null || length <= 0) {
            return;
        }
        int n = Math.min(length, data.length);
        byte[] copy = Arrays.copyOf(data, n);
        // The engine flags the HEVC IRAPs itself; hasIdr() only knows H.264
        boolean key = keyFrame || (!mHevc && hasIdr(copy));
        if (mVideoQueue.size() >= MAX_VIDEO_QUEUE) {
            // The decoder cannot keep up: start again from a key frame
            Log.w(TAG, "Video queue full, flushing");
            mVideoQueue.clear();
        }
        mVideoQueue.offer(new VideoAu(copy, ptsUs, key));
    }

    @Override
    public void onAudioFormat(int sampleRate, int channels) {
        if (!mRunning || sampleRate <= 0 || channels <= 0) {
            return;
        }
        Log.i(TAG, "Audio format " + sampleRate + " Hz, " + channels + " ch");
        synchronized (mAudioQueue) {
            mQueuedRate = sampleRate;
            mQueuedChannels = channels;
            mAudioQueue.offer(new AudioConfig(sampleRate, channels));
        }
    }

    @Override
    public void onAudioPcm(byte[] pcm, int length, long ptsUs) {
        if (!mRunning || pcm == null || length <= 0) {
            return;
        }
        byte[] copy = Arrays.copyOf(pcm, Math.min(length, pcm.length));
        synchronized (mAudioQueue) {
            mQueuedAudioUs += durationUs(copy.length, mQueuedRate, mQueuedChannels);
            mAudioQueue.offer(new Pcm(copy, ptsUs));
            // The writer fell behind (or no track yet): drop the oldest sound
            while (mQueuedAudioUs > MAX_AUDIO_QUEUE_US) {
                Object first = null;
                for (Object o : mAudioQueue) {
                    if (o instanceof Pcm) {
                        first = o;
                        break;
                    }
                }
                if (first == null || !mAudioQueue.remove(first)) {
                    break;
                }
                mQueuedAudioUs -= durationUs(((Pcm) first).data.length, mQueuedRate,
                        mQueuedChannels);
            }
        }
        if (!mTv) {
            reportPlaying();
        }
    }

    @Override
    public void onError(int code, String message) {
        Log.w(TAG, "Native error " + code + ": " + message);
        if (!mRunning) {
            return;
        }
        mMainHandler.post(() -> {
            if (mRunning) {
                mCallback.onPlaybackError(this, code, message);
            }
        });
    }

    private void reportPlaying() {
        if (mPlayingReported) {
            return;
        }
        mPlayingReported = true;
        mMainHandler.post(() -> {
            if (mRunning) {
                mCallback.onPlaying(this);
            }
        });
    }

    // ---- Video thread ----

    private static final class OutFrame {
        final int index;
        final long ptsUs;

        OutFrame(int index, long ptsUs) {
            this.index = index;
            this.ptsUs = ptsUs;
        }
    }

    private void videoLoop() {
        MediaCodec codec = null;
        VideoConfig current = null;
        boolean waitKey = true;
        int drops = 0;
        long lastPts = AvClock.UNKNOWN;
        long videoOffsetUs = 0;         // video PTS base -> clock base
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        ArrayDeque<OutFrame> pending = new ArrayDeque<>();

        try {
            while (mRunning) {
                VideoConfig wanted;
                Surface surface;
                boolean surfaceChanged;
                synchronized (mVideoLock) {
                    if (mPendingConfig != null) {
                        wanted = mPendingConfig;
                        mPendingConfig = null;
                    } else {
                        wanted = null;
                    }
                    surface = mSurface;
                    surfaceChanged = mSurfaceChanged;
                    mSurfaceChanged = false;
                }

                // A new SPS/PPS, or the Surface went away or came back: new decoder
                boolean reconfigure = false;
                if (wanted != null && !wanted.sameAs(current)) {
                    current = wanted;
                    reconfigure = true;
                }
                if (surfaceChanged) {
                    reconfigure = true;
                }
                if (reconfigure && codec != null) {
                    pending.clear();
                    releaseCodec(codec);
                    codec = null;
                }
                if (codec == null && current != null && surface != null && surface.isValid()) {
                    codec = createCodec(current, surface);
                    waitKey = true;
                    pending.clear();
                    mClock.resetFreeRun();
                    if (codec == null) {
                        // Do not try again for every AU
                        current = null;
                    }
                }

                if (codec == null) {
                    // Nothing to decode with: keep the queue short, from a key frame on
                    VideoAu au = mVideoQueue.poll(20, TimeUnit.MILLISECONDS);
                    if (au != null && au.key) {
                        mVideoQueue.addFirst(au);
                        trimToLastKey();
                    }
                    continue;
                }

                try {
                    // Feed
                    boolean fed = false;
                    VideoAu au;
                    while ((au = mVideoQueue.peek()) != null) {
                        if (waitKey && !au.key) {
                            mVideoQueue.poll();
                            continue;
                        }
                        int in = codec.dequeueInputBuffer(0);
                        if (in < 0) {
                            break;
                        }
                        mVideoQueue.poll();
                        ByteBuffer buf = codec.getInputBuffer(in);
                        if (buf == null || buf.capacity() < au.data.length) {
                            Log.w(TAG, "AU of " + au.data.length + " bytes does not fit");
                            codec.queueInputBuffer(in, 0, 0, au.ptsUs, 0);
                            continue;
                        }
                        buf.clear();
                        buf.put(au.data);
                        codec.queueInputBuffer(in, 0, au.data.length, Math.max(au.ptsUs, 0),
                                au.key ? MediaCodec.BUFFER_FLAG_KEY_FRAME : 0);
                        waitKey = false;
                        fed = true;
                    }

                    // Drain
                    int out = codec.dequeueOutputBuffer(info, fed ? 0 : 5_000);
                    while (out != MediaCodec.INFO_TRY_AGAIN_LATER) {
                        if (out == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                            onOutputFormat(codec.getOutputFormat());
                        } else if (out >= 0) {
                            pending.addLast(new OutFrame(out, info.presentationTimeUs));
                        }
                        out = codec.dequeueOutputBuffer(info, 0);
                    }

                    // Present by the clock
                    OutFrame f;
                    while ((f = pending.peekFirst()) != null) {
                        long clock = mClock.nowUs(f.ptsUs + videoOffsetUs);
                        long nowNs = System.nanoTime();
                        if (lastPts != AvClock.UNKNOWN && Math.abs(f.ptsUs - lastPts) > 3_000_000) {
                            // The timestamps jumped: let the free running clock follow
                            mClock.resetFreeRun();
                            videoOffsetUs = 0;
                        }
                        if (clock == AvClock.UNKNOWN) {
                            codec.releaseOutputBuffer(f.index, nowNs);
                        } else {
                            long delta = f.ptsUs + videoOffsetUs - clock;
                            if (delta > OUT_OF_SYNC_US || delta < -OUT_OF_SYNC_US) {
                                // The video timestamps are on another base than
                                // the audio: follow the clock with an offset
                                // rather than show the frames as they come
                                videoOffsetUs = clock - f.ptsUs;
                                Log.i(TAG, "Video re-anchored, offset " + videoOffsetUs + " us");
                                codec.releaseOutputBuffer(f.index, nowNs);
                                drops = 0;
                            } else if (delta < -LATE_US && drops < MAX_CONSECUTIVE_DROPS) {
                                codec.releaseOutputBuffer(f.index, false);
                                drops++;
                            } else if (delta <= EARLY_US) {
                                codec.releaseOutputBuffer(f.index, nowNs + Math.max(delta, 0) * 1000);
                                drops = 0;
                            } else {
                                // Too early: keep it and look again shortly
                                break;
                            }
                        }
                        lastPts = f.ptsUs;
                        pending.pollFirst();
                        reportPlaying();
                    }
                    if (!fed && !pending.isEmpty()) {
                        Thread.sleep(4);
                    }
                } catch (IllegalStateException e) { // CodecException too
                    Log.e(TAG, "Decoder failed, starting over", e);
                    pending.clear();
                    releaseCodec(codec);
                    codec = null;
                    VideoConfig retry = current;
                    current = null;
                    synchronized (mVideoLock) {
                        if (mPendingConfig == null) {
                            mPendingConfig = retry;
                        }
                    }
                    Thread.sleep(100);
                }
            }
        } catch (InterruptedException e) {
            // released
        } finally {
            if (codec != null) {
                releaseCodec(codec);
            }
        }
    }

    /** Without a decoder, keep only the AUs from the last key frame on. */
    private void trimToLastKey() {
        VideoAu last = null;
        for (VideoAu au : mVideoQueue) {
            if (au.key) {
                last = au;
            }
        }
        if (last == null) {
            mVideoQueue.clear();
            return;
        }
        while (mVideoQueue.peekFirst() != last && mVideoQueue.pollFirst() != null) {
            // drop
        }
    }

    private MediaCodec createCodec(VideoConfig config, Surface surface) {
        boolean hevc = MIME_HEVC.equals(config.mime);
        // The HD services are 1280x720 HEVC, the others 320x240 H.264
        int w = config.width > 0 ? config.width : hevc ? 1280 : 320;
        int h = config.height > 0 ? config.height : hevc ? 720 : 240;
        MediaFormat format = MediaFormat.createVideoFormat(config.mime, w, h);
        format.setByteBuffer("csd-0", ByteBuffer.wrap(config.csd0));
        if (config.csd1 != null) {
            format.setByteBuffer("csd-1", ByteBuffer.wrap(config.csd1));
        }
        format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 512 * 1024);
        MediaCodec codec = null;
        try {
            codec = MediaCodec.createDecoderByType(config.mime);
            Log.i(TAG, "Decoder " + codec.getName() + " for " + w + "x" + h);
            codec.configure(format, surface, null, 0);
            codec.start();
            if (config.width > 0 && config.height > 0) {
                postVideoSize(config.width, config.height);
            }
            return codec;
        } catch (Exception e) {
            Log.e(TAG, "Cannot create the " + config.mime + " decoder", e);
            if (codec != null) {
                codec.release();
            }
            mMainHandler.post(() -> {
                if (mRunning) {
                    mCallback.onPlaybackError(this, 2, config.mime + " decoder: "
                            + e.getMessage());
                }
            });
            return null;
        }
    }

    private static void releaseCodec(MediaCodec codec) {
        try {
            codec.stop();
        } catch (Exception ignored) {
        }
        try {
            codec.release();
        } catch (Exception ignored) {
        }
    }

    private void onOutputFormat(MediaFormat format) {
        Log.i(TAG, "Output format " + format);
        int w = format.getInteger(MediaFormat.KEY_WIDTH);
        int h = format.getInteger(MediaFormat.KEY_HEIGHT);
        if (format.containsKey("crop-left") && format.containsKey("crop-right")) {
            w = format.getInteger("crop-right") - format.getInteger("crop-left") + 1;
        }
        if (format.containsKey("crop-top") && format.containsKey("crop-bottom")) {
            h = format.getInteger("crop-bottom") - format.getInteger("crop-top") + 1;
        }
        if (format.containsKey("sar-width") && format.containsKey("sar-height")) {
            int sw = format.getInteger("sar-width");
            int sh = format.getInteger("sar-height");
            if (sw > 0 && sh > 0 && sw != sh) {
                w = (int) ((long) w * sw / sh);
            }
        }
        if (w > 0 && h > 0) {
            postVideoSize(w, h);
        }
    }

    private void postVideoSize(int w, int h) {
        mMainHandler.post(() -> {
            if (mRunning) {
                mCallback.onVideoSize(this, w, h);
            }
        });
    }

    // ---- Audio thread ----

    private void audioLoop() {
        AudioTrack track = null;
        int rate = 0;
        int channels = 0;
        boolean buffering = true;
        long bufferingSinceNs = 0;
        try {
            while (mRunning) {
                if (buffering) {
                    long queued;
                    synchronized (mAudioQueue) {
                        queued = mQueuedAudioUs;
                    }
                    long now = System.nanoTime();
                    if (bufferingSinceNs == 0) {
                        bufferingSinceNs = now;
                    }
                    if (queued < AUDIO_PREBUFFER_US
                            && (queued == 0 || now - bufferingSinceNs < AUDIO_PREBUFFER_MAX_NS)) {
                        Thread.sleep(10);
                        continue;
                    }
                    buffering = false;
                    bufferingSinceNs = 0;
                }
                Object item = mAudioQueue.poll(50, TimeUnit.MILLISECONDS);
                if (item == null) {
                    // Ran dry: gather again rather than play every crumb
                    buffering = true;
                    continue;
                }
                if (item instanceof AudioConfig) {
                    AudioConfig c = (AudioConfig) item;
                    if (track == null || c.sampleRate != rate || c.channels != channels) {
                        if (track != null) {
                            releaseTrack(track);
                        }
                        rate = c.sampleRate;
                        channels = c.channels;
                        track = createTrack(rate, channels);
                        mTrack = track;
                        mClock.setTrack(track, rate);
                    }
                    continue;
                }
                Pcm pcm = (Pcm) item;
                synchronized (mAudioQueue) {
                    mQueuedAudioUs -= durationUs(pcm.data.length, mQueuedRate, mQueuedChannels);
                    if (mQueuedAudioUs < 0) {
                        mQueuedAudioUs = 0;
                    }
                }
                if (track == null) {
                    continue;
                }
                int frameBytes = 2 * channels;
                int len = pcm.data.length - pcm.data.length % frameBytes;
                mClock.onAudioWrite(pcm.ptsUs, len / frameBytes);
                int off = 0;
                while (off < len && mRunning) {
                    int n = track.write(pcm.data, off, len - off, AudioTrack.WRITE_BLOCKING);
                    if (n < 0) {
                        Log.w(TAG, "AudioTrack.write: " + n);
                        break;
                    }
                    off += n;
                }
            }
        } catch (InterruptedException e) {
            // released
        } finally {
            mTrack = null;
            if (track != null) {
                releaseTrack(track);
            }
        }
    }

    private AudioTrack createTrack(int rate, int channels) {
        int mask = channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
        int min = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
        // About a quarter of a second: enough against jitter, short enough for sync
        int size = Math.max(min * 2, rate * channels * 2 / 4);
        try {
            AudioTrack track = new AudioTrack.Builder()
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                            .build())
                    .setAudioFormat(new AudioFormat.Builder()
                            .setSampleRate(rate)
                            .setChannelMask(mask)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                            .build())
                    .setTransferMode(AudioTrack.MODE_STREAM)
                    .setBufferSizeInBytes(size)
                    .build();
            track.setVolume(mVolume);
            track.play();
            return track;
        } catch (Exception e) {
            Log.e(TAG, "Cannot create the AudioTrack " + rate + " Hz " + channels + " ch", e);
            mMainHandler.post(() -> {
                if (mRunning) {
                    mCallback.onPlaybackError(this, 3, "AudioTrack: " + e.getMessage());
                }
            });
            return null;
        }
    }

    private static void releaseTrack(AudioTrack track) {
        try {
            track.pause();
            track.flush();
            track.stop();
        } catch (IllegalStateException ignored) {
        }
        track.release();
    }

    // ---- Helpers ----

    private static long durationUs(int bytes, int rate, int channels) {
        if (rate <= 0 || channels <= 0) {
            return 0;
        }
        return bytes / (2L * channels) * 1_000_000L / rate;
    }

    /** Adds a start code when a parameter set comes without one. */
    private static byte[] annexB(byte[] nal) {
        if (nal.length >= 4 && nal[0] == 0 && nal[1] == 0
                && (nal[2] == 1 || (nal[2] == 0 && nal[3] == 1))) {
            return nal.clone();
        }
        byte[] out = new byte[nal.length + 4];
        out[3] = 1;
        System.arraycopy(nal, 0, out, 4, nal.length);
        return out;
    }

    /** Whether an Annex-B AU holds an IDR slice (NAL type 5). */
    static boolean hasIdr(byte[] au) {
        int zeros = 0;
        for (int i = 0; i < au.length; i++) {
            int b = au[i] & 0xff;
            if (b == 0) {
                zeros++;
                continue;
            }
            if (b == 1 && zeros >= 2 && i + 1 < au.length) {
                int type = au[i + 1] & 0x1f;
                if (type == 5) {
                    return true;
                }
            }
            zeros = 0;
        }
        return false;
    }
}
