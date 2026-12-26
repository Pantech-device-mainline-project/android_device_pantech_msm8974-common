/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "GloveMode.h"

#include "TouchMode.h"

namespace vendor::lineage::touch::pantech {

Return<bool> GloveMode::isEnabled() {
    return TouchMode::get().gloveEnabled();
}

Return<bool> GloveMode::setEnabled(bool enabled) {
    return TouchMode::get().setGloveEnabled(enabled);
}

}  // namespace vendor::lineage::touch::pantech
