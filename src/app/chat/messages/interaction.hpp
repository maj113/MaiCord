#pragma once

#include "maicord/core/base.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/ui/core/geometry.hpp"

#include "maicord/platform/window/event.hpp"

namespace maicord {
struct MessageActionBarHit;
struct PopupItem;
}

namespace maicord::app_detail {
struct ApplicationPluginMenuExtra;

bool clear_message_text_selection(bool rebuild) noexcept;
// `double_click` is true for WM_LBUTTONDBLCLK; a following third press selects the paragraph.
bool begin_message_text_selection(const WindowEvent& event, bool double_click = false) noexcept;
void end_message_text_selection() noexcept;
bool handle_message_text_selection_drag(const WindowEvent& event) noexcept;
bool copy_message_text_selection() noexcept;
// A selection drag held past the timeline's top or bottom scrolls it and extends the selection (each frame).
void application_message_text_selection_tick(u64 now_ms) noexcept;
// After each timeline text build: keeps the selected messages' text for the copy (a selection made in another
// channel is dropped).
void application_message_text_selection_presented() noexcept;

bool dismiss_popup() noexcept;
bool refresh_popup_text() noexcept;
// The title bar's tab menu (Close, Close other tabs, Close tabs to the right) and the list of every tab, in content
// DIPs: the strip's rectangle lifted by the title bar's height.
bool application_tab_menu_open(u32 index, const UiRect& anchor) noexcept;
bool application_tab_list_open(const UiRect& anchor) noexcept;
bool open_reaction_picker(u64 message_id) noexcept;
bool open_reaction_picker(u64 message_id, const UiRect& anchor) noexcept;
bool open_message_context_popup(u64 message_id, const UiRect& anchor) noexcept;
// The message menu with a right-clicked attachment's media and link groups
// (received_attachment_menu rows) before the developer-mode Copy ID. plugin
// names what the pointer was on for plugin rows (attachment, link, emoji).
bool open_message_media_context_popup(u64 message_id, UiRect anchor, ConstSlice<PopupItem> media,
                                      const ApplicationPluginMenuExtra* plugin = nullptr) noexcept;
bool open_context_popup(i32 client_x, i32 client_y) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A channel's context menu (a sheet on touch) at `anchor`: the touch shell's details page opens it from its bell.
bool application_channel_menu_open(u64 channel_id, UiRect anchor) noexcept;
#endif
bool open_focused_context_popup() noexcept;
void focus_context_at(float x, float y) noexcept;
bool begin_message_reply(u64 message_id) noexcept;
// Hover bar authority (MessageActionBarCapability bits) and dispatch.
u16 application_message_action_bar_capabilities(u64 message_id) noexcept;
bool application_message_action_bar_activate(const MessageActionBarHit& hit, bool shift) noexcept;
// Shift press/release re-expands or collapses the open bar without pointer motion.
bool application_message_action_bar_modifiers_changed() noexcept;
bool handle_reaction_viewer_hover(float pointer_x, float pointer_y) noexcept;
bool handle_reaction_viewer_click(float pointer_x, float pointer_y) noexcept;
bool handle_reaction_viewer_key(u32 key) noexcept;
bool handle_popup_hover(const WindowEvent& event) noexcept;
bool handle_popup_click(const WindowEvent& event) noexcept;
bool handle_popup_key(u32 key) noexcept;

}
