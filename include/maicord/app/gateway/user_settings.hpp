#pragma once
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"

namespace maicord {

// Publishes one user_settings dispatch whose payload holds the stored
// PreloadedUserSettings groups (protocol/user/settings_proto.hpp), the session hash
// when given, and the partial marker for USER_SETTINGS_PROTO_UPDATE. An
// empty or groupless partial update publishes nothing. storage must not
// alias the JSON sources.
GatewayClientDispatchRouteResult gateway_client_publish_user_settings(
    JsonValue settings_proto, JsonValue session_hash, bool partial, Slice<char> storage, u64 sequence,
    bool has_sequence, u64 now_ms, bool (*publish)(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept,
    void* context) noexcept;
// Publishes one frecency_settings dispatch for a USER_SETTINGS_PROTO_UPDATE of type 2: its base64 text and behind
// it one byte, 1 for a partial update. A text larger than storage goes to the large record. One larger than that
// publishes an empty payload, which tells the app that its copy is stale.
GatewayClientDispatchRouteResult gateway_client_publish_frecency_settings(
    JsonValue settings_proto, bool partial, Slice<char> storage, GatewayClientLargeRecord large, u64 sequence,
    bool has_sequence, u64 now_ms, bool (*publish)(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept,
    void* context) noexcept;

} // namespace maicord
