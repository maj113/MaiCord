#include "maicord/protocol/auth/login_continuations.hpp"
#include "maicord/core/ascii.hpp"
#include "../encoding/json_write.hpp"
#include "../encoding/json_field_lists.hpp"

namespace maicord {
namespace {
using namespace protocol_detail;
UserAuthWriteError encode_reset(Utf8View value, u32 maximum, EncodedString* encoded) noexcept {
    if (!value.bytes) return UserAuthWriteError::invalid_input;
    if (value.bytes > maximum) return UserAuthWriteError::value_too_large;
    return encoded_string(value, maximum, encoded) ? UserAuthWriteError::none : UserAuthWriteError::invalid_utf8;
}
Utf8View reset_method(UserAuthMfaType type) noexcept {
    switch (type) {
    case UserAuthMfaType::totp: return utf8_literal("totp");
    case UserAuthMfaType::sms: return utf8_literal("sms");
    case UserAuthMfaType::backup: return utf8_literal("backup");
    case UserAuthMfaType::webauthn: return utf8_literal("webauthn");
    default: return {};
    }
}
// Native assertion strings contain only unescaped base64url binary fields.
bool binary_string(JsonValue value, Utf8View* text) noexcept {
    Utf8View string{};
    if (!json_value_as_plain_string(value, &string) || !string.bytes || (string.bytes & 3u) == 1) return false;
    for (u32 i = 0; i < string.bytes; ++i) {
        const char c = string.data[i];
        if (!(ascii_is_alnum(c) || c == '-' || c == '_')) return false;
    }
    *text = string;
    return true;
}
struct AssertionContext {
    JsonIndexedDocument document;
    Utf8View id, raw_id;
    u32 fields;
};
bool mark_assertion(AssertionContext* context, u32 bit) noexcept {
    if (context->fields & bit) return false;
    context->fields |= bit;
    return true;
}
bool visit_assertion_response(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<AssertionContext*>(opaque);
    const u32 bit = member_bit<"authenticatorData", "clientDataJSON", "signature", "userHandle">(name);
    if (!bit || !mark_assertion(context, bit)) return false;
    if (bit == 8 && value.kind == JsonValueKind::null_value) return true;
    Utf8View binary{};
    return binary_string(value, &binary);
}
bool visit_assertion(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<AssertionContext*>(opaque);
    const u32 bit = member_bit<"id", "rawId", "response", "type", "clientExtensionResults", "authenticatorAttachment">(name);
    if (!bit || !mark_assertion(context, bit)) return false;
    if (bit == 1 || bit == 2) return binary_string(value, bit == 1 ? &context->id : &context->raw_id);
    if (bit == 4) {
        if (value.kind != JsonValueKind::object) return false;
        AssertionContext response{context->document, {}, {}, 0};
        return json_visit_indexed_object(context->document, value, 4, visit_assertion_response, &response).ok() &&
            response.fields == 15;
    }
    if (bit == 16) {
        // Extension results must be an empty object.
        if (value.kind != JsonValueKind::object) return false;
        const auto read = json_visit_indexed_object(context->document, value, 4, nullptr, nullptr);
        return read.ok() && read.member_count == 0;
    }
    if (bit == 32 && value.kind == JsonValueKind::null_value) return true;
    JsonString string{};
    return json_value_as_string(value, &string) &&
        (bit == 8 ? json_string_equals_ascii(string, utf8_literal("public-key")) :
         member_index<"platform", "cross-platform">(string) < 2);
}
bool native_assertion_valid(Utf8View credential) noexcept {
    u32 scratch[128];
    const auto scan = json_scan_structurals_avx1(credential, {scratch, 128});
    if (!scan.ok()) return false;
    AssertionContext context{{credential, {scratch, scan.count}}, {}, {}, 0};
    const auto read = json_visit_root_object(credential, {scratch, scan.count}, 4, visit_assertion, &context);
    return read.ok() && context.fields == 63 && context.id.bytes == context.raw_id.bytes &&
        bytes_equal(context.id.data, context.raw_id.data, context.id.bytes);
}
// The bytes of ,"password":...,"source":"/reset"} for a valid password.
UserAuthWriteResult reset_password_tail_size(Utf8View password) noexcept {
    EncodedString encoded{};
    const auto error = encode_reset(password, kUserAuthMaximumPasswordBytes, &encoded);
    constexpr u32 framing = sizeof(",\"password\":,\"source\":\"/reset\"}") - 1;
    return {error == UserAuthWriteError::none ? framing + encoded.bytes : 0, error};
}
} // namespace

UserAuthWriteResult user_auth_write_reset_password_tail(Utf8View password, Slice<u8> output) noexcept {
    const auto measured = reset_password_tail_size(password);
    if (!measured.ok()) return measured;
    if (measured.bytes > output.count) return {measured.bytes, UserAuthWriteError::output_too_small};
    ProtocolWriter writer{output, 0};
    protocol_write(&writer, ",\"password\":", json_text(password), ",\"source\":\"/reset\"}");
    return {writer.used, UserAuthWriteError::none};
}
UserAuthResetWriteResult user_auth_write_reset_password_request(const UserAuthResetPasswordRequest& request,
    Slice<u8> output) noexcept {
    EncodedString token{};
    const auto error = encode_reset(request.token, kLoginResetMaximumTokenBytes, &token);
    if (error != UserAuthWriteError::none) return {0, 0, error};
    const auto tail = reset_password_tail_size(request.password);
    if (!tail.ok()) return {0, 0, tail.error};
    const u32 prefix = u32{sizeof("{\"token\":") - 1} + token.bytes, bytes = prefix + tail.bytes;
    if (bytes > output.count) return {bytes, prefix, UserAuthWriteError::output_too_small};
    ProtocolWriter writer{output, 0};
    protocol_write(&writer, "{\"token\":", json_text(request.token), ",\"password\":", json_text(request.password),
                   ",\"source\":\"/reset\"}");
    return {bytes, prefix, UserAuthWriteError::none};
}
UserAuthWriteResult user_auth_write_reset_mfa_suffix(Utf8View code, Utf8View ticket, UserAuthMfaType type,
    Slice<u8> output) noexcept {
    const Utf8View method = reset_method(type);
    if (!method.bytes) return {0, UserAuthWriteError::invalid_input};
    EncodedString encoded_code{}, encoded_ticket{};
    auto error = encode_reset(code, user_auth_mfa_data_maximum(type), &encoded_code);
    if (error != UserAuthWriteError::none) return {0, error};
    error = encode_reset(ticket, kUserAuthMaximumTicketBytes, &encoded_ticket);
    if (error != UserAuthWriteError::none) return {0, error};
    if (type == UserAuthMfaType::webauthn && !native_assertion_valid(code)) return {0, UserAuthWriteError::invalid_input};
    const u32 bytes = u32{sizeof(",\"code\":,\"ticket\":,\"method\":\"\"}") - 1} + encoded_code.bytes +
                      encoded_ticket.bytes + method.bytes;
    if (bytes > output.count) return {bytes, UserAuthWriteError::output_too_small};
    ProtocolWriter writer{output, 0};
    protocol_write(&writer, ",\"code\":", json_text(code), ",\"ticket\":", json_text(ticket), ",\"method\":\"", method,
                   "\"}");
    return {writer.used, UserAuthWriteError::none};
}
UserAuthWriteResult login_verification_write_request(Utf8View token, Slice<u8> output) noexcept {
    EncodedString encoded{};
    if (!encoded_string(token, kLoginVerificationMaximumTokenBytes, &encoded))
        return {0, UserAuthWriteError::invalid_utf8};
    const u32 required = u32{sizeof("{\"token\":}") - 1} + encoded.bytes;
    if (required > output.count) return {required, UserAuthWriteError::output_too_small};
    ProtocolWriter writer{output, 0};
    protocol_write(&writer, "{\"token\":", json_text(token), '}');
    return {writer.used, UserAuthWriteError::none};
}
} // namespace maicord
