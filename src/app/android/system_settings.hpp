#pragma once

#include "maicord/core/base.hpp"

namespace maicord::app_detail {

// The device's font size (Settings, Display, Font size): Android makes 16 sp some dp (TypedValue.applyDimension, with
// its non-linear curve for large fonts from Android 14), and MaiCord's text, which is sp in Discord's app, scales by the
// same ratio (`scale`): the theme's body size (all the interface's text) and Text size in chat. A scaled size stays
// within the typography's range, 12 to 24 DIPs; a chat size of 0 (it follows the body's) stays 0.
constexpr float android_scaled_text(float size, float scale) noexcept {
    if (!(size > 0)) return size;
    const float scaled = size * scale;
    return scaled < 12 ? 12 : scaled > 24 ? 24 : scaled;
}

// The scale of the device's font size (1 at the default size).
float application_android_text_scale() noexcept;

}
