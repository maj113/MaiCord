#include "maicord/protocol/auth/remote_auth.hpp"

#include "maicord/core/ascii.hpp"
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
    if (!mark(context, field, name.source_offset)) return false;
    if (!json_value_as_string(value, output) || output->has_escapes) {
        context->error = RemoteAuthError::invalid_field;
        context->error_offset = value.source_offset;
        return false;
    }
    return true;
}

bool read_u64(DecodeContext* context, JsonString name, JsonValue value, u32 field, u64* output) noexcept {
    if (!mark(context, field, name.source_offset)) return false;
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
    if (index > 7) return true;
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
    if (result.error == Base64Error::output_too_small && result.bytes == kRemoteAuthRsaBytes)
        return failure(RemoteAuthError::none);
    return failure(RemoteAuthError::invalid_field, string.source_offset, JsonScanError::none, JsonReadError::none,
                   result.error);
}

RemoteAuthDecodeResult parse(const Utf8View& body, const Slice<u32>& structural_scratch, u32 maximum_depth,
                             DecodeContext* context) noexcept {
    if (body.bytes == 0 || body.bytes > kRemoteAuthMaximumPacketBytes ||
        !structural_scratch.data || structural_scratch.count == 0 || maximum_depth == 0) {
        return failure(body.bytes > kRemoteAuthMaximumPacketBytes ? RemoteAuthError::packet_too_large
                                                                  : RemoteAuthError::invalid_input);
    }
    const JsonScanResult scan = json_scan_structurals_avx1(body, structural_scratch);
    if (!scan.ok()) return failure(RemoteAuthError::scan_failed, scan.error_offset, scan.error);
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

RemoteAuthWriteResult write_safe_field(const Utf8View& prefix, const Utf8View& value,
                                       const Utf8View& suffix, const Slice<char>& output) noexcept {
    // Every caller gives a nonempty prefix and validates its value to a few hundred bytes first.
    const u32 required = prefix.bytes + value.bytes + suffix.bytes;
    if (required > output.count || !output.data)
        return RemoteAuthWriteResult{required, RemoteAuthWriteError::output_too_small};
    copy_bytes(output.data, prefix.data, prefix.bytes);
    copy_bytes(output.data + prefix.bytes, value.data, value.bytes);
    copy_bytes(output.data + prefix.bytes + value.bytes, suffix.data, suffix.bytes);
    return RemoteAuthWriteResult{required, RemoteAuthWriteError::none};
}

bool safe_wire_string(Utf8View value) noexcept {
    if (value.bytes == 0 || !utf8_validate(value).valid) return false;
    for (u32 index = 0; index < value.bytes; ++index) {
        const u8 character = static_cast<u8>(value.data[index]);
        if (character < 0x20 || character == '"' || character == '\\') return false;
    }
    return true;
}

} // namespace

RemoteAuthDecodeResult remote_auth_decode_server_packet(Utf8View body, Slice<u32> structural_scratch,
                                                        u32 maximum_depth, Slice<char> text,
                                                        RemoteAuthPacket* packet) noexcept {
    DecodeContext context{};
    const RemoteAuthDecodeResult parsed = parse(body, structural_scratch, maximum_depth, &context);
    if (!parsed.ok()) return parsed;
    if ((context.fields & field_op) == 0) return failure(RemoteAuthError::missing_field);
    // read_string admits no escaped string, so the op compares byte for byte.
    const u32 op = protocol_detail::member_index<"hello", "nonce_proof", "pending_remote_init", "pending_ticket",
                                                 "pending_login", "cancel", "heartbeat_ack">(context.op);
    static_assert(static_cast<u32>(RemoteAuthPacketKind::heartbeat_ack) == 7);
    RemoteAuthPacket decoded{};
    JsonString packet_text{};
    switch (op) {
    case 0:
        // As the desktop client: no upper bounds, a heartbeat at least each second, timeout_ms optional (zero).
        if ((context.fields & field_heartbeat_interval) == 0)
            return failure(RemoteAuthError::invalid_field, context.op.source_offset);
        decoded.timeout_ms = static_cast<u32>(minimum<u64>(context.timeout_ms, ~0u));
        decoded.heartbeat_interval_ms = static_cast<u32>(clamp_value<u64>(context.heartbeat_interval_ms, 1000, ~0u));
        break;
    case 1:
    case 3: {
        const bool nonce = op == 1;
        if ((context.fields & (nonce ? field_encrypted_nonce : field_encrypted_user_payload)) == 0)
            return failure(RemoteAuthError::missing_field);
        packet_text = nonce ? context.encrypted_nonce : context.encrypted_user_payload;
        const RemoteAuthDecodeResult checked = check_rsa_block(packet_text);
        if (!checked.ok()) return checked;
        break;
    }
    case 2: {
        if ((context.fields & field_fingerprint) == 0) return failure(RemoteAuthError::missing_field);
        const Base64Result checked = base64url_decode(context.fingerprint.encoded, Slice<u8>{nullptr, 0});
        if (checked.error != Base64Error::output_too_small || checked.bytes != kRemoteAuthFingerprintBytes)
            return failure(RemoteAuthError::invalid_field, context.fingerprint.source_offset);
        packet_text = context.fingerprint;
        break;
    }
    case 4:
        if ((context.fields & field_ticket) == 0 || context.ticket.encoded.bytes == 0 ||
            context.ticket.encoded.bytes > kRemoteAuthMaximumTicketBytes)
            return failure(RemoteAuthError::invalid_field, context.ticket.source_offset);
        packet_text = context.ticket;
        break;
    default: // cancel and heartbeat_ack carry no text; an op this client does not know gets kind none
        break;
    }
    decoded.kind = static_cast<RemoteAuthPacketKind>(op < 7 ? op + 1 : 0);

    if (packet_text.encoded.bytes > text.count)
        return failure(RemoteAuthError::output_too_small, packet_text.source_offset);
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
        if (digit > 9 || user_id > (~0ull - digit) / 10ull) return false;
        user_id = user_id * 10ull + digit;
    }
    // The username follows the third separator and may hold more.
    for (u32 separators = 0; index < payload.bytes && separators < 3; ++index)
        separators += payload.data[index] == ':';
    const Utf8View username{payload.data + index, payload.bytes - index};
    if (user_id == 0 || username.bytes == 0 || !utf8_validate(username).valid) return false;
    *preview = RemoteAuthUserPreview{user_id, username};
    return true;
}

RemoteAuthWriteResult remote_auth_write_init(Utf8View encoded_public_key, Slice<char> output) noexcept {
    const Base64Result checked = base64_decode(encoded_public_key, Slice<u8>{nullptr, 0});
    if (checked.error != Base64Error::output_too_small || checked.bytes < 256 || checked.bytes > 320)
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    return write_safe_field(utf8_literal("{\"op\":\"init\",\"encoded_public_key\":\""), encoded_public_key,
                            utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_nonce_proof(Utf8View nonce, Slice<char> output) noexcept {
    const Base64Result checked = base64url_decode(nonce, Slice<u8>{nullptr, 0});
    if (checked.error != Base64Error::output_too_small || checked.bytes == 0 ||
        checked.bytes > kRemoteAuthMaximumNonceBytes)
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    return write_safe_field(utf8_literal("{\"op\":\"nonce_proof\",\"nonce\":\""), nonce,
                            utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_heartbeat(Slice<char> output) noexcept {
    return write_safe_field(utf8_literal("{\"op\":\"heartbeat\"}"), Utf8View{}, Utf8View{}, output);
}

RemoteAuthWriteResult remote_auth_write_ticket_request(Utf8View ticket, Slice<char> output) noexcept {
    if (ticket.bytes > kRemoteAuthMaximumTicketBytes || !safe_wire_string(ticket))
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    return write_safe_field(utf8_literal("{\"ticket\":\""), ticket, utf8_literal("\"}"), output);
}

RemoteAuthWriteResult remote_auth_write_qr_url(Utf8View fingerprint, Slice<char> output) noexcept {
    const Base64Result checked = base64url_decode(fingerprint, Slice<u8>{nullptr, 0});
    if (checked.error != Base64Error::output_too_small || checked.bytes != kRemoteAuthFingerprintBytes)
        return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    return write_safe_field(utf8_literal("https://discord.com/ra/"), fingerprint, Utf8View{}, output);
}

RemoteAuthDecodeResult remote_auth_decode_ticket_response(Utf8View body, Slice<u32> structural_scratch,
                                                          u32 maximum_depth, Slice<char> encrypted_token,
                                                          u32* encrypted_token_bytes) noexcept {
    DecodeContext context{};
    const RemoteAuthDecodeResult parsed = parse(body, structural_scratch, maximum_depth, &context);
    if (!parsed.ok()) return parsed;
    if ((context.fields & field_encrypted_token) == 0) return failure(RemoteAuthError::missing_field);
    const RemoteAuthDecodeResult checked = check_rsa_block(context.encrypted_token);
    if (!checked.ok()) return checked;
    if (context.encrypted_token.encoded.bytes > encrypted_token.count || !encrypted_token.data)
        return failure(RemoteAuthError::output_too_small, context.encrypted_token.source_offset);
    copy_bytes(encrypted_token.data, context.encrypted_token.encoded.data, context.encrypted_token.encoded.bytes);
    *encrypted_token_bytes = context.encrypted_token.encoded.bytes;
    return failure(RemoteAuthError::none);
}

#if defined(MAICORD_TOUCH_SHELL)
namespace {

bool fingerprint_byte(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// Visible ASCII but '"' and '\': written into a JSON string as it is.
bool token_bytes_valid(Utf8View value) noexcept {
    if (!value.bytes || value.bytes > kRemoteAuthMaximumHandshakeBytes) return false;
    for (u32 i = 0; i < value.bytes; ++i) {
        const char c = value.data[i];
        if (c <= ' ' || c > '~' || c == '"' || c == '\\') return false;
    }
    return true;
}

// The host is one of the three names, or a subdomain of one.
bool discord_host(Utf8View host) noexcept {
    const Utf8View names[3]{utf8_literal("discord.com"), utf8_literal("discordapp.com"),
                            utf8_literal("discordmerch.com")};
    for (const Utf8View name : names) {
        if (host.bytes < name.bytes) continue;
        const u32 start = host.bytes - name.bytes;
        if (ascii_equal_ignore_case({host.data + start, name.bytes}, name) && (!start || host.data[start - 1] == '.'))
            return true;
    }
    return false;
}

struct HandshakeContext {
    JsonString token;
    bool found, duplicate, invalid;
};

bool visit_handshake(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<HandshakeContext*>(opaque);
    if (protocol_detail::member_index<"handshake_token">(name) != 0) return true;
    context->duplicate = context->found;
    context->found = true;
    context->invalid = !json_value_as_string(value, &context->token) || context->token.has_escapes;
    return !context->duplicate && !context->invalid;
}

} // namespace

Utf8View remote_auth_link_fingerprint(Utf8View text) noexcept {
    // scheme "://" [userinfo "@"] host [":" port] path ["?" query] ["#" fragment]
    u32 at = 0;
    while (at < text.bytes && ((text.data[at] >= 'a' && text.data[at] <= 'z') ||
                               (text.data[at] >= 'A' && text.data[at] <= 'Z') ||
                               (at && ((text.data[at] >= '0' && text.data[at] <= '9') || text.data[at] == '+' ||
                                       text.data[at] == '-' || text.data[at] == '.'))))
        ++at;
    if (!at || text.bytes - at < 3 || !bytes_equal(text.data + at, "://", 3))
        return {};
    u32 host = at + 3, end = host;
    while (end < text.bytes && text.data[end] != '/' && text.data[end] != '?' && text.data[end] != '#') {
        if (text.data[end] == '@') host = end + 1;
        ++end;
    }
    u32 host_end = host;
    while (host_end < end && text.data[host_end] != ':') ++host_end;
    if (!discord_host({text.data + host, host_end - host}) || text.bytes - end < 5 ||
        !bytes_equal(text.data + end, "/ra/", 4))
        return {};
    const u32 first = end + 4;
    u32 last = first;
    while (last < text.bytes && fingerprint_byte(text.data[last])) ++last;
    if (last == first || last - first > kRemoteAuthMaximumScannedFingerprintBytes ||
        (last < text.bytes && text.data[last] != '?' && text.data[last] != '#'))
        return {};
    return {text.data + first, last - first};
}

RestRouteKey remote_auth_mobile_route(RemoteAuthMobileStep step) noexcept {
    return {kRemoteAuthMobileRouteBase + 1 + static_cast<u64>(step), 0, RestMethod::post, RestMajorParameter::none};
}

RemoteAuthWriteResult remote_auth_mobile_write_target(RemoteAuthMobileStep step, Slice<char> output) noexcept {
    return write_safe_field(utf8_literal("/api/v9/users/@me/remote-auth"),
                            step == RemoteAuthMobileStep::finish   ? utf8_literal("/finish")
                            : step == RemoteAuthMobileStep::cancel ? utf8_literal("/cancel")
                                                                   : Utf8View{},
                            Utf8View{}, output);
}

RemoteAuthWriteResult remote_auth_mobile_write_body(const RemoteAuthMobileRequest& request,
                                                    Slice<char> output) noexcept {
    const Utf8View value = request.value;
    if (request.step == RemoteAuthMobileStep::session) {
        bool valid = value.bytes && value.bytes <= kRemoteAuthMaximumScannedFingerprintBytes;
        for (u32 i = 0; valid && i < value.bytes; ++i) valid = fingerprint_byte(value.data[i]);
        if (!valid) return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
        return write_safe_field(utf8_literal("{\"fingerprint\":\""), value, utf8_literal("\"}"), output);
    }
    if (!token_bytes_valid(value)) return RemoteAuthWriteResult{0, RemoteAuthWriteError::invalid_input};
    return write_safe_field(utf8_literal("{\"handshake_token\":\""), value, utf8_literal("\"}"), output);
}

RemoteAuthDecodeResult remote_auth_decode_handshake(Utf8View body, Slice<u32> structural_scratch, u32 maximum_depth,
                                                    Slice<char> token, u32* token_bytes) noexcept {
    if (body.bytes == 0 || body.bytes > kRemoteAuthMaximumPacketBytes || !structural_scratch.data ||
        !structural_scratch.count || !maximum_depth)
        return failure(body.bytes > kRemoteAuthMaximumPacketBytes ? RemoteAuthError::packet_too_large
                                                                  : RemoteAuthError::invalid_input);
    const JsonScanResult scan = json_scan_structurals_avx1(body, structural_scratch);
    if (!scan.ok()) return failure(RemoteAuthError::scan_failed, scan.error_offset, scan.error);
    HandshakeContext context{};
    const JsonReadResult read = json_visit_root_object(
        body, ConstSlice<u32>{structural_scratch.data, scan.count}, maximum_depth, visit_handshake, &context);
    if (context.duplicate || context.invalid)
        return failure(context.duplicate ? RemoteAuthError::duplicate_field : RemoteAuthError::invalid_field,
                       context.token.source_offset);
    if (!read.ok())
        return failure(RemoteAuthError::invalid_json, read.error_offset, JsonScanError::none, read.error);
    if (!context.found) return failure(RemoteAuthError::missing_field);
    if (!token_bytes_valid(context.token.encoded))
        return failure(RemoteAuthError::invalid_field, context.token.source_offset);
    if (context.token.encoded.bytes > token.count || !token.data)
        return failure(RemoteAuthError::output_too_small, context.token.source_offset);
    copy_bytes(token.data, context.token.encoded.data, context.token.encoded.bytes);
    *token_bytes = context.token.encoded.bytes;
    return failure(RemoteAuthError::none);
}
#endif

} // namespace maicord
