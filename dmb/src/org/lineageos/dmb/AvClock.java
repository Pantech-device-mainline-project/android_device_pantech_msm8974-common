/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.media.AudioTimestamp;
import android.media.AudioTrack;

import java.util.ArrayDeque;

/**
 * The playback clock. The audio is the master: the PTS of each PCM chunk is
 * mapped to the frame position it was written at, and the frame the
 * AudioTrack is playing now (getTimestamp, extrapolated) gives the media time.
 * Without audio, a free running clock anchored on the video takes over.
 */
final class AvClock {
    static final long UNKNOWN = Long.MIN_VALUE;

    /** How long the video waits for the audio clock before it runs on its own. */
    private static final long AUDIO_WAIT_NS = 600_000_000L;
    /**
     * The lead the free running clock gives the decoder: the tuner hands the
     * stream over in bursts of 32 TS packets (about 140 ms at 350 kbit/s),
     * so a frame may come that much after its neighbours.
     */
    private static final long FREE_RUN_LEAD_US = 400_000L;

    private final AudioTimestamp mTimestamp = new AudioTimestamp();
    /** {first frame of the segment, its PTS in us} */
    private final ArrayDeque<long[]> mSegments = new ArrayDeque<>();

    private AudioTrack mTrack;
    private int mSampleRate;
    private long mFramesWritten;
    private long mLastAudioPts = UNKNOWN;
    private long mLastAudioWriteNs;

    private long mFreeRunBasePts = UNKNOWN;
    private long mFreeRunBaseNs;
    private long mFirstVideoNs;

    /** A new AudioTrack (format change): the frame count starts over. */
    synchronized void setTrack(AudioTrack track, int sampleRate) {
        mTrack = track;
        mSampleRate = sampleRate;
        mFramesWritten = 0;
        mSegments.clear();
    }

    /** Called by the audio writer before it writes frames with this PTS. */
    synchronized void onAudioWrite(long ptsUs, int frames) {
        if (ptsUs >= 0) {
            long[] last = mSegments.peekLast();
            // Skip segments that only continue the previous one
            boolean contiguous = last != null && mSampleRate > 0
                    && Math.abs(last[1] + (mFramesWritten - last[0]) * 1_000_000L / mSampleRate
                            - ptsUs) < 2_000;
            if (!contiguous) {
                mSegments.addLast(new long[] { mFramesWritten, ptsUs });
                while (mSegments.size() > 64) {
                    mSegments.removeFirst();
                }
            }
            mLastAudioPts = ptsUs;
        }
        mFramesWritten += frames;
        mLastAudioWriteNs = System.nanoTime();
    }

    /** The media time of the audio that is heard now, or UNKNOWN. */
    private long audioNowUs() {
        if (mTrack == null || mSampleRate <= 0 || mSegments.isEmpty()) {
            return UNKNOWN;
        }
        // The audio stalled (no signal, radio, stream gap): it is no clock
        if (System.nanoTime() - mLastAudioWriteNs > 1_000_000_000L) {
            return UNKNOWN;
        }
        long played;
        try {
            if (mTrack.getPlayState() != AudioTrack.PLAYSTATE_PLAYING) {
                return UNKNOWN;
            }
            if (mTrack.getTimestamp(mTimestamp) && mTimestamp.nanoTime > 0) {
                played = mTimestamp.framePosition
                        + (System.nanoTime() - mTimestamp.nanoTime) * mSampleRate / 1_000_000_000L;
            } else {
                played = mTrack.getPlaybackHeadPosition() & 0xffffffffL;
                if (played == 0) {
                    return UNKNOWN;
                }
            }
        } catch (IllegalStateException e) {
            return UNKNOWN;
        }
        if (played > mFramesWritten) {
            played = mFramesWritten;
        }
        // Drop the segments already played out, keep the one playing
        while (mSegments.size() > 1) {
            long[] second = null;
            int i = 0;
            for (long[] s : mSegments) {
                if (i++ == 1) {
                    second = s;
                    break;
                }
            }
            if (second != null && second[0] <= played) {
                mSegments.removeFirst();
            } else {
                break;
            }
        }
        long[] seg = mSegments.peekFirst();
        if (seg == null || played < seg[0]) {
            return UNKNOWN;
        }
        return seg[1] + (played - seg[0]) * 1_000_000L / mSampleRate;
    }

    /**
     * The media time to show the video against, or UNKNOWN to show it at once.
     * ptsUs is the frame about to be shown: it anchors the free running clock.
     */
    synchronized long nowUs(long ptsUs) {
        long now = System.nanoTime();
        long audio = audioNowUs();
        if (audio != UNKNOWN) {
            mFreeRunBasePts = UNKNOWN;
            return audio;
        }
        if (mFirstVideoNs == 0) {
            mFirstVideoNs = now;
        }
        // Give the audio a moment to start before the video runs on its own
        if (now - mFirstVideoNs < AUDIO_WAIT_NS && mLastAudioPts == UNKNOWN) {
            return UNKNOWN;
        }
        if (mFreeRunBasePts == UNKNOWN) {
            mFreeRunBasePts = ptsUs;
            mFreeRunBaseNs = now + FREE_RUN_LEAD_US * 1000;
        }
        return mFreeRunBasePts + (now - mFreeRunBaseNs) / 1000;
    }

    /** The video jumped (discontinuity): anchor the free running clock again. */
    synchronized void resetFreeRun() {
        mFreeRunBasePts = UNKNOWN;
    }
}
