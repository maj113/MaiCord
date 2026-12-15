#include "menu.hpp"
#include "maicord/core/memory.hpp"
#include "../shell/toast.hpp"

#include "../account/application_account_logout.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/composer/composer.hpp"
#include "community.hpp"
#include "lifecycle.hpp"
#include "../account/profile_editor.hpp"
#include "settings/settings.hpp"
#include "../chat/messages/interaction.hpp"
#include "../notifications/controls.hpp"
#include "../notifications/guild_page.hpp"
#include "../plugins/plugins.hpp"
#include "../shell/state.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/model/guild/member_moderation.hpp"
#include "maicord/ui/guild/context_policy.hpp"
#include "maicord/ui/chat/messages/context_menu.hpp"
#include "../account/account_ui_runtime.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "card.hpp"
#include "channels_roles.hpp"
#include "../chat/scoped_read.hpp"
#include "../chat/report.hpp"
#include "../settings/user_settings.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/model/chat/message_rich_store.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif
#if defined(__ANDROID__)
#include "../shell/touch_shell.hpp"
#endif

namespace maicord::app_detail {
namespace {
enum : u32 {
    action_invite = kGuildMenuActionFirst + 1,
    action_settings,
    action_create_channel,
    action_create_category,
    action_create_event,
    action_privacy,
    action_profile,
    action_hide_muted,
    action_leave,
    action_copy_id,
    action_settings_submenu,
    action_show_all_channels,
    // Server Settings submenu rows: this base plus the page value.
    action_settings_page = kGuildMenuActionFirst + 0x40,
};
static_assert(action_settings_page + kGuildSettingsPageCount <= kGuildMenuActionLast);

struct HeaderMenu {
    u64 guild_id;
    u32 popup_opens;
    u16 popup_generation;
    bool active;
};
HeaderMenu header;

bool available() noexcept {
    return g_app.account_ui && !g_app.login.visible && !application_account_logout_blocked();
}
ChatStateStore& state() noexcept { return g_app.account_ui->chat_state; }
bool popup_owned(u64 guild_id) noexcept {
    const auto& popup = g_app.popup_scene;
    return guild_id && popup.active && popup.kind == PopupKind::context_menu &&
           g_app.popup_owner_kind == PopupOwnerKind::guild && popup.owner_id == guild_id;
}
bool header_popup_current() noexcept {
    return header.active && popup_owned(header.guild_id) && g_app.popup_scene.opens == header.popup_opens &&
           g_app.popup_scene.widgets.generation == header.popup_generation;
}
u64 selected_guild() noexcept {
    const auto& s = state();
    return s.home_selected ? 0 : s.selected_guild_id;
}
// The official client offers the per-server profile to anyone who may change
// their own nickname there; MaiCord edits that nickname.
bool profile_allowed(u64 guild_id) noexcept {
    const auto& ui = *g_app.account_ui;
    const u64 self = ui.chat_state.self_user_id;
    return self && moderation_capabilities(ui.chat_state, ui.guild_member_store, guild_id, self,
                                           clock_unix_milliseconds() / 1000)
                       .nickname_self;
}
// The notification controls own "Notification settings" and its follow-up
// menu; the header reuses that row's action so its range dispatches it.
inline u32 notification_settings_action(u64 guild_id) noexcept {
    PopupItem rows[kNotificationMenuItemCount];
    const u32 count = application_notification_menu_items(guild_id, 0, {rows, kNotificationMenuItemCount});
    return count == kNotificationMenuItemCount ? rows[count - 1].action : 0;
}
inline UiRect header_rectangle() noexcept {
    const auto* node =
        ui_scene_node(g_app.shell_scene, UiSemantic::guild_menu);
    return node && node->visible ? node->rectangle : UiRect{};
}
inline bool enabled_in_popup(u32 action) noexcept {
    const auto& popup = g_app.popup_scene;
    for (u32 i = 0; i < popup.item_count; ++i)
        if (popup.items[i].action == action && (popup.items[i].flags & popup_item_enabled)) return true;
    return false;
}
inline bool open_settings_pages(u64 guild_id) noexcept {
    PopupItem rows[kGuildSettingsPageCount]; // the page items reset each row they write
    const u32 count =
        application_guild_settings_page_items(guild_id, action_settings_page, {rows, kGuildSettingsPageCount});
    if (!count) return dismiss_popup();
    const UiRect anchor = g_app.popup_scene.anchor;
    application_plugins_menu_dismissed();
    const auto opened = popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, guild_id, {rows, count},
                                         anchor, application_viewport_dips(), kGuildHeaderMenuWidth);
    if (!opened.ok() || !g_app.popup_scene.active) {
        dismiss_popup();
        return opened.ok();
    }
    set_popup_owner(PopupOwnerKind::guild);
    reset_value(&header);
    g_app.context_focus = &g_app.popup_scene.widgets;
    return refresh_popup_text();
}
inline bool copy_guild_id(u64 guild_id) noexcept {
    char text[20];
    const u32 bytes = message_context_format_snowflake(guild_id, {text, sizeof(text)});
    return application_copy_text({text, bytes}, kToastIdCopied, kToastIdCopyFailed);
}
}

bool application_guild_menu_header_open() noexcept {
    return available() && header_popup_current() && selected_guild() == header.guild_id;
}

void application_guild_menu_synchronize() noexcept {
    if (header_popup_current() && (!available() || selected_guild() != header.guild_id)) dismiss_popup();
    if (header.active && !header_popup_current()) reset_value(&header);
    const bool open = application_guild_menu_header_open();
    if (g_app.shell_scene.guild_menu_expanded != open) {
        g_app.shell_scene.guild_menu_expanded = open;
        application_request_frame();
    }
}

bool application_guild_menu_toggle(bool keyboard) noexcept {
    if (application_guild_menu_header_open()) {
        const bool dismissed = dismiss_popup();
        application_guild_menu_synchronize();
        return dismissed;
    }
    if (!available() || g_app.text_form) return true;
    const auto& s = state();
    const u64 guild = selected_guild();
    const UiRect source = header_rectangle();
    if (!guild || !ui_rect_has_area(source) || !guild_context_target_valid(s, guild)) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (g_app.popup_scene.sheets) return application_guild_card_open_sheet(guild);
#endif
    if (g_app.popup_scene.active && !dismiss_popup()) return false;
    const GuildMenuActions actions{action_invite,  action_settings, action_create_channel,
                                   action_create_category, action_create_event,
                                   notification_settings_action(guild), action_privacy, action_profile,
                                   action_hide_muted, action_leave, action_copy_id, action_show_all_channels};
    u16 capabilities = 0;
    // Community channel opt-in: "Show all channels" is checked while opt-in is off.
    if (const auto opt_in = application_notification_controls_channel_opt_in(guild); opt_in.available)
        capabilities |= static_cast<u16>(guild_menu_capability_show_all |
                                         (opt_in.enabled ? 0u : guild_menu_capability_show_all_checked));
    if (application_guild_community_can_create(guild)) capabilities |= guild_menu_capability_create_event;
    if (actions.notifications) capabilities |= guild_menu_capability_notifications;
    if (profile_allowed(guild)) capabilities |= guild_menu_capability_profile;
    if (g_app.preferences.developer_mode) capabilities |= guild_menu_capability_developer;
    // The build writes the rows it counts, and the popup reads only those.
    PopupItem items[kGuildHeaderMenuMaximumItems];
    const u32 count = guild_header_menu_build(s, guild, s.selected_channel_id, actions, capabilities,
                                              {items, kGuildHeaderMenuMaximumItems});
    if (!count) return true;
    // As in the official client: below the header, centred, 4 DIP away. A popout taller than the
    // space below shortens and scrolls; it never flips or slides over the header.
    const float left = (source.left + source.right - kGuildHeaderMenuWidth) * .5f;
    const UiRect anchor{left, source.top, left + kGuildHeaderMenuWidth, source.bottom + kGuildHeaderMenuSpacing};
    const auto opened = popup_scene_open_below(&g_app.popup_scene, guild, {items, count}, anchor,
                                               application_viewport_dips(), kGuildHeaderMenuWidth);
    if (!opened.ok()) {
        log_u64(LogLevel::warning, "ui", "guild_menu_popup_error", static_cast<u64>(opened.error));
        return false;
    }
    if (!g_app.popup_scene.active) return true;
    set_popup_owner(PopupOwnerKind::guild);
    header = {guild, g_app.popup_scene.opens, g_app.popup_scene.widgets.generation, true};
    if (ui_widget_manager_focus(&g_app.shell_scene.widgets,
                                g_app.shell_scene.semantics[static_cast<u32>(UiSemantic::guild_menu)]))
        g_app.context_focus = &g_app.shell_scene.widgets;
    if (keyboard) {
        bool changed = false;
        popup_scene_select_index(&g_app.popup_scene, 0, &changed);
    }
    application_guild_menu_synchronize();
    return refresh_popup_text();
}

bool application_guild_menu_activate(u32 action) noexcept {
    if (!application_guild_menu_action(action)) return false;
    const u64 guild = g_app.popup_scene.owner_id;
    // A stale or foreign activation stays consumed and changes nothing.
    if (!available() || !popup_owned(guild) || !guild_context_target_valid(state(), guild) ||
        !enabled_in_popup(action)) {
        if (g_app.popup_scene.active && g_app.popup_owner_kind == PopupOwnerKind::guild) dismiss_popup();
        return true;
    }
    if (action == action_settings_submenu) return open_settings_pages(guild) || dismiss_popup();
    if (!dismiss_popup()) return false;
    reset_value(&header);
    application_guild_menu_synchronize();
    if (action > action_settings_page && action <= action_settings_page + kGuildSettingsPageCount) {
        application_guild_settings_open(guild, static_cast<u8>(action - action_settings_page));
        return true;
    }
    switch (action) {
    case action_invite:
        application_guild_lifecycle_open_invite(guild);
        return true;
    case action_settings:
        application_guild_settings_open(guild);
        return true;
    case action_create_channel:
        application_guild_settings_create_channel(guild, 0, 0);
        return true;
    case action_create_category:
        application_guild_settings_create_channel(guild, 0, 4);
        return true;
    case action_create_event:
        application_guild_community_open_create(guild);
        return true;
    case action_privacy:
        application_guild_lifecycle_open_privacy(guild);
        return true;
    case action_profile:
        // Opens Settings > Profiles on the Per-server tab for this server, as the official client does.
        application_profile_editor_open(ProfileEditorTab::guild, guild);
        return true;
    case action_hide_muted: {
        // Synced through the user guild settings (hide_muted_channels), as the
        // official client does; the projection applies it at once.
        const auto* record = chat_state_store_find_guild(state(), guild);
        if (!record || !application_notification_controls_set_hide_muted(guild, !record->hide_muted_channels))
            return true;
        return synchronize_navigation_view() && refresh_account_frame();
    }
    case action_show_all_channels: {
        const auto opt_in = application_notification_controls_channel_opt_in(guild);
        if (!opt_in.available || !application_notification_controls_set_channel_opt_in(guild, !opt_in.enabled))
            return true;
        return synchronize_navigation_view() && refresh_account_frame();
    }
    case action_leave:
        application_guild_lifecycle_leave(guild);
        return true;
    case action_copy_id:
        if (g_app.preferences.developer_mode && !copy_guild_id(guild))
            log_write(LogLevel::warning, "ui", "guild_id_copy_failed");
        return true;
    default: return true;
    }
}

u32 application_guild_menu_context_items(u64 guild_id, GuildMenuContextGroup group,
                                         Slice<PopupItem> output) noexcept {
    if (!available() || !guild_context_target_valid(state(), guild_id)) return 0;
    const auto& s = state();
    u32 used = 0;
    switch (group) {
    case GuildMenuContextGroup::channel_list:
        used = guild_context_hide_muted_item(s, guild_id, action_hide_muted, output);
        break;
    case GuildMenuContextGroup::create:
        used = guild_context_create_category_item(s, guild_id, action_create_category, output);
        break;
    case GuildMenuContextGroup::server:
        if (guild_context_settings_item(s, guild_id, action_settings_submenu, {output.data, 1})) {
            output[used].presentation =
                ui_menu_row_presentation(UiIcon::chevron_right, false, UiMenuIconPlacement::trailing);
            ++used;
        }
        if (used < output.count)
            popup_item_set(&output[used++], utf8_literal("Privacy settings"), action_privacy, popup_item_enabled);
        if (used < output.count && profile_allowed(guild_id))
            popup_item_set(&output[used++], utf8_literal("Edit per-server profile"), action_profile,
                           popup_item_enabled);
        break;
    }
    for (u32 i = 0; i < used; ++i) output[i].flags &= static_cast<u16>(~popup_item_separator_before);
    return used;
}

#if defined(MAICORD_TOUCH_SHELL)
namespace {
using Target = UiGuildSheetTarget;
// The Boost Perks page of Server Settings (its page value), when the account may open it.
constexpr u8 kBoostPerksPage = 4;
bool boost_perks_allowed(u64 guild_id) noexcept {
    PopupItem rows[kGuildSettingsPageCount];
    const u32 count = application_guild_settings_page_items(guild_id, 0, {rows, kGuildSettingsPageCount});
    for (u32 i = 0; i < count; ++i)
        if (rows[i].action == kBoostPerksPage) return true;
    return false;
}
bool privacy_allowed(GuildPrivacyList list, u64 guild_id) noexcept {
    return !application_user_settings_guild_restricted(list, guild_id);
}
// The icon's CDN link at 1024 pixels (an animated one's GIF).
bool copy_icon_link(u64 guild_id) noexcept {
    const auto* guild = chat_state_store_find_guild(state(), guild_id);
    const Utf8View hash = guild ? chat_state_store_guild_icon_hash(*guild) : Utf8View{};
    if (!hash.bytes) return true;
    char link[160];
    TextBank url{link, sizeof(link), 0};
    url.add("https://cdn.discordapp.com/icons/");
    url.number(guild_id);
    url.add("/");
    url.add(hash);
    url.add(hash.bytes > 2 && hash.data[0] == 'a' && hash.data[1] == '_' ? Utf8View{utf8_literal(".gif?size=1024")}
                                                                       : Utf8View{utf8_literal(".png?size=1024")});
    return application_copy_text(url.view(), kToastIdCopied, kToastIdCopyFailed);
}
}

bool application_guild_menu_sheet_content(u64 guild_id, UiGuildSheetContent* c) noexcept {
    if (!available() || !guild_context_target_valid(state(), guild_id)) return false;
    const auto& s = state();
    const auto* guild = chat_state_store_find_guild(s, guild_id);
    const auto bit = ui_guild_sheet_bit;
    u32 shown = bit(Target::boosts) | bit(Target::notifications) | bit(Target::mark_read) | bit(Target::hide_muted) |
                bit(Target::allow_dms) | bit(Target::allow_requests),
        on = 0, muted = 0;
    if (guild_context_invite_channel(s, guild_id, s.selected_channel_id)) shown |= bit(Target::invite);
    if (application_guild_settings_available(guild_id)) shown |= bit(Target::settings);
    if (!guild->unread_channels && !guild->mention_count) muted |= bit(Target::mark_read);
    const u32 features = guild->upload_features;
    c->community = (features & guild_record_community) != 0;
    c->browse = c->community && !(features & guild_record_onboarding_prompts);
    if (c->community) shown |= bit(Target::channels_roles);
    if (profile_allowed(guild_id)) {
        shown |= bit(Target::profile);
        const auto& ui = *g_app.account_ui;
        if (const auto* member = guild_member_store_find(ui.guild_member_store, guild_id, s.self_user_id))
            c->nickname = {member->nickname, member->nickname_bytes};
    }
    if (const auto opt_in = application_notification_controls_channel_opt_in(guild_id); opt_in.available) {
        shown |= bit(Target::show_all);
        on |= opt_in.enabled ? 0 : bit(Target::show_all);
    }
    on |= guild->hide_muted_channels ? bit(Target::hide_muted) : 0;
    // The privacy lists edit only once the synced settings are here, and requests only while DMs are allowed.
    const bool dms = privacy_allowed(GuildPrivacyList::direct_messages, guild_id);
    on |= dms ? bit(Target::allow_dms) : 0;
    on |= dms && privacy_allowed(GuildPrivacyList::message_requests, guild_id) ? bit(Target::allow_requests) : 0;
    if (!application_user_settings_ready() || !application_account_connected())
        muted |= bit(Target::allow_dms) | bit(Target::allow_requests);
    else if (!dms) muted |= bit(Target::allow_requests);
    // Report Server and Leave Server for a member who does not own the server (an owner cannot leave it).
    if (!guild_context_owner(s, guild_id)) shown |= bit(Target::report) | bit(Target::leave);
    if (g_app.preferences.developer_mode) {
        shown |= bit(Target::copy_id);
        if (guild->icon_hash_bytes) shown |= bit(Target::copy_icon);
    }
    c->shown = shown;
    c->on = on;
    c->muted = muted;
    // The server's emoji in their order; an animated one plays while "Play animated emoji" is on.
    const ConstSlice<CustomEmojiRecord> emoji = chat_state_store_guild_emojis(s, guild_id);
    const bool animate = message_rich_display().emoji == MessageMediaAnimation::always;
    c->emoji_total = emoji.count;
    c->emoji_count = minimum(emoji.count, kUiGuildSheetEmoji);
    for (u32 i = 0; i < c->emoji_count; ++i)
        c->emoji[i] = media_asset_custom_emoji(emoji[i].id, animate && (emoji[i].flags & custom_emoji_animated));
    return true;
}

void application_guild_menu_sheet_activate(u64 guild_id, UiGuildSheetTarget target) noexcept {
    UiGuildSheetContent content{};
    if (!application_guild_menu_sheet_content(guild_id, &content) ||
        !(content.shown & ui_guild_sheet_bit(target)) || (content.muted & ui_guild_sheet_bit(target) &&
                                                          ui_guild_sheet_switch(target)))
        return;
    const bool on = (content.on & ui_guild_sheet_bit(target)) != 0;
    switch (target) {
    case Target::boosts:
        if (boost_perks_allowed(guild_id)) application_guild_settings_open(guild_id, kBoostPerksPage);
        return;
    case Target::invite:
        application_guild_lifecycle_open_invite(guild_id);
        return;
    case Target::notifications:
        application_guild_notifications_open(guild_id);
        return;
    case Target::settings:
        application_guild_settings_open(guild_id);
        return;
    case Target::mark_read: {
        ApplicationScopedReadTicket ticket{};
        if (!(content.muted & ui_guild_sheet_bit(target)) &&
            application_scoped_read_capture(ReadScopeKind::guild, guild_id, &ticket))
            application_scoped_read_begin(ticket);
        return;
    }
    case Target::channels_roles:
        // The page takes the chat's column, which the chat page holds on a phone.
        if (application_guild_channels_roles_open(guild_id)) {
#if defined(__ANDROID__)
            application_touch_shell_open_chat(clock_now_microseconds());
#endif
        }
        return;
    case Target::profile:
        application_profile_editor_open(ProfileEditorTab::guild, guild_id);
        return;
    case Target::show_all:
        if (application_notification_controls_set_channel_opt_in(guild_id, on))
            synchronize_navigation_view() && refresh_account_frame();
        return;
    case Target::hide_muted:
        if (application_notification_controls_set_hide_muted(guild_id, !on))
            synchronize_navigation_view() && refresh_account_frame();
        return;
    case Target::allow_dms:
    case Target::allow_requests:
        // A switch on allows the server: its ID leaves the restricted list.
        application_user_settings_set_guild_restricted(target == Target::allow_dms ? GuildPrivacyList::direct_messages
                                                                                   : GuildPrivacyList::message_requests,
                                                       guild_id, on);
        return;
    case Target::report: {
        ApplicationReportTarget report{};
        report.name = ReportMenuName::guild;
        report.guild_id = guild_id;
        application_report_open(report);
        return;
    }
    case Target::leave:
        application_guild_lifecycle_leave(guild_id);
        return;
    case Target::copy_id:
        if (!copy_guild_id(guild_id)) log_write(LogLevel::warning, "ui", "guild_id_copy_failed");
        return;
    case Target::copy_icon:
        if (!copy_icon_link(guild_id)) log_write(LogLevel::warning, "ui", "guild_icon_copy_failed");
        return;
    default: return;
    }
}

namespace {
// The card's rows; its header takes no action of its own (a muted row).
enum : u32 {
    action_card_header = kGuildMenuActionFirst + 0x30,
    action_card_mark_read,
    action_card_notifications,
    action_card_more,
};
}

bool application_guild_menu_card_open(u64 guild_id, float x, float y) noexcept {
    UiGuildSheetContent content{};
    const auto& rail = g_app.guild_rail_scene;
    const GuildRailRowWidget* row = guild_rail_scene_resolve(rail, guild_rail_scene_hit_test(rail, x, y).widget);
    const UiLayoutNode* tile = row ? guild_rail_scene_layout_node(rail, *row) : nullptr;
    if (!tile || !application_guild_menu_sheet_content(guild_id, &content) ||
        (g_app.popup_scene.active && !dismiss_popup()))
        return false;
    const auto row_item = [](Utf8View label, u32 action, UiIcon icon, bool enabled) noexcept {
        PopupItem item{};
        popup_item_set(&item, label, action, enabled ? popup_item_enabled : popup_item_none);
        item.presentation = ui_menu_row_presentation(icon);
        return item;
    };
    PopupItem items[4]{};
    popup_item_set(&items[0], chat_state_store_guild_name(state(), *chat_state_store_find_guild(state(), guild_id)),
                   action_card_header);
    // The pack has no envelope: the inbox tray marks the server read.
    items[1] = row_item(utf8_literal("Mark As Read"), action_card_mark_read, UiIcon::inbox,
                        !(content.muted & ui_guild_sheet_bit(UiGuildSheetTarget::mark_read)));
    items[2] = row_item(utf8_literal("Notifications"), action_card_notifications, UiIcon::bell, true);
    items[3] = row_item(utf8_literal("More Options"), action_card_more, UiIcon::settings, true);
    const float top = guild_rail_icon_rectangle(tile->rectangle).top;
    g_app.popup_scene.card = {rail.viewport.right, top, rail.viewport.right + kUiTouchPopoutWidth, top};
    const auto opened = popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, guild_id, {items, 4},
                                         tile->rectangle, application_viewport_dips(), kUiTouchPopoutWidth);
    if (!opened.ok() || !g_app.popup_scene.active) {
        g_app.popup_scene.card = {};
        return false;
    }
    set_popup_owner(PopupOwnerKind::guild);
    return refresh_popup_text();
}

bool application_guild_menu_card_tap(float x, float y) noexcept {
    const PopupHit hit = popup_scene_hit_test(g_app.popup_scene, x, y);
    const u64 guild = g_app.popup_scene.owner_id;
    if (hit.inside && !hit.enabled) return false;
    if (hit.action == action_card_more) application_guild_card_open_sheet(guild);
    else if (hit.enabled)
        application_guild_menu_sheet_activate(guild, hit.action == action_card_mark_read
                                                         ? UiGuildSheetTarget::mark_read
                                                         : UiGuildSheetTarget::notifications);
    return true;
}
#endif
}
