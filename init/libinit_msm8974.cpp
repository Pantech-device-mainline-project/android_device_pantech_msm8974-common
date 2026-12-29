/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <libinit_msm8974.h>

#include <stdlib.h>
#include <string.h>

#include <string>

#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_
#include <sys/_system_properties.h>

#include <android-base/file.h>

// The names the stock kernel gives the IDs, in /proc/cpuinfo
static const char* soc_model(int id) {
    switch (id) {
        case 126:
        case 184:
        case 185:
        case 186:
            return "MSM8974";
        case 208:
        case 211:
        case 214:
        case 217:
            return "MSM8974PRO-AA";
        case 209:
        case 212:
        case 215:
        case 218:
            return "MSM8974PRO-AB";
        case 194:
        case 210:
        case 213:
        case 216:
            return "MSM8974PRO-AC";
        default:
            return nullptr;
    }
}

static void set_property(const char* name, const char* value) {
    prop_info* pi = const_cast<prop_info*>(__system_property_find(name));

    if (pi)
        __system_property_update(pi, value, strlen(value));
    else
        __system_property_add(name, strlen(name), value, strlen(value));
}

void set_soc_properties() {
    std::string id;

    if (!android::base::ReadFileToString("/sys/devices/soc0/soc_id", &id)) return;

    const char* model = soc_model(atoi(id.c_str()));
    if (!model) return;

    set_property("ro.soc.manufacturer", "Qualcomm");
    set_property("ro.soc.model", model);
}
