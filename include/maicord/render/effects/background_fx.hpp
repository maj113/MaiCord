#pragma once
#include "maicord/render/effects/background_fx_data.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/theme/theme.hpp"

// Built-in Stars/Comets pass: CPU-side policy shared by the renderer and the tests. The effect
// draws over each background canvas after its base fill, with a fixed constant buffer and premultiplied
// output composited as dst = src.rgb + dst * (1 - src.a).
namespace maicord {

constexpr u32 background_fx_builtin_mask(BackgroundEffect effect) noexcept {
    return effect == BackgroundEffect::stars            ? 1u
           : effect == BackgroundEffect::comets         ? 2u
           : effect == BackgroundEffect::stars_and_comets ? 3u
                                                        : 0u;
}

// 0..1 from the theme's effect strength; lower in a light theme. A flat theme
// with no built-in effect carries no strength, so the None profile applies.
constexpr float background_fx_intensity(const Theme& theme) noexcept {
    const auto& background = theme.background;
    const u8 strength = background.effect != BackgroundEffect::none || background.strength
                            ? background.strength
                            : background_effect_settings_defaults(BackgroundEffect::none).strength;
    const float value = (strength > 100 ? 100 : strength) / 100.f;
    return theme.appearance == ThemeAppearance::light ? value * .75f : value;
}

// The frame's rows of the Stars/Comets constants (background_fx_canvas fills the rest for each canvas): the phase in
// seconds, which the shader scales by the speed, and the window in DIPs, which the effect geometry spans so
// overlapping canvases stay continuous. Returns the effect's mask (1 stars, 2 comets), 0 when the theme shows none.
constexpr u32 background_fx_pack(BackgroundFxConstants* output, const Theme& theme, float phase, float window_width,
                                 float window_height) noexcept {
    const auto& background = theme.background;
    const u32 mask = background_fx_builtin_mask(background.effect);
    if (!mask || !background_effects_active(background))
        return 0;
    output->time = phase;
    output->speed = background.speed / 100.f;
    output->density = background.density / 100.f;
    output->strength = background.strength / 100.f;
    output->window[0] = window_width;
    output->window[1] = window_height;
    output->dark = theme.appearance == ThemeAppearance::light ? 0.f : 1.f;
    return mask;
}

constexpr i32 background_fx_floor(float value) noexcept {
    const i32 truncated = static_cast<i32>(value);
    return value < static_cast<float>(truncated) ? truncated - 1 : truncated;
}

// Staggered comet paths across the window: density admits one (to a quarter),
// then two, three and four.
constexpr u32 background_fx_comet_lanes(float density) noexcept {
    return 1u + (density > .25f) + (density > .5f) + (density > .75f);
}

// The rows of one canvas (DIPs) for fx_vertex: the canvas, its width in pixels and the sprite grid. Returns the
// instance count, one per comet lane then one per star cell the canvas touches. Only the part of the canvas near the
// window can show, so an oversized canvas stays bounded. Returns 0 when nothing can show.
constexpr u32 background_fx_canvas(BackgroundFxConstants* output, UiRect canvas, u32 mask, float pixel_scale) noexcept {
    output->canvas[0] = canvas.left;
    output->canvas[1] = canvas.top;
    output->canvas[2] = canvas.right;
    output->canvas[3] = canvas.bottom;
    output->canvas_pixels = (canvas.right - canvas.left) * pixel_scale;
    const float density = output->density;
    const u32 lanes = mask & 2u ? background_fx_comet_lanes(density) : 0u;
    u32 columns = 0, rows = 0;
    i32 first_column = 0, first_row = 0;
    if (mask & 1u) {
        const float width = output->window[0], height = output->window[1];
        const float left = maximum(canvas.left, -width), top = maximum(canvas.top, -height);
        const float right = minimum(canvas.right, width * 2), bottom = minimum(canvas.bottom, height * 2);
        if (right > left && bottom > top) {
            const float pitch = 180.f + (48.f - 180.f) * (density > 1 ? 1.f : density < 0 ? 0.f : density);
            first_column = background_fx_floor(left / pitch);
            first_row = background_fx_floor(top / pitch);
            columns = static_cast<u32>(background_fx_floor(right / pitch) - first_column + 1);
            rows = static_cast<u32>(background_fx_floor(bottom / pitch) - first_row + 1);
        }
    }
    output->grid[0] = static_cast<float>(first_column);
    output->grid[1] = static_cast<float>(first_row);
    output->grid[2] = static_cast<float>(columns);
    output->grid[3] = static_cast<float>(lanes);
    return lanes + columns * rows;
}

} // namespace maicord
