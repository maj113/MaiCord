#pragma once
#include "maicord/protocol/user/self_status_settings.hpp"

namespace maicord { struct ProfileScene; }
namespace maicord::app_detail {
// Effective custom status: the edit the settings store holds, else the saved one. False while the synced settings
// are not loaded.
bool application_custom_status_snapshot(SelfCustomStatus*) noexcept;
bool application_custom_status_available() noexcept;
// Saves a replacement through the settings store (application_self_status_publish); an empty or null status clears
// it.
bool application_custom_status_request(const SelfCustomStatus*) noexcept;
// Expiry clears the saved status and projects the account's own appearance.
void application_custom_status_tick() noexcept;
// The expiry of the shown status.
u64 application_custom_status_next_wake() noexcept;
void application_custom_status_clear() noexcept;

// "Set custom status" dialog: a modal settings form (emoji, text, clear
// after). Text input routes through application_channel_overview.
bool application_custom_status_open() noexcept;
bool application_custom_status_active() noexcept;
void application_custom_status_close(bool restore_focus = true) noexcept;
void application_custom_status_release() noexcept;
bool application_custom_status_synchronize() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch page's preview card while it shows (its media load as the profile editor's preview does), or null.
ProfileScene* application_custom_status_preview() noexcept;
#endif
// Inline editor engine while the page is open (accessibility SetValue).
struct SettingsLayer;
SettingsLayer* application_custom_status_settings_layer() noexcept;
}
