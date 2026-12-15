#include "page_common.hpp"
#include "../../shell/toast.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/intrinsics.hpp"
#include "../../account/account_ui_runtime.hpp"

namespace maicord::app_detail::server_settings {
namespace {

constexpr u32 kTextChannels = 1u << 0;
constexpr u32 kVoiceChannels = 1u << 2;
// Text, voice, announcement, store, stage, directory, forum and media.
constexpr u32 kInviteChannels = (1u << 0) | (1u << 2) | (1u << 5) | (1u << 6) | (1u << 13) | (1u << 14) |
                                (1u << 15) | (1u << 16);
constexpr u8 kVisibilityPublic = 1, kVisibilityPublicWithRecruitment = 3;

// The system message toggles: the suppress bit of each, and its label in kMessageLabels in the same order.
constexpr u32 kMessageBits[]{guild_system_suppress_join,         guild_system_suppress_join_replies,
                             guild_system_suppress_boost,        guild_system_suppress_setup_tips,
                             guild_system_suppress_subscription, guild_system_suppress_subscription_replies,
                             guild_system_suppress_voice_session};
constexpr char kMessageLabels[] =
    "Welcome new members with a message.\0"
    "Let members answer welcome messages with a sticker.\0"
    "Post a message when someone boosts the server.\0"
    "Post server setup tips.\0"
    "Post a message when someone buys a Server Product or Server Subscription\0"
    "Let members answer subscription messages with a sticker\0"
    "Post a message when a voice hangout starts.\0";
constexpr char kNotificationChoices[] = "All Messages\0Only @mentions";
constexpr char kAfkLabels[] = "1 minute\0" "5 minutes\0" "15 minutes\0" "30 minutes\0" "1 hour\0";
static_assert(name_list_count(kAfkLabels) == sizeof(kGuildAfkTimeouts) / sizeof(u32));

// Subscription rows need a monetizable server; voice session messages are
// offered only where the bit is already set. Either way a set bit shows.
inline bool message_shown(u32 bit) noexcept {
    const u32 stored = owner->engagement_base.system_channel_flags;
    if (bit == guild_system_suppress_join || bit == guild_system_suppress_join_replies ||
        bit == guild_system_suppress_boost || bit == guild_system_suppress_setup_tips)
        return true;
    if (stored & bit) return true;
    if (bit == guild_system_suppress_subscription || bit == guild_system_suppress_subscription_replies) {
        const u64 f = guild_features();
        return (f & (guild_feature_creator_monetizable | guild_feature_creator_monetizable_provisional)) &&
               !(f & guild_feature_creator_monetizable_disabled);
    }
    return false;
}

inline bool member_count(u32* count) noexcept {
    const auto& list = g_app.account_ui->member_list;
    if (list.guild_id == owner->guild_id && list.authoritative && !list.thread_mode && list.member_count) {
        *count = list.member_count;
        return true;
    }
    const auto* record = guild_details();
    if (record && (record->known & guild_detail_member_count)) {
        *count = record->member_count;
        return true;
    }
    return false;
}

bool names_available() noexcept {
    const auto* record = guild_details();
    return record && record->feature_names_kept && (record->known & guild_detail_features);
}

GuildEngagementDraft stored() noexcept {
    auto& p = *owner;
    auto current = guild_engagement_from_state(state(), details(), p.guild_id);
    guild_engagement_set_widget(&current, p.engagement_base.widget_enabled, p.engagement_base.widget_channel_id);
    return current;
}

void load() noexcept {
    auto& p = *owner;
    p.engagement_base = p.engagement_draft = stored();
    p.engagement_conflict = p.engagement_guild_sent = false;
    p.engagement_echo_until = 0;
#if defined(MAICORD_TOUCH_SHELL)
    if (touch_settings()) {
        boost_overview_load();
        profile_overview_load();
    }
#endif
}

// The server ID, or with `json` the widget's JSON API address.
Utf8View widget_text(Bank& bank, bool json) noexcept {
    const u32 start = bank.used;
    if (json)
        bank.add("https://discord.com/api/guilds/");
    bank.number(owner->guild_id);
    if (json) bank.add("/widget.json");
    return bank.since(start);
}

// The shown system message toggles, in kMessageBits order.
void push_message_toggles(const GuildEngagementDraft& d, bool enabled) noexcept {
    NameList label{kMessageLabels};
    for (const u32 bit : kMessageBits) {
        if (message_shown(bit))
            push_toggle(control_message + lowest_set_bit(bit), label.name(), {}, enabled,
                        guild_engagement_message_enabled(d, bit));
        label.next();
    }
}

u32 afk_timeout_choice(u32 seconds) noexcept {
    for (u32 i = 0; i < sizeof(kGuildAfkTimeouts) / sizeof(u32); ++i)
        if (kGuildAfkTimeouts[i] == seconds) return i;
    return kUiSettingsNoChoice;
}

#if defined(MAICORD_TOUCH_SHELL)
// The mobile app's Overview, in its order and words: Server Name, Inactive Settings, System Messages
// Settings, Default Notification Settings, Boost Progress Bar, Server Description, then Delete Server. The name and
// the description are the server profile's, saved through its request after the others.
void project_overview(Bank& bank) noexcept {
    auto& p = *owner;
    auto& d = p.engagement_draft;
    const bool edit = editable() && can_manage_guild();
    if (p.engagement_conflict)
        push_error("Changed elsewhere", "Someone else updated these settings. Load the latest values or keep editing.",
                   "Load latest");
    if (p.profile_loaded)
        push_editor(control_name, "Server Name", {}, UiSettingsControlKind::edit, edit, editor_name, "Name");
    else push_loading("Loading the server profile…");
    push_category(control_inactive_category, "Inactive Settings",
                  "Members who stay idle past the timeout move here and are muted. Browsers are not moved.");
    push_choice(control_afk_channel, "Inactive Channel", {}, edit,
                channel_label(bank, d.afk_channel_id, "No Inactive Channel"));
    push_names(control_afk_timeout, "Inactive Timeout", {}, UiSettingsControlKind::choice, edit && d.afk_channel_id,
               kAfkLabels, name_list_count(kAfkLabels), afk_timeout_choice(d.afk_timeout_seconds));
    push_category(control_messages_category, "System Messages Settings",
                  "Server event messages go to this channel. You can turn them off.");
    push_choice(control_system_channel, "Channel", {}, edit,
                channel_label(bank, d.system_channel_id, "No System Messages"));
    push_message_toggles(d, edit && d.system_channel_id);
    push_category(control_notifications_category, "Default Notification Settings",
                  "Which messages notify members who did not choose for themselves. Mentions only is best for a Community server.");
    push_names(control_notifications, {}, {}, UiSettingsControlKind::radio, edit, kNotificationChoices, 2,
               d.default_notifications);
    push_category(control_boost_category, "Boost Progress Bar",
                  "The bar shows Boost progress at the top of the channel list, under the server name or banner.");
    push_toggle(control_progress_bar, "Show Boost progress bar", {}, edit, boost_overview_bar());
    if (p.profile_loaded) {
        u32 used = 0;
        const Utf8View text = editor_text(editor_description);
        for (u32 i = 0; i < text.bytes; ++i) used += (static_cast<u8>(text.data[i]) & 0xc0) != 0x80;
        const Utf8View left = bank.number(kGuildAdminProfileDescriptionCodepoints -
                                          minimum(used, kGuildAdminProfileDescriptionCodepoints));
        push_editor(control_description, "Server Description", {}, UiSettingsControlKind::multiline, edit,
                    editor_description, "Describe this server.", left);
        push_row(control_description_help,
                 "Shown in previews of this server's invite links.",
                 {}, UiSettingsControlKind::footnote, true);
    }
    if (guild_settings_can_delete(p.access))
        push_row(control_delete_server, "Delete Server", {}, UiSettingsControlKind::action, editable(), false, {},
                 {UiSettingsVariant::critical, 0, kUiSettingsNoDefault, 0,
                  static_cast<u8>(static_cast<u32>(UiIcon::trash) + 1), 0});
}
#endif

void project(Bank& bank) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (touch_settings()) {
        project_overview(bank);
        return;
    }
#endif
    auto& p = *owner;
    auto& d = p.engagement_draft;
    const bool manage = can_manage_guild();
    const bool edit = editable() && manage;
    const bool features = edit && names_available();
    const u64 stored_features = guild_features();
    if (p.engagement_conflict)
        push_error("Changed elsewhere", "Someone else updated these settings. Load the latest values or keep editing.",
                   "Load latest");
    if (stored_features & guild_feature_summaries_ga) {
        push_category(control_summaries_category, "Channel Summaries",
                      "Members can see the topics being discussed in text channels and who is taking part, to catch "
                      "up quickly.");
        push_toggle(control_summaries, "Enable Channel Summaries", "Beta", features,
                    (d.features & guild_feature_summaries_enabled) != 0);
    }
    push_category(control_messages_category, "System Messages",
                  "Configure the system event messages sent to your server.");
    // Without a channel no system message is sent; the flags stay as they are.
    push_message_toggles(d, edit && d.system_channel_id);
    push_choice(control_system_channel, "System Messages Channel", "The channel system event messages are posted to.",
                edit, channel_label(bank, d.system_channel_id, "No System Messages"));

    push_category(control_activity_category, "Activity Feed Settings",
                  "A feed of activity from games and connected apps in this server.");
    u32 members = 0;
    const bool count_known = member_count(&members);
    push_toggle(control_activity_feed, "Display Activity Feed in this server",
                edit && !names_available() ? "Available once Discord sends this server's details again." : nullptr,
                features, guild_engagement_activity_feed(d, members, count_known));

    push_category(control_notifications_category, "Default Notification Settings",
                  "Whether members who haven't chosen their own notification settings are notified for every message "
                  "in this server or only for mentions.");
    push_names(control_notifications, "Default notifications",
               count_known && members >= kGuildLargeNotificationMembers
                   ? "Only @mentions is recommended for Community servers. With this many members, non-mention "
                     "messages don't send mobile push notifications."
                   : "Only @mentions is recommended for Community servers.",
               UiSettingsControlKind::radio, edit, kNotificationChoices, 2, d.default_notifications);

    push_choice(control_afk_channel, "Inactive Channel", {}, edit,
                channel_label(bank, d.afk_channel_id, "No Inactive Channel"));
    push_names(control_afk_timeout, "Inactive Timeout",
               "Members idle for longer than the timeout are moved to this channel and muted. This doesn't affect "
               "browsers.",
               UiSettingsControlKind::choice, edit && d.afk_channel_id, kAfkLabels, name_list_count(kAfkLabels),
               afk_timeout_choice(d.afk_timeout_seconds));

    if (!manage) return;
    push_category(control_widget_category, "Server Widget",
                  "Embed an HTML widget on your website showing online members, voice channels and an invite link.");
    if (p.widget_failed) push_error("Couldn't load the widget", {}, "Try again");
    else if (!p.widget_loaded) push_loading("Loading the widget…");
    // A failed read settles too: the notice then assumes a private profile.
    bool visibility_settled = false;
    const auto* profile = server_profile(&visibility_settled);
    const bool visible = profile && profile->visibility_known &&
                         (profile->visibility == kVisibilityPublic ||
                          profile->visibility == kVisibilityPublicWithRecruitment);
    if (p.widget_loaded && visibility_settled && !visible && !d.widget_enabled)
        push_row(control_widget_notice, {},
                 "Turning on the widget makes your server profile visible to people outside the server. Profile "
                 "privacy is part of the Server Profile settings.",
                 UiSettingsControlKind::notice, true);
    push_toggle(control_widget, "Enable Server Widget", {}, edit && p.widget_loaded, d.widget_enabled);
    if (!d.widget_enabled) return;
    push_choice(control_widget_channel, "Invite Channel",
                "With a channel selected, the widget offers an invite link to it.", edit,
                channel_label(bank, d.widget_channel_id, "No Invite"));
    push_action(control_widget_id, "Server ID", widget_text(bank, false), "Copy", true,
                {UiSettingsVariant::standard, ui_settings_presentation_compact, kUiSettingsNoDefault});
    push_action(control_widget_json, "JSON API", widget_text(bank, true), "Copy", true,
                {UiSettingsVariant::standard, ui_settings_presentation_compact, kUiSettingsNoDefault});
}

void open_timeout_menu(const UiRect& anchor) noexcept {
    auto& p = *owner;
    constexpr u32 count = sizeof(kGuildAfkTimeouts) / sizeof(u32);
    u32 i = 0;
    for (NameList names{kAfkLabels}; names; names.next(), ++i)
        popup_row(i, names.name(), i,
                  kGuildAfkTimeouts[i] == p.engagement_draft.afk_timeout_seconds ? popup_item_checked : 0);
    open_popup(Menu::afk_timeout, p.guild_id, count, anchor, 240);
}

void activate(const SettingsLayerActivation& activation) noexcept {
    auto& p = *owner;
    auto& d = p.engagement_draft;
    const u64 id = activation.value.target.control_id;
    if (id == control_widget_id || id == control_widget_json) {
        char text[96];
        Bank bank{text, sizeof(text), 0};
        const bool json = id == control_widget_json;
        application_copy_text(widget_text(bank, json), json ? kToastLinkCopied : kToastIdCopied,
                              json ? kToastLinkCopyFailed : kToastIdCopyFailed);
        return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (id == control_delete_server) {
        delete_server();
        return;
    }
#endif
    if (!can_manage_guild()) return;
    const bool checked = activation.value.checked;
#if defined(MAICORD_TOUCH_SHELL)
    if (id == control_progress_bar && touch_settings()) {
        boost_overview_set_bar(checked);
        animate_toggle(activation);
        repaint();
        return;
    }
#endif
    if (id >= control_message && id < control_message + 32) {
        if (!d.system_channel_id) return;
        guild_engagement_set_message(&d, 1u << (id - control_message), checked);
        animate_toggle(activation);
    } else if (id == control_summaries && names_available()) {
        if (checked) guild_engagement_add_feature(&d, guild_feature_summaries_enabled);
        else guild_engagement_remove_feature(&d, guild_feature_summaries_enabled);
        animate_toggle(activation);
    } else if (id == control_activity_feed && names_available()) {
        guild_engagement_set_activity_feed(&d, checked);
        animate_toggle(activation);
    } else if (id == control_notifications && activation.value.selected_choice < 2)
        d.default_notifications = static_cast<u8>(activation.value.selected_choice);
    else if (id == control_system_channel) {
        open_channel_menu(Menu::system_channel, kTextChannels, d.system_channel_id, "No System Messages",
                          kPermissionViewChannel, activation.anchor);
        return;
    } else if (id == control_afk_channel) {
        open_channel_menu(Menu::afk_channel, kVoiceChannels, d.afk_channel_id, "No Inactive Channel",
                          kPermissionViewChannel, activation.anchor);
        return;
    } else if (id == control_afk_timeout) {
        open_timeout_menu(activation.anchor);
        return;
    } else if (id == control_widget && p.widget_loaded) {
        d.widget_enabled = checked;
        animate_toggle(activation);
    } else if (id == control_widget_channel) {
        open_channel_menu(Menu::widget_channel, kInviteChannels, d.widget_channel_id, "No Invite",
                          kPermissionViewChannel | kPermissionCreateInvite, activation.anchor);
        return;
    } else return;
    repaint();
}

void choose(Menu menu, u32 index) noexcept {
    auto& p = *owner;
    auto& d = p.engagement_draft;
    if (!can_manage_guild()) return;
    if (menu == Menu::afk_timeout) d.afk_timeout_seconds = kGuildAfkTimeouts[index];
    else if (menu == Menu::system_channel) d.system_channel_id = p.menu_channel[index];
    else if (menu == Menu::afk_channel) d.afk_channel_id = p.menu_channel[index];
    else if (menu == Menu::widget_channel) d.widget_channel_id = p.menu_channel[index];
}

bool dirty() noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch Overview's Boost progress bar, name and description save with it.
    if (touch_settings() && (boost_overview_dirty() || profile_overview_dirty())) return true;
#endif
    return !guild_engagement_equal(owner->engagement_base, owner->engagement_draft);
}

bool can_save() noexcept {
    const auto& p = *owner;
#if defined(MAICORD_TOUCH_SHELL)
    if (touch_settings() && !profile_overview_valid()) return false;
    const bool engagement = !guild_engagement_equal(p.engagement_base, p.engagement_draft);
    if (touch_settings() && (boost_overview_dirty() || profile_overview_dirty()) && !engagement)
        return !p.engagement_conflict;
#endif
    return can_manage_guild() && !p.engagement_conflict && dirty() &&
           (!guild_engagement_features_changed(p.engagement_base, p.engagement_draft) || names_available());
}

Op next_save() noexcept {
    const auto& p = *owner;
    switch (guild_engagement_next_step(p.engagement_base, p.engagement_draft, p.engagement_guild_sent)) {
    case GuildEngagementStep::guild: return Op::engagement_update;
    case GuildEngagementStep::widget: return Op::widget_update;
    default:
#if defined(MAICORD_TOUCH_SHELL)
        // Then the Overview's Boost progress bar, then its name and description (the profile save ends the chain).
        if (touch_settings() && boost_overview_dirty()) return Op::boost_update;
        if (touch_settings() && profile_overview_dirty()) return Op::profile_update;
#endif
        return Op::none;
    }
}

bool reconcile(u64 now) noexcept {
    auto& p = *owner;
    const auto current = stored();
    if (p.engagement_echo_until) {
        if (!guild_engagement_equal(current, p.engagement_base) && !deadline_due(now, p.engagement_echo_until))
            return false;
        p.engagement_echo_until = 0;
        if (!dirty() && !mutation_pending()) load();
        return false;
    }
    if (guild_engagement_equal(current, p.engagement_base) || mutation_pending()) return false;
    if (dirty()) {
        const bool changed = !p.engagement_conflict;
        p.engagement_conflict = true;
        return changed;
    }
    load();
    return true;
}

bool ensure_data() noexcept {
    auto& p = *owner;
    return can_manage_guild() && (request_read(p.widget_requested, p.widget_failed, Op::widget_get) ||
                                  (p.widget_loaded && request_profile()));
}

void notice_action() noexcept {
    auto& p = *owner;
    if (p.engagement_conflict) load();
    else if (p.widget_failed) {
        p.widget_requested = false;
        ensure_data();
    }
}

}

void engagement_widget_loaded(const GuildAdminWidget* widget) noexcept {
    auto& p = *owner;
    p.widget_loaded = widget != nullptr;
    p.widget_failed = widget == nullptr;
    if (!widget) return;
    const bool draft_dirty = guild_engagement_widget_changed(p.engagement_base, p.engagement_draft);
    guild_engagement_set_widget(&p.engagement_base, widget->enabled, widget->channel_id);
    if (!draft_dirty) guild_engagement_set_widget(&p.engagement_draft, widget->enabled, widget->channel_id);
}

bool engagement_guild_patch(GuildSettingsPatch* patch) noexcept {
    auto& p = *owner;
    const auto* record = guild_details();
    const ConstSlice<u8> names = record ? guild_detail_store_feature_names(details(), *record) : ConstSlice<u8>{};
    return guild_engagement_patch(p.engagement_base, p.engagement_draft, names, record ? record->feature_count : 0,
                                  {p.feature_names, kFeatureNameBytes}, patch);
}

void engagement_widget_patch(GuildSettingsPatch* patch) noexcept {
    guild_engagement_widget_patch(owner->engagement_draft, patch);
}

void engagement_saved(Op op, bool ok, u64 now) noexcept {
    auto& p = *owner;
    if (op == Op::engagement_update) {
        if (ok) {
            // The widget keeps its saved value until its own PATCH succeeds.
            const bool widget = p.engagement_base.widget_enabled;
            const u64 channel = p.engagement_base.widget_channel_id;
            p.engagement_base = p.engagement_draft;
            guild_engagement_set_widget(&p.engagement_base, widget, channel);
            p.engagement_echo_until = deadline_after(now, kEchoMs);
        }
        // The widget PATCH follows only when the widget changed.
        p.engagement_guild_sent = guild_engagement_widget_changed(p.engagement_base, p.engagement_draft);
        return;
    }
    p.engagement_guild_sent = false;
    if (ok)
        guild_engagement_set_widget(&p.engagement_base, p.engagement_draft.widget_enabled,
                                    p.engagement_draft.widget_channel_id);
}

const PageOps kEngagementPage{load,      project,     activate,      choose,  dirty, can_save,
                              next_save, reconcile, ensure_data, notice_action, nullptr};

}
