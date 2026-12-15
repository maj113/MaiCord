#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/controls/touch_switch.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {
// Thumb keyframes inside the 24-unit thumb box while turning on; turning off
// mirrors x. Stops are normalized animation time.
constexpr float kStops[]{0, .1f, .2f, .5f, .7f, 1};
constexpr float kX[]{4, 4, 2.5f, 1, 2.5f, 4};
constexpr float kY[]{4, 7, 2.5f, 7, 2.5f, 4};
constexpr float kW[]{16, 16, 19, 22, 19, 16};
constexpr float kH[]{16, 10, 19, 10, 19, 16};
constexpr float kR[]{8, 5, 9.5f, 5, 9.5f, 8};

float keyframe(const float (&values)[6], float t) noexcept {
    for (u32 i = 1; i < 6; ++i)
        if (t <= kStops[i]) {
            const float local = (t - kStops[i - 1]) / (kStops[i] - kStops[i - 1]);
            return values[i - 1] + (values[i] - values[i - 1]) * local;
        }
    return values[5];
}
// How far a switch has turned on: its position moves between 40% and 60% of the morph; reduced motion slides.
float on_fraction(float t, bool reduced_motion, bool checked) noexcept {
    const float slide = reduced_motion ? t : clamp_unit((t - .4f) / .2f);
    return checked ? slide : 1 - slide;
}
struct Thumb {
    UiRect box;
    float radius;
};
Thumb thumb_geometry(const UiSettingsLayoutTokens& tokens, const UiRect& track, bool checked, float t, float position,
                     bool reduced_motion, bool pressed) noexcept {
    const float unit = ui_rect_height(track) / 24;
    const float travel = ui_rect_width(track) - ui_rect_height(track);
    float x = 4, y = 4, w = 16, h = 16, r = 8;
    if (!reduced_motion && t < 1) {
        x = keyframe(kX, t), y = keyframe(kY, t), w = keyframe(kW, t), h = keyframe(kH, t),
        r = keyframe(kR, t);
        if (!checked) x = 24 - x - w;
    } else if (pressed && !reduced_motion) {
        y = kY[1], h = kH[1], r = kR[1];
    }
    const float scale = tokens.metric.switch_thumb / 16;
    const float cx = track.left + position * travel + 12 * unit, cy = track.top + 12 * unit;
    const float left = cx + (x - 12) * unit * scale, top = cy + (y - 12) * unit * scale;
    return {{left, top, left + w * unit * scale, top + h * unit * scale}, r * unit * scale};
}
} // namespace

bool ui_switch_paint(PaintStream* paint, const UiSettingsTokens& tokens, const UiRect& track, bool checked,
                     float motion, bool reduced_motion, UiControlState state) noexcept {
    const auto& c = tokens.color;
    const float t = clamp_unit(motion), on = on_fraction(t, reduced_motion, checked);
    const Color on_fill = state.pressed ? c.brand_active : state.hovered ? c.brand_hover : c.brand;
    Color fill = ui_settings_color_mix(c.switch_track, on_fill, on);
    Color border = ui_settings_color_mix(state.hovered ? c.switch_border_hover : c.switch_border,
                                         c.switch_border_on, on);
    Color thumb = c.thumb;
    if (!state.enabled) {
        fill = ui_settings_color_alpha(fill, tokens.disabled_alpha);
        border = ui_settings_color_alpha(border, tokens.disabled_alpha);
        thumb = ui_settings_color_alpha(thumb, tokens.disabled_alpha);
    }
    const float radius = ui_rect_height(track) * .5f;
    const auto knob = thumb_geometry(tokens, track, checked, t, on, reduced_motion, state.pressed && state.enabled);
    bool ok = paint_stream_push_rounded_border(paint, track, fill, border, radius, 1) &&
              paint_stream_push_rounded(paint, knob.box, thumb, knob.radius);
    if (ok && state.focused) ok = ui_settings_focus_paint(paint, tokens, track, radius);
    return ok;
}

#if defined(MAICORD_TOUCH_SHELL)
void ui_touch_switch_flip(UiTouchSwitchMotion* motion, u64 key, bool on) noexcept {
    motion->key = key;
    motion->on = on;
    motion->started_ms = 0;
}

bool ui_touch_switch_tick(UiTouchSwitchMotion* motion, u64 now_ms, bool reduced_motion) noexcept {
    if (!motion->key) return false;
    if (!motion->started_ms) motion->started_ms = now_ms ? now_ms : 1;
    motion->clock_ms = now_ms;
    motion->reduced = reduced_motion;
    const u64 duration = reduced_motion ? kUiTouchSwitchReducedMs : kUiTouchSwitchSlideMs;
    if (now_ms >= motion->started_ms + duration + kUiTransitionFrameMs) motion->key = 0;
    return true;
}

float ui_touch_switch_elapsed(const UiTouchSwitchMotion& motion, u64 key, bool on) noexcept {
    if (!motion.key || motion.key != key || motion.on != on) return kUiTouchSwitchSlideMs;
    return motion.started_ms && motion.clock_ms > motion.started_ms
               ? static_cast<float>(motion.clock_ms - motion.started_ms)
               : 0.f;
}

bool ui_touch_switch_paint(PaintStream* paint, const UiSettingsTokens& tokens, const UiRect& track, bool on,
                           float elapsed_ms, bool reduced_motion, float alpha, bool pressed) noexcept {
    // How far the knob (`thumb`) and the colours (`fill`) have moved to the on side; exactly there at rest.
    const auto moved = [&](u32 duration_ms) noexcept {
        const float t = elapsed_ms / static_cast<float>(duration_ms);
        return t >= 1 ? 1.f : reduced_motion ? t : ui_motion_curve_sample(UiMotionCurve::css_ease, t);
    };
    float thumb = moved(reduced_motion ? kUiTouchSwitchReducedMs : kUiTouchSwitchSlideMs),
          fill = moved(reduced_motion ? kUiTouchSwitchReducedMs : kUiTouchSwitchFadeMs);
    if (!on) thumb = 1 - thumb, fill = 1 - fill;
    // Discord's mobile switch colours (the owner's recording, discord-ref/51; the server sheet's, capture 03, match):
    // a dark translucent track with a grey border while off, the brand while on, a white knob.
    const auto& c = tokens.color;
    const auto mix = [&](const Color& off, const Color& lit) noexcept {
        return ui_settings_color_alpha(fill >= 1 ? lit : fill <= 0 ? off : ui_settings_color_mix(off, lit, fill), alpha);
    };
    const Color body = mix(c.switch_track, pressed ? c.brand_active : c.brand),
                border = mix(c.switch_border, c.switch_border_on);
    // The knob keeps the gap to the track's edge it has to its top and bottom; it travels the width less the height.
    const float height = ui_rect_height(track), radius = height * .5f;
    const float knob = height * (kUiTouchSwitchKnob / kUiTouchSwitchHeight), inset = (height - knob) * .5f;
    const float left = track.left + inset + thumb * (ui_rect_width(track) - height), top = track.top + inset;
    return paint_stream_push_rounded_border(paint, track, body, border, radius, 1) &&
           paint_stream_push_rounded(paint, {left, top, left + knob, top + knob}, ui_settings_color_alpha(c.thumb, alpha),
                                     knob * .5f);
}
#endif

} // namespace maicord
