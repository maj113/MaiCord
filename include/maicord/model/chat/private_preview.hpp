#pragma once

#include "maicord/core/utf.hpp"
#include "maicord/model/chat/sorted_search.hpp"

namespace maicord {

// The touch shell's conversation previews (Discord's mobile DM list: the last message under each conversation's
// name). One record for each conversation whose last message the client has seen: from MESSAGE_CREATE, UPDATE and
// DELETE, the conversation's loaded messages and POST /channels/preload-messages (protocol/messages/preload.hpp).
// Sorted by channel; committed on demand, 128 bytes a conversation.
inline constexpr u32 kPrivatePreviewTextBytes = 92;
// What the line shows (Discord 358.0's formatMessagePreview, PhoenixRE). A content message's line follows its author:
// the text (the content, or an embed's title or description), "Sent a voice message", a count of images, videos,
// audio files, mixed files or links, a sticker's name, a poll's question or "Forwarded a message". A system
// message's sentence names its author itself: a group's member added or removed, a call, the group's new name
// (the text) or icon, a pinned message.
enum class PrivatePreviewKind : u8 {
    text,
    voice,
    images,
    videos,
    audio,
    files,
    links,
    sticker,
    poll,
    forward,
    member_added,
    member_removed,
    call_ongoing,
    call_missed,
    call_ended,
    renamed,
    icon,
    pinned,
};
// True for the kinds whose line follows "Name: " or "You: ".
constexpr bool private_preview_authored(PrivatePreviewKind kind) noexcept {
    return kind <= PrivatePreviewKind::forward;
}
struct PrivatePreview {
    u64 channel_id, message_id, author_id;
    // The member that a group's member_added or member_removed names (the author for one who left).
    u64 member_id;
    PrivatePreviewKind kind;
    // The images, videos, audio files, files or links (at most 255).
    u8 count;
    u8 text_bytes;
    char text[kPrivatePreviewTextBytes];
    u8 reserved;
};
static_assert(sizeof(PrivatePreview) == 128);

struct PrivatePreviewStore {
    PrivatePreview* records;
    u32 count, capacity;
};

// The media of an attachment or an embed, as bits: a message whose attachments (or embeds) are all one medium counts
// them by it.
enum PrivatePreviewMedia : u8 {
    private_preview_image = 1,
    private_preview_video = 2,
    private_preview_audio = 4,
    private_preview_other = 8,
};
// An attachment's content_type ("image/png") or an embed's type (Userdoccers: image, video and gifv, a video shown
// as a GIF, carry one medium). Inline: the Preload Messages decoder (maicord_protocol) reads them.
inline u8 private_preview_attachment_media(Utf8View content_type) noexcept {
    return utf8_starts_with(content_type, utf8_literal("image/"))   ? private_preview_image
           : utf8_starts_with(content_type, utf8_literal("video/")) ? private_preview_video
           : utf8_starts_with(content_type, utf8_literal("audio/")) ? private_preview_audio
                                                                     : private_preview_other;
}
inline u8 private_preview_embed_media(Utf8View type) noexcept {
    return utf8_equal(type, utf8_literal("image")) ? private_preview_image
           : utf8_equal(type, utf8_literal("video")) || utf8_equal(type, utf8_literal("gifv")) ? private_preview_video
                                                                                               : private_preview_other;
}

struct PrivatePreviewInput {
    u64 channel_id, message_id, author_id;
    Utf8View content;
    // The first sticker's name, the poll's question, and the first embed's title, description and URL.
    Utf8View sticker, poll, embed_title, embed_description, embed_url;
    // A shared Checkpoint card's label (gateway_checkpoint_label).
    Utf8View checkpoint;
    // The first mentioned user: the member a group's RECIPIENT_ADD or RECIPIENT_REMOVE names.
    u64 member_id;
    // Discord's message type (Userdoccers: https://docs.discord.food/resources/message#message-type).
    u16 type;
    // The attachments and embeds (at most 255 counted) and the PrivatePreviewMedia bits of all of them.
    u8 attachments, embeds, attachment_media, embed_media;
    // A voice message (flag IS_VOICE_MESSAGE), a forwarded one (message snapshots); a call (type 3) still going on,
    // and one this account took part in.
    bool voice, forwarded, call_ongoing, call_joined;
};

// Shows `input` for its conversation unless the conversation shows a newer message. Text folds to one line (each run
// of white space becomes one space, none leads) cut at a code point to kPrivatePreviewTextBytes. A content message
// (DEFAULT, REPLY, CHAT_INPUT_COMMAND, CONTEXT_MENU_COMMAND, AUTO_MODERATION_ACTION, POLL_RESULT) shows, by the first
// that it has: a single embed's title when its URL is the content; the content; a voice message; its attachments;
// its embeds (by medium, else the first one's title or description, else as links); a sticker; a poll; a Checkpoint
// card's label; a forwarded message. The system messages of a conversation (types 1 to 6) show their kind;
// RECIPIENT_ADD needs its member. Any other message shows nothing new. False when nothing changed (or the store could
// not grow).
bool private_preview_store_note(PrivatePreviewStore* store, const PrivatePreviewInput& input) noexcept;
// An edit of the message a conversation shows changes its line; other edits change nothing.
bool private_preview_store_edit(PrivatePreviewStore* store, const PrivatePreviewInput& input) noexcept;
// The message a conversation shows was deleted: the conversation shows none until another one comes.
bool private_preview_store_delete(PrivatePreviewStore* store, u64 channel_id, u64 message_id) noexcept;
// Replaces the store's records with saved ones (an account image's, so a resumed start shows its lines in its first
// frame). False, with nothing changed, for records not in channel order, without IDs, or that the store cannot hold.
bool private_preview_store_restore(PrivatePreviewStore* store, ConstSlice<PrivatePreview> records) noexcept;
void private_preview_store_release(PrivatePreviewStore* store) noexcept;
// Inline: the shared conversation rows (maicord_ui) read the store without linking its writers.
inline const PrivatePreview* private_preview_store_find(const PrivatePreviewStore& store, u64 channel_id) noexcept {
    const u32 low =
        sorted_lower_bound(store.count, [&](u32 at) noexcept { return store.records[at].channel_id < channel_id; });
    return low < store.count && store.records[low].channel_id == channel_id ? store.records + low : nullptr;
}
} // namespace maicord
