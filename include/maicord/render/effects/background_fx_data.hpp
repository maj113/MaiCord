#pragma once
#include "maicord/core/base.hpp"

// The data of the built-in background effect pass (see background_fx.hpp): what the renderer's
// owner stores, without the policy functions or the theme.
namespace maicord {

inline constexpr u32 kBackgroundFxPaletteRoles = 8;

// Four 16-byte rows, all of them read by background_fx.hlsl: the clock and the Stars/Comets profile; the window in
// DIPs, the canvas's width in pixels and the appearance; the canvas in DIPs; the sprite grid (first star cell, star
// cells per row, comet lanes).
struct BackgroundFxConstants {
    float time, speed, density, strength;
    float window[2];
    float canvas_pixels;
    float dark; // 1 on a dark theme, 0 on a light one
    float canvas[4];
    float grid[4];
};
static_assert(sizeof(BackgroundFxConstants) == 64);

} // namespace maicord
