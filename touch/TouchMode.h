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
 * The one writer of the touch mode, which the touchscreen drivers number
 * alike: 0 the fingers, 1 high sensitivity (gloves), 2 the pen, 3 the pen
 * drawing where the touchscreen tells it from writing.
 *
 * ro.vendor.touch.pen tells how the pen is used:
 *  slot   - the pen of the note phones, in use as it is out of its slot,
 *           to write or to draw as the pen app is set
 *  switch - a pen like any other, in use as it is switched on in the pen
 *           settings
 */
class TouchMode {
  public:
    static TouchMode& get();

    bool gloveEnabled();
    bool setGloveEnabled(bool enabled);

    // Sets the mode and follows the pen from then on
    void start();

  private:
    TouchMode();

    int penMode();
    void update();
    void watchPenSlot();
    void watchProp(const char* name);

    std::mutex mLock;
    std::string mPen;
    std::string mModePath;
    // The touch keys of some, which take gloves too
    std::string mKeyGlovePath;
    int mMode = -1;
};

}  // namespace vendor::lineage::touch::pantech
