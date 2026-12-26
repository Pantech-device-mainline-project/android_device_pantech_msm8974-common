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
constexpr char kKeyGloveGlob[] = "/sys/bus/i2c/devices/*/glove_mode";
constexpr char kPenSlot[] = "/sys/devices/platform/vpen-detect/state";
constexpr char kPenUevent[] = "PEN_STATE=";

constexpr char kPenProp[] = "ro.vendor.touch.pen";
// Set by this HAL from the settings
constexpr char kGloveProp[] = "persist.vendor.touch.glove";
// Set by the pen settings where the pen is switched on: 0 or 1
constexpr char kStylusProp[] = "persist.vendor.touch.stylus";
// Set by the pen app of the note phones: off, letter or draw
constexpr char kPenModeProp[] = "persist.vendor.vpen.mode";

enum Mode {
    MODE_NORMAL = 0,
    MODE_GLOVE = 1,
    MODE_PEN = 2,
    MODE_PEN_DRAW = 3,
};

std::string findOne(const char* pattern) {
    std::string path;
    glob_t g;

    if (!glob(pattern, 0, nullptr, &g) && g.gl_pathc) path = g.gl_pathv[0];
    globfree(&g);

    return path;
}

}  // namespace

TouchMode& TouchMode::get() {
    static TouchMode instance;
    return instance;
}

TouchMode::TouchMode()
    : mPen(GetProperty(kPenProp, "")),
      mModePath(findOne(kModeGlob)),
      mKeyGlovePath(findOne(kKeyGloveGlob)) {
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

// The pen mode in use, or the normal mode without the pen
int TouchMode::penMode() {
    if (mPen == "switch") return GetBoolProperty(kStylusProp, false) ? MODE_PEN : MODE_NORMAL;

    if (mPen == "slot") {
        std::string state;

        if (!ReadFileToString(kPenSlot, &state) || Trim(state) != "0") return MODE_NORMAL;

        std::string mode = GetProperty(kPenModeProp, "letter");
        if (mode == "letter") return MODE_PEN;
        if (mode == "draw") return MODE_PEN_DRAW;
    }

    return MODE_NORMAL;
}

void TouchMode::update() {
    std::lock_guard<std::mutex> lock(mLock);
    int mode = penMode();

    if (mode == MODE_NORMAL && gloveEnabled()) mode = MODE_GLOVE;

    if (mode == mMode || mModePath.empty()) return;

    if (!WriteStringToFile(std::to_string(mode), mModePath)) {
        PLOG(ERROR) << "Cannot set the touch mode " << mode;
        return;
    }

    // The keys take gloves and pens alike, as the vendor ROM had them
    if (!mKeyGlovePath.empty() &&
        !WriteStringToFile(mode == MODE_NORMAL ? "0" : "1", mKeyGlovePath))
        PLOG(ERROR) << "Cannot set the glove mode of the keys";

    LOG(INFO) << "Touch mode " << mode;
    mMode = mode;
}

// The uevents of the pen slot
void TouchMode::watchPenSlot() {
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

// A setting of the pen app
void TouchMode::watchProp(const char* name) {
    uint32_t serial = 0;

    for (;;) {
        const prop_info* pi = __system_property_find(name);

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

    if (mPen == "slot") {
        std::thread(&TouchMode::watchPenSlot, this).detach();
        std::thread(&TouchMode::watchProp, this, kPenModeProp).detach();
    } else if (mPen == "switch") {
        std::thread(&TouchMode::watchProp, this, kStylusProp).detach();
    }
}

}  // namespace vendor::lineage::touch::pantech
