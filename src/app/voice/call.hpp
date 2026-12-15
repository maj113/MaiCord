#pragma once
#include "maicord/core/base.hpp"
#include "maicord/ui/core/geometry.hpp"
#if defined(__ANDROID__)
#include "maicord/ui/input/gesture.hpp"
#endif

#include "maicord/core/win32_types.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord::app_detail {
// Call view: participant tiles for the current voice or DM call over the
// content column, or the whole window in borderless fullscreen. Opened from
// the voice card, a voice channel row or a participant with their camera on;
// any navigation (a channel, friends, search, pins, threads) closes it.
//
// Opens the view for channel_id (the current call when zero), focused on
// focus_user when nonzero. A join in flight shows the connecting state.
bool application_call_open(u64 channel_id, u64 focus_user) noexcept;
void application_call_close() noexcept;
bool application_call_visible() noexcept;
// Per presented frame, after the panels published: layout and renderer binding.
void application_call_synchronize() noexcept;
// Video receive: wants follow tile visibility; new pictures are presented.
// Polls frames only when due (application_call_next_wake).
void application_call_pump(bool* repaint) noexcept;
// Voice pump cadence: wants only (also while the window is hidden).
void application_call_voice_pump() noexcept;
// The module's new-picture event while visible tiles poll (null otherwise);
// the loop waits on it and reports a signal, which makes the poll due.
HANDLE application_call_video_notification() noexcept;
void application_call_video_signaled() noexcept;
u64 application_call_next_wake() noexcept;
bool application_call_window_event(const WindowEvent& event) noexcept;
// Text in voice: the call's share of the content column while its chat shows
// beside it (zero otherwise). The shell layout reserves it from `available`.
float application_call_chat_split(float available) noexcept;
// While the call view covers the shell title bar (open, no chat split): true,
// with the header slot for the channel search field of the given width in
// *field (empty: no room or fullscreen, so the search hides).
bool application_call_header_search(float width, UiRect* field) noexcept;
// Focuses tile_id in borderless fullscreen, or leaves fullscreen when it is already.
void application_call_toggle_tile_fullscreen(u64 tile_id) noexcept;
void application_call_release() noexcept;
#if defined(__ANDROID__)
// A phone (the touch shell's compact layout) shows Discord's voice panel (ui/voice/call_scene.hpp UiCallPhone). A voice
// channel opened from its row previews it first: a sheet along the bottom of the page in front (no join until its
// Join Voice, which then joins with the mute its mic set). The sheet slides in, follows a finger down and closes
// (UiTouchSheet); a tap on it is its click.
bool application_call_preview(u64 channel_id) noexcept;
// A gesture on the voice panel: a vertical pan moves the preview sheet, raises or lowers the call page's drawer (its
// rows scroll once it reaches the top) or scrolls the call page's tiles; true when the panel took the event.
bool application_call_touch_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
// Steps the sheet and the call page's motion to the frame's presentation time (closing the preview once it slid out);
// true while any of them moves.
bool application_call_touch_frame(u64 present_us) noexcept;
// Back closes the preview (it slides out) or lowers the call page's raised drawer; false when neither shows.
// touch_overlay: whether one of them shows (back has it to close).
bool application_call_touch_back(u64 now_us) noexcept;
bool application_call_touch_overlay() noexcept;
// Whether a DIP point lies on the voice panel shown (the preview or the call page): a tap there is its own.
bool application_call_touch_contains(float x, float y) noexcept;
// A row of the voice panel's sheets (PopupOwnerKind::call_panel): its switch flips in place, the others act and close it.
bool application_call_panel_action(u32 action) noexcept;
#endif
}
