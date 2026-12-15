#pragma once
#include "maicord/app/shell/quick_switcher_controller.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/ui/core/geometry.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/layout/scroll_host.hpp"
#endif

#include "maicord/platform/window/event.hpp"

namespace maicord::app_detail {
// The scope and the sources of the active account: the switcher and the Forward To dialog (which lists its channels).
QuickSwitcherScope quick_switcher_scope() noexcept;
QuickSwitcherSources quick_switcher_sources() noexcept;
bool application_quick_switcher_active() noexcept;
// Opens the switcher (Ctrl+K; Home's "Find or start a conversation").
bool application_quick_switcher_open() noexcept;
// Friend picker for a new conversation (zero) or for adding people to a DM or group.
bool application_quick_switcher_open_picker(u64 channel_id) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Discord's New Message page over the touch shell (Home's new message button): friends to open a DM with, and links
// to New Group (the picker on the same page) and to Add a Friend.
bool application_quick_switcher_open_new_message() noexcept;
// Whether the touch page shows (New Message, or the picker as a page): it covers the shell's pages and takes every
// gesture.
bool application_quick_switcher_page_shown() noexcept;
// The page's list for a finger's pan, empty when it does not scroll.
UiScrollBinding application_quick_switcher_scroll_list() noexcept;
void application_quick_switcher_relayout() noexcept;
#endif
void application_quick_switcher_close() noexcept;
void application_quick_switcher_release() noexcept;
bool application_quick_switcher_synchronize() noexcept;
bool application_quick_switcher_input(UiInputKind, u32 key, bool repeated) noexcept;
bool application_quick_switcher_filter(const WindowEvent&) noexcept;
bool application_quick_switcher_window_event(const WindowEvent&) noexcept;
void application_quick_switcher_note_channel(u64 channel_id) noexcept;
void application_quick_switcher_tick(u64 now_ms) noexcept;
u64 application_quick_switcher_caret_wake() noexcept;
MessageComposer* application_quick_switcher_edit_model() noexcept;
TextInputTarget application_quick_switcher_edit_target() noexcept;
UiRect application_quick_switcher_edit_bounds() noexcept;
bool application_quick_switcher_edit_focused() noexcept;
bool application_quick_switcher_edit_changed() noexcept;
void application_quick_switcher_edit_cancel_native_group(const TextInputTarget&) noexcept;
}
