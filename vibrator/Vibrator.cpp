/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vibrator-msm8974"

#include "Vibrator.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <android-base/logging.h>
#include <android-base/properties.h>

#include <cmath>
#include <cstring>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

namespace {

constexpr const char* kInputDir = "/dev/input";
constexpr const char* kDeviceName = "pm8xxx_vib_ffmemless";

// The weakest magnitude that still spins the motor
constexpr uint16_t kMinMagnitude = 0x6000;

// The click and tick effects: their length in ms, by strength, for a medium
// click of kClickMs[1]; a heavier motor takes longer to spin up, and its
// device stretches them all with ro.vendor.vibrator.click_ms
constexpr int32_t kClickMs[] = {15, 20, 30};
constexpr int32_t kTickMs[] = {8, 10, 15};
constexpr int32_t kHeavyClickMs[] = {30, 40, 50};

ndk::ScopedAStatus unsupported() {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

int openVibrator() {
    DIR* dir = opendir(kInputDir);
    if (!dir) {
        PLOG(ERROR) << "Failed to open " << kInputDir;
        return -1;
    }

    int found = -1;
    while (struct dirent* ent = readdir(dir)) {
        if (strncmp(ent->d_name, "event", 5)) continue;

        std::string path = std::string(kInputDir) + "/" + ent->d_name;
        int fd = TEMP_FAILURE_RETRY(open(path.c_str(), O_RDWR | O_CLOEXEC));
        if (fd < 0) continue;

        char name[64] = {};
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) > 0 && !strcmp(name, kDeviceName)) {
            LOG(INFO) << "Vibrator at " << path;
            found = fd;
            break;
        }
        close(fd);
    }
    closedir(dir);

    if (found < 0) LOG(ERROR) << "No " << kDeviceName << " input device";
    return found;
}

}  // namespace

Vibrator::Vibrator()
    : mFd(openVibrator()),
      mClickMs(::android::base::GetIntProperty("ro.vendor.vibrator.click_ms", kClickMs[1], 1,
                                               1000)) {}

Vibrator::~Vibrator() {
    std::lock_guard<std::mutex> lock(mLock);
    stopLocked();
}

bool Vibrator::playLocked(int32_t timeoutMs, uint16_t magnitude) {
    if (mFd < 0) return false;

    stopLocked();

    struct ff_effect effect = {};
    effect.type = FF_RUMBLE;
    effect.id = -1;
    effect.replay.length = std::min(timeoutMs, 0x7fff);
    effect.u.rumble.strong_magnitude = magnitude;

    if (ioctl(mFd, EVIOCSFF, &effect) < 0) {
        PLOG(ERROR) << "Failed to upload the effect";
        return false;
    }
    mEffectId = effect.id;

    struct input_event play = {};
    play.type = EV_FF;
    play.code = mEffectId;
    play.value = 1;
    if (write(mFd, &play, sizeof(play)) != sizeof(play)) {
        PLOG(ERROR) << "Failed to play the effect";
        return false;
    }
    return true;
}

void Vibrator::stopLocked() {
    if (mFd < 0 || mEffectId < 0) return;

    struct input_event stop = {};
    stop.type = EV_FF;
    stop.code = mEffectId;
    stop.value = 0;
    if (write(mFd, &stop, sizeof(stop)) != sizeof(stop)) PLOG(ERROR) << "Failed to stop";

    if (ioctl(mFd, EVIOCRMFF, mEffectId) < 0) PLOG(ERROR) << "Failed to remove the effect";
    mEffectId = -1;
}

void Vibrator::notifyLater(int32_t timeoutMs,
                           const std::shared_ptr<IVibratorCallback>& callback) {
    if (!callback) return;

    std::thread([=] {
        usleep(timeoutMs * 1000);
        if (!callback->onComplete().isOk()) LOG(ERROR) << "Failed to call onComplete";
    }).detach();
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
                    IVibrator::CAP_AMPLITUDE_CONTROL;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    std::lock_guard<std::mutex> lock(mLock);
    stopLocked();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    std::lock_guard<std::mutex> lock(mLock);
    if (!playLocked(timeoutMs, mMagnitude))
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_SERVICE_SPECIFIC));

    notifyLater(timeoutMs, callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    int s;
    switch (strength) {
        case EffectStrength::LIGHT:
            s = 0;
            break;
        case EffectStrength::MEDIUM:
            s = 1;
            break;
        case EffectStrength::STRONG:
            s = 2;
            break;
        default:
            return unsupported();
    }

    int32_t ms;
    switch (effect) {
        case Effect::CLICK:
        case Effect::POP:
            ms = kClickMs[s];
            break;
        case Effect::TICK:
        case Effect::TEXTURE_TICK:
            ms = kTickMs[s];
            break;
        case Effect::HEAVY_CLICK:
        case Effect::THUD:
            ms = kHeavyClickMs[s];
            break;
        case Effect::DOUBLE_CLICK:
            ms = kClickMs[s] * 2;
            break;
        default:
            return unsupported();
    }
    ms = ms * mClickMs / kClickMs[1];

    std::lock_guard<std::mutex> lock(mLock);
    if (!playLocked(ms, 0xffff))
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_SERVICE_SPECIFIC));

    notifyLater(ms, callback);
    *_aidl_return = ms;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {Effect::CLICK,       Effect::POP,         Effect::TICK,
                     Effect::TEXTURE_TICK, Effect::HEAVY_CLICK, Effect::THUD,
                     Effect::DOUBLE_CLICK};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (amplitude <= 0.0f || amplitude > 1.0f)
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_ILLEGAL_ARGUMENT));

    std::lock_guard<std::mutex> lock(mLock);
    mMagnitude = kMinMagnitude + std::lround(amplitude * (0xffff - kMinMagnitude));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>* supported) {
    *supported = {};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive, int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>&,
                                     const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return) {
    *_aidl_return = {};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t, Effect, EffectStrength) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getQFactor(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking>* supported) {
    *supported = {};
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle>&,
                                         const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
