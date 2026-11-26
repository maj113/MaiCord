#pragma once
#include "maicord/protocol/gateway/commands.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/gateway/events.hpp"

namespace maicord {
// One copied pending request. A new channel supersedes unsent old interest;
// same-channel backpressure never silently drops an admitted batch. A name
// search (the composer's @mention lookup) has its own last-write-wins slot,
// so typing never displaces visible-author batches or the reverse.
struct GatewayMemberRequestOwner {
    GatewayGuildMemberRequest pending;
    bool occupied;
    GatewayGuildMemberRequest query;
    bool query_pending;
    u64 batch_sent_nonce, query_sent_nonce;
    bool batch_current, query_current;
};

inline bool gateway_member_request_equal(const GatewayGuildMemberRequest& a,
                                         const GatewayGuildMemberRequest& b) noexcept {
    if (a.guild_id != b.guild_id || a.channel_id != b.channel_id || a.nonce != b.nonce ||
        a.user_count != b.user_count || a.limit != b.limit || a.query_bytes != b.query_bytes)
        return false;
    for (u32 index = 0; index < a.user_count; ++index)
        if (a.user_ids[index] != b.user_ids[index])
            return false;
    for (u32 index = 0; index < a.query_bytes; ++index)
        if (a.query[index] != b.query[index])
            return false;
    return true;
}
// request is valid (gateway_client_request_guild_members tests gateway_guild_member_request_valid first).
// A request the server does not answer is not sent again: the next keystroke or the author cooldown asks again, as
// in both official clients.
inline bool gateway_member_request_admit(GatewayMemberRequestOwner* owner,
                                         const GatewayGuildMemberRequest& request) noexcept {
    if (gateway_guild_member_request_is_query(request)) {
        if (owner->query_current && owner->query.nonce == request.nonce)
            return gateway_member_request_equal(owner->query, request);
        copy_value(&owner->query, request);
        owner->query_pending = true;
        owner->query_current = true;
        owner->query_sent_nonce = 0;
        return true;
    }
    if (owner->batch_current && owner->pending.nonce == request.nonce)
        return gateway_member_request_equal(owner->pending, request);
    if (owner->occupied && owner->pending.guild_id == request.guild_id &&
        owner->pending.channel_id == request.channel_id) {
        if (owner->pending.nonce != request.nonce || owner->pending.user_count != request.user_count)
            return false;
        for (u32 i = 0; i < request.user_count; ++i)
            if (owner->pending.user_ids[i] != request.user_ids[i])
                return false;
        return true;
    }
    copy_value(&owner->pending, request);
    owner->occupied = true;
    owner->batch_current = true;
    owner->batch_sent_nonce = 0;
    return true;
}
// The next request to send: an interactive name search first.
inline const GatewayGuildMemberRequest* gateway_member_request_next(const GatewayMemberRequestOwner& owner) noexcept {
    if (owner.query_pending)
        return &owner.query;
    if (owner.occupied)
        return &owner.pending;
    return nullptr;
}
// Retires the request gateway_member_request_next returned once it is sent.
inline void gateway_member_request_sent(GatewayMemberRequestOwner* owner,
                                        const GatewayGuildMemberRequest* sent = nullptr) noexcept {
    if (!sent)
        sent = gateway_member_request_next(*owner);
    if (sent == &owner->query) {
        owner->query_pending = false;
        owner->query_sent_nonce = owner->query.nonce;
    } else if (sent == &owner->pending) {
        owner->occupied = false;
        owner->batch_sent_nonce = owner->pending.nonce;
    }
}
// Cancels an unsent visible-author batch; a pending name search remains.
inline void gateway_member_request_cancel_batch(GatewayMemberRequestOwner* owner) noexcept {
    owner->occupied = false;
    owner->batch_current = false;
    owner->batch_sent_nonce = 0;
}
inline void gateway_member_request_cancel_query(GatewayMemberRequestOwner* owner) noexcept {
    owner->query_pending = false;
    owner->query_current = false;
    owner->query_sent_nonce = 0;
}
inline void gateway_member_request_complete(GatewayMemberRequestOwner* owner,
                                            const GatewayMemberChunkReceipt& receipt) noexcept {
    if (!receipt.nonce || !receipt.chunk_count || receipt.chunk_index != receipt.chunk_count - 1)
        return;
    if (owner->query_current && owner->query.guild_id == receipt.guild_id &&
        owner->query_sent_nonce == receipt.nonce)
        gateway_member_request_cancel_query(owner);
    if (owner->batch_current && owner->pending.guild_id == receipt.guild_id &&
        owner->batch_sent_nonce == receipt.nonce)
        gateway_member_request_cancel_batch(owner);
}
// A new connection retires the UI work of the old one.
inline void gateway_member_request_reset_connection(GatewayMemberRequestOwner* owner) noexcept {
    gateway_member_request_cancel_batch(owner);
    gateway_member_request_cancel_query(owner);
}
} // namespace maicord
