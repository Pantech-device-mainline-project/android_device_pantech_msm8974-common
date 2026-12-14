/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

/**
 * The JNI interface of libtdmb_jni. The native library builds {@link Ensemble}
 * and {@link Service} and calls {@link Listener} by these exact names.
 */
public final class TdmbNative {
    static { System.loadLibrary("tdmb_jni"); }

    private TdmbNative() {}

    /** Opens /dev/tdmb and powers the tuner on; false on failure. */
    public static native boolean open();
    /** Stops, powers off and closes. */
    public static native void close();
    /** Tune freqKhz and collect the FIC for up to timeoutMs. null when there is no lock or no services. */
    public static native Ensemble scan(int freqKhz, int timeoutMs);
    /** Start a service; the callbacks come from a native thread. */
    public static native boolean start(int freqKhz, int subchId, int type, int bitrateKbps, Listener l);
    /** Plays a recorded TS file (type 2) or MP2 file (type 1) at real-time pace, without /dev/tdmb. */
    public static native boolean startFile(String path, int type, Listener l);
    public static native void stop();
    /** {locked, pcber, rsber, rssi, level, dropped} */
    public static native int[] signal();
    /** Where the HD CAS client keeps its card; before the first start. */
    public static native void setCasDir(String dir);

    public static final class Ensemble {
        public int freqKhz;
        public int eid;
        public byte[] label;
        public Service[] services;
    }

    public static final class Service {
        public int sid;
        public byte[] label;
        public int type;   // 1 radio (DAB MP2), 2 TV (DMB), 3 data
        public int subchId;
        public int bitrateKbps;
    }

    public interface Listener {
        /**
         * The video codec config, before the first AU and on change: mime
         * "video/avc" (csd0 SPS, csd1 PPS) or "video/hevc" for the HD
         * services (csd0 VPS + SPS + PPS, csd1 null). Annex-B NALs.
         */
        void onVideoFormat(String mime, int width, int height, byte[] csd0, byte[] csd1);
        /** One H.264 / HEVC AU in Annex-B. */
        void onVideoFrame(byte[] data, int length, long ptsUs, boolean keyFrame);
        void onAudioFormat(int sampleRate, int channels);
        /** 16-bit interleaved PCM. */
        void onAudioPcm(byte[] pcm, int length, long ptsUs);
        /** A problem, for the log and UI: 1 no signal, 2 stream error, 3 audio decoder error. */
        void onError(int code, String message);
    }
}
