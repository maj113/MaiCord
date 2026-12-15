#pragma once
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord { struct GatewayClientEvent; struct RestClientResponse; }

namespace maicord::app_detail {
bool application_channel_overview_open(u64 channel_id) noexcept;
bool application_channel_overview_active() noexcept;
void application_channel_overview_close(bool restore_focus = true) noexcept;
void application_channel_overview_release() noexcept;
bool application_channel_overview_synchronize() noexcept;
bool application_channel_overview_submit(u64 now) noexcept;
bool application_channel_overview_response(const RestClientResponse&, Utf8View) noexcept;
void application_channel_overview_gateway(const GatewayClientEvent&, Utf8View) noexcept;
bool application_channel_overview_input(UiInputKind, u32, bool) noexcept;
// Inline editor engine while the page is open (accessibility SetValue).
struct SettingsLayer;
SettingsLayer* application_channel_overview_settings_layer() noexcept;
bool application_channel_overview_window_event(const WindowEvent&) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The layer of the settings surface the renderer draws (a dialog, a channel's settings, Server Settings); null for
// Settings itself or none.
SettingsLayer* application_settings_surface_layer() noexcept;
// Back on the touch page of a channel's settings: from its permissions it returns to the Channel Settings page (when
// `go`) and answers true; false elsewhere, where back pops the page.
bool application_channel_overview_touch_back(bool go) noexcept;
#endif
bool application_channel_overview_edit_focused() noexcept;
MessageComposer* application_channel_overview_edit_model() noexcept;
TextInputTarget application_channel_overview_edit_target() noexcept;
void application_channel_overview_edit_cancel_native_group(TextInputTarget) noexcept;
UiRect application_channel_overview_edit_bounds() noexcept;
bool application_channel_overview_edit_changed(bool content) noexcept;
u64 application_channel_overview_next_wake() noexcept;
u64 application_channel_overview_caret_wake() noexcept;
void application_channel_overview_tick(u64 now) noexcept;
}
