#pragma once
#include "maicord/ui/motion/motion.hpp"

namespace maicord {

// The expression keyboard's motion on a phone (Discord Android's, DiscordMobileRef.md §2.4): the picker shows in the
// soft keyboard's place. Its visible height rests at `rest` (the soft keyboard's last height), a drag or a fling takes
// it up to `full` (the window less the top inset and a 56-DIP header) and back, and below its rest it closes. The host
// lays the panel out `layout` high along the window's bottom and draws it `shift` lower; the composer rides on `inset`
// as it does on the soft keyboard, and the page under the panel dims by `scrim` above the rest. Values the touch
// shell's host steps at each frame's presentation time.
struct UiTouchKeyboard {
    UiSpring height; // the visible height, DIPs
    float rest, full;
    bool held, closing;
    float stepped; // the height at the last step (-1 after opening): a frame shows each new one
};
// Opens at its rest: at once over the soft keyboard (`instant`, the composer stays where it is), else sliding up.
void touch_keyboard_open(UiTouchKeyboard*, float rest, float full, bool instant, u64 now_us) noexcept;
// A finger holds it and moves its top by dy DIPs (downward positive), between closed and full.
void touch_keyboard_drag(UiTouchKeyboard*, float dy, u64 now_us) noexcept;
// The finger lets go at vy DIP/s (downward positive): a fling faster than kUiTouchSheetFling goes on to the next
// height in its direction (full, rest, closed); else it settles on the nearer of rest and full, or closes once below
// its rest by kUiSheetDismissFraction of it. True when it closes.
bool touch_keyboard_release(UiTouchKeyboard*, float vy, u64 now_us) noexcept;
// Springs to `height` (full for the search field, rest to collapse), or slides out (0).
void touch_keyboard_settle(UiTouchKeyboard*, float height, u64 now_us) noexcept;
// Advances the spring; true while it moves and on the step after any other change, so the host asks for that frame.
bool touch_keyboard_step(UiTouchKeyboard*, u64 now_us) noexcept;
struct UiTouchKeyboardPose {
    float layout, shift, inset, scrim;
};
// `follow`: the media sheet, a light grid under a floating bar, lays out at its visible height above its rest (no
// shift: its bar stays at the window's bottom through a drag) instead of keeping one full-height layout.
UiTouchKeyboardPose touch_keyboard_pose(const UiTouchKeyboard&, bool follow = false) noexcept;

} // namespace maicord
