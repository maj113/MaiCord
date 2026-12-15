#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/protocol/user/guild_settings.hpp"

namespace maicord::app_detail {
// Mute and notification-level controls for servers, categories, channels and
// direct messages. Choices apply locally at once and are written through the
// user guild settings endpoint; a rejected write restores the prior setting.
inline constexpr u32 kNotificationMenuActionFirst = 0x4e430000;
inline constexpr u32 kNotificationMenuActionLast = 0x4e43003f;
inline constexpr u32 kNotificationMenuItemCount = 2;
// Rows for a context menu: "Mute …"/"Unmute …" and "Notification settings".
// guild_id alone targets a server; channel_id targets a channel or DM.
u32 application_notification_menu_items(u64 guild_id, u64 channel_id,
                                        const Slice<PopupItem>& output) noexcept;
constexpr bool application_notification_menu_action(u32 action) noexcept {
    return action >= kNotificationMenuActionFirst && action <= kNotificationMenuActionLast;
}
bool application_notification_menu_activate(u32 action) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch Notification Settings page's (guild_page.hpp) reads and writes: a server's or a channel's own setting,
// the level it notifies at (a server's effective level; a channel's own, or inherit), and a change, shown at once
// and written in turn (a refused write shows the prior setting again).
MessageNotificationSetting application_notification_controls_setting(u64 guild_id, u64 channel_id) noexcept;
MessageNotificationLevel application_notification_controls_level(u64 guild_id, u64 channel_id) noexcept;
bool application_notification_controls_write(const UserGuildSettingsPatch&) noexcept;
#endif
bool application_notification_controls_set_hide_muted(u64 guild_id, bool hide) noexcept;
// Channel opt-in ("Show all channels" is its inverse) on a community server:
// available once opt-in is on, a channel is opted in or onboarding is done.
// Written as the guild flags word with OPT_IN_CHANNELS_ON set or cleared.
struct GuildChannelOptIn {
    bool available, enabled;
};
GuildChannelOptIn application_notification_controls_channel_opt_in(u64 guild_id) noexcept;
bool application_notification_controls_set_channel_opt_in(u64 guild_id, bool enabled) noexcept;
// Browse Channels: follows or unfollows one channel or category (channel flags OPT_IN_ENABLED) of a community
// server, shown at once. The first follow also turns opt-in on. Later ones save together, a second after the last.
bool application_notification_controls_follow_channel(u64 guild_id, u64 channel_id, bool follow) noexcept;
// Projects effective mutes and "Hide muted channels" into the navigation
// state and re-projects when a timed mute ends. Unix time drives expiry.
void application_notification_controls_tick(u64 now_ms) noexcept;
u64 application_notification_controls_next_wake() noexcept;
bool application_notification_controls_pending(u64 now_ms) noexcept;
bool application_notification_controls_submit(u64 request_id, u64 now_ms) noexcept;
bool application_notification_controls_response(const RestClientResponse&, Utf8View) noexcept;
void application_notification_controls_clear() noexcept;
}
