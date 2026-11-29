#pragma once
#include "maicord/core/base.hpp"

namespace maicord {
// Request Channel Info (opcode 43) pacing, as the official client sends it: at
// most once per guild per Gateway session. A new session (READY or RESUMED)
// and a guild's GUILD_CREATE allow it again. Sends also take the connection's
// outbound rate limit; a request the server does not answer is not sent again.
inline constexpr u32 kGatewayChannelInfoRequested = 64;
inline constexpr u32 kGatewayChannelInfoPending = 8;
struct GatewayChannelInfoRequests {
    u64 requested[kGatewayChannelInfoRequested]; // Ring of guilds asked this session.
    u32 requested_next, requested_count;
    u64 pending[kGatewayChannelInfoPending];
    u32 pending_count;
};

inline bool gateway_channel_info_requested(const GatewayChannelInfoRequests& owner, u64 guild_id) noexcept {
    for (u32 i = 0; i < owner.requested_count; ++i)
        if (owner.requested[i] == guild_id)
            return true;
    return false;
}
inline bool gateway_channel_info_queued(const GatewayChannelInfoRequests& owner, u64 guild_id) noexcept {
    for (u32 i = 0; i < owner.pending_count; ++i)
        if (owner.pending[i] == guild_id)
            return true;
    return false;
}
// guild_id is not zero (the one caller, gateway_client_request_channel_info, tests it). False for a guild already
// asked this session or queued, or a full queue.
inline bool gateway_channel_info_admit(GatewayChannelInfoRequests* owner, u64 guild_id) noexcept {
    if (gateway_channel_info_requested(*owner, guild_id) ||
        gateway_channel_info_queued(*owner, guild_id) || owner->pending_count == kGatewayChannelInfoPending)
        return false;
    owner->pending[owner->pending_count++] = guild_id;
    return true;
}
// The first queued guild, or 0.
inline u64 gateway_channel_info_next(const GatewayChannelInfoRequests& owner) noexcept {
    return owner.pending_count ? owner.pending[0] : 0;
}
// guild_id is the admitted guild that gateway_channel_info_next gave.
inline void gateway_channel_info_sent(GatewayChannelInfoRequests* owner, u64 guild_id) noexcept {
    for (u32 i = 0; i < owner->pending_count; ++i)
        if (owner->pending[i] == guild_id) {
            for (u32 j = i + 1; j < owner->pending_count; ++j)
                owner->pending[j - 1] = owner->pending[j];
            --owner->pending_count;
            break;
        }
    if (gateway_channel_info_requested(*owner, guild_id))
        return;
    owner->requested[owner->requested_next] = guild_id;
    owner->requested_next = (owner->requested_next + 1) % kGatewayChannelInfoRequested;
    if (owner->requested_count < kGatewayChannelInfoRequested)
        ++owner->requested_count;
}
inline void gateway_channel_info_forget(GatewayChannelInfoRequests* owner, u64 guild_id) noexcept {
    for (u32 i = 0; guild_id && i < owner->requested_count; ++i)
        if (owner->requested[i] == guild_id)
            owner->requested[i] = 0;
}
// READY or RESUMED: every guild may be asked again; queued guilds stay queued.
inline void gateway_channel_info_reset_session(GatewayChannelInfoRequests* owner) noexcept {
    for (auto& guild : owner->requested)
        guild = 0;
    owner->requested_next = owner->requested_count = 0;
}
} // namespace maicord
