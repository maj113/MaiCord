#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/ui/widgets/activity_status.hpp"
#include "maicord/ui/account/profile_activity.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/model/user/store.hpp"
#include "maicord/protocol/gateway/client_status.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/theme/background_presentation.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#include "maicord/ui/account/profile_appearance.hpp"
#include "maicord/ui/account/profile_media.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/core/time.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/model/chat/private_preview.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "maicord/ui/shell/navigation_foreground.hpp"
#endif
#include "maicord/ui/plugins/slot_surfaces.hpp"
#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord {
namespace {
const PrivateChannelRecord* record(const ChatStateStore& state, const ChannelRecord* channel) noexcept {
    return channel && channel_is_private(channel->type) && state.private_channels
               ? private_channel_store_find(*state.private_channels, channel->id)
               : nullptr;
}
// A private conversation as the store holds it, found once for each row: its channel, its record and its first member
// other than you. `peer` is that member for a one-to-one conversation, else 0.
struct PrivateRow {
    const ChannelRecord* channel;
    const PrivateChannelRecord* metadata;
    u64 peer;
    bool member;
};
PrivateRow find_row(const ChatStateStore* state, u64 channel_id) noexcept {
    PrivateRow row{};
    row.channel = chat_state_store_find_channel(*state, channel_id);
    row.metadata = record(*state, row.channel);
    if (!row.metadata) return row;
    const auto recipients = private_channel_store_recipients(*state->private_channels, *row.metadata);
    for (u32 i = 0; i < recipients.count && !row.member; ++i)
        if (recipients[i] != state->self_user_id) {
            row.member = true;
            if (row.channel->type == 1) row.peer = recipients[i];
        }
    return row;
}
// The peer is online on mobile only; the caller knows the row is online.
inline bool mobile_peer(const UiPrivateRowSource& source, const PrivateRow& row) noexcept {
    return client_status_mobile_online(user_store_client_status(*source.users, row.peer));
}
// Where a conversation row's text ends: before its plugin badge, else its label's end (shell_text_presentation).
float row_text_right(const ShellNavigationScene& scene, u32 index, const UiRect& content) noexcept {
    UiPluginSlotBadge plugin{};
    return shell_navigation_plugin_badge(scene, index, &plugin) ? plugin.badge.rectangle.left - 6.0f : content.right;
}
// Where a row's name line ends: before its plugin badge and, on a touch row, its age; the text pass takes
// the same.
float row_name_right(const ShellNavigationScene& scene, u32 index,
                     [[maybe_unused]] const UiPrivateRowSource& source, [[maybe_unused]] u64 channel_id,
                     const UiRect& content) noexcept {
    const float right = row_text_right(scene, index, content);
#if defined(MAICORD_TOUCH_SHELL)
    char storage[8];
    if (g_ui_touch_lists)
        return ui_private_row_name_right(
            source, channel_id, ui_private_row_age(source, channel_id, {storage, sizeof(storage)}), right);
#endif
    return right;
}
enum class UiPrivateRowStatus : u8 { none, online, idle, dnd, offline };
} // namespace

// Row statuses and presences share their numbering; the sources share offline..dnd as 0..3.
static_assert(static_cast<u8>(UiPrivateRowStatus::online) == static_cast<u8>(UiPresence::online) &&
              static_cast<u8>(UiPrivateRowStatus::idle) == static_cast<u8>(UiPresence::idle) &&
              static_cast<u8>(UiPrivateRowStatus::dnd) == static_cast<u8>(UiPresence::busy) &&
              static_cast<u8>(UiPrivateRowStatus::offline) == static_cast<u8>(UiPresence::offline));
static_assert(static_cast<u8>(RelationshipPresence::dnd) == 3 && static_cast<u8>(ClientPlatformStatus::dnd) == 3 &&
              static_cast<u8>(RelationshipPresence::online) == 1 && static_cast<u8>(ClientPlatformStatus::online) == 1 &&
              static_cast<u8>(RelationshipPresence::idle) == 2 && static_cast<u8>(ClientPlatformStatus::idle) == 2);
UiPresence ui_user_presence(const UiPrivateRowSource& source, u64 user) noexcept {
    static constexpr UiPresence kPresence[]{UiPresence::offline, UiPresence::online, UiPresence::idle, UiPresence::busy};
    const auto* relation = source.relationships && user ? relationship_store_find(*source.relationships, user) : nullptr;
    if (relation && relation->type == RelationshipType::friend_ && relation->presence != RelationshipPresence::unknown)
        return kPresence[static_cast<u8>(relation->presence)];
    // Everyone else: the latest presence of any scope (a guild presence of an
    // open DM's recipient included) left its platforms on the user record.
    return user
               ? kPresence[static_cast<u8>(client_status_overall(user_store_client_status(*source.users, user)))]
               : UiPresence::offline;
}
namespace {
UiPrivateRowStatus row_status(const UiPrivateRowSource& source, const PrivateRow& row) noexcept {
    if (row.metadata && row.channel->type == 3) {
        // As in the DM list: a group is online (and nothing else) while
        // any other member's own status is online.
        const auto recipients = private_channel_store_recipients(*source.state->private_channels, *row.metadata);
        for (u32 i = 0; i < recipients.count; ++i)
            if (recipients[i] != source.state->self_user_id &&
                ui_user_presence(source, recipients[i]) == UiPresence::online)
                return UiPrivateRowStatus::online;
        return UiPrivateRowStatus::none;
    }
    return row.peer ? static_cast<UiPrivateRowStatus>(ui_user_presence(source, row.peer)) : UiPrivateRowStatus::none;
}
// A one-to-one peer's activity line while online (activity_status.hpp), its
// glyph leading it: the DM rows' subtitle and the DM header.
Utf8View peer_activity(const UiPrivateRowSource& source, const PrivateRow& row, const Slice<char>& storage,
                       UiActivityGlyph* glyph) noexcept {
    if (glyph) *glyph = UiActivityGlyph::none;
    // The online peer's activity line (activity_status.hpp).
    if (!row.metadata || row.channel->type != 1 || !row.member ||
        row_status(source, row) == UiPrivateRowStatus::offline)
        return {};
    char line[kAppearanceActivityBytes];
    UiActivityStatus status{};
    if (!ui_user_activity_status(*source.users, row.peer, user_appearance_find_activity(source.users->appearance, row.peer),
                                 {line, sizeof(line)}, &status))
        return {};
    if (glyph) *glyph = status.glyph;
    u32 used = 0;
    if (status.emoji.bytes && status.emoji.bytes + 1u <= static_cast<u32>(storage.count)) {
        copy_bytes(storage.data, status.emoji.data, status.emoji.bytes);
        used = status.emoji.bytes;
        if (status.text.bytes) storage.data[used++] = ' ';
    }
    const u32 text = utf8_truncated_length(status.text, static_cast<u32>(storage.count) - used);
    copy_bytes(storage.data + used, status.text.data, text);
    return {storage.data, used + text};
}
Utf8View row_subtitle(const UiPrivateRowSource& source, const PrivateRow& row, const Slice<char>& storage,
                      UiActivityGlyph* glyph) noexcept {
    if (glyph) *glyph = UiActivityGlyph::none;
    const auto* metadata = row.metadata;
    if (!metadata) return {};
    if (source.typing && typing_store_channel_count(*source.typing, row.channel->id, source.state->self_user_id))
        return utf8_literal("Typing…");
    if (metadata->request_flags & private_request_spam) return utf8_literal("Possible spam");
    if (metadata->request_flags & private_request_pending) return utf8_literal("Message request");
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's mobile rows show the last message (ui_private_row_preview); without one a one-to-one row shows the
    // peer's activity status and a group its member count.
    UiPrivateRowPreview preview;
    if (g_ui_touch_lists && ui_private_row_preview(source, row.channel->id, storage, &preview))
        return preview.line;
#endif
    if (row.channel->type == 1) {
        const auto* peer_appearance =
            row.peer ? user_appearance_find(source.users->appearance, row.peer) : nullptr;
        if (peer_appearance && peer_appearance->system) return utf8_literal("Message from Discord");
        return peer_activity(source, row, storage, glyph);
    }
    if (row.channel->type != 3) return {};
    const auto recipients = private_channel_store_recipients(*source.state->private_channels, *metadata);
    u64 members = 1;
    for (u32 i = 0; i < recipients.count; ++i) members += recipients[i] != source.state->self_user_id;
    const Utf8View suffix = members == 1 ? utf8_literal(" Member") : utf8_literal(" Members");
    char digits[20];
    const u32 digit_count = decimal_write(digits, members);
    if (storage.count < digit_count + suffix.bytes) return {};
    copy_bytes(storage.data, digits, digit_count);
    copy_bytes(storage.data + digit_count, suffix.data, suffix.bytes);
    return {storage.data, digit_count + suffix.bytes};
}
} // namespace
Utf8View ui_private_row_subtitle(const UiPrivateRowSource& source, u64 channel_id, const Slice<char>& storage,
                                 UiActivityGlyph* glyph) noexcept {
    return row_subtitle(source, find_row(source.state, channel_id), storage, glyph);
}
u32 ui_private_row_group_members(const ChatStateStore& state, u64 channel_id, u64 output[2]) noexcept {
    const auto* metadata = record(state, chat_state_store_find_channel(state, channel_id));
    if (!metadata) return 0;
    const auto recipients = private_channel_store_recipients(*state.private_channels, *metadata);
    u32 count = 0;
    for (u32 i = 0; i < recipients.count && count < 2; ++i)
        if (recipients[i] != state.self_user_id) output[count++] = recipients[i];
    return count;
}
UiRect ui_private_row_subtitle_rectangle(const UiRect& label) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // Touch: the preview's 16 line under the name's 20 one, which starts 3 inside the highlight.
    if (g_ui_touch_lists) {
        const float top = label.top + kUiTouchPrivateRowHighlightTop + 3.f + kUiTouchLabelLine;
        return {label.left, top, label.right, top + kUiTouchPrivateRowPreviewLine};
    }
#endif
    const float middle = (label.top + label.bottom) * .5f;
    return {label.left, middle + 1.f, label.right, middle + 17.f};
}
#if defined(MAICORD_TOUCH_SHELL)
Utf8View ui_private_row_age(const UiPrivateRowSource& source, u64 channel_id, Slice<char> storage) noexcept {
    const ChannelRecord* channel = source.state ? chat_state_store_find_channel(*source.state, channel_id) : nullptr;
    if (!channel || !channel->last_message_id || !source.now_ms) return {};
    const u64 sent = (channel->last_message_id >> 22) + kSnowflakeEpochMilliseconds;
    return ui_compact_age((source.now_ms - minimum(source.now_ms, sent)) / 1000, storage);
}
float ui_private_row_name_right(const UiPrivateRowSource& source, u64 channel_id, Utf8View age,
                                float text_right) noexcept {
    return age.bytes ? text_right - kUiTouchPrivateRowAgeGap -
                           shell_text_width(source.measure, channel_id, kUiPrivateRowAgeMeasure, age,
                                            kUiPrivateRowPreviewStyle, 64.f)
                     : text_right;
}
namespace {
// Appends `text` to `out` at `*used`, cut at a code point when it does not fit.
void put(Slice<char> out, u32* used, Utf8View text) noexcept {
    const u32 bytes = utf8_truncated_length(text, static_cast<u32>(out.count) - *used);
    copy_bytes(out.data + *used, text.data, bytes);
    *used += bytes;
}
// The snowflake after `at` up to '>' (the mention's end, set in *end); 0 when the text holds none there.
u64 mention_id(Utf8View text, u32 at, u32* end) noexcept {
    u64 id = 0;
    u32 i = at;
    for (; i < text.bytes && text.data[i] >= '0' && text.data[i] <= '9' && id <= (~0ull - 9) / 10; ++i)
        id = id * 10 + static_cast<u64>(text.data[i] - '0');
    if (i == at || i >= text.bytes || text.data[i] != '>') return 0;
    *end = i + 1;
    return id;
}
// A link to an attachment on Discord's CDN at `at`: its end, with the file's name (the path's last segment, without
// the query) in *name; 0 elsewhere.
u32 attachment_link(Utf8View text, u32 at, Utf8View* name) noexcept {
    static constexpr Utf8View kHosts[]{utf8_literal("https://cdn.discordapp.com/attachments/"),
                                       utf8_literal("https://media.discordapp.net/attachments/")};
    for (const Utf8View& host : kHosts) {
        if (text.bytes - at < host.bytes || !utf8_equal({text.data + at, host.bytes}, host)) continue;
        u32 end = at + host.bytes, file = end, query = 0;
        for (; end < text.bytes && !ascii_is_space(text.data[end]); ++end) {
            if (!query && text.data[end] == '/') file = end + 1;
            else if (!query && text.data[end] == '?') query = end;
        }
        const u32 stop = query ? query : end;
        if (stop <= file) return 0;
        *name = {text.data + file, stop - file};
        return end;
    }
    return 0;
}
// The message's text as Discord's list shows it: <@id> and <@!id> as @name, <#id> as #channel, <:name:id> and
// <a:name:id> as :name:, a link to an attachment as a paperclip and the file's name (its smartOutput rule); anything
// else as written.
void put_message(const UiPrivateRowSource& source, Utf8View text, Slice<char> out, u32* used) noexcept {
    u32 at = 0;
    while (at < text.bytes && *used < out.count) {
        const char* data = text.data;
        u32 end = 0;
        Utf8View file;
        if (data[at] == 'h' && (end = attachment_link(text, at, &file)) != 0) {
            put(out, used, utf8_literal("\xF0\x9F\x93\x8E "));
            put(out, used, file);
            at = end;
            continue;
        }
        if (data[at] == '<' && at + 2 < text.bytes) {
            const bool user = data[at + 1] == '@', channel = data[at + 1] == '#';
            const u32 digits = at + 2 + (user && data[at + 2] == '!' ? 1u : 0u);
            if (const u64 id = user || channel ? mention_id(text, digits, &end) : 0) {
                const UserRecord* person = user ? user_store_find(*source.users, id) : nullptr;
                const ChannelRecord* place = channel ? chat_state_store_find_channel(*source.state, id) : nullptr;
                const Utf8View named = person  ? user_store_name(*source.users, *person)
                                       : place ? chat_state_store_channel_name(*source.state, *place)
                                               : Utf8View{};
                // A mention whose user or channel has no name here stays as written.
                if (named.bytes) {
                    put(out, used, user ? utf8_literal("@") : utf8_literal("#"));
                    put(out, used, named);
                    at = end;
                    continue;
                }
            }
            const u32 name = data[at + 1] == ':' ? at + 2 : data[at + 1] == 'a' && data[at + 2] == ':' ? at + 3 : 0;
            u32 colon = name;
            while (name && colon < text.bytes && data[colon] != ':' && data[colon] != '>') ++colon;
            if (name && colon > name && colon < text.bytes && data[colon] == ':' && mention_id(text, colon + 1, &end)) {
                put(out, used, utf8_literal(":"));
                put(out, used, {data + name, colon - name});
                put(out, used, utf8_literal(":"));
                at = end;
                continue;
            }
        }
        u32 next = at + 1;
        while (next < text.bytes && (static_cast<u8>(data[next]) & 0xC0) == 0x80) ++next;
        if (next - at > out.count - *used) break;
        put(out, used, {data + at, next - at});
        at = next;
    }
}
// A person's name as the list shows it; empty when the client does not know them.
Utf8View person(const UiPrivateRowSource& source, u64 id) noexcept {
    const UserRecord* user = id ? user_store_find(*source.users, id) : nullptr;
    return user ? user_store_name(*source.users, *user) : Utf8View{};
}
void put_count(Slice<char> out, u32* used, u32 count, Utf8View one, Utf8View many) noexcept {
    char digits[20];
    put(out, used, {digits, decimal_write(digits, count)});
    put(out, used, count == 1 ? one : many);
}
} // namespace
bool ui_private_row_preview(const UiPrivateRowSource& source, u64 channel_id, Slice<char> storage,
                            UiPrivateRowPreview* output) noexcept {
    reset_value(output);
    if (!source.previews || !g_ui_touch_lists) return false;
    const PrivateRow row = find_row(source.state, channel_id);
    const PrivatePreview* preview = row.metadata && (row.channel->type == 1 || row.channel->type == 3)
                                        ? private_preview_store_find(*source.previews, channel_id)
                                        : nullptr;
    // A one-to-one row with a message shows it, never the peer's status (MessagesItemChannelContent).
    if (!preview || (row.metadata->request_flags & (private_request_spam | private_request_pending)) ||
        (source.typing && typing_store_channel_count(*source.typing, channel_id, source.state->self_user_id)))
        return false;
    const u64 self = source.state->self_user_id;
    const Utf8View author = person(source, preview->author_id), member = person(source, preview->member_id);
    const Utf8View text{preview->text, preview->text_bytes};
    u32 used = 0;
    if (private_preview_authored(preview->kind) && (preview->author_id == self || author.bytes)) {
        put(storage, &used, preview->author_id == self ? utf8_literal("You") : author);
        put(storage, &used, utf8_literal(": "));
    }
    output->prefix = used;
    // A system sentence needs its author's name; one about another member needs theirs.
    const bool system = !private_preview_authored(preview->kind) && preview->kind != PrivatePreviewKind::call_ongoing &&
                        preview->kind != PrivatePreviewKind::call_missed &&
                        preview->kind != PrivatePreviewKind::call_ended;
    const bool other =
        preview->kind == PrivatePreviewKind::member_added ||
        (preview->kind == PrivatePreviewKind::member_removed && preview->member_id != preview->author_id);
    if ((system && !author.bytes) || (other && !member.bytes)) return false;
    if (system) put(storage, &used, author);
    UiIcon glyph = UiIcon::count;
    switch (preview->kind) {
    case PrivatePreviewKind::text: put_message(source, text, storage, &used); break;
    case PrivatePreviewKind::voice: put(storage, &used, utf8_literal("Voice message")); break;
    case PrivatePreviewKind::images:
        put_count(storage, &used, preview->count, utf8_literal(" image"), utf8_literal(" images"));
        glyph = UiIcon::image;
        break;
    case PrivatePreviewKind::videos:
        put_count(storage, &used, preview->count, utf8_literal(" video"), utf8_literal(" videos"));
        glyph = UiIcon::video;
        break;
    case PrivatePreviewKind::audio:
        put_count(storage, &used, preview->count, utf8_literal(" audio file"), utf8_literal(" audio files"));
        glyph = UiIcon::file_audio;
        break;
    case PrivatePreviewKind::files:
        put_count(storage, &used, preview->count, utf8_literal(" file"), utf8_literal(" files"));
        glyph = UiIcon::attachment;
        break;
    case PrivatePreviewKind::links:
        put_count(storage, &used, preview->count, utf8_literal(" link"), utf8_literal(" links"));
        glyph = UiIcon::link;
        break;
    case PrivatePreviewKind::sticker:
        put(storage, &used, text);
        glyph = UiIcon::sticker;
        break;
    case PrivatePreviewKind::poll:
        put(storage, &used, text);
        glyph = UiIcon::poll;
        break;
    case PrivatePreviewKind::forward: put(storage, &used, utf8_literal("Forwarded a message")); break;
    case PrivatePreviewKind::member_added:
        put(storage, &used, utf8_literal(" added "));
        put(storage, &used, member);
        put(storage, &used, utf8_literal(" to the group."));
        break;
    case PrivatePreviewKind::member_removed:
        if (!other) {
            put(storage, &used, utf8_literal(" left the group."));
            break;
        }
        put(storage, &used, utf8_literal(" removed "));
        put(storage, &used, member);
        put(storage, &used, utf8_literal(" from the group."));
        break;
    case PrivatePreviewKind::call_ongoing:
        put(storage, &used, utf8_literal("Ongoing Call"));
        glyph = UiIcon::phone;
        output->positive = true;
        break;
    case PrivatePreviewKind::call_missed:
        put(storage, &used, utf8_literal("Missed Call"));
        glyph = UiIcon::phone_off;
        break;
    case PrivatePreviewKind::call_ended:
        put(storage, &used, utf8_literal("Call Ended"));
        glyph = UiIcon::phone_off;
        break;
    case PrivatePreviewKind::renamed:
        put(storage, &used, utf8_literal(" renamed the channel: "));
        put(storage, &used, text);
        break;
    case PrivatePreviewKind::icon: put(storage, &used, utf8_literal(" set a new group icon.")); break;
    case PrivatePreviewKind::pinned: put(storage, &used, utf8_literal(" pinned a message.")); break;
    }
    output->glyphed = glyph != UiIcon::count;
    output->glyph = output->glyphed ? glyph : UiIcon::message_text;
    output->line = {storage.data, used};
    return used > output->prefix;
}
#endif
UiRect ui_private_row_status_rectangle(const UiRect& avatar) noexcept {
    const float size = ui_rect_width(avatar) * .3125f;
    return {avatar.right - size, avatar.bottom - size, avatar.right, avatar.bottom};
}
UiRect ui_private_row_close_rectangle(const UiRect& row) noexcept {
    const float middle = (row.top + row.bottom) * .5f;
    return {row.right - 34.f, middle - 8.f, row.right - 18.f, middle + 8.f};
}
UiRect ui_private_row_name_rectangle(const UiRect& content, bool subtitle, float right) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // Touch: the first of the two 20 lines 3 inside the highlight, or alone centred on it.
    if (g_ui_touch_lists) {
        const float top = content.top + kUiTouchPrivateRowHighlightTop +
                          (subtitle ? 3.f : (kUiTouchPrivateRowHighlight - kUiTouchLabelLine) * .5f);
        return {content.left, top, right, top + kUiTouchLabelLine};
    }
#endif
    const float middle = (content.top + content.bottom) * .5f;
    return subtitle ? UiRect{content.left, middle - 19.f, right, middle + 1.f}
                    : UiRect{content.left, middle - 10.f, right, middle + 10.f};
}
namespace {
#if defined(MAICORD_TOUCH_SHELL)
// A touch conversation row keeps its two lines while its last message's preview is on its way (Preload Messages), so
// the name does not move when the line comes.
bool two_line(const UiPrivateRowSource& source, const PrivateRow& row, bool subtitle) noexcept {
    if (subtitle || !g_ui_touch_lists || !source.previews || !row.metadata ||
        (row.channel->type != 1 && row.channel->type != 3) || !row.channel->last_message_id)
        return subtitle;
    const PrivatePreview* preview = private_preview_store_find(*source.previews, row.channel->id);
    return !preview || preview->message_id < row.channel->last_message_id;
}
#else
constexpr bool two_line(const UiPrivateRowSource&, const PrivateRow&, bool subtitle) noexcept {
    return subtitle;
}
#endif
bool row_chip(const UiPrivateRowSource& source, const PrivateRow& row, UiWidgetHandle owner, const UiRect& content,
              float right, bool subtitle, UiPrivateRowChip* output) noexcept {
    reset_value(output);
    output->name = ui_private_row_name_rectangle(content, two_line(source, row, subtitle), right);
    const u64 peer = row.peer;
    const auto* appearance = peer ? user_appearance_find(source.users->appearance, peer) : nullptr;
    if (!appearance) return false;
    auto& badge = output->badge;
    badge.owner = owner;
    badge.style = text_style_subtext | text_style_bold;
    if (appearance->system) {
        badge.label = utf8_literal("OFFICIAL");
        badge.leading = badge.accent = badge.compact = true;
        output->kind = UiPrivateRowChipKind::official;
    } else if (!appearance->bot && appearance->primary_enabled && appearance->primary_tag.bytes) {
        badge.label = appearance->primary_tag.view();
        badge.leading = true;
        output->kind = UiPrivateRowChipKind::server_tag;
        output->guild_id = appearance->primary_guild_id;
#if defined(MAICORD_TOUCH_SHELL)
        // Touch: Discord's mobile row shows the tag on a filled chip without an outline, as the APP tag's.
        badge.compact = g_ui_touch_lists;
#endif
    } else {
        return false;
    }
    // The name as the row draws it (shell_text_presentation), in the peer's display-name face. A peer means the row
    // has its channel.
    char title[256];
    const Utf8View name = private_channel_title(*source.state, source.users, *row.channel, {title, sizeof(title)});
    const float width = ui_rect_width(output->name);
    float name_width = static_cast<float>(name.bytes) * 8.f;
    UiTextMeasureValue measured{};
    if (source.measure && name.bytes &&
        ui_text_measure_cache_measure(source.measure,
                                      {{peer, hash64_words(kHash64Seed, name.data, name.bytes),
                                        appearance->name.font_id, 0x5052, 0},
                                       name,
                                       {},
                                       {maximum(1.f, width), 64},
                                       true,
                                       profile_name_face(appearance->name.font_id)},
                                      &measured)
            .ok())
        name_width = measured.size.width + 2.f;
    const UiRect wide{0.f, output->name.top, 4096.f, output->name.bottom};
    const float chip_width = ui_rect_width(ui_badge_widget_layout(source.measure, badge, wide).outer);
    output->name.right =
        output->name.left + minimum(name_width, maximum(0.f, width - chip_width - kUiPrivateRowChipGap));
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's mobile rows drop the chip rather than cut the name to a stub: the name keeps the whole line.
    if (g_ui_touch_lists && ui_rect_width(output->name) < minimum(name_width, kUiTouchPrivateRowNameMinimum)) {
        const UiRect whole{output->name.left, output->name.top, right, output->name.bottom};
        reset_value(output);
        output->name = whole;
        return false;
    }
#endif
    UiRect line = output->name;
    line.left = output->name.right + kUiPrivateRowChipGap;
    line.right = minimum(right, line.left + chip_width);
    badge.rectangle = ui_badge_widget_layout(source.measure, badge, line).outer;
    return true;
}
} // namespace
#if defined(MAICORD_TOUCH_SHELL)
bool ui_private_row_two_line(const UiPrivateRowSource& source, u64 channel_id, bool subtitle) noexcept {
    return two_line(source, find_row(source.state, channel_id), subtitle);
}
#endif
bool ui_private_row_chip(const UiPrivateRowSource& source, u64 channel_id, UiWidgetHandle owner, const UiRect& content,
                         float right, bool subtitle, UiPrivateRowChip* output) noexcept {
    return row_chip(source, find_row(source.state, channel_id), owner, content, right, subtitle, output);
}
u64 ui_private_row_menu_channel(const UiPrivateRowSource& source) noexcept {
    return source.menu && source.menu->active && source.menu->kind == PopupKind::context_menu ? source.menu->owner_id : 0;
}
// Where a hovered or selected row shows its peer's nameplate: the row's highlight, as the navigation chrome paints a
// conversation's hover and selection (shell_presentation_build_chrome).
static UiRect ui_private_row_highlight(const UiRect& row, const UiRect& avatar) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (g_ui_touch_lists) return ui_private_row_touch_highlight(row);
#endif
    const float right = row.right - kShellChannelHighlightRight;
    return {minimum(right - 1.f, maximum(row.left + 8.f, avatar.left - 8.f)), row.top + 1.f, right, row.bottom - 1.f};
}
#if defined(MAICORD_TOUCH_SHELL)
Color ui_private_row_touch_selected(const Theme& theme) noexcept {
    Color fill = theme.tokens.state.row_hover;
    fill.alpha *= 2.f / 3.f;
    return fill;
}
Color ui_private_row_preview_color(const Theme& theme, bool bright) noexcept {
    return bright ? theme.text_primary : ui_background_muted_text_color(theme);
}
#endif
bool ui_private_row_media(const ShellNavigationScene& scene, u32 index, const UiPrivateRowSource& source,
                          u64 selected_channel_id, bool animate, UiPrivateRowMedia layer, ProfileMedia* output) noexcept {
    if (!scene.active || index >= scene.count) return false;
    const auto& row = scene.rows[index];
    const PrivateRow private_row = row.view.type == 1 ? find_row(source.state, row.view.id) : PrivateRow{};
    const auto* appearance = private_row.peer ? user_appearance_find(source.users->appearance, private_row.peer) : nullptr;
    const auto* layout = shell_navigation_scene_layout_node(scene, row);
    const auto* icon = ui_widget_manager_layout_node(scene.widgets, row.icon);
    const auto* label = ui_widget_manager_layout_node(scene.widgets, row.label);
    if (!appearance || !layout || !icon || !label) return false;
    if (layer == UiPrivateRowMedia::tag) {
        char subtitle[192];
        UiPrivateRowChip chip{};
        return row_chip(source, private_row, row.label, label->content_rectangle,
                        row_name_right(scene, index, source, row.view.id, label->content_rectangle),
                        row_subtitle(source, private_row, {subtitle, sizeof(subtitle)}, nullptr).bytes != 0, &chip) &&
               chip.kind == UiPrivateRowChipKind::server_tag &&
               user_guild_badge_media(*appearance, ui_badge_geometry(chip.badge, scene.widgets).icon, scene.viewport,
                                      output);
    }
    bool selected = selected_channel_id ? row.view.id == selected_channel_id : row.view.selected;
#if defined(MAICORD_TOUCH_SHELL)
    // A touch row is selected while its conversation is the one the chat page showed (navigation_view.cpp).
    if (g_ui_touch_lists) selected = row.view.selected;
#endif
    const bool hovered = shell_navigation_scene_resolve(scene, scene.widgets.hovered) == &row;
    const auto plate = ui_private_row_plate(selected, hovered, animate,
                                            ui_private_row_menu_channel(source) == row.view.id);
    if (!plate.shown || (layer == UiPrivateRowMedia::nameplate_still && !plate.animated)) return false;
    const bool animated = plate.animated && layer == UiPrivateRowMedia::nameplate;
    return user_nameplate_media(*appearance, animated, ui_private_row_highlight(layout->rectangle, icon->rectangle),
                                scene.viewport, output);
}
UiRect ui_private_row_group_avatar(const UiRect& avatar, u32 index) noexcept {
    const float size = ui_rect_width(avatar) * .625f;
    return index ? UiRect{avatar.right - size, avatar.bottom - size, avatar.right, avatar.bottom}
                 : UiRect{avatar.left, avatar.top, avatar.left + size, avatar.top + size};
}
namespace {
Utf8View custom_icon(const PrivateRow& row) noexcept {
    const auto* metadata = row.metadata;
    if (!metadata || row.channel->type != 3 || !metadata->icon_bytes || metadata->icon_bytes > sizeof(metadata->icon))
        return {};
    const Utf8View hash{metadata->icon, metadata->icon_bytes};
    // Same hash-variant identity as avatars and guild icons.
    return user_avatar_variant(hash) ? hash : Utf8View{};
}
} // namespace
Utf8View ui_private_row_custom_icon(const ChatStateStore& state, u64 channel_id) noexcept {
    const auto* channel = chat_state_store_find_channel(state, channel_id);
    return custom_icon({channel, record(state, channel), 0, false});
}
u8 ui_private_avatar_shape(const ChatStateStore* state, u64 channel_id, u8 type) noexcept {
    return type == 3 && state && ui_private_row_custom_icon(*state, channel_id).bytes ? 1 : type;
}
namespace {
bool ring(PaintStream* stream, const UiRect& r, const Color& color) noexcept {
    return paint_stream_push_rounded_border(stream, r.left - 2, r.top - 2, r.right + 2, r.bottom + 2, Color{0, 0, 0, 0},
                                            color, ui_rect_width(r) * .5f + 2.f, 2);
}
// Cutouts repeat the row highlight so the ring matches the composited surface.
// Only a conversation row shows a group's online dot (not the header). A group with its own icon has a round avatar.
bool decorations(PaintStream* stream, const UiPrivateRowSource& source, const PrivateRow& private_row, u8 type,
                 const UiRect& avatar, const Color& surface, const Color* highlight, const Theme& theme,
                 bool row) noexcept {
    if (type == 3 && !custom_icon(private_row).bytes) {
        const auto front = ui_private_row_group_avatar(avatar, 1);
        if (!ring(stream, front, surface) || (highlight && !ring(stream, front, *highlight))) return false;
        if (!row || row_status(source, private_row) != UiPrivateRowStatus::online) return true;
        const auto dot = ui_private_row_status_rectangle(avatar);
        return ui_presence_paint(stream, dot, UiPresence::online, surface, theme) &&
               (!highlight || ring(stream, dot, *highlight));
    }
    const auto status = row_status(source, private_row);
    if (status == UiPrivateRowStatus::none || (!row && !private_row.peer)) return true;
    const auto dot = ui_private_row_status_rectangle(avatar);
    if (status == UiPrivateRowStatus::online && mobile_peer(source, private_row)) {
        const auto phone = ui_presence_mobile_geometry(dot, 2.f);
        return ui_presence_paint(stream, dot, UiPresence::online, surface, theme, true) &&
               (!highlight || paint_stream_push_rounded_border(stream, phone.cutout, Color{0, 0, 0, 0}, *highlight, phone.cutout_radius, 2));
    }
    // `status` is not none here: it maps onto UiPresence by value.
    return ui_presence_paint(stream, dot, static_cast<UiPresence>(status), surface, theme) &&
           (!highlight || ring(stream, dot, *highlight));
}
} // namespace
bool ui_private_avatar_placeholder_paint(PaintStream* stream, u8 type, const UiRect& avatar, const Theme& theme) noexcept {
    if (type != 3)
        return paint_stream_push_rounded(stream, avatar, theme.avatar_placeholder, ui_rect_width(avatar) * .5f);
    for (u32 i = 0; i < 2; ++i) {
        const auto r = ui_private_row_group_avatar(avatar, i);
        if (!paint_stream_push_rounded(stream, r, theme.avatar_placeholder, ui_rect_width(r) * .5f))
            return false;
    }
    return true;
}
bool ui_private_rows_overlay_paint(const ShellNavigationScene& scene, const UiRect& clip, const UiPrivateRowSource& source,
                                   u64 selected_channel_id, const Theme& theme, PaintStream* stream) noexcept {
    if (!scene.active || !ui_rect_has_area(clip)) return true;
    if (!paint_stream_push_clip(stream, clip)) return false;
    const auto* hovered = shell_navigation_scene_resolve(scene, scene.widgets.hovered);
    bool ok = true;
    for (u32 i = 0; ok && i < scene.count; ++i) {
        const auto& row = scene.rows[i];
        if (!channel_is_private(row.view.type)) continue;
        const auto* layout = shell_navigation_scene_layout_node(scene, row);
        const auto* icon = ui_widget_manager_layout_node(scene.widgets, row.icon);
        if (!layout || !icon || !ui_rect_intersects(layout->rectangle, clip)) continue;
        bool selected = selected_channel_id ? row.view.id == selected_channel_id : row.view.selected;
        bool over = hovered == &row;
        Color highlight = ui_background_hover_color(theme, selected ? theme.interactive : theme.surface_high,
                                                    selected ? .28f : .20f);
        // A touch row has no hover fill (the chrome); the close button still shows on the row last tapped.
        const bool closable = over;
#if defined(MAICORD_TOUCH_SHELL)
        if (g_ui_touch_lists) {
            selected = row.view.selected;
            highlight = ui_private_row_touch_selected(theme);
            over = false;
        }
#endif
        const PrivateRow private_row = find_row(source.state, row.view.id);
        // A nameplate replaces the highlight, so the status dot's ring is cut from the plate instead.
        const auto* appearance = row.view.type == 1
                                     ? user_appearance_find(source.users->appearance, private_row.peer)
                                     : nullptr;
        const bool plate = appearance && appearance->nameplate_sku && !g_ui_profile_decorations_off &&
                           ui_private_row_plate(selected, over, false, ui_private_row_menu_channel(source) == row.view.id).shown;
        ok = decorations(stream, source, private_row, row.view.type, icon->rectangle,
                         theme.base_lower, (selected || over) && !plate ? &highlight : nullptr, theme, true);
        // The activity glyph leads the subtitle line and the chip ends the name (shell_text_presentation).
        UiActivityGlyph glyph = UiActivityGlyph::none;
        char subtitle[192];
        const auto* label = ui_widget_manager_layout_node(scene.widgets, row.label);
        const Utf8View line = label && row.view.type == 1
                                  ? row_subtitle(source, private_row, {subtitle, sizeof(subtitle)}, &glyph)
                                  : Utf8View{};
        if (ok && line.bytes && glyph != UiActivityGlyph::none)
            ok = ui_icon_paint(stream, ui_activity_glyph_icon(glyph),
                               ui_activity_glyph_rectangle(ui_private_row_subtitle_rectangle(label->content_rectangle)),
                               theme.tokens.status.online);
#if defined(MAICORD_TOUCH_SHELL)
        // A touch preview's glyph 4 after its text (shell_text_presentation draws the text short of it).
        UiPrivateRowPreview preview{};
        char preview_storage[192];
        if (ok && label && g_ui_touch_lists && (row.view.type == 1 || row.view.type == 3) &&
            ui_private_row_preview(source, row.view.id, {preview_storage, sizeof(preview_storage)}, &preview) &&
            preview.glyphed) {
            UiRect line_rectangle = ui_private_row_subtitle_rectangle(label->content_rectangle);
            line_rectangle.right = row_text_right(scene, i, label->content_rectangle);
            const float width = shell_text_width(
                source.measure, row.view.id, kUiPrivateRowPreviewMeasure, preview.line, kUiPrivateRowPreviewStyle,
                ui_rect_width(line_rectangle) - kUiPrivateRowPreviewGlyph - kUiPrivateRowPreviewGlyphGap);
            ok = ui_icon_paint(stream, preview.glyph, ui_private_row_preview_glyph(line_rectangle, width),
                               preview.positive ? theme.tokens.text.positive
                                                : ui_private_row_preview_color(
                                                      theme, selected || (row.view.unread && !row.view.muted)));
        }
#endif
        UiPrivateRowChip chip{};
        if (ok && label && row.view.type == 1 &&
            row_chip(source, private_row, row.label, label->content_rectangle,
                     row_name_right(scene, i, source, row.view.id, label->content_rectangle),
                     line.bytes != 0, &chip) &&
            chip.kind != UiPrivateRowChipKind::none)
            ok = ui_badge_paint(chip.badge, scene.widgets, theme, stream);
        if (ok && closable && !row.view.mention_count)
            ok = ui_icon_paint(stream, UiIcon::close, ui_private_row_close_rectangle(layout->rectangle),
                               theme.text_secondary);
    }
    return paint_stream_pop_clip(stream) && ok;
}
UiRect ui_private_header_avatar(const UiScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // A page in the chat's place on Home (the Servers page) holds the header: no DM's avatar over its title.
    if (scene.layout_flags & ui_shell_layout_page) return {};
#endif
    const auto* title = ui_scene_node(scene, UiSemantic::title_bar);
    const auto* label = ui_scene_node(scene, UiSemantic::title_label);
    if (!title || !label) return {};
    const float middle = (title->rectangle.top + title->rectangle.bottom) * .5f;
    return {label->rectangle.left, middle - kUiPrivateHeaderAvatar * .5f,
            label->rectangle.left + kUiPrivateHeaderAvatar, middle + kUiPrivateHeaderAvatar * .5f};
}
bool ui_private_header_overlay_paint(const UiScene& scene, const UiPrivateRowSource& source, u64 channel_id,
                                     const Theme& theme, PaintStream* stream) noexcept {
    const PrivateRow private_row = find_row(source.state, channel_id);
    const auto* channel = private_row.channel;
    const auto avatar = ui_private_header_avatar(scene);
    if (!channel || !channel_is_private(channel->type) || !ui_rect_has_area(avatar)) return true;
    if (!decorations(stream, source, private_row, channel->type, avatar, theme.base_lower,
                     nullptr, theme, false))
        return false;
    char line[192];
    UiPrivateHeaderActivity activity{};
    return !ui_private_header_activity(scene, source, channel_id, {line, sizeof(line)}, &activity) ||
           activity.glyph == UiActivityGlyph::none ||
           ui_icon_paint(stream, ui_activity_glyph_icon(activity.glyph), activity.icon, theme.text_secondary);
}
namespace {
// The header's line: the first activity by the official priority (competing,
// streaming, playing, then the rest; rich presence, then the newer first),
// and "+N" for the other distinct activities while no custom status text
// takes the line. Custom status is never counted.
Utf8View header_line(const UiPrivateRowSource& source, u64 channel_id, const Slice<char>& storage,
                     UiActivityGlyph* glyph) noexcept {
    // A line means a one-to-one conversation with its peer.
    const PrivateRow row = find_row(source.state, channel_id);
    const Utf8View plain = peer_activity(source, row, storage, glyph);
    UserActivitySet set{};
    if (!plain.bytes || !user_activity_find(source.users->activities, row.peer, &set)) return plain;
    u8 order[kUserActivityMaximum];
    const u32 ordered = profile_activity_order(set, {order, kUserActivityMaximum});
    u32 count = 0;
    for (u32 i = 0; i < ordered; ++i)
        if (set.items[order[i]].type != UserActivityType::custom) order[count++] = order[i];
    if (!count) return plain;
    const auto* global = user_appearance_find(source.users->appearance, row.peer);
    char text[kAppearanceActivityBytes];
    UiActivityStatus status{};
    if (!ui_activity_status(&set.items[order[0]], user_appearance_find_activity(source.users->appearance, row.peer),
                            global && global->bot, {text, sizeof(text)}, &status))
        return plain;
    *glyph = status.glyph;
    u32 used = 0;
    const auto put = [&](Utf8View value) noexcept {
        const u32 bytes = utf8_truncated_length(value, static_cast<u32>(storage.count) - used);
        copy_bytes(storage.data + used, value.data, bytes);
        used += bytes;
    };
    if (status.emoji.bytes) {
        put(status.emoji);
        if (status.text.bytes) put(utf8_literal(" "));
    }
    put(status.text);
    if (count > 1 && status.text.data == text && !(global && global->bot)) {
        char digits[24] = {' ', '+'};
        put({digits, 2 + decimal_write(digits + 2, count - 1)});
    }
    return {storage.data, used};
}
} // namespace
// The header name's measured width in `room` DIPs on one line (the peer's display-name face), with the peer.
static bool header_name_width(const UiPrivateRowSource& source, u64 channel_id, float room, float* width,
                              u64* peer_out) noexcept {
    const PrivateRow row = find_row(source.state, channel_id);
    const auto* channel = row.channel;
    if (!channel || channel->type != 1 || !source.measure || room <= 0 || !row.member) return false;
    // The name as the header shows it (shell_text_presentation): after the avatar, one line.
    char name_storage[512];
    const Utf8View name = private_channel_title(*source.state, source.users, *channel, {name_storage, sizeof(name_storage)});
    const auto* appearance = user_appearance_find(source.users->appearance, row.peer);
    const u16 font = appearance ? appearance->name.font_id : 0;
    UiTextMeasureValue measured{};
    if (!name.bytes ||
        !ui_text_measure_cache_measure(source.measure,
                                       {{0x484E414D, hash64_words(kHash64Seed, name.data, name.bytes), 0, font, 0},
                                        name,
                                        {},
                                        {room, 64},
                                        true,
                                        profile_name_face(font)},
                                       &measured)
             .ok())
        return false;
    *width = measured.size.width;
    *peer_out = row.peer;
    return true;
}
float ui_private_header_identity_width(const UiPrivateRowSource& source, u64 channel_id) noexcept {
    float width = 0;
    u64 peer = 0;
    return header_name_width(source, channel_id, 4096.f, &width, &peer) ? kUiPrivateHeaderAvatar + 8.f + width : 0.f;
}
bool ui_private_header_identity(const UiScene& scene, const UiPrivateRowSource& source, u64 channel_id,
                                UiPrivateHeaderIdentity* output) noexcept {
    reset_value(output);
    const auto* title = ui_scene_node(scene, UiSemantic::title_bar);
    const auto* label = ui_scene_node(scene, UiSemantic::title_label);
    if (!title || !label || scene.view != UiShellView::private_channels) return false;
    const float left = label->rectangle.left + kUiPrivateHeaderAvatar + 8.f;
    const float room = label->rectangle.right - left;
    float width = 0;
    if (!header_name_width(source, channel_id, room, &width, &output->user)) return false;
    output->avatar = ui_private_header_avatar(scene);
    output->name = {left, title->rectangle.top, left + minimum(room, width), title->rectangle.bottom};
    return true;
}
bool ui_private_header_activity(const UiScene& scene, const UiPrivateRowSource& source, u64 channel_id,
                                const Slice<char>& storage, UiPrivateHeaderActivity* output) noexcept {
    reset_value(output);
    UiPrivateHeaderIdentity identity{};
    if (!ui_private_header_identity(scene, source, channel_id, &identity)) return false;
    const auto* title = ui_scene_node(scene, UiSemantic::title_bar);
    const auto* label = ui_scene_node(scene, UiSemantic::title_label);
    output->line = header_line(source, channel_id, storage, &output->glyph);
    if (!output->line.bytes) return false;
    const float start = identity.name.right + kUiPrivateHeaderActivityGap;
    if (label->rectangle.right - start < kUiPrivateHeaderActivityMinimum) return false;
    const UiRect line{start, title->rectangle.top, label->rectangle.right, title->rectangle.bottom};
    output->icon = output->glyph != UiActivityGlyph::none ? ui_activity_glyph_rectangle(line) : UiRect{};
    output->text = ui_activity_glyph_text(line, output->glyph);
    return ui_rect_width(output->text) > 0;
}
bool ui_private_member_owner_paint(const MemberListScene& scene, const Theme& theme,
                                   PaintStream* stream) noexcept {
    if (!scene.count || !member_list_group_owner(scene)) return true;
    if (!paint_stream_push_clip(stream, scene.viewport)) return false;
    bool ok = true;
    for (u32 i = 0; ok && i < scene.count; ++i) {
        const UiRect crown = member_list_crown_rectangle(scene, i);
        if (ui_rect_width(crown) > 0)
            ok = ui_icon_paint(stream, UiIcon::crown, crown, theme.tokens.accent.warning);
    }
    return paint_stream_pop_clip(stream) && ok;
}

#if defined(MAICORD_TOUCH_SHELL)
Utf8View ui_compact_age(u64 seconds, Slice<char> storage) noexcept {
    static constexpr struct {
        u64 seconds;
        char unit[3];
    } kUnits[]{{365 * 86'400ull, "y"}, {30 * 86'400ull, "mo"}, {86'400, "d"}, {3'600, "h"}, {60, "m"}};
    u32 unit = 0;
    while (unit + 1 < sizeof(kUnits) / sizeof(kUnits[0]) && seconds < kUnits[unit].seconds) ++unit;
    if (storage.count < 8) return {};
    // Five digits and two letters at most.
    u32 used = decimal_write(storage.data, clamp_value<u64>(seconds / kUnits[unit].seconds, 1, 99'999));
    for (const char* c = kUnits[unit].unit; *c; ++c) storage.data[used++] = *c;
    return {storage.data, used};
}
#endif
} // namespace maicord
