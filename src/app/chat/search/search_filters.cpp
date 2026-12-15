#include "search_internal.hpp"
#include "../composer/composer.hpp"
#include "../composer/text_input.hpp"
#include "../../account/friends.hpp"
#include "maicord/ui/chat/search/query.hpp"
#include "maicord/model/user/friend_search.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/os/local_time.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/core/ascii.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#endif

namespace maicord::app_detail {
namespace search_detail {

void current_scope(ApplicationSearch& s) noexcept {
    MessageSearchScope kind{};
    u64 id = 0;
    selected_scope(&kind, &id);
    const u64 user = g_app.account_ui ? g_app.account_ui->chat_state.self_user_id : 0;
    const u64 profile = g_app.account.status.profile_id, epoch = g_app.plugin_account_scope_serial;
    if (s.scope == kind && s.scope_id == id && s.account_id == user && s.profile_id == profile &&
        s.account_scope == epoch)
        return;
    if (s.panel || s.focused || s.captured) g_app.context_focus = nullptr;
    application_composer_text_input_suspend();
    cancel_submitted(s);
    message_search_cancel(&s.controller);
    g_app.renderer.search_scene = nullptr;
    renderer_unbind_search_message_text_presentation(&g_app.renderer);
    bank_release(s.bank);
    bank_release(s.candidate);
    choices_release(s);
    s.bank = s.candidate = nullptr;
#if defined(MAICORD_TOUCH_SHELL)
    pages_drop();
#endif
    s.source.rich_timeline = nullptr;
    s.source.polls = nullptr;
    reset_value(&s.source.rich_order);
    retire_actions(s);
    s.panel = !id && s.panel;
    focus(s, false);
    s.source.count = 0;
    ++s.source.revision;
    release_pointer(s);
    message_composer_clear(&s.edit);
    message_composer_refresh_borrowed(&s.edit, 0);
    s.scope = kind;
    s.scope_id = id;
#if defined(MAICORD_TOUCH_SHELL)
    s.scope_channel = 0;
    s.scope_channel_bytes = 0;
#endif
    s.account_id = user;
    s.profile_id = profile;
    s.account_scope = epoch;
    s.admission_busy = false;
    menus_close(s);
    s.tab = s.result_tab = MessageSearchTab::messages;
    s.tab_known = 0;
    s.validation = id && profile && epoch
                       ? Utf8View{}
                       : utf8_literal("Select a channel to search.");
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's search of every DM has no id.
    if (kind == MessageSearchScope::private_channels && profile && epoch) reset_value(&s.validation);
#endif
    s.scene.scroll_dips = 0;
}
bool heading(ApplicationSearch& s, const ApplicationThreadBrowserSearchScope* threads) noexcept {
    Utf8View label = utf8_literal("Search");
    Utf8View prefix = utf8_literal("Search ");
    if (threads) {
        prefix = threads->forum ? utf8_literal("Search posts in ") : utf8_literal("Search threads in ");
        label = threads->parent_name;
    } else if (g_app.account_ui && s.scope_id) {
        const auto& state = g_app.account_ui->chat_state;
        if (s.scope == MessageSearchScope::guild) {
            const auto* guild = chat_state_store_find_guild(state, s.scope_id);
            if (guild) label = chat_state_store_guild_name(state, *guild);
        } else {
            const auto* channel = chat_state_store_find_channel(state, s.scope_id);
            if (channel) label = chat_state_store_channel_name(state, *channel);
        }
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (!threads && s.scope == MessageSearchScope::private_channels) {
        prefix = utf8_literal("Search in ");
        label = utf8_literal("DMs");
    }
#endif
    const u32 bytes = utf8_truncated_length(label, static_cast<u32>(sizeof(s.scope_heading) - prefix.bytes));
    const u32 total = prefix.bytes + bytes;
    if (s.heading_bytes == total && bytes_equal(s.scope_heading, prefix.data, prefix.bytes) &&
        bytes_equal(s.scope_heading + prefix.bytes, label.data, bytes))
        return false;
    copy_bytes(s.scope_heading, prefix.data, prefix.bytes);
    copy_bytes(s.scope_heading + prefix.bytes, label.data, bytes);
    s.heading_bytes = static_cast<u16>(total);
    return true;
}

}
namespace {

SearchFilterStamp choices_stamp(const ApplicationSearch& s) noexcept {
    SearchFilterStamp v{};
    if (!g_app.account_ui) return v;
    const auto& ui = *g_app.account_ui;
    const auto& state = ui.chat_state;
    const auto* relationships = application_friends_relationships();
    v.actor = g_app.account.instance;
    v.ui = &ui;
    v.relationships = relationships;
    v.private_channels = state.private_channels;
    v.account = g_app.plugin_account_scope_serial;
    v.profile = g_app.account.status.profile_id;
    v.epoch = s.action_epoch;
    v.channel_epoch = g_app.load_trace.channel_epoch;
    v.active = ui.active_channel_id;
    v.document = s.edit.document_identity;
    v.text = s.edit.text_revision;
    v.anchor = s.edit.anchor;
    v.caret = s.edit.caret;
    v.guilds = state.guild_mutations;
    v.channels = state.channel_mutations;
    v.permissions = state.permission_mutations;
    v.names = state.compactions;
    v.users = ui.user_store.revision;
    v.members = ui.guild_member_store.revision;
    v.relationship_revision = relationships ? relationships->revision : 0;
    v.private_revision = state.private_channels ? state.private_channels->revision : 0;
    const auto& store = g_app.message_view.store;
    v.created = store.created;
    v.updated = store.updated;
    v.deleted = store.deleted;
    v.compacted = store.compactions;
    v.publication = s.bank ? s.bank->publication : 0;
    return v;
}
bool choice_channel(const ApplicationSearch&, const ChannelRecord&) noexcept;

}
namespace search_detail {

bool choices_current(void* opaque) noexcept {
    const auto* s = static_cast<const ApplicationSearch*>(opaque);
    if (!s || !s->choices || !s->focused || !s->suggestions || !front() || !context_current(*s) ||
        application_composer_text_input_composing())
        return false;
    const auto stamp = choices_stamp(*s);
    const auto* active = chat_state_store_find_channel(g_app.account_ui->chat_state,
                                                          g_app.account_ui->active_channel_id);
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's Suggested people and matching conversations need no channel: the page searches its own scope.
    if (s->choices->suggested || s->choices->conversations) return stamp == s->choices->stamp;
#endif
    return active && choice_channel(*s, *active) && stamp == s->choices->stamp;
}
bool channel_usable(const ChannelRecord& c) noexcept {
    return c.occupied && channel_is_message_capable(c.type) && !(c.flags & kChannelObfuscatedFlag);
}
// A guild channel whose permissions do not yet let this user view and read it.
bool channel_view_denied(const ChatStateStore& state, const ChannelRecord& c) noexcept {
    constexpr u32 required = channel_action_view | channel_action_read_history;
    return !c.permissions_resolved || (c.actions & required) != required ||
           !chat_state_store_channel_visible(state, c);
}

}
namespace {

bool choice_channel(const ApplicationSearch& s, const ChannelRecord& c) noexcept {
    // The record predicate already covers the guild, permissions and thread access.
    if (!application_channel_record_readable(g_app.account_ui->chat_state, c)) return false;
    return s.scope == MessageSearchScope::channel ? c.id == s.scope_id : c.guild_id && c.guild_id == s.scope_id;
}
bool choice_user_allowed(u64 id) noexcept {
    const auto* relationships = application_friends_relationships();
    const auto* record = relationships ? relationship_store_find(*relationships, id) : nullptr;
    return id && (!record || (record->type != RelationshipType::blocked && !record->ignored));
}
// Every source is valid UTF-8: the user, member and channel stores validate names when they store them, and the
// rest are ASCII (literals, digits, fixed choices, asset hashes).
Utf8View choice_copy(char* output, u32 capacity, const Utf8View& text) noexcept {
    const u32 bytes = utf8_truncated_length(text, capacity);
    if (bytes) copy_bytes(output, text.data, bytes);
    return {output, bytes};
}

bool choice_capacity(SearchFilterChoices& b, const Utf8View& value) noexcept {
    if (b.filter.other_value_count < 4 ||
        (b.filter.kind != UiSearchFilterKind::from && b.filter.kind != UiSearchFilterKind::mentions &&
         b.filter.kind != UiSearchFilterKind::in))
        return true;
    const auto& s = *static_cast<ApplicationSearch*>(b.source.context);
    const auto query = message_composer_text(s.edit);
    char isolated[kMessageSearchContentBytes];
    u32 used = 0;
    const auto key =
        Utf8View{query.data + b.filter.token_begin, b.filter.value_begin - b.filter.token_begin};
    for (u32 at = 0; at < query.bytes;) {
        while (at < query.bytes && query.data[at] == ' ') ++at;
        const u32 first = at;
        bool quoted = false;
        while (at < query.bytes) {
            const char c = query.data[at];
            if (c == '\\' && quoted && at + 1 < query.bytes) {
                at += 2;
                continue;
            }
            if (c == '"') quoted = !quoted;
            if (c == ' ' && !quoted) break;
            ++at;
        }
        if (first != b.filter.token_begin && at - first >= key.bytes &&
            bytes_equal(query.data + first, key.data, key.bytes)) {
            if (used + at - first + 1 > sizeof(isolated)) return false;
            copy_bytes(isolated + used, query.data + first, at - first);
            used += at - first;
            isolated[used++] = ' ';
        }
    }
    const u32 last_token = used;
    if (used + key.bytes + value.bytes > sizeof(isolated)) return false;
    copy_bytes(isolated + used, key.data, key.bytes);
    used += key.bytes;
    copy_bytes(isolated + used, value.data, value.bytes);
    used += value.bytes;
    const UiSearchQueryContext context{b.source.context, resolve_user, resolve_channel, nullptr};
    const auto result = ui_search_query_parse({isolated, used}, s.scope, s.scope_id, s.sort, &context);
    const bool allowed = result.ok() || result.error_offset != last_token;
    b.capacity_limited |= !allowed;
    return allowed;
}
void choice_add(SearchFilterChoices& b, u64 id, u8 rank, const Utf8View& label, const Utf8View& detail,
                const Utf8View& value, u32 semantic = 0, const Utf8View& avatar = {}) noexcept {
    if (!label.bytes || !value.bytes || value.bytes > sizeof(b.values[0])) return;
    if (!choice_capacity(b, value)) return;
    for (u32 i = 0; i < b.source.rows.count; ++i)
        if (b.rows[i].id == id && b.rows[i].semantic == semantic) return;
    u32 position = 0;
    while (position < b.source.rows.count &&
           (b.ranks[position] < rank ||
            (b.ranks[position] == rank && (rank == 2 || rank == 3 || b.rows[position].id < id))))
        ++position;
    if (position >= kUiSearchFilterChoiceMaximum) return;
    const u32 count = minimum(b.source.rows.count + 1, kUiSearchFilterChoiceMaximum);
    const u32 shifted = count - position - 1;
    if (shifted) {
        copy_bytes(b.rows + position + 1, b.rows + position, shifted * sizeof(b.rows[0]));
        copy_bytes(b.ranks + position + 1, b.ranks + position, shifted * sizeof(b.ranks[0]));
        copy_bytes(b.labels + position + 1, b.labels + position, shifted * sizeof(b.labels[0]));
        copy_bytes(b.details + position + 1, b.details + position, shifted * sizeof(b.details[0]));
        copy_bytes(b.values + position + 1, b.values + position, shifted * sizeof(b.values[0]));
        copy_bytes(b.avatars + position + 1, b.avatars + position, shifted * sizeof(b.avatars[0]));
    }
    // An avatar hash is ASCII; one that does not fit is dropped, not cut.
    const Utf8View avatar_hash =
        avatar.bytes <= sizeof(b.avatars[0]) ? choice_copy(b.avatars[position], sizeof(b.avatars[0]), avatar)
                                             : Utf8View{};
    b.rows[position] = {id, semantic, choice_copy(b.labels[position], 128, label),
                        choice_copy(b.details[position], 64, detail),
                        choice_copy(b.values[position], 24, value), avatar_hash};
    b.ranks[position] = rank;
    b.source.rows = {b.rows, count};
}
bool choice_match(const FriendSearchQuery& prefix, const Utf8View& name, const Utf8View& alias,
                  const Utf8View& value) noexcept {
    const auto result = friend_search_folded(prefix, name, alias, value);
    return result.ok() && result.matched;
}
void choice_user(ApplicationSearch& s, SearchFilterChoices& b, const FriendSearchQuery& prefix, u64 id, u8 rank,
                 const UserStore& users, Utf8View nickname = {}) noexcept {
    if (!choice_user_allowed(id)) return;
    const auto* user = user_store_find(users, id);
    auto label = nickname.bytes ? nickname : user ? user_store_name(users, *user) : Utf8View{};
    const auto username = user ? user_store_username(users, *user) : Utf8View{};
    char digits[24];
    const auto bytes = decimal_write(digits, id);
    const bool self = id == s.account_id;
    if (self && !label.bytes) label = utf8_literal("You");
    const auto value = self ? utf8_literal("@me") : Utf8View{digits, bytes};
    // A server nickname, the profile's display name or the username matches,
    // as in the official client's people search.
    const auto display = user && nickname.bytes ? user_store_name(users, *user) : Utf8View{};
    if (choice_match(prefix, label, username, {digits, bytes}) ||
        (display.bytes && choice_match(prefix, display, {}, {})) ||
        (self && choice_match(prefix, utf8_literal("me"), {}, {})))
        choice_add(b, id, rank, label, self ? utf8_literal("You") : username, value, 0,
                   user ? user_store_avatar_hash(*user) : Utf8View{});
}
// Points each row's views at its own storage again (inserting shifted the views, not the storage) and publishes a new
// source revision; when the counter is exhausted the chooser publishes no rows.
void choices_publish(SearchFilterChoices& b) noexcept {
    for (u32 i = 0; i < b.source.rows.count; ++i) {
        b.rows[i].label.data = b.labels[i];
        b.rows[i].detail.data = b.details[i];
        b.rows[i].value.data = b.values[i];
        b.rows[i].avatar_hash.data = b.avatars[i];
    }
    if (filter_publication_counter != ~u32{0}) {
        b.source.revision = ++filter_publication_counter;
        return;
    }
    b.source.revision = ~u32{0};
    reset_value(&b.source.rows);
    b.source.selected = kUiSearchFilterNoSelection;
    b.source.hint = utf8_literal("Suggestions unavailable. Type a value.");
}
#if defined(MAICORD_TOUCH_SHELL)
// Starts an empty touch list of `kind` rows for `stamp`; null when its pages cannot be committed.
SearchFilterChoices* touch_begin(ApplicationSearch& s, const SearchFilterStamp& stamp, UiSearchFilterKind kind) noexcept {
    if (!s.choices) s.choices = commit_pages<SearchFilterChoices>();
    if (!s.choices) return nullptr;
    auto& b = *s.choices;
    b.initialized = true;
    b.capacity_limited = false;
    reset_value(&b.source);
    reset_value(&b.filter);
    b.filter.kind = kind;
    copy_value(&b.stamp, stamp);
    b.source.context = &s;
    b.source.current = choices_current;
    b.source.kind = kind;
    return &b;
}
// The private channel with the newest message below `below` (one-to-one DMs only when `direct`), message requests
// left out; `below` becomes its recency. The records slice is the store's reserve: only the first `count` hold records.
const PrivateChannelRecord* next_newest(const ChatStateStore& state, const PrivateChannelStore& store, u64& below,
                                        bool direct) noexcept {
    const PrivateChannelRecord* newest = nullptr;
    u64 best = 0;
    for (u32 i = 0; i < store.count; ++i) {
        const auto& record = store.records[i];
        if ((direct && record.recipient_count != 1) || private_channel_is_request(record)) continue;
        const auto* channel = chat_state_store_find_channel(state, record.id);
        const u64 recency = private_channel_recency(record.id, channel ? channel->last_message_id : 0);
        if (recency < below && recency >= best) {
            best = recency;
            newest = &record;
        }
    }
    if (newest) below = best;
    return newest;
}
// "Active 6m ago": how long ago a channel's newest message came, in minutes, hours, days or months.
Utf8View active_text(u64 message_id, char (&output)[40]) noexcept {
    constexpr Utf8View kLead = utf8_literal("Active ");
    copy_bytes(output, kLead.data, kLead.bytes);
    u32 used = kLead.bytes;
    const u64 sent_ms = (message_id >> 22) + kSnowflakeEpochMilliseconds, now_ms = clock_unix_milliseconds();
    const u64 minutes = now_ms > sent_ms ? (now_ms - sent_ms) / 60'000 : 0;
    if (!minutes) {
        constexpr Utf8View kNow = utf8_literal("just now");
        copy_bytes(output + used, kNow.data, kNow.bytes);
        return {output, used + kNow.bytes};
    }
    struct Unit {
        u64 below, size;
        Utf8View name;
    };
    constexpr Unit kUnits[]{{60, 1, utf8_literal("m ago")},
                            {24 * 60, 60, utf8_literal("h ago")},
                            {30 * 24 * 60, 24 * 60, utf8_literal("d ago")},
                            {~0ull, 30 * 24 * 60, utf8_literal("mo ago")}};
    for (const auto& unit : kUnits)
        if (minutes < unit.below) {
            used += static_cast<u32>(decimal_write(output + used, minutes / unit.size));
            copy_bytes(output + used, unit.name.data, unit.name.bytes);
            return {output, used + unit.name.bytes};
        }
    return {};
}
// A server's search page with its field empty: the server's channels with the newest messages, at most five, newest
// first, each with how long ago it was active. A row's value is a whole in: filter, which a tap puts in the field.
bool touch_suggested_channels(ApplicationSearch& s, const SearchFilterStamp& stamp) noexcept {
    member_query_withdraw(s);
    auto* list = touch_begin(s, stamp, UiSearchFilterKind::in);
    if (!list) return false;
    const auto& state = g_app.account_ui->chat_state;
    auto& b = *list;
    b.suggested = true;
    b.source.heading = utf8_literal("Suggested");
    u64 below = ~u64{0};
    for (u32 pick = 0; pick < 5; ++pick) {
        const ChannelRecord* newest = nullptr;
        for (auto* c = chat_state_store_first_guild_channel(state, s.scope_id); c;
             c = chat_state_store_next_guild_channel(state, *c)) {
            if (c->last_message_id < below && (!newest || c->last_message_id > newest->last_message_id) &&
                c->last_message_id && choice_channel(s, *c))
                newest = c;
        }
        if (!newest) break;
        below = newest->last_message_id;
        char value[24] = {'i', 'n', ':'};
        const u32 bytes = 3 + static_cast<u32>(decimal_write(value + 3, newest->id));
        char active[40];
        // Rank 2 keeps the order of insertion: newest first.
        choice_add(b, newest->id, 2, chat_state_store_channel_name(state, *newest),
                   active_text(newest->last_message_id, active), {value, bytes});
    }
    choices_publish(b);
    b.source.selected = kUiSearchFilterNoSelection;
    return true;
}
// The touch page's field, empty (the suggestions): on a server's page its channels (above), else the other users of
// the one-to-one DMs with the newest messages, at most five, newest first. A row's value is a whole from: filter,
// which a tap puts in the field.
bool touch_suggested(ApplicationSearch& s, const SearchFilterStamp& stamp) noexcept {
    if (s.scope == MessageSearchScope::guild) return touch_suggested_channels(s, stamp);
    member_query_withdraw(s);
    const auto& ui = *g_app.account_ui;
    auto* list = ui.chat_state.private_channels ? touch_begin(s, stamp, UiSearchFilterKind::from) : nullptr;
    if (!list) return false;
    auto& b = *list;
    b.suggested = true;
    b.source.heading = utf8_literal("Suggested");
    const auto& store = *ui.chat_state.private_channels;
    u64 below = ~u64{0};
    for (u32 pick = 0; pick < 5; ++pick) {
        const auto* newest = next_newest(ui.chat_state, store, below, true);
        if (!newest) break;
        const u64 id = private_channel_store_recipients(store, *newest)[0];
        const auto* user = choice_user_allowed(id) ? user_store_find(ui.user_store, id) : nullptr;
        if (!user) continue;
        char value[24] = {'f', 'r', 'o', 'm', ':'};
        const u32 bytes = 5 + static_cast<u32>(decimal_write(value + 5, id));
        // Rank 2 keeps the order of insertion: newest first.
        choice_add(b, id, 2, user_store_name(ui.user_store, *user), user_store_username(ui.user_store, *user),
                   {value, bytes}, 0, user_store_avatar_hash(*user));
    }
    choices_publish(b);
    // No row is selected: Enter searches the field.
    b.source.selected = kUiSearchFilterNoSelection;
    return true;
}
bool holds_folded(Utf8View text, Utf8View query) noexcept {
    for (u32 at = 0; at + query.bytes <= text.bytes; ++at) {
        u32 i = 0;
        while (i < query.bytes && ascii_lower(text.data[at + i]) == ascii_lower(query.data[i])) ++i;
        if (i == query.bytes) return true;
    }
    return false;
}
// The touch page for every DM, its field typed with no filter (Discord's Recent tab as it types): the DMs and group
// DMs whose names hold the text (a DM's person by name or username too), newest first. A row's value names its
// conversation ("dm:" and its id), which a tap opens (choice_accept); a DM's row shows its person's avatar.
bool touch_conversations(ApplicationSearch& s, const SearchFilterStamp& stamp, Utf8View query) noexcept {
    member_query_withdraw(s);
    const auto& ui = *g_app.account_ui;
    auto* list = ui.chat_state.private_channels ? touch_begin(s, stamp, UiSearchFilterKind::from) : nullptr;
    if (!list) return false;
    while (query.bytes && query.data[query.bytes - 1] == ' ') --query.bytes;
    auto& b = *list;
    b.conversations = true;
    const auto& store = *ui.chat_state.private_channels;
    u64 below = ~u64{0};
    while (b.source.rows.count < kUiSearchFilterChoiceMaximum) {
        const auto* newest = next_newest(ui.chat_state, store, below, false);
        if (!newest) break;
        const auto* channel = chat_state_store_find_channel(ui.chat_state, newest->id);
        if (!channel) continue;
        char storage[128];
        const Utf8View title =
            private_channel_title(ui.chat_state, &ui.user_store, *channel, {storage, sizeof(storage)});
        const bool direct = newest->recipient_count == 1;
        const u64 peer = direct ? private_channel_store_recipients(store, *newest)[0] : 0;
        const auto* user = direct && choice_user_allowed(peer) ? user_store_find(ui.user_store, peer) : nullptr;
        const Utf8View username = user ? user_store_username(ui.user_store, *user) : Utf8View{};
        if (!holds_folded(title, query) && !holds_folded(username, query)) continue;
        char value[24] = {'d', 'm', ':'};
        const u32 bytes = 3 + static_cast<u32>(decimal_write(value + 3, newest->id));
        // Rank 2 keeps the order of insertion: newest first.
        choice_add(b, user ? peer : newest->id, 2, title, user ? username : utf8_literal("Group DM"), {value, bytes},
                   0, user ? user_store_avatar_hash(*user) : Utf8View{});
    }
    choices_publish(b);
    b.source.selected = kUiSearchFilterNoSelection;
    return true;
}
// A server's page as its field types plain text: the server's channels whose names hold it, then its members (cached,
// and the gateway's member search for the text, whose results rebuild this list). A channel's row is a whole in:
// filter and shows the channel glyph (semantic kUiSearchTouchChannelRow); a member's is a whole from: filter with the
// avatar.
// A tap puts the filter in the field in place of the typed text (choice_accept).
bool touch_server_matches(ApplicationSearch& s, const SearchFilterStamp& stamp, Utf8View query) noexcept {
    auto* list = touch_begin(s, stamp, UiSearchFilterKind::from);
    if (!list) {
        member_query_withdraw(s);
        return false;
    }
    const auto& ui = *g_app.account_ui;
    const auto& state = ui.chat_state;
    while (query.bytes && query.data[query.bytes - 1] == ' ') --query.bytes;
    auto& b = *list;
    b.conversations = true;
    FriendSearchQuery folded;
    friend_search_query(query, &folded);
    for (auto* c = chat_state_store_first_guild_channel(state, s.scope_id); c;
         c = chat_state_store_next_guild_channel(state, *c)) {
        const auto name = chat_state_store_channel_name(state, *c);
        if (!choice_channel(s, *c) || !choice_match(folded, name, {}, {})) continue;
        char value[24] = {'i', 'n', ':'};
        const u32 bytes = 3 + static_cast<u32>(decimal_write(value + 3, c->id));
        choice_add(b, c->id, 0, name, utf8_literal("Channel"), {value, bytes}, kUiSearchTouchChannelRow);
    }
    if (query.bytes) {
        application_member_query_note(s.scope_id, ui.active_channel_id, query);
        s.member_query_active = true;
    } else member_query_withdraw(s);
    for (u32 i = 0; i < ui.guild_member_store.count; ++i) {
        const auto& member = ui.guild_member_store.records[ui.guild_member_store.order[i]];
        if (!member.occupied || member.guild_id != s.scope_id || !choice_user_allowed(member.user_id))
            continue;
        const auto* user = user_store_find(ui.user_store, member.user_id);
        const Utf8View nickname{member.nickname, member.nickname_bytes};
        const auto label = nickname.bytes ? nickname : user ? user_store_name(ui.user_store, *user) : Utf8View{};
        const auto username = user ? user_store_username(ui.user_store, *user) : Utf8View{};
        if (!choice_match(folded, label, username, {})) continue;
        char value[24] = {'f', 'r', 'o', 'm', ':'};
        const u32 bytes = 5 + static_cast<u32>(decimal_write(value + 5, member.user_id));
        choice_add(b, member.user_id, 1, label, username, {value, bytes}, 0,
                   user ? user_store_avatar_hash(*user) : Utf8View{});
    }
    choices_publish(b);
    b.source.selected = kUiSearchFilterNoSelection;
    return true;
}
#endif

}
namespace search_detail {

bool choices_synchronize(ApplicationSearch& s) noexcept {
    if (!s.focused || !s.suggestions || !front() || !context_current(s) ||
        application_composer_text_input_composing()) {
        member_query_withdraw(s, true);
        return false;
    }
    auto stamp = choices_stamp(s);
    if (s.choices && s.choices->initialized && stamp == s.choices->stamp) return false;
    const auto& filter =
        ui_search_filter_context(message_composer_text(s.edit), s.edit.anchor, s.edit.caret);
#if defined(MAICORD_TOUCH_SHELL)
    if (s.choices) s.choices->suggested = s.choices->conversations = false;
    if (filter.kind == UiSearchFilterKind::none && touch_page.open && !s.filters &&
        !message_composer_text(s.edit).bytes)
        return touch_suggested(s, stamp);
    // Every DM's page as its field types plain text (no filter in it): the conversations that match (Discord's DMRow
    // and GroupDMRow); a server's page: its channels and members that match.
    if (filter.kind == UiSearchFilterKind::none && touch_page.open && !s.filters &&
        ((touch_page.scope == MessageSearchScope::private_channels && !touch_page.scope_id) ||
         touch_page.scope == MessageSearchScope::guild)) {
        const Utf8View text = message_composer_text(s.edit);
        bool plain = true;
        for (u32 i = 0; plain && i < text.bytes; ++i) plain = text.data[i] != ':';
        if (plain)
            return touch_page.scope == MessageSearchScope::guild ? touch_server_matches(s, stamp, text)
                                                                 : touch_conversations(s, stamp, text);
    }
#endif
    if (filter.kind == UiSearchFilterKind::none) {
        member_query_withdraw(s);
        if (s.choices) {
            copy_value(&s.choices->filter, filter);
            s.choices->stamp = stamp;
        }
        return false;
    }
    if (!s.choices) s.choices = commit_pages<SearchFilterChoices>();
    if (!s.choices) return false;
    auto& b = *s.choices;
    // Selection/caret changes still invalidate every captured row, while
    // identical matching inputs keep the existing choices.
    const u32 stamp_anchor = stamp.anchor, stamp_caret = stamp.caret;
    stamp.anchor = b.stamp.anchor;
    stamp.caret = b.stamp.caret;
    const bool same_inputs =
        b.initialized && stamp == b.stamp && b.filter.kind == filter.kind &&
        b.filter.token_begin == filter.token_begin && b.filter.token_end == filter.token_end &&
        b.filter.value_begin == filter.value_begin && b.filter.value_end == filter.value_end &&
        utf8_equal(b.filter.prefix(), filter.prefix());
    stamp.anchor = stamp_anchor;
    stamp.caret = stamp_caret;
    const bool preserve_selection =
        b.initialized && b.source.selected < b.source.rows.count && b.stamp.document == stamp.document &&
        b.stamp.text == stamp.text && b.stamp.anchor == stamp.anchor && b.stamp.caret == stamp.caret &&
        b.filter.kind == filter.kind && utf8_equal(b.filter.prefix(), filter.prefix());
    const u64 selected_id = preserve_selection ? b.rows[b.source.selected].id : 0;
    const u32 selected_semantic = preserve_selection ? b.rows[b.source.selected].semantic : 0;
    copy_value(&b.stamp, stamp);
    copy_value(&b.filter, filter);
    if (same_inputs) {
        choices_publish(b);
        return true;
    }
    b.initialized = true;
    b.capacity_limited = false;
    reset_value(&b.source);
    b.source.context = &s;
    b.source.current = choices_current;
    b.source.kind = filter.kind;
    const auto kind = filter.kind;
    b.source.heading = kind == UiSearchFilterKind::in            ? utf8_literal("Channels")
                       : kind == UiSearchFilterKind::has         ? utf8_literal("Message contains")
                       : kind == UiSearchFilterKind::pinned      ? utf8_literal("Pinned messages")
                       : kind == UiSearchFilterKind::author_type ? utf8_literal("Author type")
                       : kind == UiSearchFilterKind::file_type   ? utf8_literal("File type")
                       : kind == UiSearchFilterKind::link_from   ? utf8_literal("Links from")
                       : kind == UiSearchFilterKind::file_name   ? utf8_literal("File name")
                                                                 : utf8_literal("People");
    b.source.hint = kind == UiSearchFilterKind::in || kind == UiSearchFilterKind::from ||
                            kind == UiSearchFilterKind::mentions
                        ? Utf8View{}
                    : kind == UiSearchFilterKind::link_from ? utf8_literal("Type a website, like youtube.com.")
                    : kind == UiSearchFilterKind::file_name ? utf8_literal("Type part of a file name.")
                                                            : utf8_literal("Press Enter or Tab to insert.");
    bool requested_members = false;
    // The typed value without its marker, folded once for all candidates. has: and authorType: accept "-" to exclude;
    // from: and mentions: values may start with '@', in: with '#' and fileType: with '.' (by UiSearchFilterKind).
    auto typed = b.filter.prefix();
    const bool negated = typed.bytes && typed.data[0] == '-' &&
                         (kind == UiSearchFilterKind::has || kind == UiSearchFilterKind::author_type);
    const char marker = negated ? '-' : "\0@#@\0\0\0.\0\0"[static_cast<u8>(kind)];
    if (marker) typed = without_prefix(typed, marker);
    FriendSearchQuery folded;
    friend_search_query(typed, &folded);
    if (kind == UiSearchFilterKind::has || kind == UiSearchFilterKind::pinned ||
        kind == UiSearchFilterKind::author_type || kind == UiSearchFilterKind::file_type) {
        UiSearchFilterChoiceView row;
        for (u32 i = 0; ui_search_filter_fixed_choice(kind, i, &row); ++i) {
            if (!choice_match(folded, row.label, {}, row.value)) continue;
            char value[24];
            u32 bytes = 0;
            if (negated) value[bytes++] = '-';
            copy_bytes(value + bytes, row.value.data, row.value.bytes);
            bytes += row.value.bytes;
            choice_add(b, row.id, kind == UiSearchFilterKind::file_type ? 0 : static_cast<u8>(row.semantic),
                       row.label, negated ? utf8_literal("Exclude") : row.detail, {value, bytes},
                       row.semantic);
        }
    } else if (kind == UiSearchFilterKind::link_from || kind == UiSearchFilterKind::file_name) {
    } else if (filter.kind == UiSearchFilterKind::in) {
        const auto& state = g_app.account_ui->chat_state;
        // choice_channel takes only channels of the scope's server, so only its channel list is read.
        const ChannelRecord* listed = nullptr;
        if (s.scope != MessageSearchScope::channel)
            listed = chat_state_store_first_guild_channel(state, s.scope_id);
        else if (const auto* scoped = chat_state_store_find_channel(state, s.scope_id))
            listed = chat_state_store_first_guild_channel(state, scoped->guild_id);
        for (; listed; listed = chat_state_store_next_guild_channel(state, *listed)) {
            const auto& c = *listed;
            if (!choice_channel(s, c)) continue;
            const auto label = chat_state_store_channel_name(state, c);
            char digits[24];
            const auto n = decimal_write(digits, c.id);
            if (choice_match(folded, label, {}, {digits, n}))
                choice_add(b, c.id, c.id == g_app.account_ui->active_channel_id ? 0 : 1, label,
                           utf8_literal("Channel"), {digits, n});
        }
    } else if (const auto* active = chat_state_store_find_channel(g_app.account_ui->chat_state,
                                                                     g_app.account_ui->active_channel_id);
               active && choice_channel(s, *active)) {
        const auto& ui = *g_app.account_ui;
        choice_user(s, b, folded, s.account_id, 0, ui.user_store);
        if (s.scope == MessageSearchScope::channel && ui.chat_state.private_channels) {
            const auto& private_store = *ui.chat_state.private_channels;
            const auto* record = private_channel_store_find(private_store, s.scope_id);
            if (record) {
                const auto recipients = private_channel_store_recipients(private_store, *record);
                for (u32 i = 0; i < recipients.count; ++i)
                    choice_user(s, b, folded, recipients[i], 1, ui.user_store);
            }
        }
        const auto& store = g_app.message_view.store;
        // Suggestions use recent loaded authors, never an unbounded scan of
        // the conversation history on each edit.
        const u32 recent_first = store.count - minimum(store.count, 128u);
        for (u32 i = store.count; i > recent_first; --i) {
            const auto& message = store.records[store.order[i - 1]];
            const auto* c = chat_state_store_find_channel(ui.chat_state, message.channel_id);
            if (c && choice_channel(s, *c) && message.delivery == MessageDeliveryState::authoritative)
                choice_user(s, b, folded, message.author_id, 2, ui.user_store);
        }
        if (s.bank)
            for (u32 i = 0; i < s.bank->page.message_count; ++i) {
                const ChannelRecord* channel;
                if (!row_unavailable(s, i, &channel) && !row_access_check(s, i, channel))
                    choice_user(s, b, folded, s.bank->messages[i].message.author_id, 3, s.bank->users);
            }
        // Server members: the cached ones, and for a typed name the same gateway
        // member search the composer's '@' runs; its results rebuild this list.
        const u64 member_guild = s.scope == MessageSearchScope::guild ? s.scope_id : active->guild_id;
        if (member_guild) {
            if (typed.bytes) {
                application_member_query_note(member_guild, active->id, typed);
                requested_members = s.member_query_active = true;
            }
            for (u32 i = 0; i < ui.guild_member_store.count; ++i) {
                const auto& member = ui.guild_member_store.records[ui.guild_member_store.order[i]];
                if (member.occupied && member.guild_id == member_guild)
                    choice_user(s, b, folded, member.user_id, 4, ui.user_store,
                                {member.nickname, member.nickname_bytes});
            }
        }
    }
    if (!requested_members) member_query_withdraw(s);
    if (!b.source.rows.count && kind != UiSearchFilterKind::link_from &&
        kind != UiSearchFilterKind::file_name)
        b.source.hint = b.capacity_limited ? utf8_literal("Up to four values per filter.")
                                           : utf8_literal("No matches. Keep typing.");
    choices_publish(b);
    b.source.selected = b.source.rows.count ? 0 : kUiSearchFilterNoSelection;
    if (preserve_selection)
        for (u32 i = 0; i < b.source.rows.count; ++i)
            if (b.rows[i].id == selected_id && b.rows[i].semantic == selected_semantic) {
                b.source.selected = static_cast<u16>(i);
                break;
            }
    return true;
}
bool choice_accept(ApplicationSearch& s, u32 revision, u32 index) noexcept {
    if (!choices_current(&s) || !s.choices || revision != s.choices->source.revision ||
        index >= s.choices->source.rows.count)
        return false;
    auto& b = *s.choices;
    const auto row = b.rows[index];
    const auto* active = chat_state_store_find_channel(g_app.account_ui->chat_state,
                                                          g_app.account_ui->active_channel_id);
#if defined(MAICORD_TOUCH_SHELL)
    // A matching conversation opens: its value is "dm:" and its id. A server's match (a whole in: or from: filter)
    // takes the typed text's place in the field.
    if (b.conversations && row.value.bytes > 3 && row.value.data[0] == 'd' && row.value.data[2] == ':') {
        u64 channel = 0;
        for (u32 i = 3; i < row.value.bytes; ++i)
            channel = channel * 10 + static_cast<u64>(row.value.data[i] - '0');
        return touch_open_conversation(channel);
    }
    if (b.conversations) {
        char replacement[25];
        copy_bytes(replacement, row.value.data, row.value.bytes);
        replacement[row.value.bytes] = ' ';
        if (!edit_replace(s, 0, message_composer_text(s.edit).bytes, {replacement, row.value.bytes + 1}))
            return false;
        reset_value(&s.validation);
        focus(s, true);
        return repaint();
    }
    // The touch page's Suggested people need no channel: the page searches its own scope.
    const bool any_channel = b.suggested;
#else
    constexpr bool any_channel = false;
#endif
    if (!any_channel && (!active || !choice_channel(s, *active))) return false;
    if (b.filter.kind == UiSearchFilterKind::in) {
        const auto* c = chat_state_store_find_channel(g_app.account_ui->chat_state, row.id);
        if (!c || !choice_channel(s, *c)) return false;
    } else if ((b.filter.kind == UiSearchFilterKind::from ||
                b.filter.kind == UiSearchFilterKind::mentions) &&
               !choice_user_allowed(row.id))
        return false;
    char replacement[25];
    copy_bytes(replacement, row.value.data, row.value.bytes);
    u32 bytes = row.value.bytes;
    const auto text = message_composer_text(s.edit);
    if (b.filter.value_end == text.bytes || text.data[b.filter.value_end] != ' ')
        replacement[bytes++] = ' ';
    if (!edit_replace(s, b.filter.value_begin, b.filter.value_end, {replacement, bytes})) return false;
    reset_value(&s.validation);
    menus_close(s);
    focus(s, true);
    return repaint();
}
bool choice_move(ApplicationSearch& s, bool previous) noexcept {
    if (!choices_current(&s) || !s.choices->source.rows.count) return false;
    auto& source = s.choices->source;
    source.selected =
        static_cast<u16>(previous ? (source.selected ? source.selected - 1 : source.rows.count - 1)
                                  : (source.selected + 1) % source.rows.count);
    ++s.content.revision;
    return repaint();
}
bool resolve_user(void*, Utf8View name, u64* id) noexcept {
    if (!g_app.account_ui || !id) return false;
    const auto& state = g_app.account_ui->chat_state;
    name = without_prefix(name, '@');
    if (utf8_equal(name, utf8_literal("me"))) {
        *id = state.self_user_id;
        return *id != 0;
    }
    const auto& users = g_app.account_ui->user_store;
    u64 found = 0;
    for (u32 i = 0; i < users.count; ++i) {
        const auto& user = users.records[users.order[i]];
        if (!utf8_equal(name, user_store_username(users, user)) &&
            !utf8_equal(name, user_store_name(users, user)))
            continue;
        if (found && found != user.id) return false;
        found = user.id;
    }
    *id = found;
    return found != 0;
}
bool resolve_channel(void* opaque, Utf8View name, u64* id) noexcept {
    const auto& s = *static_cast<ApplicationSearch*>(opaque);
    if (!g_app.account_ui || !id) return false;
    name = without_prefix(name, '#');
    const auto& state = g_app.account_ui->chat_state;
    u64 found = 0;
    bool unique = true;
    const auto check = [&](const ChannelRecord& channel) noexcept {
        if (s.scope == MessageSearchScope::guild && channel.guild_id != s.scope_id) return;
        if (s.scope == MessageSearchScope::channel && channel.id != s.scope_id) return;
        if (!channel_is_message_capable(channel.type) ||
            !utf8_equal(name, chat_state_store_channel_name(state, channel)))
            return;
        unique = unique && (!found || found == channel.id);
        found = channel.id;
    };
    if (s.scope == MessageSearchScope::guild) {
        for (auto* channel = chat_state_store_first_guild_channel(state, s.scope_id); channel;
             channel = chat_state_store_next_guild_channel(state, *channel))
            check(*channel);
    } else {
        for (u32 i = 0; i < state.channel_count; ++i) check(state.channels[state.channel_order[i]]);
    }
    if (!unique) return false;
    *id = found;
    return found != 0;
}
bool local_date(void*, Utf8View date, u64* first, u64* last) noexcept {
    if (date.bytes != 10 || !first || !last) return false;
    CalendarTime local{};
    for (u32 i = 0; i < 4; ++i) local.wYear = static_cast<u16>(local.wYear * 10 + date.data[i] - '0');
    local.wMonth = static_cast<u16>((date.data[5] - '0') * 10 + date.data[6] - '0');
    local.wDay = static_cast<u16>((date.data[8] - '0') * 10 + date.data[9] - '0');
    // The day's first instant, and the next day's: the next day is found at local noon, which a daylight shift
    // never moves across midnight.
    i64 start_seconds = 0, noon_seconds = 0, end_seconds = 0;
    if (!local_time_to_unix(local, &start_seconds)) return false;
    local.wHour = 12;
    CalendarTime next{};
    if (!local_time_to_unix(local, &noon_seconds) || !local_time_from_unix(noon_seconds + 86'400, &next))
        return false;
    next.wHour = next.wMinute = next.wSecond = next.wMilliseconds = 0;
    if (!local_time_to_unix(next, &end_seconds)) return false;
    constexpr i64 snowflake_epoch_ms = static_cast<i64>(kSnowflakeEpochMilliseconds);
    const i64 start = start_seconds * 1000, end = end_seconds * 1000;
    if (end <= snowflake_epoch_ms) return false;
    *first = start > snowflake_epoch_ms ? static_cast<u64>(start - snowflake_epoch_ms) : 0;
    *last = static_cast<u64>(end - snowflake_epoch_ms);
    return *last > *first;
}
void recent_load(ApplicationSearch& s) noexcept {
    if (!s.profile_id || s.recent_profile == s.profile_id) return;
    if (!s.recent) s.recent = commit_pages<SearchRecentList>();
    wchar_t path[512];
    if (!s.recent || !search_recent_path(s.profile_id, path, 512)) return;
    search_recent_load_file(path, s.recent);
    s.recent_profile = s.profile_id;
}
void recent_store(ApplicationSearch& s) noexcept {
    wchar_t path[512];
    if (s.recent && s.recent_profile && s.recent_profile == s.profile_id &&
        search_recent_path(s.profile_id, path, 512))
        search_recent_save_file(path, *s.recent);
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
void list_add(SearchTouchList& l, u64 id, Utf8View label, Utf8View detail, Utf8View avatar, bool heading,
              bool channel) noexcept {
    if (l.count >= kUiSearchTouchListMaximum) return;
    const u32 i = l.count++;
    const u32 label_bytes = utf8_truncated_length(label, sizeof(l.labels[i]));
    const u32 detail_bytes = utf8_truncated_length(detail, sizeof(l.details[i]));
    const u32 avatar_bytes = minimum<u32>(avatar.bytes, sizeof(l.avatars[i]));
    copy_bytes(l.labels[i], label.data, label_bytes);
    copy_bytes(l.details[i], detail.data, detail_bytes);
    copy_bytes(l.avatars[i], avatar.data, avatar_bytes);
    l.rows[i] = {id,      {l.labels[i], label_bytes}, {l.details[i], detail_bytes}, {l.avatars[i], avatar_bytes},
                 heading, channel};
    l.signature = (l.signature ^ id ^ (u64{label_bytes} << 40) ^ (u64{detail_bytes} << 52) ^ heading) *
                  0x100000001b3ull;
}
// The server's member list as its list pane has it (role groups, then the members under each), else the members
// the client knows under one heading.
void list_members(SearchTouchList& l, const ApplicationSearch& s) noexcept {
    const auto& ui = *g_app.account_ui;
    const auto& view = ui.member_list;
    char heading[160];
    const auto heading_text = [&](Utf8View name, u32 count) noexcept {
        u32 used = utf8_truncated_length(name, 120);
        copy_bytes(heading, name.data, used);
        constexpr char kDash[] = " \xE2\x80\x94 ";
        copy_bytes(heading + used, kDash, sizeof(kDash) - 1);
        used += sizeof(kDash) - 1;
        used += decimal_write_grouped(heading + used, count);
        return Utf8View{heading, used};
    };
    if (view.guild_id == s.scope_id && view.count) {
        for (u32 i = 0; i < view.count && l.count < kUiSearchTouchListMaximum; ++i) {
            const MemberListRow* row = member_list_view_row(view, i);
            if (!row) continue;
            const Utf8View name =
                member_list_row_label(*row, ui.guild_member_store, ui.user_store, ui.chat_state, view.guild_id);
            if (row->kind == MemberListRowKind::group) {
                u32 count = view.authoritative ? row->group_count : 0;
                for (u32 j = i + 1; !view.authoritative && j < view.count; ++j) {
                    const MemberListRow* next = member_list_view_row(view, j);
                    if (next && next->kind == MemberListRowKind::group) break;
                    count += next != nullptr;
                }
                list_add(l, row->group_role_id, heading_text(name, count), {}, {}, true, false);
                continue;
            }
            const auto* user = user_store_find(ui.user_store, row->user_id);
            list_add(l, row->user_id, name, {}, user ? user_store_avatar_hash(*user) : Utf8View{}, false, false);
        }
        return;
    }
    u32 count = 0;
    for (u32 i = 0; i < ui.guild_member_store.count; ++i) {
        const auto& member = ui.guild_member_store.records[ui.guild_member_store.order[i]];
        count += member.occupied && member.guild_id == s.scope_id;
    }
    if (!count) return;
    list_add(l, 0, heading_text(utf8_literal("Members"), count), {}, {}, true, false);
    for (u32 i = 0; i < ui.guild_member_store.count && l.count < kUiSearchTouchListMaximum; ++i) {
        const auto& member = ui.guild_member_store.records[ui.guild_member_store.order[i]];
        if (!member.occupied || member.guild_id != s.scope_id) continue;
        const auto* user = user_store_find(ui.user_store, member.user_id);
        const Utf8View nickname{member.nickname, member.nickname_bytes};
        list_add(l, member.user_id, nickname.bytes ? nickname : user ? user_store_name(ui.user_store, *user) : Utf8View{},
                 {}, user ? user_store_avatar_hash(*user) : Utf8View{}, false, false);
    }
}
// The server's text and announcement channels the user can read, the newest activity first (Discord's Channels tab).
void list_channels(SearchTouchList& l, const ApplicationSearch& s) noexcept {
    const auto& state = g_app.account_ui->chat_state;
    const ChannelRecord* order[kUiSearchTouchListMaximum - 1];
    u32 count = 0;
    for (auto* c = chat_state_store_first_guild_channel(state, s.scope_id); c && count < kUiSearchTouchListMaximum - 1;
         c = chat_state_store_next_guild_channel(state, *c)) {
        if ((c->type != 0 && c->type != 5) || !choice_channel(s, *c)) continue;
        u32 at = count++;
        for (; at && order[at - 1]->last_message_id < c->last_message_id; --at) order[at] = order[at - 1];
        order[at] = c;
    }
    if (!count) return;
    list_add(l, 0, utf8_literal("Text Channels"), {}, {}, true, false);
    for (u32 i = 0; i < count; ++i) {
        char active[40];
        list_add(l, order[i]->id, chat_state_store_channel_name(state, *order[i]),
                 order[i]->last_message_id ? active_text(order[i]->last_message_id, active) : Utf8View{}, {}, false,
                 true);
    }
}
} // namespace

bool touch_list_build(ApplicationSearch& s) noexcept {
    if (!g_app.account_ui) return false;
    const auto& ui = *g_app.account_ui;
    u64 key = 0x9e37'79b9'7f4a'7c15ull ^ s.list_tab ^ (s.scope_id << 3);
    if (s.list_tab == kUiSearchTabMembers) {
        key ^= (u64{ui.member_list.revision} << 8) ^ (u64{ui.guild_member_store.revision} << 24) ^
               (u64{ui.user_store.revision} << 40);
    } else {
        for (auto* c = chat_state_store_first_guild_channel(ui.chat_state, s.scope_id); c;
             c = chat_state_store_next_guild_channel(ui.chat_state, *c))
            key = (key ^ c->id ^ c->last_message_id ^ c->effective_permissions) * 0x100000001b3ull;
        key ^= clock_unix_milliseconds() / 60'000; // "Active 6m ago" moves on by the minute
    }
    if (!s.touch_list) s.touch_list = commit_pages<SearchTouchList>();
    if (!s.touch_list) return false;
    auto& l = *s.touch_list;
    if (l.key == key && l.key) return true;
    l.key = key;
    l.count = 0;
    l.signature = 0xcbf2'9ce4'8422'2325ull;
    if (s.list_tab == kUiSearchTabMembers) list_members(l, s);
    else list_channels(l, s);
    return true;
}
#endif

}
}
