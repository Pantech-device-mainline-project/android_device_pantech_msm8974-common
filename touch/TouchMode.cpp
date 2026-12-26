/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vendor.lineage.touch@1.0-service.pantech"

#include "TouchMode.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <glob.h>
#include <linux/netlink.h>
#include <sys/socket.h>
#include <sys/system_properties.h>

#include <thread>

namespace vendor::lineage::touch::pantech {

using android::base::GetBoolProperty;
using android::base::GetProperty;
using android::base::ReadFileToString;
using android::base::SetProperty;
using android::base::Trim;
using android::base::unique_fd;
using android::base::WriteStringToFile;

namespace {

constexpr char kModeGlob[] = "/sys/bus/i2c/devices/*/touch_mode";
constexpr char kPenState[] = "/sys/devices/platform/vpen-detect/state";
constexpr char kPenUevent[] = "PEN_STATE=";

// Set by the settings of the touch HAL and of the pen app
constexpr char kGloveProp[] = "persist.vendor.touch.glove";
constexpr char kPenModeProp[] = "persist.vendor.vpen.mode";

enum Mode {
    MODE_NORMAL = 0,
    MODE_GLOVE = 1,
    MODE_PEN_LETTER = 2,
    MODE_PEN_DRAW = 3,
};

}  // namespace

TouchMode& TouchMode::get() {
    static TouchMode instance;
    return instance;
}

TouchMode::TouchMode() {
    glob_t g;

    if (!glob(kModeGlob, 0, nullptr, &g) && g.gl_pathc) mModePath = g.gl_pathv[0];
    globfree(&g);

    if (mModePath.empty()) LOG(ERROR) << "No touch_mode";
}

bool TouchMode::gloveEnabled() {
    return GetBoolProperty(kGloveProp, false);
}

bool TouchMode::setGloveEnabled(bool enabled) {
    if (!SetProperty(kGloveProp, enabled ? "1" : "0")) return false;

    update();
    return true;
}

// Without a pen slot the pen never comes out
bool TouchMode::penIn() {
    std::string state;

    if (!ReadFileToString(kPenState, &state)) return true;

    return Trim(state) != "0";
}

void TouchMode::update() {
    std::lock_guard<std::mutex> lock(mLock);
    std::string penMode = GetProperty(kPenModeProp, "letter");
    int mode;

    if (!penIn() && penMode == "letter")
        mode = MODE_PEN_LETTER;
    else if (!penIn() && penMode == "draw")
        mode = MODE_PEN_DRAW;
    else if (gloveEnabled())
        mode = MODE_GLOVE;
    else
        mode = MODE_NORMAL;

    if (mode == mMode || mModePath.empty()) return;

    if (!WriteStringToFile(std::to_string(mode), mModePath)) {
        PLOG(ERROR) << "Cannot set the touch mode " << mode;
        return;
    }

    LOG(INFO) << "Touch mode " << mode;
    mMode = mode;
}

// The uevents of the pen slot
void TouchMode::watchPen() {
    struct sockaddr_nl addr = {
            .nl_family = AF_NETLINK,
            .nl_groups = 1,
    };
    unique_fd fd(socket(PF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT));
    char buf[2048];

    if (fd < 0 || bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr))) {
        PLOG(ERROR) << "Cannot listen to the uevents";
        return;
    }

    for (;;) {
        ssize_t len = recv(fd, buf, sizeof(buf) - 1, 0);

        if (len <= 0) continue;
        buf[len] = '\0';

        // NUL separated fields
        for (char* field = buf; field < buf + len; field += strlen(field) + 1) {
            if (!strncmp(field, kPenUevent, strlen(kPenUevent))) {
                update();
                break;
            }
        }
    }
}

// The pen setting of the pen app
void TouchMode::watchPenSetting() {
    uint32_t serial = 0;

    for (;;) {
        const prop_info* pi = __system_property_find(kPenModeProp);

        if (!pi) {
            // Until the app sets it first
            __system_property_wait(nullptr, serial, &serial, nullptr);
            continue;
        }

        __system_property_wait(pi, serial, &serial, nullptr);
        update();
    }
}

void TouchMode::start() {
    update();

    if (!access(kPenState, F_OK)) {
        std::thread(&TouchMode::watchPen, this).detach();
        std::thread(&TouchMode::watchPenSetting, this).detach();
    }
}

}  // namespace vendor::lineage::touch::pantech
