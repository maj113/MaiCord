#pragma once

#include "maicord/protocol/gateway/events.hpp"
#include "maicord/protocol/messages/reaction.hpp"

namespace maicord {

enum class GatewayMessageReactionEventKind : u8 { add, remove, remove_all, remove_emoji };

struct GatewayMessageReactionEvent {
    u64 message_id;
    u64 channel_id;
    u64 user_id;
#if defined(MAICORD_TOUCH_SHELL)
    // An add's message_author_id: the author of the message reacted to (0 when absent, as in a debounced batch), for
    // Android's reaction notifications.
    u64 message_author_id;
#endif
    u64 emoji_id;
    Utf8View name;
    MessageReactionType type;
    GatewayMessageReactionEventKind kind;
    bool animated;
};

// `data` is a value of `document`, which stays intact.
GatewayEventDecodeResult gateway_decode_message_reaction(
    const JsonIndexedDocument& document, JsonValue data, u32 maximum_depth,
    Slice<char> name_output, GatewayMessageReactionEventKind kind,
    GatewayMessageReactionEvent* output) noexcept;

struct GatewayReactionBatchVisitResult {
    GatewayEventDecodeResult decoded;
    u32 visited;
    bool cancelled;

    constexpr bool ok() const noexcept { return decoded.ok() && !cancelled; }
};

// Validate the complete debounced batch before the first synchronous callback,
// then visit one normal add per user entry in wire order, including repeats.
// `data` is read through `document`, which holds it (the frame's index); nothing is scanned.
// Names borrow name_scratch until the next callback. The callback must not
// modify or invalidate data, its index or name_scratch during the
// visit. False stops immediately; visited counts only accepted callbacks.
// name_scratch is disjoint from the document.
GatewayReactionBatchVisitResult gateway_visit_message_reaction_add_many(
    const JsonIndexedDocument& document, JsonValue data, u32 maximum_depth, Slice<char> name_scratch,
    void* context, bool (*visit)(void*, const GatewayMessageReactionEvent&) noexcept) noexcept;

struct GatewayMessagePollVoteEvent;
// MESSAGE_POLL_VOTE_ADD_MANY (debounced votes, {channel_id, message_id,
// guild_id?, votes: [{answer_id, users: [id]}]}) under the same contract:
// the whole batch validates first, then one vote add per user entry is
// visited in wire order with batched set.
GatewayReactionBatchVisitResult gateway_visit_message_poll_vote_add_many(
    const JsonIndexedDocument& document, JsonValue data, u32 maximum_depth, void* context,
    bool (*visit)(void*, const GatewayMessagePollVoteEvent&) noexcept) noexcept;

} // namespace maicord
