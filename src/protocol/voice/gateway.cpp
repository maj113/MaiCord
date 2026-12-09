#include "maicord/protocol/voice/gateway.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/gateway/events.hpp"
#include "../encoding/json_command_writer.hpp"
#include "../encoding/json_field_lists.hpp"

namespace maicord {
GatewayEndpointError voice_gateway_endpoint(Utf8View server, GatewayEndpoint* output) noexcept {
    if (!server.bytes) return GatewayEndpointError::invalid_input;
    u32 path = 0;
    while (path < server.bytes && server.data[path] != '/') ++path;
    // The parser rejects these lengths too; the checks bound the copy.
    if (path >= kGatewayEndpointAuthorityCapacity) return GatewayEndpointError::invalid_authority;
    if (server.bytes - path >= kGatewayEndpointTargetCapacity)
        return GatewayEndpointError::output_too_small;
    for (u32 i = 0; i < server.bytes; ++i)
        if (server.data[i] == '?' || server.data[i] == '#') return GatewayEndpointError::invalid_authority;
    char url[6 + kGatewayEndpointAuthorityCapacity + kGatewayEndpointTargetCapacity];
    copy_bytes(url, "wss://", 6);
    copy_bytes(url + 6, server.data, server.bytes);
    // The parser writes the output only on success.
    const auto error = gateway_endpoint_parse_with_policy({url, 6 + server.bytes},
                                                          GatewayEndpointPolicy::voice_v9_json, output);
    if (error != GatewayEndpointError::none) return error;
    if (output->port == 80 || output->port == 443) {
        output->authority_bytes = output->host_bytes + (server.data[0] == '[' ? 2u : 0u);
        output->authority[output->authority_bytes] = 0;
        output->port = 443;
        clear_bytes(output->service_wide, sizeof(output->service_wide));
        output->service_wide[0] = L'4';
        output->service_wide[1] = L'4';
        output->service_wide[2] = L'3';
    }
    return GatewayEndpointError::none;
}

namespace {
struct EnvelopeRead {
    VoiceGatewayEnvelope envelope;
    GatewayDecodeError error;
    u32 seen;
};
bool field(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& read = *static_cast<EnvelopeRead*>(opaque);
    const u32 bit = protocol_detail::member_bit<"op", "d", "seq">(name);
    if (!bit)
        return true;
    if (read.seen & bit) {
        read.error = GatewayDecodeError::duplicate_field;
        return false;
    }
    read.seen |= bit;
    if (bit == 2) {
        read.envelope.data = value;
        return true;
    }
    if (bit == 4 && value.kind == JsonValueKind::null_value)
        return true;
    u64 number = 0;
    if (!json_value_to_u64(value, &number) || number > (bit == 1 ? 255u : 65535u)) {
        read.error = bit == 1 ? GatewayDecodeError::invalid_opcode : GatewayDecodeError::invalid_sequence;
        return false;
    }
    if (bit == 1)
        read.envelope.opcode = static_cast<u8>(number);
    else {
        read.envelope.sequence = static_cast<u16>(number);
        read.envelope.has_sequence = true;
    }
    return true;
}
using protocol_detail::EncodedString;
using protocol_detail::write_json_command;
using Writer = protocol_detail::JsonCommandWriter;
void sequence(Writer& writer, i32 value) noexcept {
    if (value == -1)
        writer.put("-1");
    else
        writer.put(static_cast<u32>(value));
}
bool session_fields(const VoiceGatewaySession& session, EncodedString* id, EncodedString* token) noexcept {
    return session.server_id && session.channel_id &&
           protocol_detail::encoded_string(session.session_id, true, id) &&
           protocol_detail::encoded_string(session.token, true, token);
}
bool sequence_valid(i32 value) noexcept {
    return value >= -1 && value <= 65535;
}
void session_fields(Writer& writer, const VoiceGatewaySession& session, const EncodedString& id,
                    const EncodedString& token) noexcept {
    writer.put("\"server_id\":", snowflake_text(session.server_id), ",\"channel_id\":",
               snowflake_text(session.channel_id), ",\"session_id\":", id, ",\"token\":", token);
}
} // namespace

GatewayDecodeResult voice_gateway_decode_json(Utf8View input, Slice<u32> scratch, u32 maximum_depth,
                                              VoiceGatewayEnvelope* output) noexcept {
    const auto scan = json_scan_structurals_avx1(input, scratch);
    if (!scan.ok())
        return {GatewayDecodeError::scan_failed, scan.error};
    EnvelopeRead context{};
    const auto read =
        json_visit_root_object(input, {scratch.data, scan.count}, maximum_depth, field, &context);
    if (!read.ok())
        return {context.error != GatewayDecodeError::none ? context.error : GatewayDecodeError::invalid_json,
                JsonScanError::none, read.error};
    if (!(context.seen & 1))
        return {GatewayDecodeError::missing_opcode};
    if (!(context.seen & 2))
        return {GatewayDecodeError::missing_data};
    *output = context.envelope;
    return {};
}

bool voice_gateway_decode_binary(ConstSlice<u8> input, VoiceGatewayBinary* output) noexcept {
    if (input.count < 3)
        return false;
    *output = {{input.data + 3, input.count - 3}, byte_load_be16(input.data), input[2]};
    return true;
}

GatewayEventDecodeResult voice_gateway_decode_heartbeat_ack(JsonValue data, Slice<u32> scratch,
    u32 maximum_depth, u64* nonce) noexcept {
    if (data.kind != JsonValueKind::object)
        return {data.source_offset, GatewayEventDecodeError::invalid_input};
    struct Read { u64 nonce; bool seen; GatewayEventDecodeError error; } value{};
    const auto visit = [](void* opaque, JsonString name, JsonValue field) noexcept {
        auto& read = *static_cast<Read*>(opaque);
        if (!json_string_equals_ascii(name, utf8_literal("t"))) return true;
        if (read.seen) { read.error = GatewayEventDecodeError::duplicate_field; return false; }
        read.seen = true;
        if (!json_value_to_u64(field, &read.nonce)) { read.error = GatewayEventDecodeError::invalid_data; return false; }
        return true;
    };
    const auto scan = json_scan_structurals_avx1(data.source, scratch);
    if (!scan.ok()) return {data.source_offset + scan.error_offset, GatewayEventDecodeError::scan_failed, scan.error};
    const auto read = json_visit_root_object(data.source, {scratch.data, scan.count}, maximum_depth, visit, &value);
    if (!read.ok()) return {data.source_offset + read.error_offset,
        value.error != GatewayEventDecodeError::none ? value.error : GatewayEventDecodeError::invalid_json,
        JsonScanError::none, read.error};
    if (!value.seen) return {data.source_offset, GatewayEventDecodeError::missing_required_field};
    *nonce = value.nonce;
    return {};
}
GatewayCommandWriteResult voice_gateway_write_identify(const VoiceGatewayIdentify& identify,
                                                       Slice<u8> output) noexcept {
    EncodedString id{}, token{};
    if (!identify.user_id || !session_fields(identify.session, &id, &token) || identify.streams.count > 8 ||
        (identify.streams.count && !identify.streams.data))
        return {0, GatewayCommandError::invalid_input};
    for (u32 i = 0; i != identify.streams.count; ++i)
        if (!identify.streams[i].rid || identify.streams[i].quality > 100 ||
            (identify.streams[i].type != VoiceStreamType::video && identify.streams[i].type != VoiceStreamType::screen))
            return {0, GatewayCommandError::invalid_input};
    return write_json_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":0,\"d\":{");
        session_fields(writer, identify.session, id, token);
        // Unset ssrc/active/rtx_ssrc/limits are omitted.
        writer.put(",\"user_id\":", snowflake_text(identify.user_id), ",\"max_dave_protocol_version\":",
                   identify.max_dave_protocol_version, ",\"video\":", identify.video, ",\"streams\":[");
        for (u32 i = 0; i != identify.streams.count; ++i) {
            const auto& stream = identify.streams[i];
            if (i)
                writer.put(',');
            if (stream.type == VoiceStreamType::screen)
                writer.put("{\"type\":\"screen\",\"rid\":");
            else
                writer.put("{\"type\":\"video\",\"rid\":");
            writer.put(snowflake_text(stream.rid), ",\"quality\":", stream.quality, '}');
        }
        writer.put("]}}");
    });
}
GatewayCommandWriteResult voice_gateway_write_resume(const VoiceGatewaySession& session, i32 sequence_ack,
                                                     Slice<u8> output) noexcept {
    EncodedString id{}, token{};
    if (!sequence_valid(sequence_ack) || !session_fields(session, &id, &token))
        return {0, GatewayCommandError::invalid_input};
    return write_json_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":7,\"d\":{");
        session_fields(writer, session, id, token);
        writer.put(",\"seq_ack\":");
        sequence(writer, sequence_ack);
        writer.put("}}");
    });
}
GatewayCommandWriteResult voice_gateway_write_heartbeat(u64 nonce, i32 sequence_ack,
                                                        Slice<u8> output) noexcept {
    if (!sequence_valid(sequence_ack))
        return {0, GatewayCommandError::invalid_input};
    return write_json_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":3,\"d\":{\"t\":", nonce, ",\"seq_ack\":");
        sequence(writer, sequence_ack);
        writer.put("}}");
    });
}
GatewayCommandWriteResult voice_gateway_write_speaking(u32 flags, u32 ssrc, Slice<u8> output) noexcept {
    if (flags > 7 || !ssrc)
        return {0, GatewayCommandError::invalid_input};
    return write_json_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":5,\"d\":{\"speaking\":", flags, ",\"delay\":0,\"ssrc\":", ssrc, "}}");
    });
}
// As the official desktop clients: a server that lost the session (crash, unknown server) gets a new session at once,
// because a resume would only be refused with 4006; the codes the documentation calls final, or that a reconnect
// would only repeat (our payload, credentials or capabilities), end the call; any other close, or a transport loss,
// resumes.
VoiceCloseAction voice_gateway_close_action(u16 close_code) noexcept {
    switch (close_code) {
    case 4006: // Session no longer valid.
    case 4009: // Session timed out.
    case 4011: // Server not found.
    case 4015: // Voice server crashed.
        return VoiceCloseAction::reconnect_fresh;
    case 4001: // Unknown opcode.
    case 4002: // Failed to decode payload.
    case 4003: // Not authenticated.
    case 4004: // Authentication failed.
    case 4005: // Already authenticated.
    case 4012: // Unknown protocol.
    case 4014: // Disconnected (kicked, or the main Gateway session ended).
    case 4016: // Unknown encryption mode.
    case 4017: // E2EE (DAVE) required.
    case 4020: // Bad request.
    case 4021: // Rate limited.
    case 4022: // Disconnected (channel deleted, voice server changed, call ended).
        return VoiceCloseAction::stop;
    default:
        return VoiceCloseAction::resume;
    }
}
} // namespace maicord
