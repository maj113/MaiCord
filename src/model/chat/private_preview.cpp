#include "maicord/model/chat/private_preview.hpp"

#include "maicord/core/ascii.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord {
namespace {

constexpr u32 kFirstCapacity = 32;

// The first record whose channel is not below `channel_id`.
u32 lower_bound(const PrivatePreviewStore& store, u64 channel_id) noexcept {
    return sorted_lower_bound(store.count, [&](u32 at) noexcept { return store.records[at].channel_id < channel_id; });
}

// Folds `text` into `out` (kPrivatePreviewTextBytes + 4 bytes: a few more than the line keeps, so the cut finds the
// code point that crosses its end); the bytes it took.
u32 fold(Utf8View text, char* out) noexcept {
    constexpr u32 room = kPrivatePreviewTextBytes + 4;
    u32 used = 0;
    bool space = false;
    for (u32 i = 0; i < text.bytes && used < room; ++i) {
        const char c = text.data[i];
        if (ascii_is_space(c)) {
            space = used != 0;
            continue;
        }
        if (space) {
            out[used++] = ' ';
            space = false;
            if (used == room) break;
        }
        out[used++] = c;
    }
    return used;
}

bool shows_text(Utf8View text) noexcept {
    for (u32 i = 0; i < text.bytes; ++i)
        if (!ascii_is_space(text.data[i])) return true;
    return false;
}

// The kind that counts items all of one medium; `mixed` for any other set.
PrivatePreviewKind medium(u8 media, PrivatePreviewKind mixed) noexcept {
    return media == private_preview_image   ? PrivatePreviewKind::images
           : media == private_preview_video ? PrivatePreviewKind::videos
           : media == private_preview_audio ? PrivatePreviewKind::audio
                                            : mixed;
}

// A content message's line, by the first part that it has; false for a message with none.
bool content_line(const PrivatePreviewInput& input, PrivatePreviewKind* kind, u32* count, Utf8View* text) noexcept {
    *kind = PrivatePreviewKind::text;
    if (input.embeds == 1 && input.embed_title.bytes && input.content.bytes &&
        utf8_equal(input.embed_url, input.content))
        *text = input.embed_title;
    else if (shows_text(input.content)) *text = input.content;
    else if (input.voice) *kind = PrivatePreviewKind::voice;
    else if (input.attachments) {
        *kind = medium(input.attachment_media, PrivatePreviewKind::files);
        *count = input.attachments;
    } else if (input.embeds && medium(input.embed_media, PrivatePreviewKind::text) != PrivatePreviewKind::text) {
        *kind = medium(input.embed_media, PrivatePreviewKind::text);
        *count = input.embeds;
    } else if (shows_text(input.embed_title)) *text = input.embed_title;
    else if (shows_text(input.embed_description)) *text = input.embed_description;
    else if (input.embeds) {
        *kind = PrivatePreviewKind::links;
        *count = input.embeds;
    } else if (shows_text(input.sticker)) {
        *kind = PrivatePreviewKind::sticker;
        *text = input.sticker;
    } else if (shows_text(input.poll)) {
        *kind = PrivatePreviewKind::poll;
        *text = input.poll;
    } else if (shows_text(input.checkpoint)) *text = input.checkpoint;
    else if (input.forwarded) *kind = PrivatePreviewKind::forward;
    else return false;
    return true;
}

// The line `input` shows; false for a message with none.
bool line(const PrivatePreviewInput& input, PrivatePreview* out) noexcept {
    reset_value(out);
    PrivatePreviewKind kind = PrivatePreviewKind::text;
    u32 count = 0;
    Utf8View text{};
    switch (input.type) {
    case 0:  // DEFAULT
    case 19: // REPLY
    case 20: // CHAT_INPUT_COMMAND
    case 23: // CONTEXT_MENU_COMMAND
    case 24: // AUTO_MODERATION_ACTION
    case 46: // POLL_RESULT
        if (!content_line(input, &kind, &count, &text)) return false;
        break;
    case 1: // RECIPIENT_ADD
        if (!input.member_id) return false;
        kind = PrivatePreviewKind::member_added;
        break;
    case 2: // RECIPIENT_REMOVE
        kind = PrivatePreviewKind::member_removed;
        break;
    case 3: // CALL
        kind = input.call_ongoing  ? PrivatePreviewKind::call_ongoing
               : input.call_joined ? PrivatePreviewKind::call_ended
                                   : PrivatePreviewKind::call_missed;
        break;
    case 4: // CHANNEL_NAME_CHANGE: the content is the new name.
        kind = PrivatePreviewKind::renamed;
        text = input.content;
        break;
    case 5: // CHANNEL_ICON_CHANGE
        kind = PrivatePreviewKind::icon;
        break;
    case 6: // CHANNEL_PINNED_MESSAGE
        kind = PrivatePreviewKind::pinned;
        break;
    default: return false;
    }
    char folded[kPrivatePreviewTextBytes + 4];
    const u32 used = fold(text, folded);
    out->text_bytes = static_cast<u8>(utf8_truncated_length({folded, used}, kPrivatePreviewTextBytes));
    copy_bytes(out->text, folded, out->text_bytes);
    out->kind = kind;
    out->count = static_cast<u8>(minimum(count, 255u));
    out->channel_id = input.channel_id;
    out->message_id = input.message_id;
    out->author_id = input.author_id;
    // A member who left removed themself.
    out->member_id = kind == PrivatePreviewKind::member_removed && !input.member_id ? input.author_id : input.member_id;
    return true;
}

// Every record comes from line(), which clears it first.
bool same(const PrivatePreview& a, const PrivatePreview& b) noexcept {
    return bytes_equal(&a, &b, sizeof(PrivatePreview));
}

bool grow(PrivatePreviewStore* store) noexcept {
    const u32 capacity = store->capacity ? store->capacity * 2 : kFirstCapacity;
    auto* records = commit_pages<PrivatePreview>(usize{capacity} * sizeof(PrivatePreview));
    if (!records) return false;
    if (store->records) {
        copy_bytes(records, store->records, store->count * u32{sizeof(PrivatePreview)});
        pages_release(store->records, usize{store->capacity} * sizeof(PrivatePreview));
    }
    store->records = records;
    store->capacity = capacity;
    return true;
}

} // namespace

bool private_preview_store_note(PrivatePreviewStore* store, const PrivatePreviewInput& input) noexcept {
    PrivatePreview preview;
    if (!input.channel_id || !input.message_id || !line(input, &preview)) return false;
    const u32 at = lower_bound(*store, input.channel_id);
    if (at < store->count && store->records[at].channel_id == input.channel_id) {
        PrivatePreview& shown = store->records[at];
        if (shown.message_id > input.message_id || same(shown, preview)) return false;
        shown = preview;
    } else {
        if (store->count == store->capacity && !grow(store)) return false;
        copy_bytes(store->records + at + 1, store->records + at, (store->count - at) * u32{sizeof(PrivatePreview)});
        store->records[at] = preview;
        ++store->count;
    }
    return true;
}

bool private_preview_store_edit(PrivatePreviewStore* store, const PrivatePreviewInput& input) noexcept {
    const u32 at = lower_bound(*store, input.channel_id);
    if (at == store->count || store->records[at].channel_id != input.channel_id ||
        store->records[at].message_id != input.message_id)
        return false;
    PrivatePreview preview;
    if (!line(input, &preview))
        return private_preview_store_delete(store, input.channel_id, input.message_id);
    if (same(store->records[at], preview)) return false;
    store->records[at] = preview;
    return true;
}

bool private_preview_store_restore(PrivatePreviewStore* store, ConstSlice<PrivatePreview> records) noexcept {
    for (u32 i = 0; i < records.count; ++i)
        if (!records[i].channel_id || !records[i].message_id ||
            (i && records[i - 1].channel_id >= records[i].channel_id))
            return false;
    while (store->capacity < records.count)
        if (!grow(store)) return false;
    if (records.count)
        copy_bytes(store->records, records.data, records.count * u32{sizeof(PrivatePreview)});
    store->count = records.count;
    return true;
}

bool private_preview_store_delete(PrivatePreviewStore* store, u64 channel_id, u64 message_id) noexcept {
    const u32 at = lower_bound(*store, channel_id);
    if (at == store->count || store->records[at].channel_id != channel_id ||
        store->records[at].message_id != message_id)
        return false;
    copy_bytes(store->records + at, store->records + at + 1, (store->count - at - 1) * u32{sizeof(PrivatePreview)});
    --store->count;
    return true;
}

void private_preview_store_release(PrivatePreviewStore* store) noexcept {
    if (store->records) pages_release(store->records, usize{store->capacity} * sizeof(PrivatePreview));
    reset_value(store);
}

} // namespace maicord
