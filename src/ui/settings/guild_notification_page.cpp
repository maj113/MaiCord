#include "maicord/ui/settings/guild_notification_page.hpp"

// Only the touch shell shows it (Android, and the tests): the desktop client compiles nothing of it.
#if defined(MAICORD_TOUCH_SHELL)
namespace maicord {
namespace {
constexpr Utf8View kLevels[]{utf8_literal("All Messages"), utf8_literal("Only @mentions"), utf8_literal("Nothing")};
constexpr Utf8View kCategoryLevels[]{utf8_literal("Use Category Default"), utf8_literal("All Messages"),
                                     utf8_literal("Only @mentions"), utf8_literal("Nothing")};
constexpr Utf8View kServerLevels[]{utf8_literal("Use Server Default"), utf8_literal("All Messages"),
                                   utf8_literal("Only @mentions"), utf8_literal("Nothing")};

struct Rows {
    UiSettingsControl* controls;
    UiSettingsControlPresentation* presentation;
    u32 count;
    UiSettingsControl* add(u64 id, Utf8View label, UiSettingsControlKind kind, bool checked = false) noexcept {
        presentation[count] = {UiSettingsVariant::standard, 0, kUiSettingsNoDefault};
        controls[count] = {id, label, {}, kind, true, checked, {}, 0, {}, nullptr};
        return &controls[count++];
    }
};
} // namespace

u32 ui_guild_notification_page_controls(const UiGuildNotificationPage& page, UiSettingsControl* controls,
                                        UiSettingsControlPresentation* presentation) noexcept {
    Rows rows{controls, presentation, 0};
    rows.add(ui_guild_notification_mute, page.mute_label, UiSettingsControlKind::disclosure);
    rows.add(ui_guild_notification_mute_note,
        utf8_literal("A muted server shows no unread marks or notifications, except mentions."),
        UiSettingsControlKind::footnote);
    if (page.muted_until.bytes)
        rows.add(ui_guild_notification_muted_until, page.muted_until, UiSettingsControlKind::footnote);
    rows.add(ui_guild_notification_levels, utf8_literal("Server Notification Settings"),
             UiSettingsControlKind::category);
    UiSettingsControl* level = rows.add(ui_guild_notification_level, {}, UiSettingsControlKind::radio);
    level->choices = {kLevels, 3};
    level->selected_choice = page.level < 3 ? page.level : kUiSettingsNoChoice;
    // Untitled categories part the cards, as Discord's page groups its switches.
    rows.add(ui_guild_notification_suppress, {}, UiSettingsControlKind::category);
    rows.add(ui_guild_notification_suppress_everyone, utf8_literal("Suppress @everyone and @here"),
        UiSettingsControlKind::toggle, page.suppress_everyone);
    rows.add(ui_guild_notification_suppress_roles, utf8_literal("Suppress All Role @mentions"),
        UiSettingsControlKind::toggle, page.suppress_roles);
    rows.add(ui_guild_notification_suppress_highlights, utf8_literal("Suppress Highlights"),
             UiSettingsControlKind::toggle, page.suppress_highlights);
    rows.add(ui_guild_notification_highlights_note,
        utf8_literal("Highlights tell you now and then what friends talk about in busy servers."),
        UiSettingsControlKind::footnote)
        ->action_label = utf8_literal("About Highlights");
    rows.add(ui_guild_notification_events, {}, UiSettingsControlKind::category);
    rows.add(ui_guild_notification_mute_events, utf8_literal("Mute New Events"), UiSettingsControlKind::toggle,
        page.mute_events);
    rows.add(ui_guild_notification_mobile_push, utf8_literal("Mobile Push Notifications"),
             UiSettingsControlKind::toggle, page.mobile_push);
    rows.add(ui_guild_notification_overrides, utf8_literal("Notification Overrides"), UiSettingsControlKind::category);
    rows.add(ui_guild_notification_add_override, utf8_literal("Add a Channel or Category"),
        UiSettingsControlKind::disclosure);
    const u32 overrides = minimum(page.overrides.count, kUiGuildNotificationOverrideMaximum);
    if (overrides) rows.add(ui_guild_notification_overridden, {}, UiSettingsControlKind::category);
    // Each a choice row: its setting at its end.
    for (u32 i = 0; i < overrides; ++i)
        rows.add(ui_guild_notification_override_base + i, page.overrides[i].name,
                 UiSettingsControlKind::choice)->choices = {&page.overrides[i].setting, 1};
    return rows.count;
}

u32 ui_channel_notification_page_controls(const UiChannelNotificationPage& page, UiSettingsControl* controls,
                                          UiSettingsControlPresentation* presentation) noexcept {
    Rows rows{controls, presentation, 0};
    rows.add(ui_channel_notification_mute, page.mute_label, UiSettingsControlKind::disclosure);
    rows.add(ui_channel_notification_mute_note,
             utf8_literal("Muted channels send no notifications and look grayed out in the channel list, on all your devices."),
             UiSettingsControlKind::footnote);
    if (page.muted_until.bytes)
        rows.add(ui_channel_notification_muted_until, page.muted_until, UiSettingsControlKind::footnote);
    rows.add(ui_channel_notification_levels, utf8_literal("Notification Settings"), UiSettingsControlKind::category);
    UiSettingsControl* level = rows.add(ui_channel_notification_level, {}, UiSettingsControlKind::radio);
    level->choices = {page.category ? kCategoryLevels : kServerLevels, 4};
    level->selected_choice = page.level < 4 ? page.level : kUiSettingsNoChoice;
    return rows.count;
}

u32 ui_new_override_page_controls(const UiSettingsEditor* search, ConstSlice<Utf8View> names,
                                  UiSettingsControl* controls, UiSettingsControlPresentation* presentation) noexcept {
    Rows rows{controls, presentation, 0};
    rows.add(ui_new_override_search, {}, UiSettingsControlKind::edit)->editor = search;
    if (!names.count) {
        rows.add(ui_new_override_empty, utf8_literal("Search Channels"), UiSettingsControlKind::notice)->description =
            utf8_literal("No channels found.");
        return rows.count;
    }
    // Untitled: the list is a card of its own under the field.
    rows.add(ui_new_override_empty, {}, UiSettingsControlKind::category);
    const u32 shown = minimum(names.count, kUiNewOverridePickMaximum);
    for (u32 i = 0; i < shown; ++i)
        rows.add(ui_new_override_pick_base + i, names[i], UiSettingsControlKind::disclosure);
    return rows.count;
}

} // namespace maicord
#endif
