#include "card.hpp"
#include "../account/account_presentation.hpp"
#include "../account/login/action_captcha.hpp"
#include "../shell/content_input.hpp"
#include "../shell/cursor.hpp"
#include "community.hpp"
#include "invite.hpp"
#include "../shell/input.hpp"
#include "../shell/window_events.hpp"
#include "../shell/state.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/model/guild/invite_card_cache.hpp"
#include "maicord/protocol/guild/assets.hpp"
#include "maicord/protocol/guild/community.hpp"
#include "maicord/ui/guild/card_scene.hpp"
#include "maicord/ui/guild/banner.hpp"
#include "maicord/ui/account/profile_media.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/game_media.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/ui/chat/messages/rich_layout.hpp"
#include "../chat/game_lookup.hpp"
#include "../account/account_ui_runtime.hpp"
#include "maicord/platform/window/key.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "menu.hpp"
#include "maicord/ui/guild/icon_media.hpp"
#include "lifecycle.hpp"
#include "maicord/model/user/profile.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#include "../settings/settings.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "../account/profile.hpp"
#endif

namespace maicord::app_detail {
namespace {
// Past closed, the phases follow UiGuildCardPhase.
enum class Phase : u8 { closed, loading, ready, private_profile, failed };
static_assert(static_cast<u8>(Phase::loading) - 1 == static_cast<u8>(UiGuildCardPhase::loading) &&
              static_cast<u8>(Phase::ready) - 1 == static_cast<u8>(UiGuildCardPhase::ready) &&
              static_cast<u8>(Phase::private_profile) - 1 == static_cast<u8>(UiGuildCardPhase::private_profile) &&
              static_cast<u8>(Phase::failed) - 1 == static_cast<u8>(UiGuildCardPhase::failed));

struct State {
    UiGuildCardScene scene;
    GuildProfile profile;
    u64 scope, guild_id, loaded_guild, loaded_ms;
    UiRect anchor;
    Phase phase;
    bool pressed;
    u8 media_logged; // media_failed bits: 1 icon, 2 badge, 4 banner
    bool has_icon_color;
    u32 icon_color; // the icon's dominant colour once read back (has_icon_color)
    float saturation;
    bool animate_emoji;
    MediaAssetKey icon_key, badge_key;
    char icon_url[192], badge_url[192];
    u32 icon_url_bytes, badge_url_bytes;
    UiGuildImageMedia banner;
    // The known games' pictures (the first five, then the ones "+N"'s tooltip lists, the first dimmed under it), as
    // of the game lookup's revision, and the names of the games after the fifth.
    GameImageMedia games[kUiGuildCardGames + kUiGuildCardGamesMore];
    u32 games_revision;
    char games_more_names[384];
#if defined(MAICORD_TOUCH_SHELL)
    // Shown as the server sheet (sheet) or as the server tag sheet (tag), with the server sheet's content last
    // projected.
    bool sheet, tag;
    UiGuildSheetContent sheet_content;
    UiGuildSheetTarget sheet_pressed;
    float tag_pressed_scroll; // the tag sheet's scroll when its button was pressed
    bool from_profile; // opened over a profile, which dismissing the tag sheet shows again
    // Shown as the adopt sheet (from the server sheet's Server Tag row), with the account's avatar by URL.
    bool adopt;
    char avatar_url[192];
    u32 avatar_url_bytes;
    MediaAssetKey avatar_key;
#endif
};
State* g_card;

// The popout's join outlives the popout: a CAPTCHA opens the browser (the
// popout closes with the focus) and the server arrives over the Gateway later.
enum class JoinPhase : u8 { idle, requesting, awaiting, captcha, retry };
constexpr u64 kJoinArrivalMs = 20'000;
struct JoinState {
    u64 guild_id, scope, deadline_ms;
    JoinPhase phase;
};
JoinState g_join;

bool available() noexcept { return g_app.account_ui && !g_app.login.visible; }
bool member_of(u64 guild_id) noexcept {
    return guild_id && g_app.account_ui && chat_state_store_find_guild(g_app.account_ui->chat_state, guild_id);
}
bool open_now() noexcept { return g_card && g_card->phase != Phase::closed && g_card->scene.active; }
bool joining(u64 guild_id) noexcept {
    return guild_id && g_join.phase != JoinPhase::idle && g_join.guild_id == guild_id &&
           g_join.scope == g_app.plugin_account_scope_serial;
}
// An invite to the server already resolved in chat (a known invite).
const InviteCardEntry* known_invite(u64 guild_id) noexcept {
    const auto* cache = g_app.message_scene.invite_cards;
    for (u32 i = 0; cache && i < kInviteCardCacheEntries; ++i)
        if (cache->entries[i].state == InviteCardState::resolved && cache->entries[i].invite.guild_id == guild_id &&
            cache->entries[i].code_bytes)
            return &cache->entries[i];
    return nullptr;
}
#if defined(MAICORD_TOUCH_SHELL)
// The account wears the server's tag (its primary guild, enabled).
bool wears_tag(u64 guild_id) noexcept {
    const auto& ui = *g_app.account_ui;
    const auto* self = user_appearance_find(ui.user_store.appearance, ui.chat_state.self_user_id);
    return self && (self->fields & appearance_guild_tag) && self->primary_enabled && self->primary_guild_id == guild_id;
}
// The card is dismissed (Escape, a press off it): a tag sheet opened over a profile gives the profile back.
void dismiss() noexcept {
    const bool back = g_card->from_profile;
    application_guild_card_close();
    if (back) application_profile_restore();
}
#endif
UiGuildCardAction action() noexcept {
    const auto& c = *g_card;
#if defined(MAICORD_TOUCH_SHELL)
    // The tag sheets offer a member the server's tag when the account does not wear it.
    if ((c.tag || c.adopt) && member_of(c.guild_id) && c.profile.tag_bytes && !wears_tag(c.guild_id))
        return application_guild_lifecycle_adopting(c.guild_id) ? UiGuildCardAction::adopting
                                                                : UiGuildCardAction::adopt;
#endif
    if (member_of(c.guild_id)) return UiGuildCardAction::go_to_server;
    if (joining(c.guild_id)) return UiGuildCardAction::joining;
    if ((c.profile.features & guild_profile_discoverable) || known_invite(c.guild_id))
        return UiGuildCardAction::join;
    return UiGuildCardAction::none;
}
// The icon (icons/{id}/{hash}.png) and the tag badge (clan-badges, the
// key user_guild_badge_media gives the same badge on author lines).
inline void resolve_media() noexcept {
    auto& c = *g_card;
    c.icon_key = c.badge_key = {};
    c.icon_url_bytes = c.badge_url_bytes = 0;
    c.has_icon_color = false;
    const auto& p = c.profile;
    // The profile's custom banner shows only on a discoverable server, from
    // the discovery-splash path (512 * dpr as on the official card, capped at
    // the 512 px the JPEG decoder accepts); otherwise the colour glow.
    ui_guild_card_banner_media(p.id, {p.banner, p.banner_bytes}, (p.features & guild_profile_discoverable) != 0,
                               g_app.renderer.dpi, &c.banner);
    if (p.icon_bytes) {
        // A 64 px icon request that may not animate: the CDN's still WebP
        // (an a_ icon's representative frame) at ui_media_proxy_size(64 * dpr).
        const u32 dpi = g_app.renderer.dpi ? g_app.renderer.dpi : 96u;
        TextBank url{c.icon_url, sizeof(c.icon_url), 0};
        url.add("https://cdn.discordapp.com/icons/");
        url.number(p.id);
        url.add("/");
        url.add({p.icon, p.icon_bytes});
        url.add(".webp?size=");
        url.number(ui_media_proxy_size((64u * dpi + 95u) / 96u));
        c.icon_url_bytes = url.used;
        c.icon_key = media_asset_embed(hash64_words(kHash64Seed, c.icon_url, url.used), 1, 0, MediaEmbedResource::image,
                                       MediaAttachmentFormat::webp, false, MediaResolutionTier::px512);
        c.icon_key.kind = MediaAssetKind::profile_image;
    }
    if (p.badge_bytes && p.badge_bytes < sizeof(UserAppearance{}.primary_badge.data)) {
        UserAppearance appearance{};
        appearance.primary_enabled = true;
        appearance.primary_guild_id = p.id;
        copy_bytes(appearance.primary_badge.data, p.badge, p.badge_bytes);
        appearance.primary_badge.bytes = p.badge_bytes;
        ProfileMedia media{};
        if (user_guild_badge_media(appearance, {}, {}, &media) && media.url.bytes <= sizeof(c.badge_url)) {
            copy_bytes(c.badge_url, media.url.data, media.url.bytes);
            c.badge_url_bytes = media.url.bytes;
            c.badge_key = media.key;
        }
    }
}
// The profile's games the lookup knows, by activity score (the official card leaves unknown ones out): the first
// five with their names, then the next ones' pictures and names for "+N" (the first dimmed under it) and its tooltip.
void project_games(UiGuildCardContent* content) noexcept {
    auto& c = *g_card;
    c.games_revision = game_lookup_revision();
    const u32 dpi = g_app.renderer.dpi ? g_app.renderer.dpi : 96u;
    TextBank more{c.games_more_names, sizeof(c.games_more_names), 0};
    u32 known = 0;
    for (u32 i = 0; i < c.profile.game_count; ++i) {
        const GameRecord* record = game_lookup_find(c.profile.games[i].id);
        if (!record || record->state != GameState::known) continue;
        const auto& game = record->game;
        if (known < kUiGuildCardGames + kUiGuildCardGamesMore && !game_icon_media(game, 24, dpi, &c.games[known]))
            reset_value(&c.games[known]);
        if (known < kUiGuildCardGames) {
            content->games[known] = c.games[known].key;
            content->game_names[known] = {game.name, game.name_bytes};
            content->game_high[known] = c.profile.games[i].level == kGuildProfileActivityHigh;
        } else if (known < kUiGuildCardGames + kUiGuildCardGamesMore) {
            content->games_more_icons[known - kUiGuildCardGames] = c.games[known].key;
            if (more.used) more.add("\n");
            more.add({game.name, game.name_bytes});
        }
        ++known;
    }
    for (u32 i = known; i < kUiGuildCardGames + kUiGuildCardGamesMore; ++i) reset_value(&c.games[i]);
    content->game_count = known;
    content->games_more_names = more.view();
}
// A trait's emoji as the official card resolves it: a custom one from the server's emoji (known while a member),
// else a Unicode one by name. An animated custom one plays while "Play animated emoji" is on, through the shared
// animation timeline (reduced motion holds it on its frame).
void project_trait_emoji(UiGuildCardContent* content) noexcept {
    const auto& p = g_card->profile;
    g_card->animate_emoji = message_rich_display().emoji == MessageMediaAnimation::always;
    for (u32 i = 0; i < content->trait_count; ++i) {
        const auto& trait = p.traits[i];
        if (trait.emoji_id) {
            const auto* emoji = chat_state_store_find_emoji(g_app.account_ui->chat_state, trait.emoji_id);
            if (emoji && emoji->guild_id == p.id)
                content->trait_emoji_media[i] =
                    media_asset_custom_emoji(trait.emoji_id, trait.emoji_animated && g_card->animate_emoji);
        } else if (trait.emoji_name_bytes) {
            content->trait_emoji[i] = emoji_shortcode_glyph({trait.emoji_name, trait.emoji_name_bytes});
        }
    }
}
#if defined(MAICORD_TOUCH_SHELL)
// The rows the card adds to the menu's: the boosts once the profile is here, and Server Tag with the tag while the
// account does not wear it.
void sheet_extras(UiGuildSheetContent* sheet) noexcept {
    const auto& c = *g_card;
    const bool ready = c.phase == Phase::ready;
    sheet->boosts = ready ? c.profile.premium_subscription_count : 0;
    if (ready && c.profile.tag_bytes && !wears_tag(c.guild_id)) {
        sheet->shown |= ui_guild_sheet_bit(UiGuildSheetTarget::server_tag);
        sheet->tag = {c.profile.tag, c.profile.tag_bytes};
    }
}
// The server sheet's part: its rows and emoji, the boosts once the profile is here, and until then the server's own
// name and community flag; the icon is the one the server rail shows. False once the server is gone.
bool project_sheet(UiGuildCardContent* content) noexcept {
    auto& c = *g_card;
    UiGuildSheetContent sheet{};
    if (!application_guild_menu_sheet_content(c.guild_id, &sheet)) return false;
    const bool ready = c.phase == Phase::ready;
    sheet_extras(&sheet);
    c.sheet_content = sheet;
    content->sheet = &c.sheet_content;
    const auto& state = g_app.account_ui->chat_state;
    if (!ready) {
        if (const auto* guild = chat_state_store_find_guild(state, c.guild_id))
            content->name = chat_state_store_guild_name(state, *guild);
        content->server.community = sheet.community;
    }
    content->icon = {};
    guild_icon_media_key(state, c.guild_id, &content->icon, nullptr);
    return true;
}
// The adopt sheet's part: the account's name and avatar (fetched by URL), the tag and its badge.
void project_adopt(UiGuildCardContent* content) noexcept {
    auto& c = *g_card;
    const auto& ui = *g_app.account_ui;
    const u64 self = ui.chat_state.self_user_id;
    content->adopt = true;
    if (const auto* user = user_store_find(ui.user_store, self))
        content->self_name = user_store_name(ui.user_store, *user);
    const UiSettingsAvatarMedia avatar = application_user_avatar_media(self);
    c.avatar_key = avatar.key;
    c.avatar_url_bytes = 0;
    if (avatar.hash_bytes) {
        TextBank url{c.avatar_url, sizeof(c.avatar_url), 0};
        url.add("https://cdn.discordapp.com/avatars/");
        url.number(self);
        url.add("/");
        url.add({avatar.hash, avatar.hash_bytes});
        url.add(".png?size=128");
        c.avatar_url_bytes = url.used;
    }
    content->icon = c.avatar_key;
}
#endif
bool project() noexcept {
    auto& c = *g_card;
    if (c.phase == Phase::closed || !available()) return false;
    const auto& p = c.profile;
    UiGuildCardContent content{};
    content.guild_id = c.guild_id;
    content.phase = static_cast<UiGuildCardPhase>(static_cast<u8>(c.phase) - 1);
    if (c.phase == Phase::ready) {
        content.name = {p.name, p.name_bytes};
        content.description = {p.description, p.description_bytes};
        content.tag = {p.tag, p.tag_bytes};
        content.trait_count = minimum<u32>(p.trait_count, kUiGuildCardTraits);
        for (u32 i = 0; i < content.trait_count; ++i)
            content.traits[i] = {p.traits[i].label, p.traits[i].label_bytes};
        content.online_count = p.online_count;
        content.member_count = p.member_count;
        // The banner glows in the brand colour, else in the icon's colour once read back (under the accessibility
        // saturation, as the official client tints it), else the theme's.
        c.saturation = application_user_color_saturation();
        content.has_banner_color = p.has_brand_color || c.has_icon_color;
        content.banner_color = p.has_brand_color ? p.brand_color : ui_guild_card_desaturate(c.icon_color, c.saturation);
        content.server = {(p.features & guild_profile_verified) != 0, (p.features & guild_profile_partnered) != 0,
                          (p.features & guild_profile_community) != 0, (p.features & guild_profile_discoverable) != 0,
                          (p.features & guild_profile_manual_approval) && (p.features & guild_profile_verification_gate),
                          p.premium_tier, p.premium_subscription_count};
        project_trait_emoji(&content);
        project_games(&content);
        content.icon = c.icon_key;
        content.badge = c.badge_key;
        content.banner = c.banner.key;
        content.action = action();
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (c.sheet && !project_sheet(&content)) {
        application_guild_card_close();
        return false;
    }
    content.tag_sheet = c.tag;
    if (c.adopt) project_adopt(&content);
#endif
    if (!ui_guild_card_show(&c.scene, c.guild_id, content, c.anchor, application_viewport_dips(),
                            clock_monotonic_milliseconds(), application_reduced_motion(),
                            &g_app.account_ui->text_measure_cache)) {
        c.phase = Phase::closed;
        g_app.renderer.guild_card_scene = nullptr;
        return false;
    }
    g_app.renderer.guild_card_scene = &c.scene;
    application_request_frame();
    return true;
}
bool ensure() noexcept {
    if (!g_card) {
        g_card = static_cast<State*>(commit_pages(sizeof(State)));
        if (!g_card) return false;
        g_card->scope = g_app.plugin_account_scope_serial;
    }
    if (g_card->scope != g_app.plugin_account_scope_serial) {
        application_guild_card_close();
        const auto scene = g_card->scene;
        clear_bytes(g_card, static_cast<u32>(sizeof(State)));
        g_card->scene = scene;
        g_card->scope = g_app.plugin_account_scope_serial;
    }
    return true;
}
void activate() noexcept {
    auto& c = *g_card;
    switch (action()) {
    case UiGuildCardAction::go_to_server: {
        const u64 guild = c.guild_id;
        application_guild_card_close();
        select_content_guild(guild);
        return;
    }
    case UiGuildCardAction::join:
        // As in the official client: a known invite wins (joined through the
        // invite), else a discoverable server is lurked (a lurker join, then
        // opened).
        if (const auto* invite = known_invite(c.guild_id)) {
            char code[kGuildInviteCodeMaximumBytes];
            const u32 bytes = invite->code_bytes;
            copy_bytes(code, invite->code, bytes);
            application_guild_card_close();
            application_guild_invite_open({code, bytes});
        } else if ((c.profile.features & guild_profile_discoverable) && application_guild_community_join(c.guild_id)) {
            if (g_join.phase == JoinPhase::captcha) application_action_captcha_cancel();
            g_join = {c.guild_id, g_app.plugin_account_scope_serial, 0, JoinPhase::requesting};
            project();
        }
        return;
#if defined(MAICORD_TOUCH_SHELL)
    case UiGuildCardAction::adopt:
        if (application_guild_lifecycle_adopt_tag(c.guild_id)) project();
        return;
#endif
    default: return;
    }
}
void retry() noexcept {
    auto& c = *g_card;
    c.phase = Phase::loading;
    reset_value(&c.profile);
    application_guild_community_profile(c.guild_id);
    project();
}
#if defined(MAICORD_TOUCH_SHELL)
// What the card shows as: a popout beside its chip, the server tag sheet (a tap on a server tag), the server sheet
// or the adopt sheet.
enum class Kind : u8 { popout, tag, sheet, adopt };
// Opens the card for the guild as `kind` (a popout beside `anchor`): the profile when read moments ago, else a read.
bool open(u64 guild_id, UiRect anchor, Kind kind) noexcept {
#else
}

bool application_guild_card_open(u64 guild_id, UiRect anchor) noexcept {
#endif
    if (!available() || !ensure()) return false;
    auto& c = *g_card;
#if defined(MAICORD_TOUCH_SHELL)
    const bool menu = kind == Kind::sheet || kind == Kind::adopt;
    if (open_now() && c.guild_id == guild_id && menu && c.sheet == (kind == Kind::sheet) &&
        c.adopt == (kind == Kind::adopt))
        return true;
    if (open_now() && c.guild_id == guild_id && !menu) {
#else
    if (open_now() && c.guild_id == guild_id) {
#endif
        application_guild_card_close();
        return true;
    }
#if defined(MAICORD_TOUCH_SHELL)
    c.sheet = kind == Kind::sheet;
    c.adopt = kind == Kind::adopt;
    c.tag = kind == Kind::tag;
#endif
    c.guild_id = guild_id;
    c.anchor = anchor;
    c.pressed = false;
    c.media_logged = 0;
    // A profile read moments ago opens at once (the official client keeps it a while).
    const bool cached = c.loaded_guild == guild_id && c.profile.id == guild_id &&
                        clock_monotonic_milliseconds() - c.loaded_ms < 60'000;
    if (cached) {
        c.phase = Phase::ready;
    } else {
        c.phase = Phase::loading;
        reset_value(&c.profile);
        c.icon_key = c.badge_key = {};
        c.icon_url_bytes = c.badge_url_bytes = 0;
        reset_value(&c.banner);
        if (!application_guild_community_profile(guild_id)) c.phase = Phase::failed;
    }
    return project();
}
#if defined(MAICORD_TOUCH_SHELL)
}

bool application_guild_card_open(u64 guild_id, UiRect anchor) noexcept {
    return open(guild_id, anchor, g_app.popup_scene.sheets ? Kind::tag : Kind::popout);
}

bool application_guild_card_open_from_profile(u64 guild_id) noexcept {
    if (!application_guild_card_open(guild_id, {})) return false;
    g_card->from_profile = open_now() && g_card->tag;
    return true;
}
#endif

#if defined(MAICORD_TOUCH_SHELL)
bool application_guild_card_open_sheet(u64 guild_id) noexcept { return open(guild_id, {}, Kind::sheet); }

bool application_guild_card_sheet_scrolled() noexcept {
    float scroll = 0, content = 0;
    return open_now() && ui_guild_card_sheet_range(g_card->scene, &scroll, &content) && scroll > 0;
}

namespace {
bool sheet_scroll_read(void*, u64 guild_id, UiScrollRange* out) noexcept {
    float scroll = 0, content = 0;
    if (!open_now() || g_card->guild_id != guild_id || !ui_guild_card_sheet_range(g_card->scene, &scroll, &content))
        return false;
    const auto& s = g_card->scene;
    *out = {ui_guild_card_sheet_view(s), scroll, maximum(0.f, content - ui_rect_height(s.settled)), kUiScrollLineDips, 1, 0,
            guild_id};
    return true;
}
bool sheet_scroll_write(void*, u64 guild_id, double offset, bool* changed) noexcept {
    if (!open_now() || g_card->guild_id != guild_id || !(g_card->sheet || g_card->tag)) return false;
    *changed = ui_guild_card_sheet_scroll(&g_card->scene, static_cast<float>(offset));
    if (*changed) application_request_frame();
    return true;
}
}

UiScrollBinding application_guild_card_scroll_list(float x, float y) noexcept {
    if (!open_now() || !(g_card->sheet || g_card->tag) || !ui_rect_contains(g_card->scene.settled, x, y))
        return {};
    return {g_card, g_card->guild_id, sheet_scroll_read, sheet_scroll_write};
}

UiRect application_guild_card_sheet_tile(float x, float y) noexcept {
    return open_now() && g_card->sheet ? ui_guild_card_sheet_tile(g_card->scene, x, y) : UiRect{};
}

namespace {
// A tap on the sheet: a switch flips and the sheet stays with it; anything else closes the sheet and opens.
void sheet_activate(UiGuildSheetTarget target) noexcept {
    const u64 guild = g_card->guild_id;
    if (ui_guild_sheet_switch(target)) {
        application_guild_menu_sheet_activate(guild, target);
        project();
        return;
    }
    if (target == UiGuildSheetTarget::server_tag) {
        open(guild, {}, Kind::adopt);
        return;
    }
    application_guild_card_close();
    application_guild_menu_sheet_activate(guild, target);
}
// A sheet's tap: a resize lays the card out again and is no tap; a press or a release gives its DIP point and whether
// it is over the sheet.
bool sheet_tap(const WindowEvent& event, UiPoint* point, bool* press, bool* over) noexcept {
    if (window_event_sent(EventType::resize) && event.type == EventType::resize) {
        project();
        return false;
    }
    *press = input_down(event);
    if ((!*press && !input_release(event)) || !client_event_dip(event, point)) return false;
    const UiRect& r = g_card->scene.settled;
    *over = point->x >= r.left && point->x < r.right && point->y >= r.top - kUiTouchSheetContentTop;
    return true;
}
// The sheet's pointer events (taps): a press and a release on the same tile or row runs it; a press off the sheet
// closes it. A resize (a turn of the phone) lays it out again.
bool sheet_event(const WindowEvent& event) noexcept {
    auto& c = *g_card;
    UiPoint point{};
    bool press = false, over = false;
    if (!sheet_tap(event, &point, &press, &over)) return false;
    const UiGuildSheetTarget target = ui_guild_card_sheet_hit(c.scene, point.x, point.y);
    if (press) {
        if (!over) application_guild_card_close();
        c.sheet_pressed = target;
        return true;
    }
    const UiGuildSheetTarget pressed = c.sheet_pressed;
    c.sheet_pressed = UiGuildSheetTarget::none;
    if (pressed != UiGuildSheetTarget::none && pressed == target) sheet_activate(target);
    return over;
}
// The tag sheet's pointer events (taps): a press and a release on its button, or on its failure line, run it with
// the sheet where it was; a press off the sheet closes it. A drag scrolls it (application_guild_card_scroll_list), a
// resize (a turn of the phone) lays it out again.
bool tag_event(const WindowEvent& event) noexcept {
    auto& c = *g_card;
    UiPoint point{};
    bool press = false, over = false;
    if (!sheet_tap(event, &point, &press, &over)) return false;
    const auto hit = ui_guild_card_hit(c.scene, point.x, point.y);
    if (press) {
        if (!over) dismiss();
        c.pressed = hit != UiGuildCardControl::none;
        c.tag_pressed_scroll = c.scene.tag_sheet.scroll;
        if (ui_hover_card_set_pressed(&c.scene, hit == UiGuildCardControl::action))
            application_request_frame();
        return true;
    }
    const bool pressed = c.pressed && c.tag_pressed_scroll == c.scene.tag_sheet.scroll;
    c.pressed = false;
    if (ui_hover_card_set_pressed(&c.scene, false)) application_request_frame();
    if (pressed && hit == UiGuildCardControl::action) activate();
    else if (pressed && hit == UiGuildCardControl::retry) retry();
    return over;
}
}
#endif

void application_guild_card_close() noexcept {
    if (!g_card || g_card->phase == Phase::closed) return;
    g_card->phase = Phase::closed;
    g_card->pressed = false;
#if defined(MAICORD_TOUCH_SHELL)
    g_card->from_profile = false;
#endif
    ui_hover_card_close(&g_card->scene);
    if (g_app.renderer.guild_card_scene == &g_card->scene) g_app.renderer.guild_card_scene = nullptr;
    application_request_frame();
}

void application_guild_card_response(u64 guild_id, bool join, const RestClientResponse& response,
                                     Utf8View body) noexcept {
    const bool ok = response.succeeded();
    if (join) {
        if (!joining(guild_id) || g_join.phase != JoinPhase::requesting) return;
        if (ok) {
            // The server arrives over the Gateway (GUILD_CREATE to this
            // session); application_guild_card_join_poll opens it.
            g_join.phase = JoinPhase::awaiting;
            g_join.deadline_ms = clock_monotonic_milliseconds() + kJoinArrivalMs;
        } else if (response.transport_ok() && response.status_code == 400 && response.rejection.captcha &&
                   application_action_captcha_capture(ApplicationActionCaptchaKind::guild_join, guild_id, response,
                                                      body) &&
                   application_action_captcha_verify(ApplicationActionCaptchaKind::guild_join, guild_id)) {
            // The server asks for a CAPTCHA first: its challenge opens in the
            // browser and the solved token arms one retry of the same join.
            g_join.phase = JoinPhase::captcha;
        } else {
            log_u64(LogLevel::warning, "guild_card", "join_status", response.status_code);
            reset_value(&g_join);
        }
        if (open_now() && g_card->guild_id == guild_id) project();
        return;
    }
    if (!g_card || g_card->guild_id != guild_id || g_card->phase == Phase::closed) return;
    auto& c = *g_card;
    // The card lives only inside an account UI. Each decode ends before this function returns.
    const Slice<u32> scratch{g_app.account_ui->message_history_page_structurals, 8192};
    if (ok && guild_profile_decode(body, scratch, &c.profile) && c.profile.id == guild_id) {
        c.phase = Phase::ready;
        c.loaded_guild = guild_id;
        c.loaded_ms = clock_monotonic_milliseconds();
        resolve_media();
    } else {
        const u64 code = response.transport_ok() ? guild_asset_error_code(body, scratch) : 0;
        if (ok) log_write(LogLevel::warning, "guild_card", "profile_decode_failed");
        reset_value(&c.profile);
        c.phase = code == kGuildProfilePrivateErrorCode ? Phase::private_profile : Phase::failed;
    }
    project();
}

bool application_guild_card_window_event(const WindowEvent& event) noexcept {
    if (!open_now()) return false;
    auto& c = *g_card;
    if (event.type == EventType::key_down) {
        if ((event.flags & ev_system) != 0 || event.key.key != key::escape) return false;
#if defined(MAICORD_TOUCH_SHELL)
        dismiss();
#else
        application_guild_card_close();
#endif
        return true;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (c.sheet) return sheet_event(event);
    if (c.tag) return tag_event(event);
#endif
    if (input_vertical_wheel(event) || event.type == EventType::resize || event.type == EventType::cancel_input ||
        input_focus_lost(event)) {
        application_guild_card_close();
        return false;
    }
    if (event.type == EventType::pointer_leave) {
        if (ui_guild_card_set_hover(&c.scene, -1e7f, -1e7f)) application_request_frame();
        return false;
    }
    const bool move = event.type == EventType::pointer_move;
    const bool cursor = window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query;
    const bool press = input_down(event), release = input_release(event);
    const bool secondary_press = input_press(event, PointerButton::right);
    if (!move && !cursor && !press && !release && !secondary_press && !input_release(event, PointerButton::right))
        return false;
    UiPoint point{};
    if (!client_event_dip(event, &point)) return false;
    const bool over = ui_hover_card_contains(c.scene, point.x, point.y);
    const auto hit = ui_guild_card_hit(c.scene, point.x, point.y);
    if (move) {
        if (ui_guild_card_set_hover(&c.scene, point.x, point.y)) application_request_frame();
        return over;
    }
    if (cursor) {
        if (!over) return false;
        application_set_cursor(ui_action_cursor(hit != UiGuildCardControl::none));
        return true;
    }
    if (press) {
        if (!over) {
            // Outside the popout: it closes and the click is trapped, as in the official client.
            application_guild_card_close();
            return true;
        }
        c.pressed = hit != UiGuildCardControl::none;
        if (ui_hover_card_set_pressed(&c.scene, hit == UiGuildCardControl::action))
            application_request_frame();
        return true;
    }
    if (release) {
        const bool pressed = c.pressed;
        c.pressed = false;
        if (ui_hover_card_set_pressed(&c.scene, false)) application_request_frame();
        if (!over) return pressed;
        if (pressed && hit == UiGuildCardControl::action) activate();
        else if (pressed && hit == UiGuildCardControl::retry) retry();
        return true;
    }
    if (secondary_press && !over) application_guild_card_close();
    return over;
}

void application_guild_card_join_poll(u64 now_ms) noexcept {
    if (g_join.phase == JoinPhase::idle) return;
    const u64 guild = g_join.guild_id;
    if (g_join.scope != g_app.plugin_account_scope_serial || !available()) {
        reset_value(&g_join);
        return;
    }
    // The lurked server is here: switch to it at once, as the official client does.
    if ((g_join.phase == JoinPhase::requesting || g_join.phase == JoinPhase::awaiting) && member_of(guild)) {
        reset_value(&g_join);
        if (open_now() && g_card->guild_id == guild) application_guild_card_close();
        select_content_guild(guild);
        return;
    }
    if (g_join.phase == JoinPhase::awaiting && now_ms >= g_join.deadline_ms) {
        log_write(LogLevel::warning, "guild_card", "join_arrival_timeout");
        reset_value(&g_join);
    } else if (g_join.phase == JoinPhase::captcha) {
        switch (application_action_captcha_phase(ApplicationActionCaptchaKind::guild_join, guild)) {
        case ApplicationActionCaptchaPhase::solved:
            g_join.phase = application_guild_community_join(guild) ? JoinPhase::retry : JoinPhase::idle;
            break;
        case ApplicationActionCaptchaPhase::waiting:
        case ApplicationActionCaptchaPhase::captured: return;
        default:
            reset_value(&g_join);
            break;
        }
    } else {
        return;
    }
    if (open_now() && g_card->guild_id == guild) project();
}

bool application_guild_card_join_take_captcha(u64 guild_id) noexcept {
    if (!joining(guild_id) || g_join.phase != JoinPhase::retry) return false;
    g_join.phase = JoinPhase::requesting;
    return true;
}

void application_guild_card_synchronize(u64 now_ms) noexcept {
    application_guild_card_join_poll(now_ms);
    if (!open_now()) return;
    auto& c = *g_card;
    if (!available() || c.scope != g_app.plugin_account_scope_serial) {
        application_guild_card_close();
        return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (c.sheet) {
        UiGuildSheetContent now{};
        if (!application_guild_menu_sheet_content(c.guild_id, &now)) {
            application_guild_card_close();
            return;
        }
        sheet_extras(&now);
        if (!bytes_equal(&now, &c.sheet_content, sizeof(now))) project();
        if (ui_guild_card_tick(&c.scene, application_motion_now_ms(), application_reduced_motion()))
            application_request_frame();
        return;
    }
    if (c.adopt && member_of(c.guild_id) && wears_tag(c.guild_id)) {
        application_guild_card_close();
        return;
    }
#endif
    if (c.phase == Phase::ready && c.scene.action != action()) project();
    if (c.phase == Phase::ready) {
        for (u32 i = 0; i < c.profile.game_count; ++i) game_lookup_want(c.profile.games[i].id);
        if (c.profile.game_count && c.games_revision != game_lookup_revision()) project();
    }
    if (c.phase == Phase::ready && !c.profile.has_brand_color && !c.banner.url_bytes && c.icon_url_bytes &&
        !c.has_icon_color && renderer_media_dominant_color(&g_app.renderer, c.icon_key, &c.icon_color)) {
        c.has_icon_color = true;
        project();
    }
    if (c.phase == Phase::ready && c.has_icon_color && !c.profile.has_brand_color &&
        c.saturation != application_user_color_saturation())
        project();
    if (c.phase == Phase::ready && c.animate_emoji != (message_rich_display().emoji == MessageMediaAnimation::always))
        project();
    if (ui_guild_card_tick(&c.scene, application_motion_now_ms(), application_reduced_motion()) ||
        ui_guild_card_next_wake(c.scene, application_reduced_motion()))
        application_request_frame();
}

UiGuildCardScene* application_guild_card_spinner_scene() noexcept {
    return open_now() && ui_guild_card_spinner_visible(g_card->scene) ? &g_card->scene : nullptr;
}

u32 application_guild_card_media(GuildCardMedia (&output)[kGuildCardMediaCapacity]) noexcept {
    if (!open_now() || g_card->phase != Phase::ready) return 0;
#if defined(MAICORD_TOUCH_SHELL)
    // The sheet shows the rail's icon and no pictures of the profile; the adopt sheet the account's avatar and the
    // tag's badge.
    if (g_card->sheet) return 0;
    if (g_card->adopt) {
        u32 count = 0;
        if (g_card->avatar_url_bytes)
            output[count++] = {{g_card->avatar_url, g_card->avatar_url_bytes}, g_card->avatar_key};
        if (g_card->badge_url_bytes)
            output[count++] = {{g_card->badge_url, g_card->badge_url_bytes}, g_card->badge_key};
        return count;
    }
#endif
    // The capacity holds the icon, the badge, the banner and every game.
    u32 count = 0;
    if (g_card->icon_url_bytes)
        output[count++] = {{g_card->icon_url, g_card->icon_url_bytes}, g_card->icon_key};
    if (g_card->badge_url_bytes)
        output[count++] = {{g_card->badge_url, g_card->badge_url_bytes}, g_card->badge_key};
    if (g_card->banner.url_bytes) output[count++] = {g_card->banner.url_view(), g_card->banner.key};
    for (const auto& game : g_card->games)
        if (game.url_bytes) output[count++] = {game.url_view(), game.key};
    return count;
}

u32 application_guild_card_emoji_media(MediaAssetKey (&output)[kGuildCardEmojiCapacity]) noexcept {
    if (!open_now()) return 0;
    const auto& s = g_card->scene;
    u32 count = 0;
#if defined(MAICORD_TOUCH_SHELL)
    for (u32 i = 0; s.sheet.active && i < s.sheet.emoji_count; ++i)
        if (media_asset_key_valid(s.sheet.emoji_keys[i])) output[count++] = s.sheet.emoji_keys[i];
#endif
    if (g_card->phase != Phase::ready) return count;
    for (u32 i = 0; i < s.visible_traits; ++i)
        if (media_asset_key_valid(s.trait_emoji_keys[i])) output[count++] = s.trait_emoji_keys[i];
    return count;
}

bool application_guild_card_key_current(MediaAssetKey key) noexcept {
    if (!open_now() || g_card->phase != Phase::ready) return false;
    for (const auto& game : g_card->games)
        if (game.url_bytes && media_asset_key_equal(key, game.key)) return true;
    return (g_card->icon_url_bytes && media_asset_key_equal(key, g_card->icon_key)) ||
           (g_card->badge_url_bytes && media_asset_key_equal(key, g_card->badge_key)) ||
           (g_card->banner.url_bytes && media_asset_key_equal(key, g_card->banner.key));
}

void application_guild_card_media_failed(MediaAssetKey key, const AccountMediaRequestResult& result) noexcept {
    if (!open_now() || g_card->phase != Phase::ready ||
        (result.state != AccountMediaRequestState::failed && result.state != AccountMediaRequestState::unsupported &&
         result.state != AccountMediaRequestState::invalid))
        return;
    auto& c = *g_card;
    const u8 bit = media_asset_key_equal(key, c.icon_key)       ? 1
                   : media_asset_key_equal(key, c.badge_key)    ? 2
                   : media_asset_key_equal(key, c.banner.key)   ? 4
                                                                : 0;
    if (!bit || (c.media_logged & bit)) return;
    c.media_logged |= bit;
    log_u64(LogLevel::warning, "guild_card", "media_failed",
            u64{bit} | u64{static_cast<u8>(result.state)} << 8 | u64{static_cast<u8>(result.error)} << 16 |
                u64{static_cast<u8>(result.http_error)} << 24 | u64{static_cast<u8>(result.client_error)} << 32 |
                u64{static_cast<u8>(result.jpeg_error)} << 40 | u64{static_cast<u8>(result.webp_error)} << 48 |
                u64{static_cast<u8>(result.media_url_error)} << 56);
}

void application_guild_card_release() noexcept {
    reset_value(&g_join);
    if (!g_card) return;
    if (g_app.renderer.guild_card_scene == &g_card->scene) g_app.renderer.guild_card_scene = nullptr;
    pages_release(g_card);
    g_card = nullptr;
}
}
