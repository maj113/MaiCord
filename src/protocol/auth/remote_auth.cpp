#include "maicord/protocol/auth/remote_auth.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "../encoding/json_field_lists.hpp"
#include "maicord/protocol/encoding/base64url.hpp"

namespace maicord {
namespace {

enum RemoteAuthField : u32 {
    field_op = 1u << 0,
    field_timeout = 1u << 1,
    field_heartbeat_interval = 1u << 2,
    field_encrypted_nonce = 1u << 3,
    field_fingerprint = 1u << 4,
    field_encrypted_user_payload = 1u << 5,
    field_ticket = 1u << 6,
    field_encrypted_token = 1u << 7,
};

struct DecodeContext {
    JsonString op;
    JsonString encrypted_nonce;
    JsonString fingerprint;
    JsonString encrypted_user_payload;
    JsonString ticket;
    JsonString encrypted_token;
    u64 timeout_ms;
    u64 heartbeat_interval_ms;
    u32 fields;
    u32 error_offset;
    RemoteAuthError error;
};

RemoteAuthDecodeResult failure(RemoteAuthError error, u32 offset = 0,
                               JsonScanError scan_error = JsonScanError::none,
                               JsonReadError read_error = JsonReadError::none,
                               Base64Error base64_error = Base64Error::none) noexcept {
    return RemoteAuthDecodeResult{offset, error, scan_error, read_error, base64_error};
}

bool mark(DecodeContext* context, u32 field, u32 offset) noexcept {
    if ((context->fields & field) != 0) {
        context->error = RemoteAuthError::duplicate_field;
        context->error_offset = offset;
        return false;
    }
    context->fields |= field;
    return true;
}

bool read_string(DecodeContext* context, JsonString name, JsonValue value, u32 field,
                 JsonString* output) noexcept {
    if (!mark(context, field, name.source_offset)) {
        return false;
    }
    if (!json_value_as_string(value, output) || output->has_escapes) {
        context->error = RemoteAuthError::invalid_field;
        context->error_offset = value.source_offset;
        return false;
    }
    return true;
}

bool read_u64(DecodeContext* context, JsonString name, JsonValue value, u32 field, u64* output) noexcept {
    if (!mark(context, field, name.source_offset)) {
        return false;
    }
    if (!json_value_to_u64(value, output)) {
        context->error = RemoteAuthError::invalid_field;
        context->error_offset = value.source_offset;
        return false;
    }
    return true;
}

bool visit_packet(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<DecodeContext*>(opaque);
    const u32 index = protocol_detail::member_index<"op", "timeout_ms", "heartbeat_interval", "encrypted_nonce",
                                                    "fingerprint", "encrypted_user_payload", "ticket",
                                                    "encrypted_token">(name);
    if (index > 7) {
        return true;
    }
    if (index == 1 || index == 2) {
        return read_u64(context, name, value, 1u << index,
                        index == 1 ? &context->timeout_ms : &context->heartbeat_interval_ms);
    }
    JsonString* output = &context->op;
    switch (index) {
    case 3: output = &context->encrypted_nonce; break;
    case 4: output = &context->fingerprint; break;
    case 5: output = &context->encrypted_user_payload; break;
    case 6: output = &context->ticket; break;
    case 7: output = &context->encrypted_token; break;
    default: break;
    }
    return read_string(context, name, value, 1u << index, output);
}

// The failure of a string that is not padded standard Base64 of one RSA block, else none.
RemoteAuthDecodeResult check_rsa_block(const JsonString& string) noexcept {
    const Base64Result result = base64_decode(string.encoded, Slice<u8>{nullptr, 0});
    if (result.error == Base64Error::output_too_small && result.bytes == kRemoteAuthRsaBytes) {
        return failure(RemoteAuthError::none);
    }
    return failure(RemoteAuthError::invalid_field, string.source_offset, JsonScanError::none, JsonReadError::none,
                   result.error);
}

RemoteAuthDecodeResult parse(const Utf8View& body, const Slice<u32>& structural_scratch, u32 maximum_depth,
                             DecodeContext* context) noexcept {
    if (!body.data || body.bytes == 0 || body.bytes > kRemoteAuthMaximumPacketBytes ||
        !structural_scratch.data || structural_scratch.count == 0 || maximum_depth == 0) {
        return failure(body.bytes > kRemoteAuthMaximumPacketBytes ? RemoteAuthError::packet_too_large
                                                                  : RemoteAuthError::invalid_input);
    }
    const JsonScanResult scan = json_scan_structurals_avx1(body, structural_scratch);
    if (!scan.ok()) {
        return failure(RemoteAuthError::scan_failed, scan.error_offset, scan.error);
    }
    const JsonReadResult read = json_visit_root_object(
        body, ConstSlice<u32>{structural_scratch.data, scan.count}, maximum_depth, visit_packet, context);
    if (!read.ok()) {
        return failure(context->error != RemoteAuthError::none ? context->error
                                                               : RemoteAuthError::invalid_json,
                       context->error != RemoteAuthError::none ? context->error_offset : read.error_offset,
                       JsonScanError::none, read.error);
    }
    return failure(RemoteAuthError::none);
}

RemoteAuthWriteResult write_literal(Utf8View literal, Slice<char> output) noexcept {
    if (output.count < literal.bytes) {
        return RemoteAuthWriteResult{literal.bytes, RemoteAuthWriteError::output_too_small};
    }
    copy_bytes(output.data, literal.data, literal.bytes);
    return RemoteAuthWriteResult{literal.bytes, RemoteAuthWriteError::none};
}

RemoteAuthWriteResult write_safe_field(const Utf8View& prefix, const Utf8View& value,
                                       const Utf8View& suffix, const Slice<char>& output) noexcept {
    // Every caller validates its value to a few hundred bytes first.
    const u32 required = prefix.bytes + value.bytes + suffix.bytes;
    if (required > output.count || (required != 0 && !output.data)) {
        return RemoteAuthWriteResult{required, RemoteAuthWriteError::output_too_small};
    }
    copy_bytes(output.data, prefix.data, prefix.bytes);
    copy_bytes(output.data ? output.data + prefix.bytes : nullptr, value.data, value.bytes);
    copy_bytes(output.data ? output.data + prefix.bytes + value.bytes : nullptr, suffix.data, suffix.bytes);
    return RemoteAuthWriteResult{required, RemoteAuthWriteError::none};
}

bool safe_wire_string(Utf8View value) noexcept {
    if (value.bytes == 0 || !utf8_validate(value).valid) {
        return false;
    }
    for (u32 index = 0; index < value.bytes; ++index) {
        const u8 character = static_cast<u8>(value.data[index]);
        if (character < 0x20 || character == '"' || character == '\\') {
            return false;
        }
    }
    return true;
}

} // namespace

RemoteAuthDecodeResult remote_auth_decode_server_packet(Utf8View body, Slice<u32> structural_scratch,
                                                        u32 maximum_depth, Slice<char> text,
                                                        RemoteAuthPacket* packet) noexcept {
    DecodeContext context{};
    const RemoteAuthDecodeResult parsed = parse(body, structural_scratch, maximum_depth, &context);
    if (!parsed.ok()) {
        return parsed;
    }
    if ((context.fields & field_op) == 0) {
        return failure(RemoteAuthError::missing_field);
    }
    // read_string admits no escaped string, so the op compares byte for byte.
    const u32 op = protocol_detail::member_index<"hello", "nonce_proof", "pending_remote_init", "pending_ticket",
                                                 "pending_login", "cancel", "heartbeat_ack">(context.op);
    static_assert(static_cast<u32>(RemoteAuthPacketKind::heartbeat_ack) == 7);
    RemoteAuthPacket decoded{};
    JsonString packet_text{};
    switch (op) {
    case 0:
        if ((context.fields & (field_timeout | field_heartbeat_interval)) !=
                (field_timeout | field_heartbeat_interval) ||
            context.timeout_ms == 0 || context.timeout_ms > 600000ull ||
            context.heartbeat_interval_ms == 0 || context.heartbeat_interval_ms > 120000ull) {
            return failure(RemoteAuthError::invalid_field, context.op.source_offset);
        }
        decoded.timeout_ms = static_cast<u32>(context.timeout_ms);
        decoded.heartbeat_interval_ms = static_cast<u32>(context.heartbeat_interval_ms);
        break;
    case 1:
    case 3: {
        const bool nonce = op == 1;
        if ((context.fields & (nonce ? field_encrypted_nonce : field_encrypted_user_payload)) == 0) {
            return failure(RemoteAuthError::missing_field);
        }
        packet_text = nonce ? context.encrypted_nonce : context.encrypted_user_payload;
        const RemoteAuthDecodeResult checked = check_rsa_block(packet_text);
        if (!checked.ok()) {
            return checked;
        }
        break;
    }
    case 2: {
        if ((context.fields & field_fingerprint) == 0) {
            return failure(RemoteAuthError::missing_field);
        }
        const Base64UrlResult checked = base64url_decode(context.fingerprint.encoded, Slice<u8>{nullptr, 0});
        if (checked.error != Base64UrlError::output_too_small || checked.bytes != kRemoteAuthFingerprintBytes) {
            return failure(RemoteAuthError::invalid_field, context.fingerprint.source_offset);
        }
        packet_text = context.fingerprint;
        break;
    }
    case 4:
        if ((context.fields & field_ticket) == 0 || context.ticket.encoded.bytes == 0 ||
            context.ticket.encoded.bytes > kRemoteAuthMaximumTicketBytes) {
            return failure(RemoteAuthError::invalid_field, context.ticket.source_offset);
        }
        packet_text = context.ticket;
        break;
    case 5:
    case 6:
        break;
    default:
        return failure(RemoteAuthError::unsupported_operation, context.op.source_offset);
    }
    decoded.kind = static_cast<RemoteAuthPacketKind>(op + 1);

    if (packet_text.encoded.bytes > text.count || (packet_text.encoded.bytes != 0 && !text.data)) {
        return failure(RemoteAuthError::output_too_small, packet_text.source_offset);
    }
    copy_bytes(text.data, packet_text.encoded.data, packet_text.encoded.bytes);
    decoded.text_bytes = packet_text.encoded.bytes;
    *packet = decoded;
    return failure(RemoteAuthError::none);
}

bool remote_auth_parse_user_preview(Utf8View payload, RemoteAuthUserPreview* preview) noexcept {
    u64 user_id = 0;
    u32 index = 0;
    for (; index < payload.bytes && payload.data[index] != ':'; ++index) {
        const u32 digit = static_cast<u8>(payload.data[index]) - u32{'0'};
        if (digit > 9 || user_id > (~0ull - digit) / 10ull)
            return false;
        user_id = user_id * 10ull + digit;
    }
    // The username follows the third separator and may hold more.
    for (u32 separators = 0; index < payload.bytes && separators < 3; ++index)
        separators += payload.data[index] == ':';
    const Utf8View username{payload.data + index, payload.bytes - index};
    if (user_id == 0 || username.bytes == 0 || !utf8_validate(username).valid)
        return false;
    *preview = RemoteAuthUserPreview{user_id, username};
    return true;
}

RemoteAuthWriteResult remote_auth_write_init(Utf8View encoded_public_key, Slice<char> output) noexcept {
    const Base64Result checked = base64_decode(encoded_public_key, Slice<u8>{nullptr, 0});
    if (checked.error != Base64Error::output_too_small || checked.bytes < 256 || checked.bytes > 320) {
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    }
    return write_safe_field(utf8_literal("{\"op\":\"init\",\"encoded_public_key\":\""), encoded_public_key,
                            utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_nonce_proof(Utf8View nonce, Slice<char> output) noexcept {
    const Base64UrlResult checked = base64url_decode(nonce, Slice<u8>{nullptr, 0});
    if (checked.error != Base64UrlError::output_too_small || checked.bytes == 0 ||
        checked.bytes > kRemoteAuthMaximumNonceBytes) {
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    }
    return write_safe_field(utf8_literal("{\"op\":\"nonce_proof\",\"nonce\":\""), nonce,
                            utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_heartbeat(Slice<char> output) noexcept {
    return write_literal(utf8_literal("{\"op\":\"heartbeat\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_ticket_request(Utf8View ticket, Slice<char> output) noexcept {
    if (ticket.bytes > kRemoteAuthMaximumTicketBytes || !safe_wire_string(ticket)) {
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    }
    return write_safe_field(utf8_literal("{\"ticket\":\""), ticket, utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_qr_url(Utf8View fingerprint, Slice<char> output) noexcept {
    const Base64UrlResult checked = base64url_decode(fingerprint, Slice<u8>{nullptr, 0});
    if (checked.error != Base64UrlError::output_too_small || checked.bytes != kRemoteAuthFingerprintBytes) {
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    }
    return write_safe_field(utf8_literal("https://discord.com/ra/"), fingerprint, Utf8View{}, output);
}

RemoteAuthDecodeResult remote_auth_decode_ticket_response(Utf8View body, Slice<u32> structural_scratch,
                                                          u32 maximum_depth, Slice<char> encrypted_token,
                                                          u32* encrypted_token_bytes) noexcept {
    DecodeContext context{};
    const RemoteAuthDecodeResult parsed = parse(body, structural_scratch, maximum_depth, &context);
    if (!parsed.ok()) {
        return parsed;
    }
    if ((context.fields & field_encrypted_token) == 0) {
        return failure(RemoteAuthError::missing_field);
    }
    const RemoteAuthDecodeResult checked = check_rsa_block(context.encrypted_token);
    if (!checked.ok()) {
        return checked;
    }
    if (context.encrypted_token.encoded.bytes > encrypted_token.count || !encrypted_token.data) {
        return failure(RemoteAuthError::output_too_small, context.encrypted_token.source_offset);
    }
    copy_bytes(encrypted_token.data, context.encrypted_token.encoded.data, context.encrypted_token.encoded.bytes);
    *encrypted_token_bytes = context.encrypted_token.encoded.bytes;
    return failure(RemoteAuthError::none);
}

} // namespace maicord
