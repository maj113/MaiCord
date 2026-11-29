#pragma once
// A guild event's role as the client reads it: the role offsets, then the record at one of them.
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/model/chat/chat_state.hpp"

namespace maicord {
inline bool guild_role_read(const GatewayClientEvent& event, ConstSlice<u8> payload, u32 index,
                            GatewayClientRoleMutation* role, Utf8View* name = nullptr) noexcept {
    u32 offsets[kGuildRoleMaximum];
    Utf8View ignored{};
    if (index >= event.state.role_count ||
        !gateway_client_event_guild_role_offsets(event, payload, {offsets, kGuildRoleMaximum}))
        return false;
    gateway_client_event_guild_role_at(payload, offsets[index], role, name ? name : &ignored);
    return true;
}
} // namespace maicord
