#pragma once
#include "maicord/core/utf.hpp"

namespace maicord::app_detail {
struct SettingsLayer;
// The touch shell's server Notification Settings page (ui/settings/guild_notification_page.hpp), a dialog hosted by
// the channel overview modal host: the rail card's and the server sheet's Notifications open it. Each change writes
// at once through the notification controls (controls.hpp), as Discord's page does. The mute row opens the mute
// durations; a channel's row opens its own sheet (its mute and level); "Add a Channel or Category" lists the
// server's categories and channels in the channel list's order, and the one picked opens its sheet.
bool application_guild_notifications_open(u64 guild_id) noexcept;
bool application_guild_notifications_active() noexcept;
void application_guild_notifications_close(bool restore_focus = true) noexcept;
void application_guild_notifications_release() noexcept;
bool application_guild_notifications_synchronize() noexcept;
SettingsLayer* application_guild_notifications_settings_layer() noexcept;
}
