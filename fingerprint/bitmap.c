/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "libjnigraphics_fpc1080"

#include <log/log.h>

/*
 * The bitmap functions of libjnigraphics.so that libfpc1080_jni.so imports.
 * There are no bitmaps in the fingerprint HAL; the functions of the engine
 * that it calls do not get here.
 */
#define ANDROID_BITMAP_RESULT_BAD_PARAMETER (-1)

int AndroidBitmap_getInfo(void* env, void* bitmap, void* info);
int AndroidBitmap_lockPixels(void* env, void* bitmap, void** pixels);
int AndroidBitmap_unlockPixels(void* env, void* bitmap);

int AndroidBitmap_getInfo(void* env __unused, void* bitmap __unused, void* info __unused) {
    ALOGE("%s: there are no bitmaps here", __func__);
    return ANDROID_BITMAP_RESULT_BAD_PARAMETER;
}

int AndroidBitmap_lockPixels(void* env __unused, void* bitmap __unused, void** pixels __unused) {
    ALOGE("%s: there are no bitmaps here", __func__);
    return ANDROID_BITMAP_RESULT_BAD_PARAMETER;
}

int AndroidBitmap_unlockPixels(void* env __unused, void* bitmap __unused) {
    ALOGE("%s: there are no bitmaps here", __func__);
    return ANDROID_BITMAP_RESULT_BAD_PARAMETER;
}
