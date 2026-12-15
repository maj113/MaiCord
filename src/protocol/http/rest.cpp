#include "maicord/protocol/http/rest.hpp"
#include "maicord/protocol/http/client_user_agent.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/gateway/commands.hpp"
#include "../encoding/json_command_writer.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"

namespace maicord {
namespace {

using Writer = protocol_detail::JsonCommandWriter;

struct RateHeadContext {
    RateLimitHeaders rate;
    RestRepresentation representation;
    RestHeadError error;
    u32 error_offset;
    bool has_content_type;
    bool has_content_encoding;
    // Null, or room for a value for each field: the Set-Cookie values in their order, for the cookie jar once the
    // head is complete.
    ConstSlice<u8>* cookies;
    u32 cookie_count;
};

struct RateBodyContext {
    u64 retry_after_ms;
    u32 fields;
    RateLimitBodyError error;
    bool global;
    bool retry_only;
};

constexpr u32 rate_body_field_retry_after = 1u << 0;
constexpr u32 rate_body_field_global = 1u << 1;
constexpr u32 rate_body_field_code = 1u << 2;

const char* method_literal(RestMethod method) noexcept {
    static constexpr const char* names[] = {"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    const u32 index = static_cast<u32>(method);
    return index < 6 ? names[index] : nullptr;
}

bool valid_token(ConstSlice<u8> token) noexcept {
    if (token.count == 0) return false;
    for (u32 index = 0; index < token.count; ++index)
        if (token[index] < 0x21 || token[index] > 0x7E) return false;
    return true;
}

bool parse_decimal_milliseconds(ConstSlice<u8> value, u64* output) noexcept {
    if (value.count == 0) return false;
    const auto digit_at = [&](u32 at) noexcept { return at < value.count && value[at] >= '0' && value[at] <= '9'; };
    u32 offset = 0;
    while (digit_at(offset)) ++offset;
    u64 seconds = 0;
    if (!decimal_parse_padded(ConstSlice<u8>{value.data, offset}, &seconds)) return false;
    u64 fractional_ms = 0;
    u32 fractional_digits = 0;
    bool round_up = false;
    if (offset < value.count && value[offset] == '.') {
        const u32 fraction_begin = ++offset;
        for (; digit_at(offset); ++offset, ++fractional_digits) {
            const u8 digit = static_cast<u8>(value[offset] - '0');
            if (fractional_digits < 3) fractional_ms = fractional_ms * 10ull + digit;
            else if (digit != 0) round_up = true;
        }
        if (offset == fraction_begin) return false;
    }
    if (offset != value.count) return false;
    for (; fractional_digits < 3; ++fractional_digits) fractional_ms *= 10ull;
    const u64 total_fraction = fractional_ms + (round_up ? 1ull : 0ull);
    if (seconds > (~0ull - total_fraction) / 1000ull) return false;
    *output = seconds * 1000ull + total_fraction;
    return true;
}

inline bool parse_bool_ascii(ConstSlice<u8> value, bool* output) noexcept {
    const u32 index = http_ascii_name_index(value, "false\0true\0");
    if (index > 1) return false;
    *output = index != 0;
    return true;
}

inline RestContentType classify_content_type(ConstSlice<u8> value) noexcept {
    u32 media_bytes = 0;
    while (media_bytes < value.count && value[media_bytes] != ';') ++media_bytes;
    const ConstSlice<u8> media = http_trim_ows(ConstSlice<u8>{value.data, media_bytes});
    const u32 known = http_ascii_name_index(media, "application/json\0text/json\0text/html\0application/xhtml+xml\0");
    if (known < 2 ||
        (media.count >= 5 &&
         http_ascii_equal_case_insensitive(ConstSlice<u8>{media.data + media.count - 5, 5}, "+json")))
        return RestContentType::json;
    if (known < 4) return RestContentType::html;
    return media.count >= 5 && http_ascii_equal_case_insensitive(ConstSlice<u8>{media.data, 5}, "text/")
               ? RestContentType::text
               : RestContentType::other;
}

// The names follow RestContentEncoding from identity on; no match gives other.
inline RestContentEncoding classify_content_encoding(ConstSlice<u8> value) noexcept {
    return static_cast<RestContentEncoding>(
        http_ascii_name_index(http_trim_ows(value), "identity\0gzip\0deflate\0br\0zstd\0") + 1);
}

// A rate-limit field whose value parsed (or failed to) as `parsed`; a second one of a field is an error.
bool rate_value(RateHeadContext* context, u32 field, u32 offset, bool parsed) noexcept {
    const bool duplicate = (context->rate.fields & field) != 0;
    context->rate.fields |= field;
    if (!duplicate && parsed) return true;
    context->error = duplicate ? RestHeadError::duplicate_rate_field : RestHeadError::invalid_rate_value;
    context->error_offset = offset;
    return false;
}

bool visit_rate_header(void* opaque, const HttpField& field) noexcept {
    auto* context = static_cast<RateHeadContext*>(opaque);
    auto& rate = context->rate;
    const u32 at = field.source_offset;
    switch (http_ascii_name_index(field.name,
                                  "content-type\0content-encoding\0retry-after\0x-ratelimit-global\0set-cookie\0")) {
    case 0:
        context->representation.content_type =
            context->has_content_type ? RestContentType::other : classify_content_type(field.value);
        context->has_content_type = true;
        break;
    case 1:
        context->representation.content_encoding = context->has_content_encoding
                                                       ? RestContentEncoding::other
                                                       : classify_content_encoding(field.value);
        context->has_content_encoding = true;
        break;
    case 2:
        return rate_value(context, rate_limit_field_retry_after, at,
                          parse_decimal_milliseconds(field.value, &rate.retry_after_ms));
    case 3:
        return rate_value(context, rate_limit_field_global, at, parse_bool_ascii(field.value, &rate.global));
    case 4:
        if (context->cookies) context->cookies[context->cookie_count++] = field.value;
        break;
    }
    return true;
}

inline bool rate_body_begin(RateBodyContext* context, u32 bit) noexcept {
    if ((context->fields & bit) != 0) {
        context->error = RateLimitBodyError::duplicate_field;
        return false;
    }
    context->fields |= bit;
    return true;
}

inline bool rate_body_failure(RateBodyContext* context, RateLimitBodyError error) noexcept {
    context->error = error;
    return false;
}

bool visit_rate_body(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<RateBodyContext*>(opaque);
    if (json_string_equals_ascii(name, utf8_literal("retry_after"))) {
        if (!rate_body_begin(context, rate_body_field_retry_after)) return false;
        if (value.kind != JsonValueKind::number ||
            !parse_decimal_milliseconds(
                ConstSlice<u8>{reinterpret_cast<const u8*>(value.source.data), value.source.bytes},
                &context->retry_after_ms))
            return rate_body_failure(context, RateLimitBodyError::invalid_retry_after);
    } else if (context->retry_only && json_string_equals_ascii(name, utf8_literal("code"))) {
        if (!rate_body_begin(context, rate_body_field_code)) return false;
        u64 code = 0;
        if (!json_value_to_u64(value, &code) || code != 110000)
            return rate_body_failure(context, RateLimitBodyError::invalid_code);
    } else if (!context->retry_only && json_string_equals_ascii(name, utf8_literal("global"))) {
        if (!rate_body_begin(context, rate_body_field_global)) return false;
        if (!json_value_to_bool(value, &context->global))
            return rate_body_failure(context, RateLimitBodyError::invalid_global);
    }
    return true;
}

} // namespace

RestRatePause rest_rate_pause(const RestHeadResult& head, const RateLimitBodyResult* body, u64 now_ms) noexcept {
    const RateLimitHeaders& rate = head.rate;
    const u16 status = head.head.status_code;
    RestRatePause pause{};
    pause.rate_limited = status == 429;
    pause.hold = pause.rate_limited || status == 503;
    const bool header = (rate.fields & rate_limit_field_retry_after) != 0;
    if (pause.hold) {
        const u64 delay = header && rate.retry_after_ms  ? rate.retry_after_ms
                          : body && body->retry_after_ms ? body->retry_after_ms
                                                         : kRestDefaultRetryAfterMs;
        pause.retry_at_ms = deadline_after(now_ms, delay);
        pause.global = pause.rate_limited && (rate.global || (body && body->global));
    } else if (header) {
        pause.retry_at_ms = deadline_after(now_ms, rate.retry_after_ms);
    }
    return pause;
}

bool rest_target_valid(ConstSlice<u8> target) noexcept {
    if (target.count == 0 || target[0] != '/' || (target.count > 1 && target[1] == '/')) return false;
    for (u32 index = 0; index < target.count; ++index)
        if (target[index] < 0x21 || target[index] > 0x7E || target[index] == '#') return false;
    return true;
}

bool rest_user_headers_valid(const RestUserRequestHeaders& headers) noexcept {
    const ConstSlice<u8> value = headers.super_properties;
    if (value.count == 0 || value.count > kRestUserSuperPropertiesMaximumBytes ||
        (value.count & 3u) != 0)
        return false;
    u32 padding = 0;
    for (u32 index = 0; index < value.count; ++index) {
        const u8 byte = value[index];
        if (byte == '=') {
            if (++padding > 2 || index < value.count - 2) return false;
        } else if (padding != 0 || !(ascii_is_alnum(byte) || byte == '+' || byte == '/')) {
            return false;
        }
    }
    return ascii_graphic_string(headers.locale, kRestUserLocaleMaximumBytes, true) &&
           ascii_graphic_string(headers.timezone, kRestUserTimezoneMaximumBytes) &&
           ascii_graphic_string(headers.accept_language, kRestUserAcceptLanguageMaximumBytes) &&
           ascii_graphic_string(headers.fingerprint, kRestUserFingerprintMaximumBytes) &&
           ascii_graphic_string(headers.installation_id, kRestUserInstallationMaximumBytes);
}

bool rest_route_valid(const RestRouteKey& route) noexcept {
    if (route.route_id == 0 || !method_literal(route.method)) return false;
    switch (route.major) {
    case RestMajorParameter::none: return route.major_key == 0;
    case RestMajorParameter::channel:
    case RestMajorParameter::guild:
    case RestMajorParameter::webhook: return route.major_key != 0;
    default: return false;
    }
}

RestUserPropertiesResult write_rest_user_super_properties(const GatewayUserProperties& properties,
                                                          const Slice<u8>& json_scratch,
                                                          const Slice<u8>& output) noexcept {
    if (!json_scratch.data || !output.data || json_scratch.data == output.data)
        return RestUserPropertiesResult{0, RestUserPropertiesError::invalid_input};
    const GatewayCommandWriteResult measured = gateway_write_user_properties(properties, {});
    if (!measured.ok()) return RestUserPropertiesResult{0, RestUserPropertiesError::invalid_properties};
    const u32 required = measured.bytes;
    if (required > json_scratch.count)
        return RestUserPropertiesResult{0, RestUserPropertiesError::json_capacity};
    const u32 base64_bytes = base64_encoded_size(required);
    if (base64_bytes == 0 || base64_bytes > kRestUserSuperPropertiesMaximumBytes || base64_bytes > output.count)
        return RestUserPropertiesResult{0, RestUserPropertiesError::output_capacity};

    const GatewayCommandWriteResult written =
        gateway_write_user_properties(properties, Slice<u8>{json_scratch.data, required});
    if (!written.ok() || written.bytes != required) {
        secure_clear_bytes(json_scratch.data, json_scratch.count);
        return RestUserPropertiesResult{0, RestUserPropertiesError::json_capacity};
    }
    const Base64Result base64_result =
        base64_encode(ConstSlice<u8>{json_scratch.data, required},
                      Slice<char>{reinterpret_cast<char*>(output.data), output.count});
    secure_clear_bytes(json_scratch.data, required);
    if (!base64_result.ok() || base64_result.bytes != base64_bytes)
        return RestUserPropertiesResult{0, RestUserPropertiesError::output_capacity};
    return RestUserPropertiesResult{base64_bytes, RestUserPropertiesError::none};
}

namespace {
// The bytes encodeURIComponent leaves as they are.
bool audit_unreserved(u8 value) noexcept {
    return ascii_is_alnum(value) || value == '-' || value == '_' || value == '.' || value == '!' ||
           value == '~' || value == '*' || value == '\'' || value == '(' || value == ')';
}
inline bool audit_hex(u8 value) noexcept {
    return (value >= '0' && value <= '9') || (value >= 'A' && value <= 'F');
}
} // namespace

RestAuditReasonResult rest_encode_audit_reason(const Utf8View& reason_view, const Slice<u8>& output_view) noexcept {
    // Value copies: the output stores below must not force reloads of the caller's views.
    const Utf8View reason = reason_view;
    const Slice<u8> output = output_view;
    if (reason.bytes > kRestAuditReasonMaximumBytes) return {0, false};
    const auto text = utf8_validate(reason);
    if (!text.valid || text.codepoints > kRestAuditReasonMaximumCodepoints) return {0, false};
    u32 required = 0;
    for (u32 i = 0; i < reason.bytes; ++i) {
        const u8 value = static_cast<u8>(reason.data[i]);
        if (value < 0x20 || value == 0x7F) return {0, false};
        required += audit_unreserved(value) ? 1u : 3u;
    }
    if (required > output.count) return {required, false};
    u32 used = 0;
    for (u32 i = 0; i < reason.bytes; ++i) {
        const u8 value = static_cast<u8>(reason.data[i]);
        if (audit_unreserved(value)) {
            output[used++] = value;
        } else {
            output[used++] = '%';
            output[used++] = static_cast<u8>(ascii_hex_digit_upper(value >> 4));
            output[used++] = static_cast<u8>(ascii_hex_digit_upper(value));
        }
    }
    return {used, true};
}

bool rest_audit_reason_valid(const ConstSlice<u8>& encoded) noexcept {
    if (encoded.count > kRestAuditReasonMaximumEncodedBytes) return false;
    for (u32 i = 0; i < encoded.count; ++i) {
        if (audit_unreserved(encoded[i])) continue;
        if (encoded[i] != '%' || encoded.count - i < 3 || !audit_hex(encoded[i + 1]) || !audit_hex(encoded[i + 2]))
            return false;
        i += 2;
    }
    return true;
}

namespace {
// X-Context-Properties first: its entry is kExtraHeaderNames itself.
constexpr char kExtraHeaderNames[] = "X-Context-Properties\0X-Captcha-Key\0X-Captcha-Rqtoken\0X-Captcha-Session-Id\0"
                                     "X-Discord-MFA-Authorization\0X-Discord-Original-MD5\0";
// The allowlist entry the name matches, or null.
const char* extra_header_name(const u8* data, u32 bytes) noexcept {
    for (NameList list{kExtraHeaderNames}; list; list.next())
        if (list.bytes == bytes && bytes_equal(list.at, data, bytes)) return list.at;
    return nullptr;
}
bool extra_header_value(const u8* data, u32 bytes) noexcept {
    if (!bytes) return false;
    for (u32 i = 0; i < bytes; ++i)
        if (data[i] < 0x20 || data[i] > 0x7E) return false;
    return data[0] != ' ' && data[bytes - 1] != ' ';
}
// The extra header lines checked, and where the one X-Context-Properties
// line is (none: at the end, 0 bytes).
struct ExtraHeaderLines {
    u32 context_at;
    u32 context_bytes;
    bool valid;
};
ExtraHeaderLines extra_header_lines(const ConstSlice<u8>& headers) noexcept {
    ExtraHeaderLines lines{headers.count, 0, false};
    if (headers.count > kRestExtraHeadersMaximumBytes) return lines;
    u32 at = 0;
    while (at < headers.count) {
        u32 colon = at;
        while (colon < headers.count && headers[colon] != ':') ++colon;
        if (colon + 2 >= headers.count || headers[colon + 1] != ' ') return lines;
        const char* const name = extra_header_name(headers.data + at, colon - at);
        if (!name) return lines;
        u32 end = colon + 2;
        while (end < headers.count && headers[end] != '\r') ++end;
        if (end + 1 >= headers.count || headers[end + 1] != '\n' ||
            !extra_header_value(headers.data + colon + 2, end - colon - 2))
            return lines;
        if (name == kExtraHeaderNames) {
            if (lines.context_bytes) return lines;
            lines.context_at = at;
            lines.context_bytes = end + 2 - at;
        }
        at = end + 2;
    }
    lines.valid = true;
    return lines;
}
} // namespace

bool rest_extra_headers_valid(const ConstSlice<u8>& headers) noexcept {
    return extra_header_lines(headers).valid;
}

u32 rest_append_extra_header(const Slice<u8>& output, u32 used, const Utf8View& name,
                             const ConstSlice<u8>& value) noexcept {
    const u32 bytes = name.bytes + 2 + value.count + 2;
    if (!output.data || used > output.count || bytes > output.count - used ||
        used + bytes > kRestExtraHeadersMaximumBytes ||
        !extra_header_name(reinterpret_cast<const u8*>(name.data), name.bytes) ||
        !extra_header_value(value.data, value.count))
        return ~0u;
    u8* cursor = output.data + used;
    copy_bytes(cursor, name.data, name.bytes);
    cursor += name.bytes;
    *cursor++ = ':';
    *cursor++ = ' ';
    copy_bytes(cursor, value.data, value.count);
    cursor += value.count;
    *cursor++ = '\r';
    *cursor = '\n';
    return used + bytes;
}

u8 rest_retry_budget(RestMethod method, ConstSlice<u8> target) noexcept {
    if (method != RestMethod::get || !target.data) return 0;
    // The path segments after /api/v<n>, up to the query.
    ConstSlice<u8> segments[4]{};
    u32 count = 0, at = 0;
    while (at < target.count && target[at] == '/' && count < 6) {
        const u32 begin = ++at;
        while (at < target.count && target[at] != '/' && target[at] != '?') ++at;
        const ConstSlice<u8> segment{target.data + begin, at - begin};
        if (count >= 2) segments[count - 2] = segment;
        else if (!(count == 0 ? http_ascii_equal_case_insensitive(segment, "api")
                              : segment.count > 1 && segment[0] == 'v'))
            return 0;
        ++count;
    }
    if (count < 5 || (at < target.count && target[at] != '?')) return 0;
    const auto is = [&](u32 index, const char* literal) noexcept {
        return http_ascii_equal_case_insensitive(segments[index], literal);
    };
    const auto snowflake = [&](u32 index) noexcept {
        const ConstSlice<u8> value = segments[index];
        for (u32 i = 0; i < value.count; ++i)
            if (value[i] < '0' || value[i] > '9') return false;
        return value.count != 0;
    };
    const u32 depth = count - 2;
    if (depth == 3 && is(0, "users") && is(1, "@me")) return is(2, "mentions") ? 2 : 0;
    if (depth < 3 || depth > 4 || !is(0, "channels") || !snowflake(1)) return 0;
    if (depth == 3) return is(2, "messages") || is(2, "pins") ? 2 : is(2, "invites") ? 3 : 0;
    return (is(2, "messages") && is(3, "pins")) || (is(2, "threads") && is(3, "search")) ? 2 : 0;
}

bool rest_multipart_boundary_valid(const ConstSlice<u8>& boundary) noexcept {
    if (!boundary.count || boundary.count > kRestMultipartBoundaryMaximumBytes) return false;
    for (u32 i = 0; i < boundary.count; ++i) {
        const u8 c = boundary[i];
        if (!(ascii_is_alnum(c) || c == '-' || c == '_')) return false;
    }
    return true;
}

namespace {
void put_identity(Writer& writer, const RestUserRequestHeaders& page) noexcept {
    writer.put("X-Super-Properties: ", page.super_properties, "\r\n");
    if (page.fingerprint.bytes) writer.put("X-Fingerprint: ", page.fingerprint, "\r\n");
    if (page.installation_id.bytes) writer.put("X-Installation-ID: ", page.installation_id, "\r\n");
}
// The request head for a request write_rest_request_head validated, in the
// order Chromium's network stack sends an XMLHttpRequest: Host, Connection and
// the body length first, then the page's fields (client hints and the
// headers Discord sets, Accept-Language among them), User-Agent, Content-Type,
// Accept, Origin, the fetch metadata and Referer, then Accept-Encoding and
// Cookie. An empty POST or PUT body is declared with Content-Length: 0; other
// bodyless methods send no length. Returns where the request's own headers begin.
u32 emit_request_head(Writer& writer, const RestRequestHead& request, const ExtraHeaderLines& lines) noexcept {
    const char* const method = method_literal(request.method);
    const RestUserRequestHeaders* const page = request.user_headers;
    writer.raw(method, c_string_length(method));
    writer.put(' ', request.target, " HTTP/1.1\r\nHost: discord.com\r\nConnection: keep-alive\r\n");
    if (request.json_body) writer.put("Content-Length: ", request.content_length, "\r\n");
    else if (request.method == RestMethod::post || request.method == RestMethod::put)
        writer.put("Content-Length: 0\r\n");
#if !defined(__ANDROID__)
    // The Android client's HTTP stack (Cronet) is no browser page: no client hints, origin, fetch metadata or referer.
    if (page)
        writer.put("sec-ch-ua: ", Utf8View{kClientBrandList.text, kClientBrandList.bytes},
                   "\r\nsec-ch-ua-mobile: ?0\r\nsec-ch-ua-platform: ", kClientSecChUaPlatform, "\r\n");
#endif
    // The desktop client sets the request's own headers before its request
    // preparation adds the page's: the caller's (the add-account login's empty
    // authorization, the experiments fetch's identity, a CAPTCHA answer, an MFA
    // token, an original MD5), then the audit-log reason, the context
    // properties and the failed tries. A CAPTCHA retry merges its answer after
    // the empty authorization.
    if (request.send_empty_authorization) writer.put("authorization: \r\n");
    const u32 caller_headers_at = static_cast<u32>(writer.at);
    const bool caller_identity = page && request.caller_sets_identity;
    if (caller_identity) put_identity(writer, *page);
    const ConstSlice<u8> extra = request.extra_headers;
    const u32 after_context = lines.context_at + lines.context_bytes;
    if (extra.count)
        writer.put(ConstSlice<u8>{extra.data, lines.context_at},
                   ConstSlice<u8>{extra.data + after_context, extra.count - after_context});
    if (request.audit_reason.count || request.send_empty_audit_reason)
        writer.put("X-Audit-Log-Reason: ", request.audit_reason, "\r\n");
    if (lines.context_bytes) writer.put(ConstSlice<u8>{extra.data + lines.context_at, lines.context_bytes});
    if (request.failed_requests) writer.put("X-Failed-Requests: ", request.failed_requests, "\r\n");
    if (request.authorization != RestAuthorization::none)
        writer.put("Authorization: ", request.token, "\r\n");
    if (page) {
        // In the order the desktop client's request preparation sets them;
        // its default developer options leave only the bug reporter flag on.
        if (!caller_identity) put_identity(writer, *page);
        if (page->accept_language.bytes) writer.put("Accept-Language: ", page->accept_language, "\r\n");
        writer.put("X-Discord-Locale: ", page->locale, "\r\n");
        if (page->timezone.bytes) writer.put("X-Discord-Timezone: ", page->timezone, "\r\n");
        writer.put("X-Debug-Options: bugReporterEnabled\r\n");
    }
    writer.put("User-Agent: ", kClientUserAgent, "\r\n");
    if (request.json_body) {
        if (request.multipart_boundary.count)
            writer.put("Content-Type: multipart/form-data; boundary=", request.multipart_boundary, "\r\n");
        else writer.put("Content-Type: application/json\r\n");
    }
    // XMLHttpRequest's default; Discord's HTTP wrapper sets no Accept.
    writer.put("Accept: */*\r\n");
#if !defined(__ANDROID__)
    if (page) {
        // Chromium sends the page origin on same-origin requests other than
        // GET and HEAD. The page sets no referrer policy, so the default
        // strict-origin-when-cross-origin sends its whole URL.
        if (request.method != RestMethod::get && request.method != RestMethod::head)
            writer.put("Origin: https://discord.com\r\n");
        writer.put("Sec-Fetch-Site: same-origin\r\nSec-Fetch-Mode: cors\r\nSec-Fetch-Dest: empty\r\n");
        if (request.authorization == RestAuthorization::normal_user || request.app_page)
            writer.put("Referer: https://discord.com/channels/@me\r\n");
        else
            writer.put("Referer: https://discord.com/login\r\n");
    }
#endif
    // Chromium offers gzip, deflate, br and zstd; the client decodes only the
    // first two and so advertises only those.
    if (request.accept_encoding) writer.put("Accept-Encoding: gzip, deflate\r\n");
    if (request.cookie.count) writer.put("Cookie: ", request.cookie, "\r\n");
    writer.put("\r\n");
    return caller_headers_at;
}
} // namespace

RestRequestWriteResult write_rest_request_head(const RestRequestHead& request,
                                               const Slice<u8>& output) noexcept {
    const char* const method = method_literal(request.method);
    const bool multipart = request.multipart_boundary.count != 0;
    if ((!request.multipart_boundary.data && request.multipart_boundary.count) ||
        (multipart && (!request.json_body || !rest_multipart_boundary_valid(request.multipart_boundary))))
        return RestRequestWriteResult{0, RestRequestError::invalid_input};
    const bool normal_user = request.authorization == RestAuthorization::normal_user;
    if (!method || (!normal_user && request.token.count != 0) || (normal_user && !request.user_headers) ||
        (request.user_headers && !rest_user_headers_valid(*request.user_headers)) ||
        (!request.json_body && request.content_length != 0) ||
        !rest_audit_reason_valid(request.audit_reason) ||
        (request.send_empty_audit_reason && request.method == RestMethod::get) ||
        (request.send_empty_authorization && request.authorization != RestAuthorization::none) ||
        !rest_extra_headers_valid(request.extra_headers) ||
        (request.cookie.count && !request.user_headers) || request.cookie.count > kCookieHeaderMaximumBytes ||
        !http_field_value_valid(request.cookie))
        return RestRequestWriteResult{0, RestRequestError::invalid_input};
    if (!rest_target_valid(request.target))
        return RestRequestWriteResult{0, RestRequestError::invalid_target};
    if (request.authorization != RestAuthorization::none && !valid_token(request.token))
        return RestRequestWriteResult{0, RestRequestError::invalid_token};
    return rest_write_checked_request_head(request, output);
}

RestRequestWriteResult rest_write_checked_request_head(const RestRequestHead& request,
                                                       const Slice<u8>& output) noexcept {
    const ExtraHeaderLines lines = extra_header_lines(request.extra_headers);
    if (!lines.valid) return RestRequestWriteResult{0, RestRequestError::invalid_input};
    // The first pass measures; nothing is written unless the head fits.
    Writer writer{};
    emit_request_head(writer, request, lines);
    if (writer.at > output.count) return RestRequestWriteResult{0, RestRequestError::output_capacity};
    const u32 required = static_cast<u32>(writer.at);
    writer = Writer{output.data, 0};
    const u32 caller_headers_at = emit_request_head(writer, request, lines);
    return RestRequestWriteResult{required, RestRequestError::none, caller_headers_at};
}

static RestHeadResult parse_head(ConstSlice<u8> input, u32 maximum_header_bytes, u32 maximum_fields,
                                 RateHeadContext* context) noexcept {
    const HttpHeadResult parsed =
        http_parse_response_head(input, maximum_header_bytes, maximum_fields, visit_rate_header, context);
    if (parsed.state == HttpParseState::need_more)
        return RestHeadResult{{}, {}, 0, HttpError::none, RestHeadError::none, HttpParseState::need_more};
    if (parsed.state == HttpParseState::error) {
        if (context->error != RestHeadError::none)
            return RestHeadResult{{}, context->rate, context->error_offset, parsed.error, context->error,
                                  HttpParseState::error};
        return RestHeadResult{{}, {}, parsed.error_offset, parsed.error, RestHeadError::http, HttpParseState::error};
    }
    RestHeadResult result{parsed.head, context->rate, 0, HttpError::none, RestHeadError::none,
                          HttpParseState::complete};
    result.representation = context->representation;
    return result;
}

RestHeadResult parse_rest_response_head(ConstSlice<u8> input, u32 maximum_header_bytes,
                                        u32 maximum_fields) noexcept {
    RateHeadContext context{};
    return parse_head(input, maximum_header_bytes, maximum_fields, &context);
}

RestBodyKind rest_classify_body(ConstSlice<u8> body) noexcept {
    if (body.count == 0) return RestBodyKind::empty;
    if (body.count >= 2 && body[0] == 0x1F && body[1] == 0x8B) return RestBodyKind::gzip;
    if (body.count >= 4 && body[0] == 0x28 && body[1] == 0xB5 && body[2] == 0x2F && body[3] == 0xFD)
        return RestBodyKind::zstd;
    if (body.count >= 2 && (body[0] & 0x0F) == 8 && (body[0] >> 4) <= 7 &&
        ((static_cast<u32>(body[0]) << 8) | body[1]) % 31 == 0)
        return RestBodyKind::zlib;

    u32 offset = body.count >= 3 && body[0] == 0xEF && body[1] == 0xBB && body[2] == 0xBF ? 3 : 0;
    while (offset < body.count && (body[offset] == ' ' || body[offset] == '\t' || body[offset] == '\r' || body[offset] == '\n'))
        ++offset;
    if (offset == body.count) return RestBodyKind::utf8_text;
    if (body[offset] == '{') return RestBodyKind::json_object;
    if (body[offset] == '[') return RestBodyKind::json_array;
    if (body[offset] == '<') return RestBodyKind::markup;
    return body[offset] >= 0x20 && body[offset] <= 0x7E ? RestBodyKind::utf8_text : RestBodyKind::binary;
}

static RateLimitBodyResult decode_retry_body(const Utf8View& body, const Slice<u32>& structural_scratch,
                                             u32 maximum_depth, bool retry_only) noexcept {
    if (body.bytes == 0 || !structural_scratch.data || structural_scratch.count == 0 || maximum_depth == 0)
        return RateLimitBodyResult{0, RateLimitBodyError::invalid_input, false};
    const JsonScanResult scan = json_scan_structurals_avx1(body, structural_scratch);
    if (!scan.ok()) return RateLimitBodyResult{0, RateLimitBodyError::scan_failed, false};
    RateBodyContext context{};
    context.retry_only = retry_only;
    const JsonReadResult read = json_visit_root_object(body, ConstSlice<u32>{structural_scratch.data, scan.count},
                                                       maximum_depth, visit_rate_body, &context);
    if (!read.ok())
        return RateLimitBodyResult{
            0, context.error != RateLimitBodyError::none ? context.error : RateLimitBodyError::invalid_json, false};
    const u32 required = rate_body_field_retry_after | rate_body_field_global;
    if (retry_only ? !(context.fields & (rate_body_field_code | rate_body_field_retry_after))
                   : (context.fields & required) != required)
        return RateLimitBodyResult{0, RateLimitBodyError::missing_required_field, false};
    return RateLimitBodyResult{context.retry_after_ms, RateLimitBodyError::none, context.global};
}

RateLimitBodyResult decode_rate_limit_body(Utf8View body, Slice<u32> structural_scratch,
                                           u32 maximum_depth) noexcept {
    return decode_retry_body(body, structural_scratch, maximum_depth, false);
}

RateLimitBodyResult decode_search_indexing_body(const Utf8View& body, const Slice<u32>& structural_scratch,
                                            u32 maximum_depth) noexcept {
    return decode_retry_body(body, structural_scratch, maximum_depth, true);
}

namespace {

// The decoder gives kRestMaximumHeaderFields as the field limit. The Set-Cookie fields of a complete head go to the
// jar in one step, as cookie_jar_store_response stores them, without a second parse of the head.
HttpHeadResult rest_response_head_parser(void* opaque, ConstSlice<u8> input, u32 maximum_header_bytes,
                                         u32 maximum_fields) noexcept {
    auto* response = static_cast<RestResponse*>(opaque);
    ConstSlice<u8> cookies[kRestMaximumHeaderFields];
    RateHeadContext context{};
    if (response->cookies) context.cookies = cookies;
    const RestHeadResult parsed = parse_head(input, maximum_header_bytes, maximum_fields, &context);
    response->parsed_head = parsed;
    if (context.cookie_count && parsed.state == HttpParseState::complete)
        cookie_jar_store_values(response->cookies, response->cookie_request, {cookies, context.cookie_count},
                                clock_unix_milliseconds());
    return HttpHeadResult{parsed.head, parsed.error_offset, parsed.http_error, parsed.state};
}

} // namespace

// The worker gives its header storage of kRestMaximumHeaderBytes and the method that submit checked.
void rest_response_initialize(RestResponse* response, Slice<u8> input_storage, Slice<u8> body_output,
                              RestMethod request_method) noexcept {
    reset_value<RestResponse>(response);
    http_response_decoder_initialize(&response->http, input_storage, {}, body_output, kRestMaximumHeaderBytes,
                                     kRestMaximumHeaderFields, request_method == RestMethod::head,
                                     rest_response_head_parser, response);
}

HttpResponseDecoderStep rest_response_feed(RestResponse* response, ConstSlice<u8> input,
                                           bool peer_closed) noexcept {
    return http_response_decoder_feed(&response->http, input, peer_closed);
}

} // namespace maicord
