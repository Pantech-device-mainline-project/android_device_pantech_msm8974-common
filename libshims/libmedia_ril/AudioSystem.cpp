/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "libmedia_ril"

#include <log/log.h>
#include <utils/Errors.h>
#include <utils/String8.h>

/*
 * What libril-qc-qmi-1.so uses of android::AudioSystem. It tells the audio
 * HAL of the vendor about the state of a call through these; the audio HAL
 * here takes its routing from the framework, so they are only logged.
 */
namespace android {

class AudioSystem {
  public:
    static status_t setParameters(int ioHandle, const String8& keyValuePairs);
    static String8 getParameters(int ioHandle, const String8& keys);
    static status_t setErrorCallback(void (*cb)(status_t err));
};

status_t AudioSystem::setParameters(int ioHandle, const String8& keyValuePairs) {
    ALOGI("setParameters(%d, %s)", ioHandle, keyValuePairs.string());
    return OK;
}

String8 AudioSystem::getParameters(int ioHandle, const String8& keys) {
    ALOGI("getParameters(%d, %s)", ioHandle, keys.string());
    return String8("");
}

status_t AudioSystem::setErrorCallback(void (*)(status_t err)) {
    return OK;
}

}  // namespace android
