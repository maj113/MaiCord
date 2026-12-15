#pragma once
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/motion/motion.hpp"
#include "maicord/ui/theme/touch_table.hpp"

namespace maicord {

// Touch interaction with the message list and the bottom sheets over it (MobileUI.md §1.5, §2.3 and §3.3; Discord's
// long-press message sheet, swipe to reply and double tap to react, MobileFeatures.md §1.2). Small values the touch
// shell's host steps at each frame's presentation time: a sheet and a swiped row only move, nothing is laid out.

// A bottom sheet (a context menu, the account menus, a popout on a phone) is laid out once at its full height and then
// only offset below that place: it slides in from below, follows a finger and settles on a detent (Discord's sheet
// host, PhoenixRE.md §1.3). Detents: expanded (offset 0), start (`half` DIPs lower; 0 for none) and hidden (its
// height). It moves on Discord's sheet spring (mass .5, stiffness 240, damping 17, no clamp), seeded with half the
// release velocity, none when that points away from the target; with reduced motion it moves for kUiTouchSheetReducedUs
// on a quadratic ease in and out instead. A release with offset o, start s, hidden H and velocity v (DIP/s, down
// positive; m = kUiTouchSheetMinimumFling) hides it when o + .1 v > s + (H - s) / 2, or when v > 8 m at or below the
// start detent; else expands it without a start detent; else goes by direction when |v| > 4 m; else settles on the
// nearer of expanded and start. The expression keyboard keeps RN's rule: kUiSheetDismissFraction of its travel and a
// kUiTouchSheetFling fling (touch_keyboard.hpp).
inline constexpr float kUiSheetDismissFraction = .3f, kUiTouchSheetMinimumFling = 50;
inline constexpr UiSpringSpec kUiTouchSheetSpring{.776f, 480};
inline constexpr u64 kUiTouchSheetReducedUs = 250'000;
// Predictive back: the sheet shrinks by kUiTouchSheetBackWidth DIPs of width at full progress, about its bottom edge's
// middle (Discord also takes 24 DIPs off the panel's height and keeps the content's aspect: one scale here); a cancel
// brings the progress back to 0 over kUiTouchSheetBackCancelUs.
inline constexpr float kUiTouchSheetBackWidth = 48;
inline constexpr u64 kUiTouchSheetBackCancelUs = 180'000;
struct UiTouchSheet {
    UiSpring offset; // DIPs below the laid-out place
    float height, half;
    bool held, closing;
    bool opening;  // before its first frame, which shows it hidden
    float stepped; // the offset at the last step: a frame shows each new one
    bool reduced;  // reduced motion: kUiTouchSheetReducedUs eased moves
    float back;    // the predictive back's progress, 0..1
    float from, back_from; // where a reduced-motion move started (its offset) and a back cancel (its progress)
    u64 eased_us, back_us; // when they started; 0 for none
};
// Slides in from hidden to the start detent, where `rest` of a screen `screen` DIPs high shows (Discord's start
// detent: kUiTouchSheetStart; a picker's half detent: .5), or expanded when it is shorter; a menu (`screen` 0) opens
// expanded. Its first frame shows it hidden, over no scrim; it moves from that frame on.
void touch_sheet_open(UiTouchSheet*, float height, float screen, u64 now_us, float rest = .5f) noexcept;
// Reduced motion for the sheet from now on: it moves on to where it was going over kUiTouchSheetReducedUs.
void touch_sheet_reduce(UiTouchSheet*, u64 now_us) noexcept;
// A finger holds it and moves it by dy DIPs (downward positive), between expanded and hidden.
void touch_sheet_drag(UiTouchSheet*, float dy, u64 now_us) noexcept;
// The finger lets go at vy DIP/s (downward positive); true when the sheet hides.
bool touch_sheet_release(UiTouchSheet*, float vy, u64 now_us) noexcept;
// Slides out.
void touch_sheet_close(UiTouchSheet*, u64 now_us) noexcept;
// The sheet's content grew or shrank (a card that loaded after the sheet opened): hidden is `height` DIPs down from now
// on. A sheet sliding out goes on to that, and one waiting to show starts there; one at rest or held stays where it is.
void touch_sheet_resize(UiTouchSheet*, float height, u64 now_us) noexcept;
// A tap on a row of a sheet acts at once, as Discord's does, and the sheet still slides out: the host keeps its
// picture (renderer_capture_sheet_ghost) and moves that on this copy of the sheet's motion, closing from where the
// sheet shows, while what the row closed or opened is already gone or shown. The picture takes no input.
UiTouchSheet touch_sheet_ghost(const UiTouchSheet&, u64 now_us) noexcept;
// Predictive back's progress in [0, 1] shrinks the sheet (touch_sheet_scale); a cancel brings it back over
// kUiTouchSheetBackCancelUs (the back itself closes the sheet).
void touch_sheet_back_progress(UiTouchSheet*, float progress, u64 now_us) noexcept;
void touch_sheet_back_cancel(UiTouchSheet*, u64 now_us) noexcept;
// The scale of a sheet `width` DIPs wide about its bottom edge's middle: 1, less by kUiTouchSheetBackWidth of its
// width at full back progress.
constexpr float touch_sheet_scale(const UiTouchSheet& sheet, float width) noexcept {
    return width > kUiTouchSheetBackWidth ? 1.f - kUiTouchSheetBackWidth * sheet.back / width : 1.f;
}
// The share of the sheet scrim (touch_table.hpp) under the sheet: all of it at or above the start detent, falling
// linearly to none at hidden.
float touch_sheet_scrim(const UiTouchSheet&) noexcept;
// Advances the motion; true while it moves, and on the step after any other change of the offset (an open, a cancel),
// so that the host asks for the frame that shows it. False while held or at rest (closing: out of sight, the host
// closes what it showed).
bool touch_sheet_step(UiTouchSheet*, u64 now_us) noexcept;

// A desktop popout (a profile, a server tag, an emoji or a stream card, laid out beside what opened it) shown as a
// bottom sheet (touch_table.hpp): a container as wide as the viewport up to kUiTouchSheetMaximumWidth, centred along its
// bottom edge, its content kUiTouchSheetContentTop below its top (the drag handle's band) and kUiTouchSheetPadding above
// its bottom; the card draws (dx, dy) from its laid-out place to sit centred there. A content sheet: at most
// ui_touch_sheet_cap high.
struct UiTouchPopoutSheet {
    UiRect container;
    float dx, dy;
};
UiTouchPopoutSheet touch_popout_sheet(const UiRect& card, const UiRect& viewport) noexcept;

// Swipe to reply (Discord's default right-to-left swipe, DESIGN.md §6): a leftward pan on a message row moves the row
// with the finger, one to one up to the threshold and a third of the way past it. Crossing the threshold arms the reply
// (the host plays a haptic), a release while armed replies, and the row springs back carrying the finger's velocity.
inline constexpr float kUiSwipeReplyThreshold = 64;
struct UiSwipeReply {
    UiSpring offset; // the row's shift, DIPs (zero or negative)
    float travel;    // the finger's leftward travel, DIPs
    u64 message_id;  // the row it moves: the host finds it in the list's layout each frame
    bool held;
};
constexpr bool touch_swipe_armed(const UiSwipeReply& swipe) noexcept {
    return swipe.travel >= kUiSwipeReplyThreshold;
}
// The reply icon in the gap a swiped row opens (renderer_set_row_shift): its opacity at the row's shift, full from the
// threshold on.
constexpr float touch_swipe_icon_opacity(float shift) noexcept {
    return minimum(1.f, maximum(0.f, -shift / kUiSwipeReplyThreshold));
}
// A leftward pan_start on the row of `message_id`; dx is the pan's movement past the slop.
void touch_swipe_start(UiSwipeReply*, u64 message_id, float dx, u64 now_us) noexcept;
// A pan by dx DIPs; true when it crossed the threshold, either way.
bool touch_swipe_move(UiSwipeReply*, float dx, u64 now_us) noexcept;
// The finger lets go at vx DIP/s: the message to reply to when armed, else 0. The row springs back.
u64 touch_swipe_release(UiSwipeReply*, float vx, u64 now_us) noexcept;
// Advances the spring back; false while held or at rest.
bool touch_swipe_step(UiSwipeReply*, u64 now_us) noexcept;

// What a gesture on a message does besides the shell's own routes (a tap clicks, which toggles a reaction; a long press
// opens the message sheet): a leftward pan swipes the row to reply while Discord's "Swipe right to left" is Reply to
// Message (else the shell takes it and peeks the channel details), a double tap off its reactions reacts with the
// default reaction while the setting is on (Discord's "Double tap to react to messages"), and a long press on a
// reaction shows who reacted.
enum class UiTouchMessageAction : u8 { none, swipe_reply, react, reactions };
UiTouchMessageAction touch_message_action(const UiGestureEvent&, u64 message_id, bool on_reaction, bool swipe_reply,
                                          bool double_tap_react) noexcept;

// A panel over the messages (the media sheet, the expression keyboard) takes every gesture inside it: false for
// those (`in_panel`), which the messages must not act on. A tap series that starts on the panel never pairs with a tap
// on the messages: such a tap comes back as a single tap (its count 1), and no double tap reacts.
struct UiTouchPanelGuard {
    bool panel_tap; // the last tap fell on the panel
};
bool touch_panel_guard(UiTouchPanelGuard*, UiGestureEvent*, bool in_panel) noexcept;

// The double tap's reaction from Discord's synced setting (text_and_images.default_reaction_emoji): a server emoji by
// its ID and name, a Unicode emoji by the name Discord stores ("thumbsup") or its glyph; unset (no name), Discord's
// heart. A Unicode reaction's name is its glyph.
struct UiTouchReactionEmoji {
    u64 id;
    Utf8View name;
    bool animated;
};
UiTouchReactionEmoji touch_double_tap_emoji(u64 id, Utf8View name, bool animated) noexcept;

} // namespace maicord
