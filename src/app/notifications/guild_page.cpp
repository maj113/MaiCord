#include "guild_page.hpp"
#include "controls.hpp"
#include "notifications.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../guild/channel_overview.hpp"
#include "../settings/modal.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/time.hpp"
#include "maicord/model/guild/channel_reorder.hpp"
#include "maicord/os/local_time.hpp"
#include "maicord/protocol/user/guild_settings.hpp"
#include "maicord/ui/settings/guild_notification_page.hpp"
#include "maicord/ui/text/timestamp_format.hpp"

// Only the touch shell has the page (Android, and the tests).
#if defined(MAICORD_TOUCH_SHELL)
namespace maicord::app_detail {
namespace {
constexpr u64 kPageOwner = 0x4D41474E4F544946ull; // "MAGNOTIF"
constexpr UiPageKey kPage{kPageOwner, 1};
// Discord's support article on Highlights (HelpdeskArticles.HIGHLIGHTS).
constexpr Utf8View kHighlightsArticle = utf8_literal("https://support.discord.com/hc/en-us/articles/5304469213079");
// Discord's mute durations (MuteSettingsActionSheet), as kUserGuildMuteWindows orders them.
constexpr char kWindowLabels[] = "For 15 Minutes\0For 1 Hour\0For 3 Hours\0For 8 Hours\0For 24 Hours\0"
                                 "Until I turn it back on\0";
static_assert(name_list_count(kWindowLabels) == kUserGuildMuteWindowCount);
constexpr u32 kTextBytes = 8192;
constexpr u32 kControlMaximum = kUiGuildNotificationControlMaximum > kUiNewOverrideControlMaximum
                                    ? kUiGuildNotificationControlMaximum
                                    : kUiNewOverrideControlMaximum;
// The search field's storage: Discord's channel names are at most 100 characters.
constexpr u32 kQueryBytes = 404, kQueryCodepoints = 100;
constexpr u32 item_window = 1;
// The page shown: the server's, "New Override" or a channel's. The latter two are pushed as the stack's section over
// the server's (on a phone; beside it on a tablet they take its place).
enum class Screen : u8 { server, add, channel };

struct Owner : SettingsDialog {
    UiSettingsControl controls[kControlMaximum];
    UiSettingsControlPresentation presentation[kControlMaximum];
    UiGuildNotificationOverride overrides[kUiGuildNotificationOverrideMaximum];
    u64 override_ids[kUiGuildNotificationOverrideMaximum];
    u64 picks[kUiNewOverridePickMaximum];
    Utf8View pick_names[kUiNewOverridePickMaximum];
    PopupItem items[kUserGuildMuteWindowCount];
    MessageComposer models[1];
    BoundedEdit bindings[1];
    UiSettingsEditor editors[1];
    u64 guild_id, account_scope, profile_id, lifetime;
    // The page pushed (Screen::add or a channel's), the one shown, and the channel the pushed page is of; whether
    // the stack carries the push (else the page shows in place) and the channel whose mute the durations set (0: the
    // server's).
    Screen pushed, shown;
    bool stacked;
    u64 pushed_channel, mute_channel;
    u32 override_count, pick_count, store_revision, channel_count;
    u64 mute_end_ms;
    char text[kTextBytes];
    TextBank bank;
    char query[kQueryBytes];
};
Owner* owner;
u64 lifetime_serial;
bool editable() noexcept;
using Editors = SettingsEditors<&owner, editable>;

const ChatStateStore* state() noexcept {
    return g_app.account_ui ? &g_app.account_ui->chat_state : nullptr;
}
bool scope_current() noexcept {
    const auto* s = state();
    const auto* guild = s ? chat_state_store_find_guild(*s, owner->guild_id) : nullptr;
    return application_account_available() && owner->account_scope == g_app.plugin_account_scope_serial &&
           owner->profile_id == g_app.account.status.profile_id && guild && !guild->unavailable;
}
Utf8View channel_name(u64 channel) noexcept {
    const auto* s = state();
    const auto* record = s ? chat_state_store_find_channel(*s, channel) : nullptr;
    return record ? chat_state_store_channel_name(*s, *record) : Utf8View{};
}
bool muted(const MessageNotificationSetting& setting) noexcept {
    return message_notification_muted(setting, clock_unix_milliseconds());
}
// "6/14, 3:05 PM": Discord's MutedUntilText (month and day as numbers, then the time of day).
Utf8View until_text(u64 end_ms) noexcept {
    auto& bank = owner->bank;
    CalendarTime local{};
    if (!local_time_from_unix(static_cast<i64>(end_ms / 1000), &local)) return {};
    const u32 start = bank.used;
    bank.number(local.wMonth);
    bank.add("/");
    bank.number(local.wDay);
    bank.add(", ");
    char time[32];
    const auto formatted = format_timestamp_local(static_cast<i64>(end_ms / 1000), 't', end_ms / 1000,
                                                  {time, sizeof(time)});
    if (!formatted.ok) return {};
    bank.add(Utf8View{time, formatted.bytes});
    return bank.since(start);
}
// A channel's setting as its row ends: Muted wins over the level; a level of its own names it.
Utf8View override_text(const MessageNotificationSetting& setting) noexcept {
    if (muted(setting)) return utf8_literal("Muted");
    if (!(setting.fields & notification_level)) return {};
    switch (setting.level) {
    case MessageNotificationLevel::all: return utf8_literal("All Messages");
    case MessageNotificationLevel::mentions: return utf8_literal("Only @mentions");
    case MessageNotificationLevel::none: return utf8_literal("Nothing");
    default: return {};
    }
}
// The channels and categories with their own level or mute (Discord's filterOverrides), in the channel list's order.
void collect_overrides() noexcept {
    auto& p = *owner;
    p.override_count = 0;
    const auto* s = state();
    const auto* store = application_notifications_store(&g_app);
    if (!s || !store) return;
    for (u32 i = 0; i < store->override_count; ++i) {
        const auto& row = store->overrides[i];
        const auto* channel = row.guild_id == p.guild_id ? chat_state_store_find_channel(*s, row.channel_id) : nullptr;
        if (!channel || channel->guild_id != p.guild_id || !override_text(row.setting).bytes) continue;
        p.override_count =
            channel_list_insert(*s, *channel, {p.override_ids, kUiGuildNotificationOverrideMaximum}, p.override_count);
    }
    for (u32 i = 0; i < p.override_count; ++i) {
        const auto setting = application_notification_controls_setting(p.guild_id, p.override_ids[i]);
        p.overrides[i] = {p.bank.add(channel_name(p.override_ids[i])), override_text(setting)};
    }
}

bool editable() noexcept { return owner && owner->scene.active && owner->shown == Screen::add; }
// "You have muted this server[ until 6/14, 3:05 PM]" (or channel), while `setting` is muted; empty otherwise.
Utf8View muted_line(const MessageNotificationSetting& setting, Utf8View what) noexcept {
    if (!muted(setting)) return {};
    auto& bank = owner->bank;
    const Utf8View until = setting.mute_end_ms ? until_text(setting.mute_end_ms) : Utf8View{};
    const u32 start = bank.used;
    bank.add(utf8_literal("You have muted this "));
    bank.add(what);
    if (until.bytes) {
        bank.add(utf8_literal(" until "));
        bank.add(until);
    }
    return bank.since(start);
}
Utf8View mute_label(bool is_muted, Utf8View name) noexcept {
    const u32 start = owner->bank.used;
    owner->bank.add(is_muted ? utf8_literal("Unmute ") : utf8_literal("Mute "));
    owner->bank.add(name);
    return owner->bank.since(start);
}
// The earliest end of a timed mute shown: its row changes then.
void note_mute_end(const MessageNotificationSetting& setting) noexcept {
    if (muted(setting) && setting.mute_end_ms && (!owner->mute_end_ms || setting.mute_end_ms < owner->mute_end_ms))
        owner->mute_end_ms = setting.mute_end_ms;
}

u32 project_server(Utf8View name) noexcept {
    auto& p = *owner;
    const auto setting = application_notification_controls_setting(p.guild_id, 0);
    UiGuildNotificationPage page{};
    page.mute_label = mute_label(muted(setting), name);
    page.muted_until = muted_line(setting, utf8_literal("server"));
    page.level = static_cast<u32>(application_notification_controls_level(p.guild_id, 0));
    page.suppress_everyone = setting.suppress_everyone;
    page.suppress_roles = setting.suppress_roles;
    page.suppress_highlights = (setting.fields & notification_highlights) && setting.notify_highlights == 1;
    page.mute_events = setting.mute_scheduled_events;
    page.mobile_push = !(setting.fields & notification_mobile_push) || setting.mobile_push;
    collect_overrides();
    page.overrides = {p.overrides, p.override_count};
    note_mute_end(setting);
    for (u32 i = 0; i < p.override_count; ++i)
        note_mute_end(application_notification_controls_setting(p.guild_id, p.override_ids[i]));
    return ui_guild_notification_page_controls(page, p.controls, p.presentation);
}

u32 project_channel() noexcept {
    auto& p = *owner;
    const auto* s = state();
    const auto* record = s ? chat_state_store_find_channel(*s, p.pushed_channel) : nullptr;
    const auto setting = application_notification_controls_setting(p.guild_id, p.pushed_channel);
    UiChannelNotificationPage page{};
    page.mute_label = mute_label(muted(setting), record ? chat_state_store_channel_name(*s, *record) : Utf8View{});
    page.muted_until = muted_line(setting, utf8_literal("channel"));
    page.category = record && record->parent_id;
    const auto level = application_notification_controls_level(p.guild_id, p.pushed_channel);
    page.level = level == MessageNotificationLevel::inherit ? 0 : static_cast<u32>(level) + 1;
    note_mute_end(setting);
    return ui_channel_notification_page_controls(page, p.controls, p.presentation);
}

// Whether `name` holds the query, letters compared without case (Discord lowers both).
bool matches(Utf8View name, Utf8View query) noexcept {
    const auto lower = [](char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    if (query.bytes > name.bytes) return false;
    for (u32 at = 0; at + query.bytes <= name.bytes; ++at) {
        u32 i = 0;
        while (i < query.bytes && lower(name.data[at + i]) == lower(query.data[i])) ++i;
        if (i == query.bytes) return true;
    }
    return false;
}
// The server's categories and channels that take a setting and match the query, in the channel list's order.
u32 project_add() noexcept {
    auto& p = *owner;
    const auto* s = state();
    p.pick_count = 0;
    const Utf8View query = message_composer_text(p.models[0]);
    for (const auto* channel = s ? chat_state_store_first_guild_channel(*s, p.guild_id) : nullptr; channel;
         channel = chat_state_store_next_guild_channel(*s, *channel)) {
        if (channel->guild_id != p.guild_id || channel_is_thread(channel->type) ||
            !chat_state_store_channel_visible(*s, *channel) || !matches(chat_state_store_channel_name(*s, *channel), query))
            continue;
        p.pick_count = channel_list_insert(*s, *channel, {p.picks, kUiNewOverridePickMaximum}, p.pick_count);
    }
    for (u32 i = 0; i < p.pick_count; ++i)
        p.pick_names[i] = chat_state_store_channel_name(*s, *chat_state_store_find_channel(*s, p.picks[i]));
    return ui_new_override_page_controls(Editors::view(0, ui_new_override_search, utf8_literal("Search"), true),
                                         {p.pick_names, p.pick_count}, p.controls, p.presentation);
}

bool project() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    p.bank = {p.text, kTextBytes, 0};
    p.mute_end_ms = 0;
    const auto* s = state();
    const auto* guild = s ? chat_state_store_find_guild(*s, p.guild_id) : nullptr;
    const u32 count = p.shown == Screen::add       ? project_add()
                      : p.shown == Screen::channel ? project_channel()
                                                   : project_server(guild ? chat_state_store_guild_name(*s, *guild)
                                                                          : Utf8View{});
    // A pushed page backs to the server's page with an arrow (a layer's header); the server's page closes with a
    // cross (a dialog's).
    ui_settings_scene_set_presentation(&p.scene, p.shown == Screen::server ? UiSettingsPresentation::dialog
                                                                           : UiSettingsPresentation::layer);
    p.content.title = p.shown == Screen::add ? utf8_literal("New Override") : utf8_literal("Notification Settings");
    const auto* store = application_notifications_store(&g_app);
    p.store_revision = store ? store->revision : 0;
    p.channel_count = s ? s->channel_count : 0;
    p.content.controls = {p.controls, count};
    p.content.presentation = p.presentation;
    ++p.content.revision;
    return settings_modal_update(p);
}
bool repaint() noexcept { return settings_modal_present(project()); }

bool write(const UserGuildSettingsPatch& patch) noexcept {
    const bool written = application_notification_controls_write(patch);
    repaint();
    return written;
}
void flip(u64 id) noexcept {
    const u64 guild = owner->guild_id;
    const auto setting = application_notification_controls_setting(guild, 0);
    UserGuildSettingsPatch patch{guild, 0};
    switch (id) {
    case ui_guild_notification_suppress_everyone:
        patch.fields = user_guild_settings_suppress_everyone;
        patch.suppress_everyone = !setting.suppress_everyone;
        break;
    case ui_guild_notification_suppress_roles:
        patch.fields = user_guild_settings_suppress_roles;
        patch.suppress_roles = !setting.suppress_roles;
        break;
    case ui_guild_notification_suppress_highlights:
        // DISABLED (1) suppresses them; ENABLED (2) shows them again.
        patch.fields = user_guild_settings_highlights;
        patch.notify_highlights = (setting.fields & notification_highlights) && setting.notify_highlights == 1 ? 2 : 1;
        break;
    case ui_guild_notification_mute_events:
        patch.fields = user_guild_settings_mute_events;
        patch.mute_scheduled_events = !setting.mute_scheduled_events;
        break;
    case ui_guild_notification_mobile_push:
        patch.fields = user_guild_settings_mobile_push;
        patch.mobile_push = (setting.fields & notification_mobile_push) && !setting.mobile_push;
        break;
    default: return;
    }
    write(patch);
}

// The mute row: unmutes at once, or opens the durations (Discord's MuteSettingsActionSheet).
void mute_row(u64 channel, const UiRect& anchor) noexcept {
    auto& p = *owner;
    if (muted(application_notification_controls_setting(p.guild_id, channel))) {
        write({p.guild_id, channel, 0, 0, user_guild_settings_muted});
        return;
    }
    p.mute_channel = channel;
    NameList label{kWindowLabels};
    for (u32 i = 0; i < kUserGuildMuteWindowCount; ++i, label.next()) {
        reset_value(&p.items[i]);
        p.items[i].label = label.name();
        p.items[i].action = item_window + i;
        p.items[i].flags = popup_item_enabled;
    }
    settings_layer_open_choice(&p.layer, kPageOwner, {p.items, kUserGuildMuteWindowCount}, anchor, 300);
}

// Pushes "New Override" or a channel's page over the server's. On a phone the stack slides it in as a section (the
// page changes once the slide holds its copy of the server's page, application_guild_notifications_synchronize);
// beside the list on a tablet it takes the server's place at once.
void push(Screen screen, u64 channel) noexcept {
    auto& p = *owner;
    settings_layer_close_choice(&p.layer);
    p.pushed = screen;
    p.pushed_channel = channel;
    if (screen == Screen::add) {
        message_composer_initialize(&p.models[0], {p.query, kQueryBytes});
        Editors::load(0, 0, kQueryCodepoints, false);
    }
    p.stacked = application_touch_shell_section_opening();
    if (!p.stacked) p.shown = screen;
    p.scene.focus = {UiSettingsTargetKind::page, kPage, 0};
    repaint();
}
void back() noexcept {
    auto& p = *owner;
    settings_layer_close_choice(&p.layer);
    if (p.stacked) {
        application_touch_shell_back(application_now_us());
        return;
    }
    p.shown = Screen::server;
    repaint();
}

void activate(SettingsLayer*, const SettingsLayerActivation& activation) noexcept {
    if (!owner || !scope_current()) return;
    auto& p = *owner;
    const auto target = activation.value.target;
    if (target.kind == UiSettingsTargetKind::close) {
        if (p.shown == Screen::server) application_guild_notifications_close();
        else back();
        return;
    }
    if (target.kind != UiSettingsTargetKind::control) return;
    const u64 id = target.control_id;
    const u32 choice = activation.value.selected_choice;
    if (p.shown == Screen::add) {
        if (id == ui_new_override_search) settings_layer_focus(&p.layer, target);
        else if (id >= ui_new_override_pick_base && id < ui_new_override_pick_base + p.pick_count) {
            // Discord pushes the channel's page over New Override; here it takes New Override's place.
            p.pushed = p.shown = Screen::channel;
            p.pushed_channel = p.picks[id - ui_new_override_pick_base];
            repaint();
        }
        return;
    }
    if (p.shown == Screen::channel) {
        if (id == ui_channel_notification_mute) mute_row(p.pushed_channel, activation.anchor);
        else if (id == ui_channel_notification_level && choice < 4) {
            // The default is no level of its own (NULL, 3).
            UserGuildSettingsPatch patch{p.guild_id, p.pushed_channel, 0, 0, user_guild_settings_level};
            patch.level = choice ? static_cast<MessageNotificationLevel>(choice - 1) : MessageNotificationLevel::inherit;
            write(patch);
        }
        return;
    }
    if (id == ui_guild_notification_mute) {
        mute_row(0, activation.anchor);
    } else if (id == ui_guild_notification_level) {
        if (choice < 3) {
            UserGuildSettingsPatch patch{p.guild_id, 0, 0, 0, user_guild_settings_level};
            patch.level = static_cast<MessageNotificationLevel>(choice);
            write(patch);
        }
    } else if (id == ui_guild_notification_highlights_note) {
        application_open_content_url(kHighlightsArticle);
    } else if (id == ui_guild_notification_add_override) {
        push(Screen::add, 0);
    } else if (id >= ui_guild_notification_override_base &&
               id < ui_guild_notification_override_base + p.override_count) {
        push(Screen::channel, p.override_ids[id - ui_guild_notification_override_base]);
    } else {
        flip(id);
    }
}
void choose(SettingsLayer*, u32 action) noexcept {
    if (!owner || !scope_current()) return;
    auto& p = *owner;
    if (action >= item_window && action < item_window + kUserGuildMuteWindowCount) {
        const i32 window = kUserGuildMuteWindows[action - item_window];
        UserGuildSettingsPatch patch{p.guild_id, p.mute_channel, 0, window, user_guild_settings_muted};
        patch.muted = true;
        patch.mute_end_ms = user_guild_settings_mute_end(window, clock_unix_milliseconds());
        write(patch);
    } else {
        repaint();
    }
}
bool edited(SettingsLayer*, u64 control) noexcept {
    return owner && owner->shown == Screen::add && control == ui_new_override_search;
}
SettingsLayerEditor editor_hook(SettingsLayer*, u64 control) noexcept {
    return owner && owner->shown == Screen::add && control == ui_new_override_search
               ? SettingsLayerEditor{&owner->models[0], &owner->bindings[0], false}
               : SettingsLayerEditor{};
}
constexpr SettingsLayerHooks kHooks{editor_hook,
                                    edited,
                                    activate,
                                    choose,
                                    settings_hook_close<application_guild_notifications_close>,
                                    settings_hook<repaint>,
                                    nullptr,
                                    settings_hook<editable>};

}

bool application_guild_notifications_open(u64 guild_id) noexcept {
    const auto* s = state();
    const auto* guild = s ? chat_state_store_find_guild(*s, guild_id) : nullptr;
    if (!guild || guild->unavailable || !application_account_available() || !g_app.renderer_ready ||
        g_app.text_form || application_channel_overview_active() || !application_notifications_store(&g_app))
        return false;
    if (!owner && !(owner = settings_modal_allocate<Owner>(kHooks))) return false;
    settings_modal_yield();
    auto& p = *owner;
    p.guild_id = guild_id;
    p.account_scope = g_app.plugin_account_scope_serial;
    p.profile_id = g_app.account.status.profile_id;
    p.lifetime = ++lifetime_serial;
    p.pushed = p.shown = Screen::server;
    p.stacked = false;
    p.pushed_channel = p.mute_channel = 0;
    p.pane = UiTouchPage::root;
    if (!settings_dialog_begin(p, kPage, utf8_literal("Notification Settings"))) return false;
    if (settings_dialog_show(p, kPage, 0, false, project) && repaint()) return true;
    application_guild_notifications_close(false);
    return false;
}

bool application_guild_notifications_active() noexcept { return owner && owner->scene.active; }

void application_guild_notifications_close(bool restore_focus) noexcept {
    if (!application_guild_notifications_active()) return;
    settings_modal_suspend(*owner);
    settings_modal_close(*owner, restore_focus && application_account_available());
}

void application_guild_notifications_release() noexcept {
    application_guild_notifications_close(false);
    if (!owner) return;
    message_composer_release(&owner->models[0]);
    settings_modal_free(owner);
}

bool application_guild_notifications_synchronize() noexcept {
    if (!application_guild_notifications_active()) return true;
    if (!scope_current()) {
        application_guild_notifications_close(false);
        return true;
    }
    auto& p = *owner;
    // A push or its back: the page changes panes once the slide holds its copy of the page at rest.
    if (p.stacked) {
        const UiTouchPage pane = application_touch_shell_dialog_pane();
        const Screen shown = pane == UiTouchPage::section ? p.pushed : Screen::server;
        if (shown != p.shown || pane != p.pane) {
            settings_layer_close_choice(&p.layer);
            p.shown = shown;
            p.pane = pane;
            return repaint();
        }
    }
    if (settings_layer_choice_lapsed(p.layer)) return repaint();
    const auto* store = application_notifications_store(&g_app);
    if ((store && store->revision != p.store_revision) || state()->channel_count != p.channel_count ||
        (p.mute_end_ms && clock_unix_milliseconds() >= p.mute_end_ms))
        return repaint();
    return settings_modal_refresh(p);
}

SettingsLayer* application_guild_notifications_settings_layer() noexcept {
    return owner ? &owner->layer : nullptr;
}

}
#endif
