#pragma once

#include "maicord/model/chat/private_preview.hpp"
#include "maicord/protocol/http/rest.hpp"

namespace maicord {

// Preload Messages (Userdoccers: https://docs.discord.food/resources/message#preload-messages): POST
// /channels/preload-messages {"channel_ids":[...]} answers the last message of up to 100 private channels, as message
// objects without reactions. Discord's mobile client asks it for the conversations its DM list shows.
inline constexpr u32 kPreloadMessagesMaximumChannels = 100;
// The target, and a body for the most channels: {"channel_ids":[ 100 snowflakes of up to 20 digits, quoted ]}.
inline constexpr u32 kPreloadMessagesTargetBytes = 40, kPreloadMessagesBodyBytes = 17 + 100 * 23;
struct PreloadMessagesRequest {
    u64 channel_ids[kPreloadMessagesMaximumChannels];
    u32 count;
};
struct PreloadMessagesWriteResult {
    u32 target_bytes, body_bytes;
    bool ok;
};
// False (nothing written) for no channels, more than kPreloadMessagesMaximumChannels, a zero ID or too little room.
PreloadMessagesWriteResult preload_messages_write(const PreloadMessagesRequest& request, Slice<u8> target,
                                                  Slice<u8> body) noexcept;
RestRouteKey preload_messages_route() noexcept;

// Reads the answer's array of messages and gives each one's preview input to `visit`: its ID, channel, author, type,
// voice flag and content; its attachments' and embeds' count and media; the first embed's title, description and URL;
// the first sticker's name, the first mention, the poll's question, a Checkpoint card's label, a forward, and a call's
// state (ongoing while it has no end, joined when `self_user_id` took part). Text decodes into `text` (one message's at
// a time, valid during the visit). A message without an ID, channel or author, or whose text does not fit, is left
// out. False for a body that is not a JSON array or a visit that refuses.
using PreloadMessagesVisitor = bool (*)(void* context, const PrivatePreviewInput& message) noexcept;
bool preload_messages_decode(Utf8View body, Slice<u32> structurals, Slice<char> text, u64 self_user_id,
                             PreloadMessagesVisitor visit, void* context) noexcept;

} // namespace maicord
