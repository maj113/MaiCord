#include "dm_profile.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "account_presentation.hpp"
#include "../shell/content_input.hpp"
#include "friends.hpp"
#include "../guild/card.hpp"
#include "../chat/application_link_trust.hpp"
#include "profile.hpp"
#include "../chat/private_channel.hpp"
#include "../chat/game_lookup.hpp"
#include "../chat/search/search.hpp"
#include "../shell/state.hpp"
#include "../settings/streamer_mode.hpp"
#include "maicord/model/user/profile_connection.hpp"
#include "profile_commands.hpp"
#include "user_actions.hpp"
#include "../voice/voice.hpp"

#include "maicord/core/deadline.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/core/scene.hpp"
#include "../chat/messages/history_decode.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "account_menu.hpp"
#include "custom_status.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/user/note_store.hpp"
#include "self_status.hpp"
#include "../settings/catalog.hpp"
#include "../settings/settings.hpp"
#include "../shell/touch_layout.hpp"
#include "maicord/ui/shell/touch_stack.hpp"
#endif

namespace maicord::app_detail {
namespace {
constexpr u64 kBusyRetryMs = 100;
constexpr u32 kCacheCapacity = 4;

struct CachedProfile {
    UserProfile data; // data.user_id: the entry's user
    u64 used_ms, loaded_at, failed_at;
    u32 seeded_revision;
    u16 status;
};
struct DmProfilePanel {
    ProfileScene scene;
    CachedProfile cache[kCacheCapacity];
    ProfileApplicationCache applications;
    // The shown user, the profile request in flight (zero: none) and when
    // the profile or the icons may next be asked for.
    u64 shown, requested, retry_at, icons_retry_at;
    bool fetch, icons_requested;
    // The game lookup's revision at the last layout (the Game Collection's icons).
    u32 games_revision;
    ProfileCommandSet commands;
#if defined(MAICORD_TOUCH_SHELL)
    // The You page: its Friends row's faces (read at the relationships' revision) and a copy of its note.
    u64 friends[kProfilePageFriends];
    u32 friend_count, friends_revision;
    char note[kUserNoteMaximumBytes];
    u32 note_bytes;
#endif
};
DmProfilePanel* g_panel;
// The panel as the shell's retained text last projected it.
const ProfileScene* g_text_scene;
u32 g_text_revision;

// Takes over icons the popout already fetched; true when any was new.
bool adopt_popout_icons() noexcept {
    auto& s = g_panel->scene;
    const auto* p = g_app.profile;
    bool adopted = false;
    for (u32 i = 0; p && i < s.missing_icon_count; ++i) {
        const u64 id = s.missing_icons[i];
        for (u32 k = 0; k < p->applications.count && !profile_application_known(g_panel->applications, id); ++k)
            if (p->applications.entries[k].id == id) {
                profile_application_remember(g_panel->applications, s, id, p->applications.entries[k].icon.view());
                adopted = true;
            }
    }
    return adopted;
}
bool icons_due(u64 now) noexcept {
    return g_panel->scene.active && !g_panel->requested && !g_panel->icons_requested &&
           g_panel->icons_retry_at <= now && profile_application_missing(g_panel->applications, g_panel->scene);
}
void update_wake() noexcept {
    u64 wake = 0;
    if (g_panel && g_panel->scene.active && !g_panel->requested && !g_panel->icons_requested) {
        if (g_panel->fetch) wake = maximum<u64>(1, g_panel->retry_at);
        else if (profile_application_missing(g_panel->applications, g_panel->scene))
            wake = maximum<u64>(1, g_panel->icons_retry_at);
    }
    g_app.dm_profile_wake_ms = wake;
}
bool repaint() noexcept {
    return refresh_account_text(true) && (!g_app.window || application_request_frame() != FALSE);
}
u64 selected_peer() noexcept {
    if (!g_app.account_ui) return 0;
    const auto& state = g_app.account_ui->chat_state;
    const auto* channel = chat_state_store_find_channel(state, state.selected_channel_id);
    u64 peer[2];
    return state.home_selected && channel && channel->type == 1 &&
                   ui_private_row_group_members(state, channel->id, peer)
               ? peer[0]
               : 0;
}
CachedProfile* find(u64 user) noexcept {
    for (auto& entry : g_panel->cache)
        if (entry.data.user_id == user) return &entry;
    return nullptr;
}
// The entry for user, reusing the least recently shown one (never the shown). Of kCacheCapacity entries only the
// shown one is skipped, so one is always found.
CachedProfile* claim(u64 user) noexcept {
    if (auto* entry = find(user)) return entry;
    CachedProfile* oldest = nullptr;
    for (auto& entry : g_panel->cache)
        if ((!g_panel->shown || entry.data.user_id != g_panel->shown) && (!oldest || entry.used_ms < oldest->used_ms))
            oldest = &entry;
    oldest->data.user_id = user;
    oldest->loaded_at = oldest->failed_at = 0;
    oldest->status = 0;
    return oldest;
}
bool fresh(const CachedProfile& entry, u64 now) noexcept {
    return !ui_profile_fetch_due(entry.loaded_at, entry.failed_at, now);
}
// A fresh popout profile of the same user (no server) stands in for a fetch.
bool adopt_popout(CachedProfile* entry, u64 now) noexcept {
    const auto* p = g_app.profile;
    if (!p || p->data.user_id != entry->data.user_id || p->data.guild_id || ui_profile_fetch_due(p->loaded_at, 0, now))
        return false;
    entry->data = p->data;
    entry->loaded_at = p->loaded_at;
    entry->failed_at = 0;
    entry->status = 200;
    return true;
}
// As the DM row and header show it (ui_user_presence): bots and other
// non-friends report through the guild presences an open DM subscribes to.
UiPresence presence_of(u64 user) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The You page: the status this session publishes.
    if (user == g_app.account_ui->chat_state.self_user_id) return application_self_presence(user);
#endif
    const auto* rows = application_private_channel_rows();
    return rows ? ui_user_presence(*rows, user) : UiPresence::unknown;
}
UiRect slot_rectangle() noexcept {
    const auto* node = ui_scene_node(g_app.shell_scene, UiSemantic::member_sidebar);
    return node ? node->rectangle : UiRect{};
}
// The window the card lays out in: the touch shell's whole root, whose pages lie beside the screen, so the You page's
// card keeps its text while the page slides in from there.
__forceinline UiRect panel_viewport() noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    const UiLayoutNode* root = ui_scene_node(g_app.shell_scene, UiSemantic::root);
    if (root && (g_app.shell_scene.layout_flags & ui_shell_layout_touch))
        return {0, 0, root->rectangle.right, root->rectangle.bottom};
#endif
    return application_viewport_dips();
}
#if defined(MAICORD_TOUCH_SHELL)
// The You page: the touch page's body run up behind the status bar and down behind the navigation bar; beside Home
// (a tablet) its centred card (ui_touch_you_card).
UiRect you_page() noexcept {
    const UiRect body = ui_scene_touch_page_body(g_app.shell_scene);
    const UiLayoutNode* root = ui_scene_node(g_app.shell_scene, UiSemantic::root);
    return root ? ui_touch_you_card({body.left, root->rectangle.top, body.right, root->rectangle.bottom},
                                    ui_rect_width(application_viewport_dips()))
                : UiRect{};
}
// The You page's inputs besides the profile: up to kProfilePageFriends friends (online ones first) and the note about
// the account itself. True when either changed.
bool refresh_you(ProfileScene& s, u64 self) noexcept {
    bool changed = false;
    const auto* relations = application_friends_relationships();
    if (relations && relations->revision != g_panel->friends_revision) {
        g_panel->friends_revision = relations->revision;
        u64 ids[kProfilePageFriends];
        u32 count = 0;
        for (u32 pass = 0; pass < 2; ++pass)
            for (u32 i = 0; i < relations->count && count < kProfilePageFriends; ++i) {
                const auto& r = relations->records[i];
                const bool online =
                    r.presence != RelationshipPresence::offline && r.presence != RelationshipPresence::unknown;
                if (r.type == RelationshipType::friend_ && online == (pass == 0)) ids[count++] = r.user_id;
            }
        changed = count != g_panel->friend_count || !bytes_equal(ids, g_panel->friends, count * sizeof(u64));
        copy_bytes(g_panel->friends, ids, count * sizeof(u64));
        g_panel->friend_count = count;
    }
    s.friends = {g_panel->friends, g_panel->friend_count};
    bool loading = false;
    const Utf8View note = application_user_note(self, &loading);
    const u32 bytes = minimum<u32>(note.bytes, kUserNoteMaximumBytes);
    if (bytes != g_panel->note_bytes || !bytes_equal(g_panel->note, note.data, bytes)) {
        copy_bytes(g_panel->note, note.data, bytes);
        g_panel->note_bytes = bytes;
        changed = true;
    }
    s.note_text = {g_panel->note, g_panel->note_bytes};
    return changed;
}
#endif
void hide() noexcept {
    if (g_app.renderer.dm_profile_panel) {
        g_app.renderer.dm_profile_panel = nullptr;
        application_request_frame();
    }
    if (g_panel && g_panel->scene.active) {
        g_panel->scene.active = false;
        ++g_panel->scene.revision;
    }
    if (g_panel) g_panel->shown = 0;
}
bool show(u64 user, UiRect slot) noexcept {
    if (!g_panel) {
        g_panel = static_cast<DmProfilePanel*>(
            commit_pages(sizeof(DmProfilePanel)));
        if (!g_panel) return false;
    }
    auto& s = g_panel->scene;
#if defined(MAICORD_TOUCH_SHELL)
    const bool you = user == g_app.account_ui->chat_state.self_user_id;
    bool you_moved = false;
    if (you) {
        const UiRect body = ui_scene_touch_page_body(g_app.shell_scene);
        const float top = body.top - slot.top, bottom = slot.bottom - body.bottom;
        you_moved = refresh_you(s, user) || top != s.inset_top || bottom != s.inset_bottom;
        s.inset_top = top;
        s.inset_bottom = bottom;
    }
#endif
    const u64 now = clock_monotonic_milliseconds();
    auto* entry = claim(user);
    entry->used_ms = now;
    const bool changed = g_panel->shown != user || !s.active;
    // Until the profile loads, the panel shows what the user store knows,
    // including what it learns meanwhile.
    if (!entry->loaded_at && (changed || entry->seeded_revision != g_app.account_ui->user_store.revision)) {
        entry->seeded_revision = g_app.account_ui->user_store.revision;
        application_profile_seed(&entry->data, user, 0);
    }
    s.applications = g_panel->applications.view();
    s.voice_states = &g_app.account_ui->voice_states;
    const auto* call = application_voice_call();
    const bool call_moved = s.connected_channel != (call ? call->channel_id : 0);
    s.connected_channel = call ? call->channel_id : 0;
    u64 games[kProfileWidgetGameMaximum];
    const u32 game_count = profile_widget_game_ids(entry->data, games, kProfileWidgetGameMaximum);
    for (u32 i = 0; i < game_count; ++i) game_lookup_want(games[i]);
    s.games = application_games();
    const bool games_changed = game_count && game_lookup_revision() != g_panel->games_revision;
    g_panel->games_revision = game_lookup_revision();
    if (changed) {
        g_panel->shown = user;
        // Fetched on showing when stale, never on a timer while shown.
        g_panel->fetch = !fresh(*entry, now) && !adopt_popout(entry, now);
        g_panel->retry_at = 0;
#if defined(MAICORD_TOUCH_SHELL)
        s.presentation = you ? ProfilePresentation::page : ProfilePresentation::panel;
        s.touch_sheets = application_touch_layout();
#else
        s.presentation = ProfilePresentation::panel;
#endif
        s.phase = entry->loaded_at ? ProfilePhase::ready
                  : entry->failed_at ? ProfilePhase::failed
                                     : ProfilePhase::loading;
        s.http_status = entry->status;
        s.presence = presence_of(user);
        s.presence_mobile = ui_presence_mobile(s.presence, user_store_client_status(g_app.account_ui->user_store, user));
        s.relation = application_friends_relation(user);
        s.effect = nullptr;
        s.note_visible = false;
        s.reduced_motion = application_reduced_motion();
        s.hide_personal = application_streamer_hide_personal();
        s.media_dpi = static_cast<u16>(g_app.renderer.dpi);
        s.measure = &g_app.account_ui->text_measure_cache;
        const auto& state = g_app.account_ui->chat_state;
        profile_commands_resolve(&g_panel->commands, &s, entry->data, entry->loaded_at);
        if (!profile_scene_open(&s, &entry->data, &state, &g_app.account_ui->user_store, state.self_user_id, slot,
                                panel_viewport()))
            return false;
    } else {
        const bool commands = profile_commands_resolve(&g_panel->commands, &s, entry->data, entry->loaded_at);
        const u8 relation = application_friends_relation(user);
        const UiPresence presence = presence_of(user);
        const bool mobile = ui_presence_mobile(presence, user_store_client_status(g_app.account_ui->user_store, user));
        bool moved = commands || games_changed || call_moved || !ui_rect_equal(s.anchor, slot) ||
                     relation != s.relation ||
                     presence != s.presence || mobile != s.presence_mobile ||
                     s.media_dpi != static_cast<u16>(g_app.renderer.dpi) ||
                     s.hide_personal != application_streamer_hide_personal();
#if defined(MAICORD_TOUCH_SHELL)
        moved = moved || you_moved;
#endif
        s.media_dpi = static_cast<u16>(g_app.renderer.dpi);
        s.hide_personal = application_streamer_hide_personal();
        s.anchor = slot;
        s.relation = relation;
        s.presence = presence;
        s.presence_mobile = mobile;
        if (!profile_scene_layout(&s, panel_viewport(), moved)) return false;
    }
    g_app.renderer.dm_profile_panel = &s;
    return true;
}
bool open_full(u64 user, const UiRect& anchor, ProfileTab tab = ProfileTab::widgets) noexcept {
    if (!application_profile_open(user, anchor)) return false;
    application_profile_expand(user, tab);
    return true;
}
// Shown activity timers (elapsed, track progress) advance each second. True
// when the scene changed.
bool tick_clock() noexcept {
    auto* s = g_panel && g_panel->scene.active ? &g_panel->scene : nullptr;
    g_app.dm_profile_clock_ms = 0;
    if (!s || !s->activity_timed) return false;
    const u64 unix_ms = clock_unix_milliseconds();
    const bool changed = profile_scene_tick(s, unix_ms);
    g_app.dm_profile_clock_ms = clock_monotonic_milliseconds() + (1000 - unix_ms % 1000);
    return changed;
}
bool relayout() noexcept {
    return profile_scene_layout(&g_panel->scene, panel_viewport(), true) && repaint();
}
#if defined(MAICORD_TOUCH_SHELL)
// The You page's own controls: true when the action is one of them (whether or not what it opens could open), false
// for the parts it shares with the panel. Close, Settings and Friends move the touch stack
// (application_you_page_route) before a tap reaches the page.
bool activate_page(const ProfileScene& s, ProfileAction action) noexcept {
    if (s.presentation != ProfilePresentation::page) return false;
    const u64 user = s.profile->user_id;
    const UiLayoutNode* bar = ui_scene_node(g_app.shell_scene, UiSemantic::channel_footer);
    const UiWidgetHandle source = ui_scene_widget(g_app.shell_scene, UiSemantic::channel_footer);
    switch (action) {
    case ProfileAction::set_status:
        if (bar) application_account_status_open(source, bar->rectangle);
        return true;
    case ProfileAction::account:
        if (bar) application_account_menu_open(source, bar->rectangle);
        return true;
    case ProfileAction::custom_status:
        application_custom_status_open();
        return true;
    case ProfileAction::edit:
        application_profile_open_edit(user);
        return true;
    case ProfileAction::note:
        application_user_note_open(user);
        return true;
    case ProfileAction::add_game:
        application_settings_open_page({kSettingsNativeOwner, static_cast<u64>(SettingsPanel::registered_games) + 1});
        return true;
    case ProfileAction::widgets:
    case ProfileAction::activity:
        g_panel->scene.section = action == ProfileAction::activity ? ProfileTab::activity : ProfileTab::widgets;
        g_panel->scene.scroll = 0;
        relayout();
        return true;
    case ProfileAction::close:
    case ProfileAction::settings:
    case ProfileAction::friends: return true;
    default: return false;
    }
}
#endif
bool activate(const ProfileScene& s, UiWidgetHandle target) noexcept {
    const auto* part = profile_scene_part(s, target);
    if (!part) return false;
#if defined(MAICORD_TOUCH_SHELL)
    if (activate_page(s, part->action)) return true;
#endif
    const u64 user = s.profile->user_id;
    const auto* node = ui_widget_manager_layout_node(s.widgets, target);
    const UiRect anchor = node ? node->rectangle : s.rectangle;
    switch (part->action) {
    case ProfileAction::expand:
    case ProfileAction::view_bio:
    case ProfileAction::widgets: return open_full(user, s.rectangle);
    case ProfileAction::card:
    case ProfileAction::activity:
    case ProfileAction::activity_button: return open_full(user, s.rectangle, ProfileTab::activity);
    case ProfileAction::friends: return open_full(user, s.rectangle, ProfileTab::friends);
    case ProfileAction::servers: return open_full(user, s.rectangle, ProfileTab::servers);
    case ProfileAction::command:
        if (part->source < g_panel->commands.count && !profile_commands_insert(g_panel->commands, part->source))
            log_u64(LogLevel::warning, "profile", "panel_command_insert_failed", part->source);
        return true;
    case ProfileAction::guild_tag:
        if (part->target) application_guild_card_open(part->target, anchor);
        return true;
    case ProfileAction::badge:
        if (part->source < s.profile->badge_count && s.profile->badges[part->source].link.bytes)
            application_open_content_url(s.profile->badges[part->source].link.view());
        return true;
    case ProfileAction::connection:
        if (part->source < s.profile->connection_count) {
            char url[512];
            const auto& connection = s.profile->connections[part->source];
            const u32 bytes = profile_connection_url(connection, {url, sizeof(url)});
            if (bytes) application_link_open({url, bytes}, profile_connection_link_trusted(connection));
        }
        return true;
    case ProfileAction::activity_watch:
        if (s.activity_set && part->source < s.activity_set->count)
            application_link_open(user_activity_text(s.activity_set->items[part->source], UserActivityField::url),
                                  true);
        return true;
    case ProfileAction::voice_join:
        if (part->target) {
            const auto* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, part->target);
            application_voice_join(channel ? channel->guild_id : 0, part->target);
        }
        return true;
    case ProfileAction::voice_guild: return !part->target || select_content_guild(part->target);
    case ProfileAction::activity_spotify: {
        // The track opens here; the album needs the activity's metadata, which
        // the full profile fetches.
        char url[128];
        const u32 bytes = part->media != ProfileMediaKind::activity_large && s.activity_set &&
                                  part->source < s.activity_set->count
                              ? user_activity_spotify_url(s.activity_set->items[part->source], {url, sizeof(url)})
                              : 0;
        if (!bytes) return open_full(user, s.rectangle);
        application_link_open({url, bytes}, true);
        return true;
    }
    case ProfileAction::add_friend:
    case ProfileAction::accept_friend:
        if (!application_friends_user_action(user, part->action == ProfileAction::add_friend
                                                       ? ApplicationFriendsUserAction::add
                                                       : ApplicationFriendsUserAction::accept))
            log_u64(LogLevel::warning, "profile", "panel_friend_action_refused", user);
        return true;
    case ProfileAction::more:
    case ProfileAction::relationship:
        return g_app.popup_scene.active || g_app.text_form ||
               application_user_menu_open(user, anchor, 0, UserMenuSource::profile);
    case ProfileAction::retry:
        if (auto* entry = find(user)) {
            entry->failed_at = 0;
            g_panel->fetch = true;
            g_panel->retry_at = 0;
            g_panel->scene.phase = ProfilePhase::loading;
            update_wake();
        }
        return relayout();
    default: return false;
    }
}
}

UiSidePanelInput application_side_panel_input() noexcept {
    UiSidePanelInput in{};
    in.members_visible = g_app.member_pane_visible;
    in.profile_visible = g_app.preferences.dm_profile_visible;
    in.member_width = g_app.member_pane_width > 0.0f
                          ? g_app.member_pane_width
                          : ui_theme_metrics(application_theme().styles).shell_member_width;
    in.friends = application_friends_active();
    in.window_width = static_cast<float>(g_app.renderer.width) * 96.0f /
                      static_cast<float>(maximum<u32>(g_app.renderer.dpi, 1));
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's details page (the chat header's people icon) holds the slot as a page of its own.
    in.page = ui_scene_touch_page(g_app.shell_scene) == UiTouchPage::details;
#endif
    if (!g_app.account_ui) return in;
    const auto& state = g_app.account_ui->chat_state;
    in.home = state.home_selected;
    const auto* channel = chat_state_store_find_channel(state, state.selected_channel_id);
    in.channel_type = channel ? (channel->type ? channel->type : 0xFE) : kUiSidePanelNoChannel;
    return in;
}
void application_dm_profile_synchronize(bool text_follows) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's You page: the account's own profile (ProfilePresentation::page) fills the page, behind the
    // system bars too, drawn with the shell as the DM panel is.
    const bool you = g_app.account_ui && ui_scene_touch_page(g_app.shell_scene) == UiTouchPage::you;
    const u64 user = you ? g_app.account_ui->chat_state.self_user_id : selected_peer();
    const UiRect slot = you ? you_page() : slot_rectangle();
    const bool shown = user && g_app.account_ui && !g_app.login.visible &&
                       (you || (!application_search_active() &&
                                ui_side_panel_plan(application_side_panel_input()).panel == UiSidePanel::profile)) &&
                       ui_rect_width(slot) >= kUiDmProfilePanelWidth - 1 && ui_rect_height(slot) > 0;
#else
    const u64 user = selected_peer();
    const UiRect slot = slot_rectangle();
    const bool shown = user && g_app.account_ui && !g_app.login.visible && !application_search_active() &&
                       ui_side_panel_plan(application_side_panel_input()).panel == UiSidePanel::profile &&
                       ui_rect_width(slot) >= kUiDmProfilePanelWidth - 1 && ui_rect_height(slot) > 0;
#endif
    if (!shown || !show(user, slot)) hide();
    else if (adopt_popout_icons()) relayout();
    update_wake();
    const bool ticked = tick_clock();
    // The panel's text is part of the shell's retained text: it appears,
    // leaves and moves with the panel in the same frame. A caller about to
    // rebuild that text takes the panel as it stands now.
    const auto* bound = g_app.renderer.dm_profile_panel;
    const u32 revision = bound ? bound->revision : 0;
    if (!text_follows && (ticked || bound != g_text_scene || revision != g_text_revision) &&
        !renderer_rebuild_content_text(&g_app.renderer, application_theme()))
        return;
    g_text_scene = bound;
    g_text_revision = revision;
}
void application_dm_profile_tick(u64 now) noexcept {
    if (deadline_due(now, g_app.dm_profile_clock_ms) && tick_clock()) repaint();
}
ProfileScene* application_dm_profile_scene() noexcept {
    return g_panel && g_panel->scene.active ? &g_panel->scene : nullptr;
}
bool application_dm_profile_pending(u64 now) noexcept {
    return g_panel && g_panel->scene.active &&
           ((g_panel->fetch && !g_panel->requested && !g_panel->icons_requested && g_panel->retry_at <= now) ||
            icons_due(now));
}
bool application_dm_profile_submit(u64 request_id, u64 now) noexcept {
    if (!application_dm_profile_pending(now)) return false;
    auto& host = g_app.account;
    const u64 user = g_panel->shown;
    if (!g_panel->fetch || g_panel->retry_at > now) {
        // GET /applications/public for the cards' missing icons, as the popout asks.
        const RestClientSubmitResult result =
            profile_application_request(g_panel->applications, g_panel->scene, user, request_id);
        if (result.error == RestClientSubmitError::busy) {
            g_panel->icons_retry_at = now + kBusyRetryMs;
            update_wake();
            return false;
        }
        // Refused: not retried, the card keeps its placeholder.
        g_panel->icons_requested = result.ok();
        update_wake();
        return g_panel->icons_requested;
    }
    // with_mutual_guilds and the mutual friends with their count, as the full profile asks.
    const RestClientSubmitResult result = account_module_profile_get(host.instance, user, 0, request_id, 0, {});
    if (result.error == RestClientSubmitError::busy) {
        g_panel->retry_at = now + kBusyRetryMs;
        update_wake();
        return false;
    }
    g_panel->fetch = false;
    update_wake();
    if (!result.ok()) {
        if (auto* entry = find(user)) {
            entry->failed_at = maximum<u64>(1, now);
            g_panel->scene.phase = entry->loaded_at ? ProfilePhase::ready : ProfilePhase::failed;
        }
        relayout();
        return false;
    }
    g_panel->requested = user;
    update_wake();
    return true;
}
namespace {
bool icons_response(const RestClientResponse& response, Utf8View body) noexcept {
    g_panel->icons_requested = false;
    if (profile_application_answer(g_panel->applications, g_panel->scene, response, body))
        g_panel->icons_retry_at = clock_monotonic_milliseconds() + 5000;
    const bool ok = !g_panel->scene.active || relayout();
    update_wake();
    return ok;
}
}
bool application_dm_profile_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!g_panel || !g_app.account_ui) return true;
    if (g_panel->icons_requested) return icons_response(response, body);
    if (!g_panel->requested) return true;
    const u64 user = g_panel->requested;
    g_panel->requested = 0;
    // The shown user may have changed meanwhile: its own fetch is due now.
    update_wake();
    auto* entry = find(user);
    if (!entry) return true;
    const u64 now = maximum<u64>(1, clock_monotonic_milliseconds());
    entry->status = response.status_code;
    const bool ok = response.error == RestClientError::none && response.status_code == 200;
    const bool parsed = ok && application_profile_decode_into(g_app.account_ui->profile_decode, body, user, 0, entry->data);
    if (parsed) {
        entry->loaded_at = now;
        entry->failed_at = 0;
        auto& users = g_app.account_ui->user_store;
        user_store_upsert(&users, user, entry->data.display_name.view(), entry->data.username.view());
        user_store_set_avatar(&users, user, entry->data.avatar.view());
        user_appearance_upsert(&users.appearance, entry->data.user_appearance);
        ++users.revision;
    } else {
        entry->failed_at = now;
        if (ok) log_u64(LogLevel::warning, "profile", "panel_decode_rejected_bytes", body.bytes);
    }
    if (g_panel->shown != user || !g_panel->scene.active) return true;
    auto& s = g_panel->scene;
    s.phase = parsed || entry->loaded_at ? ProfilePhase::ready : ProfilePhase::failed;
    s.http_status = response.status_code;
    const bool laid_out = relayout();
    update_wake();
    return laid_out;
}
bool application_dm_profile_hover(UiPoint point) noexcept {
    auto* s = application_dm_profile_scene();
    if (!s) return false;
    const bool inside = ui_rect_contains(s->rectangle, point.x, point.y);
    const auto hit = inside ? profile_scene_hit_test(*s, point.x, point.y) : ui_widget_invalid_handle();
    // ui_widget_manager_hover answers whether it took the handle, not whether the hover changed.
    bool changed = !ui_widget_handle_equal(s->widgets.hovered, hit) && ui_widget_manager_hover(&s->widgets, hit);
    if (s->hovered != inside) {
        s->hovered = inside;
        s->hover_changed_ms = clock_monotonic_milliseconds();
        changed = true;
    }
    if (changed) {
        ++s->revision;
        repaint();
    }
    return inside;
}
bool application_dm_profile_pointer(UiButtonPointerEvent event, UiPoint point) noexcept {
    auto* s = application_dm_profile_scene();
    if (!s || (event == UiButtonPointerEvent::press && !ui_rect_contains(s->rectangle, point.x, point.y)))
        return false;
    if (application_profile_bio_pointer(s, event, point)) return true;
    if (event != UiButtonPointerEvent::press) return false;
    const auto hit = profile_scene_hit_test(*s, point.x, point.y);
    if (hit.generation) activate(*s, hit);
    return true;
}
void application_dm_profile_release() noexcept {
    g_app.renderer.dm_profile_panel = nullptr;
    g_app.dm_profile_wake_ms = g_app.dm_profile_clock_ms = 0;
    if (!g_panel) return;
    profile_scene_release(&g_panel->scene);
    pages_release(g_panel);
    g_panel = nullptr;
}
#if defined(MAICORD_TOUCH_SHELL)
UiTouchPage application_you_page_route(float x, float y) noexcept {
    const auto* s = application_dm_profile_scene();
    if (!s || s->presentation != ProfilePresentation::page) return UiTouchPage::you;
    switch (profile_scene_action(*s, profile_scene_hit_test(*s, x, y))) {
    case ProfileAction::close: return UiTouchPage::root;
    case ProfileAction::settings: return UiTouchPage::settings;
    case ProfileAction::friends: return application_friends_show() ? UiTouchPage::chat : UiTouchPage::you;
    default: return UiTouchPage::you;
    }
}
#endif
}
