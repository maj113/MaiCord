#pragma once
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/app/chat/composer/message_composer_controller.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/layout/scroll_host.hpp"
#endif

namespace maicord::app_detail {
bool application_message_forward_available(u64 message_id) noexcept;
bool application_message_forward_active() noexcept;
bool application_message_forward_open(u64 message_id) noexcept;
void application_message_forward_close() noexcept;
void application_message_forward_release() noexcept;
bool application_message_forward_synchronize() noexcept;
bool application_message_forward_input(UiInputKind, u32 key, bool repeated) noexcept;
bool application_message_forward_filter(const WindowEvent&) noexcept;
bool application_message_forward_window_event(const WindowEvent&) noexcept;
void application_message_forward_tick(u64 now_ms) noexcept;
u64 application_message_forward_caret_wake() noexcept;
MessageComposer* application_message_forward_edit_model() noexcept;
TextInputTarget application_message_forward_edit_target() noexcept;
UiRect application_message_forward_edit_bounds() noexcept;
bool application_message_forward_edit_focused() noexcept;
bool application_message_forward_caption_focused() noexcept;
bool application_message_forward_edit_changed(bool content) noexcept;
void application_message_forward_edit_cancel_native_group(const TextInputTarget&) noexcept;
void application_message_forward_completion(const MessageSendCompletion&) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch sheet's destinations under a finger at a DIP point: its list (the touch shell's scroll), else none.
UiScrollBinding application_message_forward_scroll_list(float x, float y) noexcept;
#endif
}
