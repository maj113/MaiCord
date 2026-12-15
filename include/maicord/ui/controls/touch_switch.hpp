#pragma once

#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/core/paint.hpp"

namespace maicord {
#if defined(MAICORD_TOUCH_SHELL)
struct UiSettingsTokens;

// The touch layout's one switch, Discord's mobile switch (touch_table.hpp: 56 x 28 with a 20 knob) in the settings
// switch colours (settings_tokens.hpp: the track, the brand while on, the border, a white knob), which the owner's
// recording (discord-ref/51) and the server sheet (capture 03) show. A flip moves it as Discord's does (recording 51,
// 60 fps): the knob slides over 270 ms and the track's colour fades over 180 ms, both on CSS ease; under reduced motion
// both move linearly over 200 ms. Every touch surface paints its switches here and gives the time since their flip (a
// UiTouchSwitchMotion, or the surface's own clock), so no switch changes without its motion.
inline constexpr u32 kUiTouchSwitchSlideMs = 270, kUiTouchSwitchFadeMs = 180, kUiTouchSwitchReducedMs = 200;

// A surface's latest switch flip: the switch (`key`, the surface's own name for it; 0 for none), its new state, when
// the flip started (0 until its first tick), and the clock and reduced motion of the last tick. A flip of another switch
// puts the one before at rest.
struct UiTouchSwitchMotion {
    u64 key, started_ms, clock_ms;
    bool on, reduced;
};
// Starts switch `key`'s flip to `on`; the next tick starts its clock.
void ui_touch_switch_flip(UiTouchSwitchMotion*, u64 key, bool on) noexcept;
// Advances the flip to now_ms: true while it moves and on the tick that ends it (the frame after paints it at rest).
bool ui_touch_switch_tick(UiTouchSwitchMotion*, u64 now_ms, bool reduced_motion) noexcept;
// The milliseconds switch `key` has moved toward `on`: its flip's time, or kUiTouchSwitchSlideMs at rest.
float ui_touch_switch_elapsed(const UiTouchSwitchMotion&, u64 key, bool on) noexcept;
// Paints a switch showing `on` in `track`, `elapsed_ms` into its flip (kUiTouchSwitchSlideMs or more at rest), its
// colours faded by `alpha` (a muted or disabled row); a pressed one on the brand's pressed colour.
bool ui_touch_switch_paint(PaintStream*, const UiSettingsTokens&, const UiRect& track, bool on, float elapsed_ms,
                           bool reduced_motion, float alpha, bool pressed) noexcept;
#endif
} // namespace maicord
