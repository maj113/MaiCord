#include "maicord/app/gateway/user_settings.hpp"
#include "dispatch_common.hpp"
#include "maicord/protocol/user/settings_proto.hpp"

namespace maicord {
namespace {

// Publishes extracted groups, behind them the partial marker of a partial update (tag kUserSettingsPartialField,
// varint 1); output holds three bytes more for it.
GatewayClientDispatchRouteResult publish_groups(GatewayClientDispatchKind kind, u8* output, u32 bytes, bool partial,
                                                u64 sequence, bool has_sequence, u64 now_ms,
                                                bool (*publish)(void*, const GatewayClientEvent&,
                                                                ConstSlice<u8>) noexcept,
                                                void* context) noexcept {
    if (partial) {
        constexpr u32 key = kUserSettingsPartialField << 3;
        output[bytes++] = static_cast<u8>((key & 127) | 128);
        output[bytes++] = static_cast<u8>(key >> 7);
        output[bytes++] = 1;
    }
    GatewayClientEvent event = gateway_dispatch_event(kind, sequence, now_ms);
    event.has_sequence = has_sequence;
    event.dispatch_payload_bytes = bytes;
    GatewayClientDispatchRouteResult result{};
    if (!publish(context, event, {output, bytes}))
        result.error = GatewayClientDispatchRouteError::payload_capacity;
    return result;
}

} // namespace

GatewayClientDispatchRouteResult gateway_client_publish_user_settings(
    JsonValue settings_proto, JsonValue session_hash, bool partial, Slice<char> storage, u64 sequence,
    bool has_sequence, u64 now_ms, bool (*publish)(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept,
    void* context) noexcept {
    GatewayClientDispatchRouteResult result{};
    constexpr u32 output_bytes = kUserSettingsProtoArenaBytes + 16;
    // A READY without settings (missing or "") is an empty message: every
    // setting at its default and editable, as the official client loads it. A
    // partial update without settings carries only a new session hash
    // (AUTH_SESSION_CHANGE).
    JsonString text{};
    if (settings_proto.source.data && !json_value_as_string(settings_proto, &text)) {
        result.error = GatewayClientDispatchRouteError::decode;
        return result;
    }
    // Groups occupy the front; escaped base64 is unescaped behind them.
    Utf8View encoded = text.encoded;
    if (text.has_escapes) {
        const auto decoded = json_string_decode_utf8(text, {storage.data + output_bytes, storage.count - output_bytes});
        if (!decoded.ok()) {
            result.error = GatewayClientDispatchRouteError::payload_capacity;
            return result;
        }
        encoded = {storage.data + output_bytes, decoded.bytes};
    }
    char hash_storage[kUserSettingsSessionHashBytes];
    Utf8View hash{};
    JsonString hash_text{};
    if (session_hash.source.data && json_value_as_string(session_hash, &hash_text)) {
        const auto decoded = json_string_decode_utf8(hash_text, {hash_storage, sizeof(hash_storage)});
        if (decoded.ok())
            hash = {hash_storage, decoded.bytes};
    }
    if (!encoded.bytes && partial && !hash.bytes)
        return result;
    const Slice<u8> output{reinterpret_cast<u8*>(storage.data), output_bytes};
    const auto extracted = user_settings_proto_extract_base64(encoded, kUserSettingsStoredGroups, hash,
                                                              {output.data, kUserSettingsProtoArenaBytes});
    if (!extracted.ok()) {
        result.error = GatewayClientDispatchRouteError::decode;
        return result;
    }
    if (partial && !extracted.present_mask && !hash.bytes)
        return result;
    return publish_groups(GatewayClientDispatchKind::user_settings, output.data, extracted.bytes, partial, sequence,
                          has_sequence, now_ms, publish, context);
}

GatewayClientDispatchRouteResult gateway_client_publish_frecency_settings(
    JsonValue settings_proto, bool partial, Slice<char> storage, GatewayClientLargeRecord large, u64 sequence,
    bool has_sequence, u64 now_ms, bool (*publish)(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept,
    void* context) noexcept {
    GatewayClientDispatchRouteResult result{};
    JsonString text{};
    if (!json_value_as_string(settings_proto, &text) || text.has_escapes) {
        result.error = GatewayClientDispatchRouteError::decode;
        return result;
    }
    // The app reads the groups (frecency_settings.cpp): the network thread only copies the text and the flag.
    const u32 bytes = text.encoded.bytes + 1;
    Slice<char> output = storage;
    if (bytes > storage.count &&
        (bytes > kGatewayClientGuildRecordCapacity || !large.acquire(large.context, bytes, &output)))
        output = {};
    if (output.count) {
        copy_bytes(output.data, text.encoded.data, text.encoded.bytes);
        output.data[text.encoded.bytes] = partial;
    }
    return publish_groups(GatewayClientDispatchKind::frecency_settings, reinterpret_cast<u8*>(output.data),
                          output.count ? bytes : 0, false, sequence, has_sequence, now_ms, publish, context);
}

} // namespace maicord
