/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aidl/android/hardware/power/BnPower.h>

using ::aidl::android::hardware::power::Mode;

namespace aidl {
namespace android {
namespace hardware {
namespace power {
namespace impl {

/*
 * There is no perf lock server on msm8974, which the HAL would ask for these:
 * leave them to schedutil, and to cpu_input_boost for the touches.
 */
bool isDeviceSpecificModeSupported(Mode type, bool* _aidl_return) {
    switch (type) {
        case Mode::LAUNCH:
        case Mode::INTERACTIVE:
            *_aidl_return = false;
            return true;
        default:
            return false;
    }
}

bool setDeviceSpecificMode(Mode type, bool /*enabled*/) {
    switch (type) {
        case Mode::LAUNCH:
        case Mode::INTERACTIVE:
            return true;
        default:
            return false;
    }
}

}  // namespace impl
}  // namespace power
}  // namespace hardware
}  // namespace android
}  // namespace aidl
