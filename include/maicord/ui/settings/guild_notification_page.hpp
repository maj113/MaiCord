#pragma once
#include "maicord/ui/settings/scene.hpp"

// The touch shell's server Notification Settings page (Discord mobile's NotificationSettingsModal, capture 54; the
// strings are Discord's): the rail card's and the server sheet's Notifications open it. Top to bottom: the server's
// mute row ("Mute <server>" opens the durations, "Unmute <server>" unmutes) with Discord's note under it, and while
// muted the line saying until when; "Server Notification Settings" with the three levels as radios; the switches
// Suppress @everyone and @here, Suppress All Role @mentions and Suppress Highlights, with the Highlights note and its
// link; the switches Mute New Events and Mobile Push Notifications; then "Notification Overrides": "Add a Channel or
// Category", and a row for each channel or category with its own level or mute (its setting at its end). The host owns the values and writes each change at once; this only projects them into the
// settings scene's rows.

namespace maicord {

enum UiGuildNotificationControl : u64 {
    ui_guild_notification_mute = 1,
    ui_guild_notification_mute_note,
    ui_guild_notification_muted_until,
    ui_guild_notification_levels,
    ui_guild_notification_level,
    ui_guild_notification_suppress,
    ui_guild_notification_suppress_everyone,
    ui_guild_notification_suppress_roles,
    ui_guild_notification_suppress_highlights,
    ui_guild_notification_highlights_note,
    ui_guild_notification_events,
    ui_guild_notification_mute_events,
    ui_guild_notification_mobile_push,
    ui_guild_notification_overrides,
    ui_guild_notification_add_override,
    ui_guild_notification_overridden,
    // A channel or category of the overrides: this plus its index.
    ui_guild_notification_override_base = 0x100,
};
inline constexpr u32 kUiGuildNotificationOverrideMaximum = 64;
inline constexpr u32 kUiGuildNotificationControlMaximum =
    ui_guild_notification_overridden + kUiGuildNotificationOverrideMaximum;

// One channel or category with its own setting: its name and the setting ("Muted", "All Messages", "Only @mentions",
// "Nothing").
struct UiGuildNotificationOverride {
    Utf8View name, setting;
};
struct UiGuildNotificationPage {
    // "Mute <server>", or while muted "Unmute <server>" and "You have muted this server[ until …]".
    Utf8View mute_label, muted_until;
    u32 level; // 0 All Messages, 1 Only @mentions, 2 Nothing (MessageNotificationLevel)
    bool suppress_everyone, suppress_roles, suppress_highlights, mute_events, mobile_push;
    ConstSlice<UiGuildNotificationOverride> overrides; // at most kUiGuildNotificationOverrideMaximum shown
};
// Fills `controls` (kUiGuildNotificationControlMaximum entries) and their presentation; returns the count.
u32 ui_guild_notification_page_controls(const UiGuildNotificationPage&, UiSettingsControl* controls,
                                        UiSettingsControlPresentation* presentation) noexcept;

// The page an override row or a pick of "New Override" pushes (Discord's ChannelSettingsNotifications), titled
// "Notification Settings": the channel's mute row ("Mute <channel>" opens the durations, "Unmute <channel>" unmutes)
// with Discord's note and, while muted, the line saying until when; then "Notification Settings" with the levels as
// radios: the category's default ("Use Category Default", for a channel in one) or the server's, All Messages, Only
// @mentions and Nothing.
enum UiChannelNotificationControl : u64 {
    ui_channel_notification_mute = 1,
    ui_channel_notification_mute_note,
    ui_channel_notification_muted_until,
    ui_channel_notification_levels,
    ui_channel_notification_level,
};
struct UiChannelNotificationPage {
    Utf8View mute_label, muted_until; // as UiGuildNotificationPage's, for the channel
    bool category;                     // the channel is in a category: its default is the category's
    u32 level; // 0 the default, 1 All Messages, 2 Only @mentions, 3 Nothing
};
u32 ui_channel_notification_page_controls(const UiChannelNotificationPage&, UiSettingsControl* controls,
                                          UiSettingsControlPresentation* presentation) noexcept;

// "New Override" (Discord's ADD_OVERRIDE screen): the search field, then the server's categories and channels whose
// names hold the query (each pushes its channel page), or Discord's empty state when none does.
enum UiNewOverrideControl : u64 {
    ui_new_override_search = 1,
    ui_new_override_empty,
    // A category or channel listed: this plus its index.
    ui_new_override_pick_base = 0x100,
};
inline constexpr u32 kUiNewOverridePickMaximum = 128;
inline constexpr u32 kUiNewOverrideControlMaximum = 2 + kUiNewOverridePickMaximum;
u32 ui_new_override_page_controls(const UiSettingsEditor* search, ConstSlice<Utf8View> names,
                                  UiSettingsControl* controls, UiSettingsControlPresentation* presentation) noexcept;

} // namespace maicord
