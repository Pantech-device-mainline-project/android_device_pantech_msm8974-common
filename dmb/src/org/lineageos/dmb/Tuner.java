/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.util.Log;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Serialises every TdmbNative call on one thread: powering on takes up to
 * seconds and a scan blocks for its timeout, so none of it runs on the UI
 * thread, and open/scan/start/stop/close never overlap.
 */
final class Tuner {
    private static final String TAG = "DmbTuner";

    private final ExecutorService mExecutor = Executors.newSingleThreadExecutor(
            r -> new Thread(r, "DmbTuner"));

    // Only touched on the tuner thread
    private boolean mOpened;
    private boolean mLibraryFailed;

    void execute(Runnable r) {
        mExecutor.execute(() -> {
            try {
                r.run();
            } catch (Throwable t) {
                Log.e(TAG, "Tuner task failed", t);
            }
        });
    }

    /** Queues where the HD CAS client keeps its card, ahead of any start. */
    void setCasDir(String dir) {
        execute(() -> {
            if (mLibraryFailed) {
                return;
            }
            try {
                TdmbNative.setCasDir(dir);
            } catch (LinkageError e) {
                Log.e(TAG, "libtdmb_jni is missing", e);
                mLibraryFailed = true;
            }
        });
    }

    // ---- The following run on the tuner thread only ----

    /** Opens and powers the tuner on, once. */
    boolean ensureOpen() {
        if (mOpened) {
            return true;
        }
        if (mLibraryFailed) {
            return false;
        }
        try {
            long t = System.currentTimeMillis();
            mOpened = TdmbNative.open();
            Log.i(TAG, "open: " + mOpened + " in " + (System.currentTimeMillis() - t) + " ms");
        } catch (LinkageError e) {
            Log.e(TAG, "libtdmb_jni is missing", e);
            mLibraryFailed = true;
            mOpened = false;
        }
        return mOpened;
    }

    boolean isOpen() {
        return mOpened;
    }

    void stopService() {
        if (mLibraryFailed) {
            return;
        }
        try {
            TdmbNative.stop();
        } catch (LinkageError e) {
            mLibraryFailed = true;
        }
    }

    /** Stops and powers off. */
    void close() {
        if (mLibraryFailed || !mOpened) {
            return;
        }
        try {
            TdmbNative.close();
        } catch (LinkageError e) {
            mLibraryFailed = true;
        }
        mOpened = false;
    }

    /** The signal, or null when the tuner is closed. */
    int[] signal() {
        if (!mOpened) {
            return null;
        }
        int[] s = TdmbNative.signal();
        return s != null && s.length >= 5 ? s : null;
    }

    /** Whether the library loads at all (startFile needs no device). */
    boolean libraryAvailable() {
        if (mLibraryFailed) {
            return false;
        }
        try {
            Class.forName(TdmbNative.class.getName(), true, Tuner.class.getClassLoader());
            return true;
        } catch (Throwable e) {
            Log.e(TAG, "libtdmb_jni is missing", e);
            mLibraryFailed = true;
            return false;
        }
    }
}
