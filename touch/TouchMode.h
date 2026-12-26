/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <mutex>
#include <string>

namespace vendor::lineage::touch::pantech {

/*
 * The one writer of the touch mode of the Atmel touchscreen (touch_mode):
 * the pen modes while the pen is out of its slot, else high sensitivity
 * when enabled, else normal.
 */
class TouchMode {
  public:
    static TouchMode& get();

    bool gloveEnabled();
    bool setGloveEnabled(bool enabled);

    // Follows the pen slot and the pen setting from then on
    void start();

  private:
    TouchMode();

    void update();
    bool penIn();
    void watchPen();
    void watchPenSetting();

    std::mutex mLock;
    std::string mModePath;
    int mMode = -1;
};

}  // namespace vendor::lineage::touch::pantech
