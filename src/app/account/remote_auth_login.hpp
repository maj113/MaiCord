#pragma once
#include "maicord/app/net/rest_client.hpp"

namespace maicord::app_detail {
#if defined(MAICORD_TOUCH_SHELL)
struct SettingsLayer;
// Scan QR Code's answer for the account (https://docs.discord.food/remote-authentication/mobile): a page that creates
// the remote auth session for a scanned or opened login link's fingerprint (a spinner), then asks whether to log in
// on the other device with Log in (ready a second after it shows) and Cancel, then shows the result. A session
// Discord refuses (an expired or unknown code) shows that the device was not found. Each step is a touch hero page
// (UiSettingsPageContent::touch_hero) in MaiCord's own words. Cancel sends the session's cancel; leaving the page
// otherwise sends nothing, as in Discord's app. Hosted by the channel overview modal host, its requests on the
// details lane.
bool application_remote_auth_open(Utf8View fingerprint) noexcept;
bool application_remote_auth_active() noexcept;
void application_remote_auth_close(bool restore_focus = true) noexcept;
void application_remote_auth_release() noexcept;
bool application_remote_auth_synchronize() noexcept;
SettingsLayer* application_remote_auth_settings_layer() noexcept;
u64 application_remote_auth_next_wake() noexcept;
u64 application_remote_auth_caret_wake() noexcept;
bool application_remote_auth_submit(u64 now) noexcept;
bool application_remote_auth_owns_response(u64 request_id) noexcept;
bool application_remote_auth_response(const RestClientResponse&, Utf8View body) noexcept;
#endif
}
