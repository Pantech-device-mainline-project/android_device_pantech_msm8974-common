/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vendor.lineage.touch@1.0-service.pantech"

#include <android-base/logging.h>
#include <hidl/HidlTransportSupport.h>

#include "GloveMode.h"
#include "TouchMode.h"

using android::OK;
using android::sp;
using android::hardware::configureRpcThreadpool;
using android::hardware::joinRpcThreadpool;

using ::vendor::lineage::touch::pantech::GloveMode;
using ::vendor::lineage::touch::pantech::TouchMode;

int main() {
    sp<GloveMode> gloveMode = new GloveMode();

    TouchMode::get().start();

    configureRpcThreadpool(1, true /*callerWillJoin*/);

    if (gloveMode->registerAsService() != OK) {
        LOG(ERROR) << "Cannot register the glove mode";
        return 1;
    }

    joinRpcThreadpool();

    return 1;  // should never get here
}
