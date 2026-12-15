#pragma once
#include "maicord/model/chat/read_state.hpp"
#include "maicord/protocol/gateway/payload.hpp"

namespace maicord {
// Snapshots past the 128 KiB mailbox payload use the 1 MiB large record.
inline constexpr u32 kGatewayReadStateMaximumEntries = 32768;
// Snapshots pack ReadStateEntry records (pointer-free) by ascending channel ID. Unknown channel IDs remain
// meaningful and must reach the typed model consumer.
struct GatewayClientReadStateEvent {
    ReadStateEntry entry; // MESSAGE_ACK only; snapshots use payload records.
    u64 version;
    u32 record_count;
    bool partial;
    bool version_known;
};
static_assert(sizeof(GatewayClientReadStateEvent) <= 128);
struct GatewayClientEvent;
struct GatewayClientDispatchRouteResult;
struct GatewayClientLargeRecord;
// Metadata validates the complete root envelope, including duplicate/type
// guards, without decoding entries. Used before READY removes old channels.
GatewayClientDispatchRouteResult gateway_client_read_state_metadata(JsonValue data,
    Slice<u32> scratch, u32 maximum_depth, GatewayClientReadStateEvent* output) noexcept;
// No descriptor/payload is published on error. Caller-owned storage is staging
// scratch and may be touched; one complete validated snapshot is the output.
// A snapshot larger than `storage` is routed again into `large` (if given),
// and the payload then points there.
GatewayClientDispatchRouteResult gateway_client_route_read_state_snapshot(JsonValue data,
    Slice<u32> scratch, u32 maximum_depth, Slice<char> storage,
    GatewayClientEvent* event, ConstSlice<u8>* payload, GatewayClientLargeRecord large) noexcept;
GatewayClientDispatchRouteResult gateway_client_route_message_ack(const GatewayEnvelope& envelope,
    Slice<u32> scratch, u32 maximum_depth, GatewayClientEvent* event,
    ConstSlice<u8>* payload) noexcept;
// Record `index` of a read state snapshot payload as gateway_client_route_read_state_snapshot wrote it.
ReadStateEntry gateway_client_read_state_record(ConstSlice<u8> payload, u32 index) noexcept;
}
