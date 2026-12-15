#pragma once

#include "maicord/core/base.hpp"

#include "maicord/platform/window/event.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/layout/scroll_host.hpp"
#endif

namespace maicord::app_detail {
bool request_older_history_if_near_start() noexcept;

bool scroll_message_view_by(i64 delta_units, bool repaint = true) noexcept;
bool scroll_message_view_to(bool bottom) noexcept;
// "Jump to Present": a window detached from the live tail (after a jump or
// deep scrollback) is replaced by the latest page; otherwise scrolls to bottom.
bool application_message_jump_to_present() noexcept;
bool handle_scrollbar_begin(float pointer_x, float pointer_y) noexcept;
bool handle_scrollbar_drag(bool primary_held, float pointer_y) noexcept;
void end_scrollbar_drag() noexcept;
// Scrolls the command picker's body (or rail) to show [top, bottom).
bool reveal_command_row(float top, float bottom, bool rail = false) noexcept;
bool queue_profile_scroll(bool right, i32 delta) noexcept;
bool handle_scroll_wheel(const WindowEvent& event) noexcept;
bool handle_message_key(u32 key) noexcept;
bool tick_smooth_scrolls(u64 now_us) noexcept;
// A keyboard move or scroll-into-view already placed the rail or menu at its
// target. With smooth scrolling on, replay that move from `before` with the
// wheel curve (the frame loop ticks it); with it off, the jump stands.
bool animate_guild_rail_scroll_from(float before) noexcept;
bool animate_popup_scroll_from(float before) noexcept;
void update_scrollbar_hover(float x, float y) noexcept;
// The hover and drag look of every painted scrollbar: observes each pointer message after its owner
// handled it and republishes the renderer's hot bar (requesting a frame) when it changes.
void track_scrollbar_pointer(const WindowEvent& event) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's finger scroll (touch_scroll_gesture): the list under a point in DIPs (none: an empty binding),
// and the refresh after a finger or a fling moved it (`message_units_before`: the timeline's offset before the move).
// `moving`: the fling goes on, so the message glyphs may move by whole pixels; `settle`: an earlier step moved them so,
// and the messages are rastered again where they rest.
UiScrollBinding application_touch_scroll_list(float x, float y) noexcept;
bool application_touch_scroll_refresh(u64 message_units_before, bool moving, bool settle) noexcept;
// The touch scroll's load_before: at the timeline's start a pull or a fling asks for older messages and holds the
// list there while they load, instead of stretching it; false for other lists and once the channel's start is known.
bool application_touch_scroll_load_before(UiScrollBinding list) noexcept;
// Older messages load while the timeline is at its start: the unread bar's scene shows a spinner there.
bool application_touch_older_loading() noexcept;
#endif
}
