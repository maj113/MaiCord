#include "guide.hpp"
#include "channels_roles.hpp"
#include "community_internal.hpp"
#include "hub.hpp"
#include "../account/account_presentation.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../chat/threads/browser.hpp"
#include "../settings/settings.hpp"
#include "../shell/content_input.hpp"
#include "../shell/content_page.hpp"
#include "../voice/voice.hpp"
#include "maicord/ui/guild/icon_media.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "maicord/ui/shell/navigation_view.hpp"

namespace maicord::app_detail {
namespace {
enum : u32 { action_item = 1, action_retry = 0x100 };
// Items: the actions, then the resources.
constexpr u32 kItems = kGuildGuideActionMaximum + kGuildGuideResourceMaximum;
// The welcome's server icon and author, and an emoji for each item.
constexpr u32 kMedia = 2 + kItems;
// The servers asked for their guide this session, and whether it is enabled.
constexpr u32 kKnownGuilds = 32;
enum class Known : u8 { unknown, asked, enabled, disabled };

struct Page : GuildContentPage {
    GuildGuide guide;
    UiSettingsAvatarMedia media[kMedia];
    u64 known_ids[kKnownGuilds];
    Known known[kKnownGuilds];
    u32 known_next, media_count;
    // The guide of guild_id is decoded (ready); its progress is read (progress).
    Phase phase;
    bool progress;
};
Page* page;

Known* known(u64 guild_id) noexcept {
    for (u32 i = 0; i < kKnownGuilds; ++i)
        if (page->known_ids[i] == guild_id) return &page->known[i];
    return nullptr;
}
void remember(u64 guild_id, Known value) noexcept {
    auto& p = *page;
    Known* slot = known(guild_id);
    if (!slot) {
        const u32 at = p.known_next++ % kKnownGuilds;
        p.known_ids[at] = guild_id;
        slot = &p.known[at];
    }
    *slot = value;
}

u32 add_media(const UiSettingsAvatarMedia& media) noexcept {
    auto& p = *page;
    if (!media.key.id || p.media_count == kMedia) return 0;
    p.media[p.media_count] = media;
    return ++p.media_count;
}
inline Utf8View text(GuildVerificationText t) noexcept { return guild_guide_text(page->guide, t); }
const GuildGuideItem& item(u32 index) noexcept {
    const auto& g = page->guide;
    return index < g.action_count ? g.actions[index] : g.resources[index - g.action_count];
}

// The account's name in this server, as the welcome greets it.
Utf8View self_name() noexcept {
    const auto& ui = *g_app.account_ui;
    const u64 self = state().self_user_id;
    const auto* member = guild_member_store_find(ui.guild_member_store, page->guild_id, self);
    Utf8View name = member ? guild_member_store_nickname(*member) : Utf8View{};
    if (!name.bytes)
        if (const auto* user = user_store_find(ui.user_store, self))
            name = user_store_name(ui.user_store, *user);
    return name;
}

// The welcome: the server's icon and name, then the message under its first author ("[@username]" names the reader).
void welcome(UiStoreBuilder& b) noexcept {
    const auto& p = *page;
    const auto& ui = *g_app.account_ui;
    const auto* g = guild(p.guild_id);
    auto& card = b.open(UiStoreKind::card);
    card.pad_x = card.pad_y = 16;
    card.gap = 12;
    UiSettingsAvatarMedia icon{};
    Utf8View hash{};
    if (guild_icon_media_key(state(), p.guild_id, &icon.key, &hash) && hash.bytes <= kUiSettingsAvatarHashBytes) {
        copy_bytes(icon.hash, hash.data, hash.bytes);
        icon.hash_bytes = static_cast<u8>(hash.bytes);
    }
    b.picture(add_media(icon), 64, 16);
    b.text(b.copy(utf8_literal("Welcome to "), g ? chat_state_store_guild_name(state(), *g) : Utf8View{},
                  utf8_literal("!")),
           UiStoreType::heading, UiStoreInk::strong, ui_store_wrap);
    const Utf8View message = text(p.guide.message);
    if (message.bytes) {
        b.row(12).flags = 0;
        const u64 author = p.guide.author_count ? p.guide.authors[0] : 0;
        const auto* user = author ? user_store_find(ui.user_store, author) : nullptr;
        if (user)
            b.picture(add_media(application_listed_user_avatar_media(author, user_store_avatar_hash(*user), 0)), 32);
        auto& column = b.open(UiStoreKind::column);
        column.flags = ui_store_flex;
        column.gap = 4;
        if (user)
            b.text(b.copy(user_store_name(ui.user_store, *user)), UiStoreType::label_bold, UiStoreInk::strong);
        constexpr Utf8View kName = utf8_literal("[@username]");
        Utf8View before = message, after{};
        for (u32 i = 0; i + kName.bytes <= message.bytes; ++i)
            if (utf8_equal({message.data + i, kName.bytes}, kName)) {
                before = {message.data, i};
                after = {message.data + i + kName.bytes, message.bytes - i - kName.bytes};
                break;
            }
        const Utf8View greeted = before.bytes == message.bytes
                                     ? b.copy(message)
                                     : b.copy(before, utf8_literal("@"), self_name(), after);
        b.text(greeted, UiStoreType::body, UiStoreInk::normal, ui_store_wrap);
        b.close();
        b.close();
    }
    b.close();
}

// One action or resource: its emoji, title and channel (a resource: its description), then a check once done or the
// chevron.
void item_row(UiStoreBuilder& b, u32 index, bool last) noexcept {
    const auto& it = item(index);
    const bool action = index < page->guide.action_count;
    auto& line = b.open(UiStoreKind::card);
    line.variant = static_cast<u8>(UiStoreCard::row);
    line.pad_x = 16;
    line.pad_y = 12;
    line.flags = last ? 0 : ui_store_hairline;
    line.action = action_item + index;
    b.row(12);
    if (it.emoji_id)
        b.picture(add_media({media_asset_custom_emoji(it.emoji_id, it.emoji_animated)}), 24, 4);
    else if (it.emoji.bytes) b.text(text(it.emoji), UiStoreType::heading, UiStoreInk::strong).rw = 24;
    else b.icon(action && it.chat ? UiIcon::message_text : UiIcon::channel, 24);
    auto& column = b.open(UiStoreKind::column);
    column.flags = ui_store_flex;
    column.gap = 2;
    b.text(text(it.title), UiStoreType::body, it.completed ? UiStoreInk::subtle : UiStoreInk::strong, ui_store_wrap);
    const auto* channel = chat_state_store_find_channel(state(), it.channel_id);
    const Utf8View description = text(it.description);
    if (!action && description.bytes)
        b.text(description, UiStoreType::small, UiStoreInk::subtle, ui_store_wrap);
    else if (channel)
        b.text(b.copy(utf8_literal("#"), chat_state_store_channel_name(state(), *channel)), UiStoreType::small,
               UiStoreInk::subtle);
    b.close();
    if (it.completed) b.icon(UiIcon::circle_check, 24, UiStoreInk::positive);
    else b.icon(UiIcon::chevron_right, 20);
    b.close();
    b.close();
}

// "Get Started": how many actions are done over a bar, then the actions; once all are done, a line says so.
void actions(UiStoreBuilder& b, float width) noexcept {
    const auto& g = page->guide;
    u32 done = 0;
    for (u32 i = 0; i < g.action_count; ++i) done += g.actions[i].completed;
    auto& head = b.row(8);
    head.flags = 0;
    b.text("Get Started", UiStoreType::body_bold, UiStoreInk::strong).flags = ui_store_flex;
    if (page->progress) {
        char count[32];
        TextBank bank{count, sizeof(count), 0};
        bank.number(done);
        bank.add(" of ");
        bank.number(g.action_count);
        bank.add(" complete");
        b.text(b.copy(bank.since(0)), UiStoreType::small, UiStoreInk::subtle);
    }
    b.close();
    if (page->progress && done == g.action_count) {
        auto& all = b.row(8);
        all.flags = 0;
        b.icon(UiIcon::circle_check, 20, UiStoreInk::positive);
        b.text("Every step is done.", UiStoreType::label_bold, UiStoreInk::positive);
        b.close();
    } else if (page->progress) {
        // The bar: the brand fill as far as the actions done, over the input plate.
        auto& track = b.open(UiStoreKind::row);
        track.fill = static_cast<u8>(UiStoreFill::input);
        track.rw = width;
        track.rh = 6;
        auto& bar = b.open(UiStoreKind::row);
        bar.fill = static_cast<u8>(UiStoreFill::brand);
        bar.rw = width * static_cast<float>(done) / static_cast<float>(g.action_count);
        bar.rh = 6;
        b.close();
        b.close();
    }
    auto& plate = b.open(UiStoreKind::card);
    plate.flags = ui_store_clip;
    for (u32 i = 0; i < g.action_count; ++i) item_row(b, i, i + 1 == g.action_count);
    b.close();
}

void build(UiStoreBuilder& b, float width) noexcept {
    if (!g_app.account_ui) return;
    auto& p = *page;
    p.media_count = 0;
    guild_content_page_drawn(p);
    b.node().gap = 24;
    if (p.phase == Phase::loading) {
        b.leaf(UiStoreKind::spinner).flags = ui_store_center;
        return;
    }
    if (p.phase != Phase::ready) {
        auto& column = b.open(UiStoreKind::column);
        column.gap = 12;
        column.pad_y = 48;
        b.text("The Server Guide could not be loaded.", UiStoreType::body_bold, UiStoreInk::strong,
               ui_store_center | ui_store_wrap);
        auto& line = b.row(0);
        line.flags = ui_store_center | ui_store_justify;
        b.button("Try Again", UiStoreButton::secondary, action_retry);
        b.close();
        b.close();
        return;
    }
    welcome(b);
    const auto& g = p.guide;
    if (g.action_count) {
        auto& column = b.open(UiStoreKind::column);
        column.gap = 12;
        actions(b, width);
        b.close();
    }
    if (g.resource_count) {
        auto& column = b.open(UiStoreKind::column);
        column.gap = 12;
        b.text("Resources", UiStoreType::body_bold, UiStoreInk::strong);
        auto& plate = b.open(UiStoreKind::card);
        plate.flags = ui_store_clip;
        for (u32 i = 0; i < g.resource_count; ++i)
            item_row(b, g.action_count + i, i + 1 == g.resource_count);
        b.close();
        b.close();
    }
}

void request() noexcept {
    auto& p = *page;
    p.phase = Phase::loading;
    p.progress = false;
    enqueue(GuildCommunityOperation::guide_get, p.guild_id);
    enqueue(GuildCommunityOperation::guide_progress, p.guild_id);
}

// An item opens its channel: a voice channel joins, a forum shows its posts, any other channel shows. A viewing action
// is done as it opens, as the official client marks it.
void activate(u32 action, const UiRect&) noexcept {
    auto& p = *page;
    if (action == action_retry) {
        request();
    } else if (action >= action_item && action - action_item < p.guide.action_count + p.guide.resource_count) {
        const u32 index = action - action_item;
        auto& it = const_cast<GuildGuideItem&>(item(index));
        const auto* c = chat_state_store_find_channel(state(), it.channel_id);
        if (!c) return;
        if (index < p.guide.action_count && !it.chat && !it.completed &&
            enqueue(GuildCommunityOperation::guide_complete, p.guild_id, it.channel_id))
            it.completed = true;
        if (c->type == 2 || c->type == 13) application_voice_join(c->guild_id, c->id);
        else if (c->type == 15 || c->type == 16) application_thread_browser_open(c->id);
        else application_navigate_known_message(c->id, 0);
        return;
    }
    application_content_page_invalidate();
}

const UiSettingsAvatarMedia* media(u32 slot) noexcept {
    return slot && slot <= page->media_count ? &page->media[slot - 1] : nullptr;
}

bool stale() noexcept { return guild_content_page_stale(*page); }

#if defined(MAICORD_TOUCH_SHELL)
constexpr float kPagePadding = 16;
#else
constexpr float kPagePadding = 32;
#endif
// The official client's guide is a narrow column.
constexpr ContentPageOwner kGuidePage{kNavigationGuideRowId, build, activate, media, stale, 720, kPagePadding};

bool ensure_page() noexcept {
    if (!page && !(page = owner_allocate<Page>())) return false;
    if (page->account_scope != g_app.plugin_account_scope_serial || page->profile_id != g_app.account.status.profile_id) {
        reset_value(&page->known_ids);
        reset_value(&page->known);
        page->guild_id = 0;
        page->account_scope = g_app.plugin_account_scope_serial;
        page->profile_id = g_app.account.status.profile_id;
    }
    return true;
}
} // namespace

namespace community_detail {
void guide_response(GuildCommunityOperation op, u64 guild_id, u64 channel_id, bool ok, Utf8View body) noexcept {
    if (!page) return;
    auto& p = *page;
    const bool mine = p.guild_id == guild_id;
    if (op == GuildCommunityOperation::guide_get) {
        // The row's own read keeps the guide only while the page is not showing another.
        const bool current = mine || application_content_page() != &kGuidePage;
        static GuildGuide scratch;
        GuildGuide& target = current ? p.guide : scratch;
        const bool decoded = ok && guild_guide_decode(body, json_scratch(), &target);
        remember(guild_id, decoded && target.enabled ? Known::enabled : Known::disabled);
        if (current) {
            p.guild_id = guild_id;
            p.phase = decoded ? Phase::ready : Phase::failed;
            p.progress = false;
        }
        synchronize_navigation_view();
    } else if (op == GuildCommunityOperation::guide_progress && mine && p.phase == Phase::ready) {
        p.progress = ok && guild_guide_decode_progress(body, json_scratch(), &p.guide);
    } else if (op == GuildCommunityOperation::guide_complete && mine && !ok) {
        for (u32 i = 0; i < p.guide.action_count; ++i)
            if (p.guide.actions[i].channel_id == channel_id) p.guide.actions[i].completed = false;
    }
    if (mine) application_content_page_invalidate();
}
void guide_release() noexcept {
    if (application_content_page() == &kGuidePage) application_content_page_close();
    owner_release(page);
}
} // namespace community_detail

void application_guild_guide_navigation(NavigationView* view) noexcept {
    const auto& s = state();
    const u64 guild_id = s.home_selected ? 0 : s.selected_guild_id;
    const auto* g = guild_id ? guild(guild_id) : nullptr;
    bool shown = false;
    if (g && !g->unavailable && (g->upload_features & guild_record_onboarding) && application_account_available() &&
        ensure_page()) {
        Known* k = known(guild_id);
        if (!k) {
            // The first time a server with onboarding shows this session, ask whether it has a guide.
            remember(guild_id, Known::asked);
            if (!enqueue(GuildCommunityOperation::guide_get, guild_id)) remember(guild_id, Known::unknown);
        }
        shown = k && *k == Known::enabled;
    }
    if (shown != view->guide_row) {
        view->guide_row = shown;
        ++view->events_revision;
    }
}

bool application_guild_guide_open(u64 guild_id) noexcept {
    if (!guild(guild_id) || !application_account_available() || !g_app.renderer_ready || !ensure_page())
        return false;
    application_guild_hub_forget(guild_id);
    application_guild_channels_roles_forget(guild_id);
    if (state().home_selected || state().selected_guild_id != guild_id)
        return select_content_guild(guild_id);
    auto& p = *page;
    if (application_content_page() == &kGuidePage && p.guild_id == guild_id) return true;
    p.guild_id = guild_id;
    request();
    return application_content_page_open(&kGuidePage);
}
} // namespace maicord::app_detail
