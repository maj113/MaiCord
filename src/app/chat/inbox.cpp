#include "../shell/overlay_input.hpp"
#include "../shell/input.hpp"
#include "../shell/window_events.hpp"
#include "inbox.hpp"
#include "../shell/cursor.hpp"
#include "../account/account_presentation.hpp"
#include "composer/text_input.hpp"
#include "../shell/content_input.hpp"
#include "read_state.hpp"
#include "scoped_read.hpp"
#include "../shell/scrolling.hpp"
#include "../shell/panel_cover.hpp"
#include "../shell/state.hpp"
#include "../account/account_access.hpp"
#include "maicord/protocol/messages/card_excerpt.hpp"
#include "maicord/protocol/user/guild_settings.hpp"
#include "maicord/ui/text/timestamp_format.hpp"
#include "maicord/ui/chat/inbox_scene.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/utf.hpp"
#include "messages/history_decode.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "for_later.hpp"
#endif

#include "maicord/platform/window/key.hpp"

namespace maicord::app_detail {
namespace {
constexpr u32 kMentionCapacity = 200;
constexpr u32 kUnreadCapacity = kUiInboxMaximumRows;
struct MentionRow {
    u64 message_id, channel_id, guild_id, author_id;
    char author[128], excerpt[480], detail[192], time[64];
    u16 author_bytes, excerpt_bytes, detail_bytes, time_bytes;
    // Copied from the decoded page: the response body is transient.
    char avatar[kGatewayMessageAvatarHashMaximumBytes];
    u8 avatar_bytes;
};
struct UnreadRow {
    UiInboxRowKind kind;
    u64 guild_id, channel_id;
    u32 mentions;
    char title[160];
    u16 title_bytes;
    bool muted;
};
struct Inbox {
    UiInboxScene scene;
    UiInboxSource source;
    UiInboxContent content;
    MentionRow mentions[kMentionCapacity];
    UnreadRow unreads[kUnreadCapacity];
    GatewayMessageEvent decoded[kMentionsPageLimit];
    MentionsQuery submitted;
    UiInboxTarget pressed;
    u64 account_scope, request_id, retry_at, unread_key, opens;
    u32 mention_count, unread_count, revision;
    float thumb_grab;
    u8 attempts;
    bool open, queued, has_more, failed, loaded, captured, this_server, everyone, roles, cancelled;
    // The thumb drag owns the capture until release, even outside the panel.
    bool thumb_dragging;
#if defined(MAICORD_TOUCH_SHELL)
    // The last press, where a For Later card's options open.
    float press_x, press_y;
#endif
    UiInboxTab tab;
};
Inbox* inbox;
// Kept while the popout's storage is released between opens: preferences, the
// open count (it keys the entrance motion) and the unreads scroll position.
struct InboxRetained {
    u64 account_scope, opens;
    float scroll_dips;
    UiInboxTab tab;
    bool this_server, everyone, roles, valid;
} retained;

bool front() noexcept { return g_app.account_ui && !g_app.login.visible && application_panel_uncovered(); }
inline u64 server_filter() noexcept {
    const auto& state = g_app.account_ui->chat_state;
    return !state.home_selected ? state.selected_guild_id : 0;
}
void append(char* output, u32 capacity, u32& used, const Utf8View& text) noexcept {
    used += utf8_copy_truncated(output + used, capacity - used, text);
}
void store_mentions(u32 count) noexcept {
    auto& ui = *g_app.account_ui;
    const u64 now = clock_unix_milliseconds() / 1000;
    for (u32 i = 0; i < count && inbox->mention_count < kMentionCapacity; ++i) {
        const auto& message = inbox->decoded[i];
        bool duplicate = false;
        for (u32 k = 0; k < inbox->mention_count && !duplicate; ++k)
            duplicate = inbox->mentions[k].message_id == message.id;
        if (duplicate) continue;
        // Every field that resolve reads is written below; the text arrays are read only up to their lengths.
        auto& row = inbox->mentions[inbox->mention_count++];
        row.message_id = message.id;
        row.channel_id = message.channel_id;
        row.author_id = message.author_id;
        const auto* user = user_store_find(ui.user_store, message.author_id);
        {
            // The user cache may hold a newer hash than this page.
            const Utf8View hash =
                user && user->avatar_hash_bytes ? user_store_avatar_hash(*user) : message.author_avatar_hash;
            row.avatar_bytes = 0;
            if (hash.bytes <= sizeof(row.avatar) && user_avatar_variant(hash)) {
                copy_bytes(row.avatar, hash.data, hash.bytes);
                row.avatar_bytes = static_cast<u8>(hash.bytes);
            }
        }
        const auto* channel = chat_state_store_find_channel(ui.chat_state, message.channel_id);
        row.guild_id = channel ? channel->guild_id : 0;
        u32 used = 0;
        const Utf8View author = user ? user_store_name(ui.user_store, *user) : message.author_name;
        append(row.author, sizeof(row.author), used, author.bytes ? author : utf8_literal("Unknown user"));
        row.author_bytes = static_cast<u16>(used);
        char raw[kMessageCardExcerptMaximumBytes];
        const auto card = message_card_excerpt({message.content, message.snapshot.present ? message.snapshot.content : Utf8View{},
                                                message.snapshot.present, true, message.attachments.count,
                                                message.embeds.count, message.stickers.count, message.components.count},
                                               {raw, sizeof(raw)});
        MentionScope scope{&message, row.guild_id};
        row.excerpt_bytes = static_cast<u16>(message_markdown_mention_text(
            {raw, card.bytes}, application_mention_name, &scope, {row.excerpt, sizeof(row.excerpt)}));
        used = 0;
        if (channel) {
            if (!channel_is_private(channel->type))
                append(row.detail, sizeof(row.detail), used, utf8_literal("#"));
            char storage[160];
            append(row.detail, sizeof(row.detail), used,
                   channel_is_private(channel->type)
                       ? private_channel_title(ui.chat_state, &ui.user_store, *channel, {storage, sizeof(storage)})
                       : chat_state_store_channel_name(ui.chat_state, *channel));
            if (const auto* guild = channel->guild_id ? chat_state_store_find_guild(ui.chat_state, channel->guild_id)
                                                      : nullptr) {
                append(row.detail, sizeof(row.detail), used, utf8_literal(" · "));
                append(row.detail, sizeof(row.detail), used, chat_state_store_guild_name(ui.chat_state, *guild));
            }
        } else append(row.detail, sizeof(row.detail), used, utf8_literal("Unavailable channel"));
        row.detail_bytes = static_cast<u16>(used);
#if defined(MAICORD_TOUCH_SHELL)
        // The Notifications page shows the age as Discord's mobile app does ("16m", "2h", "3d").
        if (inbox->scene.page) {
            const Utf8View age = ui_compact_age(now - minimum(now, message.timestamp_ms / 1000), {row.time, sizeof(row.time)});
            row.time_bytes = static_cast<u16>(age.bytes);
            continue;
        }
#endif
        const auto time = format_timestamp_local(message.timestamp_ms / 1000, 'R', now,
                                                         {row.time, sizeof(row.time)});
        row.time_bytes = time.ok ? static_cast<u16>(time.bytes) : 0;
    }
}
u64 unread_key() noexcept {
    const auto& s = g_app.account_ui->chat_state;
    return (static_cast<u64>(s.activity_mutations) << 32) ^ s.channel_mutations ^
           (static_cast<u64>(s.guild_mutations) << 16);
}
bool push_unread(const UnreadRow& row) noexcept {
    if (inbox->unread_count == kUnreadCapacity) return false;
    inbox->unreads[inbox->unread_count++] = row;
    return true;
}
void title(UnreadRow& row, const Utf8View& text) noexcept {
    u32 used = 0;
    append(row.title, sizeof(row.title), used, text);
    row.title_bytes = static_cast<u16>(used);
}
// Conversations lead the unreads, newest first, as in the official inbox:
// unmuted ones holding a mention count (every message counts there).
inline void build_conversation_unreads() noexcept {
    auto& s = g_app.account_ui->chat_state;
    const ChannelRecord* rows[kUnreadCapacity - 1];
    u32 count = 0;
    for (auto* listed = chat_state_store_first_guild_channel(s, 0); listed;
         listed = chat_state_store_next_guild_channel(s, *listed)) {
        const auto& c = *listed;
        if (!channel_is_private(c.type) || !c.mention_count || c.notification_muted ||
            !chat_state_store_channel_visible(s, c))
            continue;
        if (s.private_channels)
            if (const auto* metadata = private_channel_store_find(*s.private_channels, c.id);
                metadata && private_channel_is_request(*metadata))
                continue;
        u32 at = count;
        while (at && rows[at - 1]->last_message_id < c.last_message_id) --at;
        if (at >= kUnreadCapacity - 1) continue;
        for (u32 i = minimum(count, kUnreadCapacity - 2); i > at; --i) rows[i] = rows[i - 1];
        rows[at] = &c;
        count = minimum(count + 1, kUnreadCapacity - 1);
    }
    if (!count) return;
    UnreadRow header{UiInboxRowKind::group, ~u64{0}, 0};
    title(header, utf8_literal("Direct messages"));
    if (!push_unread(header)) return;
    for (u32 i = 0; i < count; ++i) {
        UnreadRow row{UiInboxRowKind::channel, 0, rows[i]->id, rows[i]->mention_count};
        char storage[160];
        const auto name = private_channel_title(s, &g_app.account_ui->user_store, *rows[i], {storage, sizeof(storage)});
        title(row, name.bytes ? name : utf8_literal("Conversation"));
        if (!push_unread(row)) return;
    }
}
void build_unreads() noexcept {
    auto& s = g_app.account_ui->chat_state;
    inbox->unread_count = 0;
    inbox->unread_key = unread_key();
    const auto channels = [&](const GuildRecord& guild) noexcept {
        const u64 guild_id = guild.id;
        u32 added = 0;
        for (auto* listed = chat_state_store_first_guild_channel(s, guild_id); listed;
             listed = chat_state_store_next_guild_channel(s, *listed)) {
            const auto& c = *listed;
            if (c.guild_id != guild_id || channel_is_private(c.type) || !chat_state_store_channel_unread(s, c))
                continue;
            if (!added) {
                UnreadRow header{UiInboxRowKind::group, guild_id, 0};
                title(header, chat_state_store_guild_name(s, guild));
                if (!push_unread(header)) return;
            }
            UnreadRow row{UiInboxRowKind::channel, guild_id, c.id, c.mention_count};
            const auto name = chat_state_store_channel_name(s, c);
            title(row, name.bytes ? name : utf8_literal("Conversation"));
            row.muted = c.notification_dimmed;
            if (!push_unread(row)) return;
            ++added;
        }
    };
    build_conversation_unreads();
    for (u32 order = 0; order < s.guild_count; ++order) {
        const u16 slot = s.guild_order[order];
        if (slot < s.guild_capacity && !s.guilds[slot].unavailable && s.guilds[slot].unread_channels)
            channels(s.guilds[slot]);
    }
    ++inbox->revision;
}
bool resolve(void* context, u32 index, UiInboxRow* output) noexcept {
    auto& value = *static_cast<Inbox*>(context);
#if defined(MAICORD_TOUCH_SHELL)
    if (value.tab == UiInboxTab::bookmarks || value.tab == UiInboxTab::reminders)
        return application_for_later_row(value.tab == UiInboxTab::bookmarks, index, output);
    // The touch shell's Notifications page is one feed: the unread channels follow the mentions.
    const bool after = value.scene.page && value.tab == UiInboxTab::mentions && index >= value.mention_count;
    if (after) index -= value.mention_count;
    if (value.tab == UiInboxTab::mentions && !after) {
#else
    if (value.tab == UiInboxTab::mentions) {
#endif
        if (index >= value.mention_count) return false;
        const auto& row = value.mentions[index];
        *output = {UiInboxRowKind::mention, row.message_id, row.channel_id, row.guild_id,
                   {row.author, row.author_bytes}, {row.detail, row.detail_bytes}, {row.excerpt, row.excerpt_bytes},
                   {row.time, row.time_bytes}};
        output->author_id = row.author_id;
        output->avatar_hash = {row.avatar, row.avatar_bytes};
        return true;
    }
    if (index >= value.unread_count) return false;
    const auto& row = value.unreads[index];
    *output = {row.kind, row.kind == UiInboxRowKind::group ? row.guild_id : row.channel_id, row.channel_id,
               row.guild_id, {row.title, row.title_bytes}, {}, {}, {}, row.mentions, row.muted};
    return true;
}
Inbox* ensure() noexcept {
    if (!inbox) {
        inbox = static_cast<Inbox*>(commit_pages(sizeof(Inbox)));
        if (!inbox) return nullptr;
        inbox->everyone = inbox->roles = true;
        inbox->source = {inbox, 0, 1, resolve};
        if (retained.valid) {
            inbox->account_scope = retained.account_scope;
            inbox->opens = retained.opens;
            inbox->tab = retained.tab;
            inbox->this_server = retained.this_server;
            inbox->everyone = retained.everyone;
            inbox->roles = retained.roles;
        }
    }
    return inbox;
}
void cancel_request() noexcept {
    if (inbox->request_id && !inbox->cancelled && g_app.account.instance) {
        account_module_mentions(g_app.account.instance, nullptr, inbox->request_id);
        inbox->cancelled = true;
    }
}
// Queues the next mentions page.
void queue_page() noexcept {
    inbox->queued = true;
    inbox->attempts = 0;
    ++inbox->revision;
}
void restart_mentions() noexcept {
    cancel_request();
    inbox->mention_count = 0;
    inbox->has_more = inbox->failed = inbox->loaded = false;
    inbox->retry_at = 0;
    queue_page();
}
void release_capture() noexcept {
    reset_value(&inbox->pressed);
    const bool captured = inbox->captured || inbox->thumb_dragging;
    inbox->captured = false;
    inbox->thumb_dragging = false;
    if (captured) application_release_capture();
}
bool repaint() noexcept { return application_inbox_synchronize() && refresh_account_frame(); }
#if defined(MAICORD_TOUCH_SHELL)
void show_for_later(bool bookmarks) noexcept {
    inbox->tab = bookmarks ? UiInboxTab::bookmarks : UiInboxTab::reminders;
    application_for_later_list(true, bookmarks);
    ++inbox->revision;
}
// The Notifications page's list scrolled near its end asks for its next page (ui_inbox_scene_wants_more): the
// bookmarks' from their store, the mentions' as Load more does.
void load_near_end() noexcept {
    if (!ui_inbox_scene_wants_more(inbox->scene)) return;
    if (inbox->tab == UiInboxTab::bookmarks) application_for_later_load_more();
    else if (!inbox->request_id) queue_page();
}
#endif
bool activate(UiInboxTarget target) noexcept {
    auto& value = *inbox;
#if defined(MAICORD_TOUCH_SHELL)
    if (value.tab == UiInboxTab::bookmarks || value.tab == UiInboxTab::reminders) {
        switch (target.action) {
        case UiInboxAction::tab_bookmarks:
        case UiInboxAction::tab_reminders:
            show_for_later(target.action == UiInboxAction::tab_bookmarks);
            return repaint();
        case UiInboxAction::options:
            return application_for_later_options(target.channel_id, target.id,
                                                 {value.press_x, value.press_y, value.press_x + 1, value.press_y + 1});
        case UiInboxAction::load_more:
        case UiInboxAction::retry:
            application_for_later_load_more();
            return repaint();
        default: break;
        }
    }
#endif
    switch (target.action) {
    case UiInboxAction::close:
        application_inbox_close();
        return refresh_account_frame();
    case UiInboxAction::tab_mentions:
    case UiInboxAction::tab_unreads:
        value.tab = target.action == UiInboxAction::tab_mentions ? UiInboxTab::mentions : UiInboxTab::unreads;
        if (value.tab == UiInboxTab::unreads) build_unreads();
        else if (!value.loaded && !value.request_id) restart_mentions();
        ++value.revision;
        break;
    case UiInboxAction::filter_server:
        value.this_server = !value.this_server;
        restart_mentions();
        break;
    case UiInboxAction::filter_everyone:
        value.everyone = !value.everyone;
        restart_mentions();
        break;
    case UiInboxAction::filter_roles:
        value.roles = !value.roles;
        restart_mentions();
        break;
    case UiInboxAction::load_more:
        if (value.has_more && !value.request_id) queue_page();
        break;
    case UiInboxAction::retry:
        value.failed = false;
        queue_page();
        break;
    case UiInboxAction::jump:
        application_inbox_close();
        return application_navigate_known_message(target.channel_id, target.id);
    case UiInboxAction::open_channel:
        application_inbox_close();
        return application_navigate_known_message(target.channel_id, 0);
    case UiInboxAction::mark_channel:
        application_read_state_mark(target.id, true);
        build_unreads();
        break;
    case UiInboxAction::mark_guild:
        if (target.id == ~u64{0}) {
            for (u32 i = 0; i < value.unread_count; ++i)
                if (value.unreads[i].kind == UiInboxRowKind::channel && !value.unreads[i].guild_id)
                    application_read_state_mark(value.unreads[i].channel_id, true);
        } else {
            ApplicationScopedReadTicket ticket{};
            if (application_scoped_read_capture(ReadScopeKind::guild, target.id, &ticket))
                application_scoped_read_begin(ticket);
        }
        build_unreads();
        break;
    default: return true;
    }
    return repaint();
}
}

bool application_inbox_available() noexcept {
    return g_app.account_ui && !g_app.login.visible && g_app.account_ui->chat_state.self_user_id &&
           g_app.plugin_account_scope_serial;
}
bool application_inbox_active() noexcept { return inbox && inbox->open; }
bool application_inbox_toggle() noexcept {
    if (application_inbox_active()) {
        application_inbox_close();
        return refresh_account_frame();
    }
    if (!application_inbox_available() || !ensure()) return false;
    auto& value = *inbox;
    if (value.account_scope != g_app.plugin_account_scope_serial) {
        const UiInboxSource source = value.source;
        cancel_request();
        ui_inbox_scene_release(&value.scene);
        clear_bytes(&value, sizeof(value));
        value.source = source;
        value.everyone = value.roles = true;
        value.account_scope = g_app.plugin_account_scope_serial;
    }
    application_composer_text_input_suspend();
    g_app.message_composer.focused = false;
    value.open = true;
    ++value.opens;
#if defined(MAICORD_TOUCH_SHELL)
    if (value.tab == UiInboxTab::bookmarks || value.tab == UiInboxTab::reminders)
        value.tab = UiInboxTab::mentions;
#endif
    // Mentions reload on each open, as the client's popout refetches.
    if (value.tab == UiInboxTab::mentions) restart_mentions();
    else build_unreads();
    if (!repaint()) return false;
    if (retained.valid) {
        // Reapplied after the first layout bounds it; a reloading mentions list clamps to the top.
        if (retained.scroll_dips > 0 && ui_inbox_scene_scroll(&value.scene, retained.scroll_dips) && g_app.window)
            application_request_frame();
        retained.valid = false;
    }
    g_app.context_focus = &value.scene.widgets;
    ui_inbox_scene_focus(&value.scene, {value.tab == UiInboxTab::mentions ? UiInboxAction::tab_mentions
                                                                          : UiInboxAction::tab_unreads});
    return true;
}
void application_inbox_close() noexcept {
    g_app.renderer.inbox_scene = nullptr;
    if (!inbox) return;
    inbox->open = false;
#if defined(MAICORD_TOUCH_SHELL)
    if (inbox->tab == UiInboxTab::bookmarks || inbox->tab == UiInboxTab::reminders)
        application_for_later_list(false, false);
#endif
    release_capture();
    if (g_app.context_focus == &inbox->scene.widgets) g_app.context_focus = nullptr;
    application_request_frame();
}
void application_inbox_trim() noexcept {
    if (!inbox || inbox->open || inbox->request_id || inbox->captured || inbox->thumb_dragging) return;
    retained = {inbox->account_scope, inbox->opens, inbox->scene.scroll_dips, inbox->tab,
                inbox->this_server, inbox->everyone, inbox->roles, true};
    ui_inbox_scene_release(&inbox->scene);
    pages_release(inbox);
    inbox = nullptr;
}
void application_inbox_release() noexcept {
    reset_value(&retained);
    application_inbox_close();
    if (!inbox) return;
    cancel_request();
    ui_inbox_scene_release(&inbox->scene);
    pages_release(inbox);
    inbox = nullptr;
}
bool application_inbox_synchronize() noexcept {
    if (!inbox || !inbox->open) {
        g_app.renderer.inbox_scene = nullptr;
        return true;
    }
    auto& value = *inbox;
    if (!application_inbox_available() || value.account_scope != g_app.plugin_account_scope_serial) {
        application_inbox_close();
        return true;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's Notifications page holds the inbox under its header (a wide window keeps the popout): its one
    // feed is the mentions, then the unread channels.
    value.scene.page = ui_scene_touch_page(g_app.shell_scene) == UiTouchPage::notifications;
    const bool saved = value.tab == UiInboxTab::bookmarks || value.tab == UiInboxTab::reminders;
    if (value.scene.page ? value.tab == UiInboxTab::unreads : saved) {
        if (saved) application_for_later_list(false, false);
        value.tab = UiInboxTab::mentions;
        restart_mentions();
    }
    if ((value.tab == UiInboxTab::unreads || value.scene.page) && value.unread_key != unread_key())
        build_unreads();
#else
    if (value.tab == UiInboxTab::unreads && value.unread_key != unread_key()) build_unreads();
#endif
    const bool server = server_filter() != 0;
    if (value.this_server && !server) {
        value.this_server = false;
        restart_mentions();
    }
    value.source.count = value.tab == UiInboxTab::mentions ? value.mention_count : value.unread_count;
#if defined(MAICORD_TOUCH_SHELL)
    if (value.scene.page)
        value.source.count = minimum(kUiInboxMaximumRows, value.mention_count + value.unread_count);
#endif
    value.source.revision = value.revision;
#if defined(MAICORD_TOUCH_SHELL)
    if (value.tab == UiInboxTab::bookmarks || value.tab == UiInboxTab::reminders) {
        const bool bookmarks = value.tab == UiInboxTab::bookmarks;
        value.source.count = minimum(kUiInboxMaximumRows, application_for_later_count(bookmarks));
        value.source.revision = value.revision + application_for_later_revision();
        value.content = {{},
                         value.source.revision,
                         value.tab,
                         application_for_later_phase(bookmarks),
                         false,
                         false,
                         true,
                         true,
                         bookmarks && application_for_later_has_more(),
                         bookmarks && application_for_later_loading_more()};
        if (!ui_inbox_scene_update(&value.scene, &value.source, &value.content,
                                   ui_scene_touch_page_body(g_app.shell_scene)))
            return false;
        g_app.renderer.inbox_scene = front() ? &value.scene : nullptr;
        load_near_end();
        return true;
    }
#endif
    const bool loading = value.queued || value.request_id, connected = application_account_connected();
    value.content = {value.failed ? utf8_literal("Check your connection and try again.")
                     : !connected  ? utf8_literal("Your inbox loads when MaiCord is connected.")
                                   : Utf8View{},
                     value.revision,
                     value.tab,
                     value.tab == UiInboxTab::unreads ? UiInboxPhase::ready
                     : value.failed                   ? UiInboxPhase::failed
                     : value.loaded || !connected     ? UiInboxPhase::ready
                                                      : UiInboxPhase::loading,
                     value.this_server,
                     server,
                     value.everyone,
                     value.roles,
                     value.has_more,
                     loading && value.mention_count != 0};
    auto viewport = ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::content);
    viewport.top = ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::title_bar).bottom;
    viewport.right = static_cast<float>(g_app.renderer.width) * 96.f / maximum(g_app.renderer.dpi, 1u);
#if defined(MAICORD_TOUCH_SHELL)
    if (value.scene.page) viewport = ui_scene_touch_page_body(g_app.shell_scene);
#endif
    if (!ui_inbox_scene_update(&value.scene, &value.source, &value.content, viewport)) return false;
    g_app.renderer.inbox_scene = front() ? &value.scene : nullptr;
#if defined(MAICORD_TOUCH_SHELL)
    load_near_end();
#endif
    return true;
}
bool application_inbox_pending(u64 now_ms) noexcept {
    return inbox && inbox->open && inbox->queued && !inbox->request_id && application_account_connected() &&
           (!inbox->retry_at || inbox->retry_at <= now_ms) &&
           inbox->account_scope == g_app.plugin_account_scope_serial;
}
bool application_inbox_submit(u64 request_id, u64 now_ms) noexcept {
    if (!request_id || !application_inbox_pending(now_ms)) return false;
    auto& value = *inbox;
    const u64 oldest = value.mention_count ? value.mentions[value.mention_count - 1].message_id : 0;
    value.submitted = {oldest, value.this_server ? server_filter() : 0, kMentionsPageLimit, value.roles,
                       value.everyone};
    const auto submitted = account_module_mentions(g_app.account.instance, &value.submitted, request_id);
    if (submit_busy(submitted, value.retry_at, now_ms, 50)) return false;
    value.queued = false;
    if (!submitted.ok()) {
        value.failed = true;
        repaint();
        return false;
    }
    value.request_id = request_id;
    value.cancelled = false;
    ++value.attempts;
    repaint();
    return true;
}
bool application_inbox_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!inbox || !inbox->request_id || response.request_id != inbox->request_id) return false;
    auto& value = *inbox;
    value.request_id = 0;
    if (value.cancelled) {
        value.cancelled = false;
        return true;
    }
    if (response.transport_ok() && response.rate_limited && response.status_code == 429 &&
        response.retry_at_ms != 0 && value.attempts < 3) {
        value.queued = true;
        value.retry_at = response.retry_at_ms;
        return true;
    }
    bool ok = response.transport_ok() && response.status_code == 200 && g_app.account_ui;
    if (ok) {
        MessageHistoryDecodeScratch scratch;
        ok = application_message_decode_scratch(*g_app.account_ui, &scratch, body);
        const auto decoded = ok ? decode_message_mentions_page(body, scratch.page_structurals,
                                                               scratch.maximum_depth, scratch.content,
                                                               {value.decoded, kMentionsPageLimit},
                                                               scratch.mention_users)
                                : MessageHistoryDecodeResult{};
        ok = ok && decoded.ok();
        if (ok) {
            store_mentions(decoded.page.count);
            value.has_more = mentions_has_more(decoded.page.count, value.submitted.limit) &&
                             value.mention_count < kMentionCapacity;
            value.loaded = true;
        }
    }
    if (!ok) {
        log_u64(LogLevel::warning, "inbox", "mentions_response_status", response.status_code);
        value.failed = true;
    }
    ++value.revision;
    return repaint();
}
u64 application_inbox_opens() noexcept {
    return inbox ? inbox->opens : retained.valid ? retained.opens : 0;
}
#if defined(MAICORD_TOUCH_SHELL)
bool application_inbox_for_later(bool bookmarks) noexcept {
    if (!application_inbox_active()) return false;
    show_for_later(bookmarks);
    return repaint();
}
bool application_inbox_for_later_shown() noexcept {
    return application_inbox_active() &&
           (inbox->tab == UiInboxTab::bookmarks || inbox->tab == UiInboxTab::reminders);
}
void application_inbox_recent_activity() noexcept {
    if (!application_inbox_for_later_shown()) return;
    application_for_later_list(false, false);
    inbox->tab = UiInboxTab::mentions;
    restart_mentions();
    repaint();
}
#endif
u64 application_inbox_next_wake() noexcept {
    return inbox && inbox->open && inbox->queued && !inbox->request_id && application_account_connected()
               ? (inbox->retry_at ? inbox->retry_at : 1)
               : 0;
}
bool application_inbox_scroll_range(UiScrollRange* output) noexcept {
    if (!application_inbox_active() || !front()) return false;
    *output = {inbox->scene.body, inbox->scene.scroll_dips, ui_inbox_scene_scroll_maximum(inbox->scene), 40., 1., 0.,
               inbox->revision};
    return true;
}
// A scroll moves only the popout's retained rows: its text suffix is rebuilt
// from the scene revision at present, never by a forced account refresh.
bool application_inbox_scroll_to(double offset) noexcept {
    return application_inbox_active() && ui_inbox_scene_scroll(&inbox->scene, static_cast<float>(offset)) &&
           (!g_app.window || application_request_frame() != FALSE);
}
bool application_inbox_window_event(const WindowEvent& event) noexcept {
    if (!g_app.account_ui || g_app.login.visible) return false;
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        // The open popout owns its panel; elsewhere the shell resolves as usual.
        UiPoint point{};
        if (!application_inbox_active() || !front() ||
            !client_cursor_dip(event, &point) ||
            !ui_inbox_scene_contains(inbox->scene, point.x, point.y))
            return false;
        application_set_cursor(ui_inbox_scene_cursor(inbox->scene, point.x, point.y));
        return true;
    }
    if (event.type != EventType::capture_lost && event.type != EventType::cancel_input && !input_pointer(event))
        return false;
    float x = 0, y = 0;
    if (event.type == EventType::wheel) {
        const UiPoint wheel = client_wheel_dip(event);
        x = wheel.x;
        y = wheel.y;
    } else if (input_pointer(event)) {
        x = client_dip_x(event);
        y = client_dip_y(event);
    }
    const bool header = front() && ui_rect_contains(ui_scene_header_geometry(g_app.shell_scene).inbox, x, y);
    if (input_press(event) && header) {
        if (!ensure()) return true;
        inbox->pressed = {UiInboxAction::none, ~u64{0}};
        inbox->captured = true;
        window_capture_pointer(g_app.window);
        return true;
    }
    if (!inbox) return false;
    if (event.type == EventType::capture_lost || event.type == EventType::cancel_input) {
        if (inbox->captured || inbox->thumb_dragging) release_capture();
        return false;
    }
    if (inbox->thumb_dragging) {
        if (event.type == EventType::pointer_move) {
            if (!input_held(event) || !application_inbox_active()) {
                release_capture();
                application_request_frame();
                return true;
            }
            const auto geometry = ui_inbox_scene_scrollbar(inbox->scene);
            if (geometry.visible)
                application_inbox_scroll_to(ui_scrollbar_scroll_from_pointer(geometry, y, inbox->thumb_grab));
            return true;
        }
        if (input_release(event)) {
            release_capture();
            application_request_frame();
            return true;
        }
    }
    const bool inside = application_inbox_active() && front() && ui_inbox_scene_contains(inbox->scene, x, y);
    if (input_release(event) && inbox->captured) {
        const auto pressed = inbox->pressed;
        const auto hit = inside ? ui_inbox_scene_hit_test(inbox->scene, x, y) : UiInboxTarget{};
        release_capture();
        if (pressed.id == ~u64{0} && pressed.action == UiInboxAction::none) {
            if (header) application_inbox_toggle();
            return true;
        }
        if (ui_inbox_target_equal(pressed, hit) && hit.action != UiInboxAction::none) activate(hit);
        return true;
    }
    if (!application_inbox_active() || !front()) return false;
    if (!inside) {
        // Popouts close on an outside click, letting the click through.
        if (input_press(event) || input_press(event, PointerButton::right)) {
            application_inbox_close();
            refresh_account_frame();
        } else if (event.type == EventType::pointer_move) {
            bool changed = false;
            ui_inbox_scene_set_hover(&inbox->scene, -1.f, -1.f, &changed);
            if (changed) application_request_frame();
        }
        return false;
    }
    if (input_vertical_wheel(event)) {
        handle_scroll_wheel(event);
        return true;
    }
    const auto scrollbar = ui_inbox_scene_scrollbar(inbox->scene);
    if (event.type == EventType::pointer_move) {
        // The covered timeline must not keep its hover-only scrollbar lit.
        update_scrollbar_hover(x, y);
        bool changed = false;
        ui_inbox_scene_set_hover(&inbox->scene, x, y, &changed);
        if (changed) application_request_frame();
        return true;
    }
    if (input_press(event) && ui_scrollbar_track_hit(scrollbar, x, y)) {
        ui_scroll_host_cancel(&g_app.scroll_host);
        inbox->thumb_grab = ui_scrollbar_thumb_hit(scrollbar, x, y) ? y - scrollbar.thumb.top
                                                                    : ui_rect_height(scrollbar.thumb) * .5f;
        inbox->thumb_dragging = true;
        window_capture_pointer(g_app.window);
        application_inbox_scroll_to(ui_scrollbar_scroll_from_pointer(scrollbar, y, inbox->thumb_grab));
        application_request_frame();
        return true;
    }
    if (input_press(event)) {
        inbox->pressed = ui_inbox_scene_hit_test(inbox->scene, x, y);
#if defined(MAICORD_TOUCH_SHELL)
        inbox->press_x = x;
        inbox->press_y = y;
#endif
        if (inbox->pressed.action != UiInboxAction::none)
            ui_inbox_scene_focus(&inbox->scene, inbox->pressed);
        inbox->captured = true;
        g_app.context_focus = &inbox->scene.widgets;
        window_focus(g_app.window);
        window_capture_pointer(g_app.window);
        application_request_frame();
        return true;
    }
    return input_double(event) || input_press(event, PointerButton::right) ||
           input_release(event, PointerButton::right) || input_press(event, PointerButton::middle) ||
           input_release(event, PointerButton::middle);
}
bool application_inbox_input(UiInputKind kind, u32 code, bool repeated) noexcept {
    if (!application_inbox_active() || !front()) return false;
    if (kind != UiInputKind::key_down && kind != UiInputKind::system_key_down)
        return (kind == UiInputKind::character || kind == UiInputKind::system_character) &&
               g_app.context_focus == &inbox->scene.widgets;
    if (code == key::escape) {
        application_inbox_close();
        refresh_account_frame();
        return true;
    }
    if (application_control_down() || application_alt_down() ||
        g_app.context_focus != &inbox->scene.widgets)
        return false;
    if (code == key::enter || code == key::space) {
        if (!repeated) activate(ui_inbox_scene_focused_target(inbox->scene));
        return true;
    }
    UiInboxFocusMove move{};
    if (code == key::tab)
        move = application_shift_down() ? UiInboxFocusMove::previous : UiInboxFocusMove::next;
    else if (code == key::down) move = UiInboxFocusMove::next;
    else if (code == key::up) move = UiInboxFocusMove::previous;
    else if (code == key::home) move = UiInboxFocusMove::first;
    else if (code == key::end) move = UiInboxFocusMove::last;
    else return false;
    ui_inbox_scene_move_focus(&inbox->scene, move);
    application_request_frame();
    return true;
}

// Names a tag of a mention excerpt (message_markdown_mention_text): a channel, a role of the message's server, or a
// user from the user cache or from the message's own mentions. The official client stores those users, so a user
// that the message names is never unknown.
Utf8View application_mention_name(void* context, MessageMarkdownEntityKind kind, u64 id) noexcept {
    const auto& scope = *static_cast<const MentionScope*>(context);
    const auto& ui = *g_app.account_ui;
    if (kind == MessageMarkdownEntityKind::channel) {
        const auto* channel = chat_state_store_find_channel(ui.chat_state, id);
        return channel ? chat_state_store_channel_name(ui.chat_state, *channel) : Utf8View{};
    }
    if (kind == MessageMarkdownEntityKind::role) {
        const auto* role = chat_state_store_find_role(ui.chat_state, scope.guild_id, id);
        return role ? chat_state_store_role_name(ui.chat_state, *role) : Utf8View{};
    }
    if (const auto* user = user_store_find(ui.user_store, id)) return user_store_name(ui.user_store, *user);
    const ConstSlice<GatewayMessageNamedUser> lists[]{scope.message->mention_users,
                                                      scope.message->snapshot.mention_users};
    for (const auto& list : lists)
        for (u32 index = 0; index < list.count; ++index)
            if (list[index].id == id) return list[index].name;
    return {};
}
}
