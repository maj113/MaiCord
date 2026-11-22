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
    if (!token.data || token.count == 0)
        return false;
    for (u32 index = 0; index < token.count; ++index)
        if (token[index] < 0x21 || token[index] > 0x7E)
            return false;
    return true;
}

bool parse_u32(const ConstSlice<u8>& value, u32* output) noexcept {
    u64 parsed = 0;
    if (!value.data || !decimal_parse_padded(value, &parsed) || parsed > ~u32{0})
        return false;
    *output = static_cast<u32>(parsed);
    return true;
}

bool parse_decimal_milliseconds(ConstSlice<u8> value, u64* output) noexcept {
    if (!value.data || value.count == 0)
        return false;
    const auto digit_at = [&](u32 at) noexcept { return at < value.count && value[at] >= '0' && value[at] <= '9'; };
    u32 offset = 0;
    while (digit_at(offset))
        ++offset;
    u64 seconds = 0;
    if (!decimal_parse_padded(ConstSlice<u8>{value.data, offset}, &seconds))
        return false;
    u64 fractional_ms = 0;
    u32 fractional_digits = 0;
    bool round_up = false;
    if (offset < value.count && value[offset] == '.') {
        const u32 fraction_begin = ++offset;
        for (; digit_at(offset); ++offset, ++fractional_digits) {
            const u8 digit = static_cast<u8>(value[offset] - '0');
            if (fractional_digits < 3)
                fractional_ms = fractional_ms * 10ull + digit;
            else if (digit != 0)
                round_up = true;
        }
        if (offset == fraction_begin)
            return false;
    }
    if (offset != value.count)
        return false;
    for (; fractional_digits < 3; ++fractional_digits)
        fractional_ms *= 10ull;
    const u64 total_fraction = fractional_ms + (round_up ? 1ull : 0ull);
    if (seconds > (~0ull - total_fraction) / 1000ull)
        return false;
    *output = seconds * 1000ull + total_fraction;
    return true;
}

inline bool parse_bool_ascii(ConstSlice<u8> value, bool* output) noexcept {
    const u32 index = http_ascii_name_index(value, "false\0true\0");
    if (index > 1)
        return false;
    *output = index != 0;
    return true;
}

inline bool rate_head_failure(RateHeadContext* context, RestHeadError error, u32 offset) noexcept {
    context->error = error;
    context->error_offset = offset;
    return false;
}

inline bool begin_rate_field(RateHeadContext* context, u32 field, u32 offset) noexcept {
    if ((context->rate.fields & field) != 0)
        return rate_head_failure(context, RestHeadError::duplicate_rate_field, offset);
    context->rate.fields |= field;
    return true;
}

inline RestContentType classify_content_type(ConstSlice<u8> value) noexcept {
    u32 media_bytes = 0;
    while (media_bytes < value.count && value[media_bytes] != ';')
        ++media_bytes;
    const ConstSlice<u8> media = http_trim_ows(ConstSlice<u8>{value.data, media_bytes});
    const u32 known = http_ascii_name_index(media, "application/json\0text/json\0text/html\0application/xhtml+xml\0");
    if (known < 2 ||
        (media.count >= 5 &&
         http_ascii_equal_case_insensitive(ConstSlice<u8>{media.data + media.count - 5, 5}, "+json")))
        return RestContentType::json;
    if (known < 4)
        return RestContentType::html;
    return media.count >= 5 && http_ascii_equal_case_insensitive(ConstSlice<u8>{media.data, 5}, "text/")
               ? RestContentType::text
               : RestContentType::other;
}

// The names follow RestContentEncoding from identity on; no match gives other.
inline RestContentEncoding classify_content_encoding(ConstSlice<u8> value) noexcept {
    return static_cast<RestContentEncoding>(
        http_ascii_name_index(http_trim_ows(value), "identity\0gzip\0deflate\0br\0zstd\0") + 1);
}

// A rate-limit field whose value parsed (or failed to) as `parsed`.
bool rate_value(RateHeadContext* context, u32 field, u32 offset, bool parsed) noexcept {
    return begin_rate_field(context, field, offset) &&
           (parsed || rate_head_failure(context, RestHeadError::invalid_rate_value, offset));
}

bool visit_rate_header(void* opaque, HttpField field) noexcept {
    auto* context = static_cast<RateHeadContext*>(opaque);
    auto& rate = context->rate;
    const u32 at = field.source_offset;
    switch (http_ascii_name_index(field.name, "content-type\0content-encoding\0x-ratelimit-limit\0"
                                              "x-ratelimit-remaining\0x-ratelimit-reset\0x-ratelimit-reset-after\0"
                                              "retry-after\0x-ratelimit-bucket\0x-ratelimit-global\0"
                                              "x-ratelimit-scope\0")) {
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
        return rate_value(context, rate_limit_field_limit, at, parse_u32(field.value, &rate.limit));
    case 3:
        return rate_value(context, rate_limit_field_remaining, at, parse_u32(field.value, &rate.remaining));
    case 4:
        return rate_value(context, rate_limit_field_reset, at,
                          parse_decimal_milliseconds(field.value, &rate.reset_epoch_ms));
    case 5:
        return rate_value(context, rate_limit_field_reset_after, at,
                          parse_decimal_milliseconds(field.value, &rate.reset_after_ms));
    case 6:
        return rate_value(context, rate_limit_field_retry_after, at,
                          parse_decimal_milliseconds(field.value, &rate.retry_after_ms));
    case 7:
        if (!begin_rate_field(context, rate_limit_field_bucket, at))
            return false;
        if (!field.value.data || field.value.count == 0 || field.value.count > kRateLimitBucketMaximumBytes)
            return rate_head_failure(context, RestHeadError::bucket_capacity, at);
        if (!valid_token(field.value))
            return rate_head_failure(context, RestHeadError::invalid_rate_value, at);
        copy_bytes(rate.bucket, field.value.data, field.value.count);
        rate.bucket_bytes = static_cast<u8>(field.value.count);
        break;
    case 8:
        return rate_value(context, rate_limit_field_global, at, parse_bool_ascii(field.value, &rate.global));
    case 9: {
        if (!begin_rate_field(context, rate_limit_field_scope, at))
            return false;
        // The names follow RateLimitScope from user on.
        const u32 scope = http_ascii_name_index(field.value, "user\0global\0shared\0");
        if (scope > 2)
            return rate_head_failure(context, RestHeadError::invalid_rate_value, at);
        rate.scope = static_cast<RateLimitScope>(scope + 1);
        break;
    }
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
        if (!rate_body_begin(context, rate_body_field_retry_after))
            return false;
        if (value.kind != JsonValueKind::number ||
            !parse_decimal_milliseconds(
                ConstSlice<u8>{reinterpret_cast<const u8*>(value.source.data), value.source.bytes},
                &context->retry_after_ms))
            return rate_body_failure(context, RateLimitBodyError::invalid_retry_after);
    } else if (context->retry_only && json_string_equals_ascii(name, utf8_literal("code"))) {
        if (!rate_body_begin(context, rate_body_field_code))
            return false;
        u64 code = 0;
        if (!json_value_to_u64(value, &code) || code != 110000)
            return rate_body_failure(context, RateLimitBodyError::invalid_code);
    } else if (!context->retry_only && json_string_equals_ascii(name, utf8_literal("global"))) {
        if (!rate_body_begin(context, rate_body_field_global))
            return false;
        if (!json_value_to_bool(value, &context->global))
            return rate_body_failure(context, RateLimitBodyError::invalid_global);
    }
    return true;
}

constexpr u16 invalid_rate_index = 0xFFFF;

inline bool same_route(const RestRouteKey& left, const RestRouteKey& right) noexcept {
    return left.route_id == right.route_id && left.major_key == right.major_key &&
           left.method == right.method && left.major == right.major;
}

inline bool same_hash(const RestRateBucket& bucket, const RateLimitHeaders& rate, const RestRouteKey& route) noexcept {
    return bucket.used && bucket.canonical && bucket.hash_bytes == rate.bucket_bytes && bucket.major == route.major &&
           bucket.major_key == route.major_key && bytes_equal(bucket.hash, rate.bucket, rate.bucket_bytes);
}

inline bool same_provisional(const RestRateBucket& bucket, const RestRouteKey& route) noexcept {
    return bucket.used && !bucket.canonical && bucket.route_id == route.route_id &&
           bucket.major_key == route.major_key && bucket.method == route.method &&
           bucket.major == route.major;
}

inline u16 find_binding(const RestRateScheduler& scheduler, const RestRouteKey& route) noexcept {
    for (u32 index = 0; index < scheduler.bindings.count; ++index)
        if (scheduler.bindings[index].used && same_route(scheduler.bindings[index].route, route))
            return static_cast<u16>(index);
    return invalid_rate_index;
}

// The first unused entry, else the least recently used one with nothing in flight.
template <typename Entry> u16 reusable_slot(const Slice<Entry>& entries) noexcept {
    u16 candidate = invalid_rate_index;
    u64 oldest = ~0ull;
    for (u32 current = 0; current < entries.count; ++current) {
        const Entry& entry = entries[current];
        if (!entry.used)
            return static_cast<u16>(current);
        if (!entry.in_flight && entry.last_used_ms < oldest) {
            oldest = entry.last_used_ms;
            candidate = static_cast<u16>(current);
        }
    }
    return candidate;
}

u16 acquire_binding_slot(RestRateScheduler* scheduler, const RestRouteKey& route, u64 now_ms) noexcept {
    u16 index = find_binding(*scheduler, route);
    if (index != invalid_rate_index) {
        scheduler->bindings[index].last_used_ms = now_ms;
        return index;
    }
    const u16 candidate = reusable_slot(scheduler->bindings);
    if (candidate == invalid_rate_index)
        return candidate;
    RestRateBinding& binding = scheduler->bindings[candidate];
    const u16 generation = next_generation(binding.generation);
    reset_value<RestRateBinding>(&binding);
    binding.route = route;
    binding.last_used_ms = now_ms;
    binding.bucket_index = invalid_rate_index;
    binding.generation = generation;
    binding.used = true;
    return candidate;
}

// invalid_rate_index is past every table: the owners' tables hold fewer entries.
RestRateBucket* resolve_bucket(RestRateScheduler* scheduler, u16 index, u16 generation) noexcept {
    if (index >= scheduler->buckets.count)
        return nullptr;
    RestRateBucket& bucket = scheduler->buckets[index];
    return bucket.used && bucket.generation == generation ? &bucket : nullptr;
}

u16 find_bucket(const RestRateScheduler& scheduler, const RestRouteKey& route, const RateLimitHeaders* rate) noexcept {
    for (u32 index = 0; index < scheduler.buckets.count; ++index) {
        const RestRateBucket& bucket = scheduler.buckets[index];
        if (rate ? same_hash(bucket, *rate, route) : same_provisional(bucket, route))
            return static_cast<u16>(index);
    }
    return invalid_rate_index;
}

u16 acquire_bucket_slot(RestRateScheduler* scheduler, const RestRouteKey& route, const RateLimitHeaders* rate,
                        u64 now_ms) noexcept {
    u16 index = find_bucket(*scheduler, route, rate);
    if (index != invalid_rate_index) {
        scheduler->buckets[index].last_used_ms = now_ms;
        return index;
    }
    const u16 candidate = reusable_slot(scheduler->buckets);
    if (candidate == invalid_rate_index)
        return candidate;
    RestRateBucket& bucket = scheduler->buckets[candidate];
    const u16 generation = next_generation(bucket.generation);
    reset_value<RestRateBucket>(&bucket);
    bucket.route_id = route.route_id;
    bucket.major_key = route.major_key;
    bucket.last_used_ms = now_ms;
    bucket.generation = generation;
    bucket.method = route.method;
    bucket.major = route.major;
    bucket.used = true;
    bucket.canonical = rate != nullptr;
    if (rate) {
        bucket.hash_bytes = rate->bucket_bytes;
        copy_bytes(bucket.hash, rate->bucket, rate->bucket_bytes);
    }
    return candidate;
}

void release_lease_bucket(RestRateScheduler* scheduler, const RestRateLease& lease) noexcept {
    RestRateBucket* bucket = resolve_bucket(scheduler, lease.bucket_index, lease.bucket_generation);
    if (bucket && bucket->in_flight != 0)
        --bucket->in_flight;
}

RestRateObservation observation_error(RestRateError error) noexcept {
    return RestRateObservation{0, error, false, false};
}

} // namespace

bool rest_target_valid(ConstSlice<u8> target) noexcept {
    if (!target.data || target.count == 0 || target[0] != '/' || (target.count > 1 && target[1] == '/'))
        return false;
    for (u32 index = 0; index < target.count; ++index)
        if (target[index] < 0x21 || target[index] > 0x7E || target[index] == '#')
            return false;
    return true;
}

bool rest_user_headers_valid(const RestUserRequestHeaders& headers) noexcept {
    const ConstSlice<u8> value = headers.super_properties;
    if (!value.data || value.count == 0 || value.count > kRestUserSuperPropertiesMaximumBytes ||
        (value.count & 3u) != 0)
        return false;
    u32 padding = 0;
    for (u32 index = 0; index < value.count; ++index) {
        const u8 byte = value[index];
        if (byte == '=') {
            if (++padding > 2 || index < value.count - 2)
                return false;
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
    if (route.route_id == 0 || !method_literal(route.method))
        return false;
    switch (route.major) {
    case RestMajorParameter::none:
        return route.major_key == 0;
    case RestMajorParameter::channel:
    case RestMajorParameter::guild:
    case RestMajorParameter::webhook:
        return route.major_key != 0;
    default:
        return false;
    }
}

RestUserPropertiesResult write_rest_user_super_properties(const GatewayUserProperties& properties,
                                                          const Slice<u8>& json_scratch,
                                                          const Slice<u8>& output) noexcept {
    if (!json_scratch.data || !output.data || json_scratch.data == output.data)
        return RestUserPropertiesResult{0, RestUserPropertiesError::invalid_input};
    const GatewayCommandWriteResult measured = gateway_write_user_properties(properties, {});
    if (!measured.ok())
        return RestUserPropertiesResult{0, RestUserPropertiesError::invalid_properties};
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
    if ((!reason.data && reason.bytes) || (!output.data && output.count) ||
        reason.bytes > kRestAuditReasonMaximumBytes)
        return {0, false};
    const auto text = utf8_validate(reason);
    if (!text.valid || text.codepoints > kRestAuditReasonMaximumCodepoints)
        return {0, false};
    u32 required = 0;
    for (u32 i = 0; i < reason.bytes; ++i) {
        const u8 value = static_cast<u8>(reason.data[i]);
        if (value < 0x20 || value == 0x7F)
            return {0, false};
        required += audit_unreserved(value) ? 1u : 3u;
    }
    if (required > output.count)
        return {required, false};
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
    if ((!encoded.data && encoded.count) || encoded.count > kRestAuditReasonMaximumEncodedBytes)
        return false;
    for (u32 i = 0; i < encoded.count; ++i) {
        if (audit_unreserved(encoded[i]))
            continue;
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
        if (list.bytes == bytes && bytes_equal(list.at, data, bytes))
            return list.at;
    return nullptr;
}
bool extra_header_value(const u8* data, u32 bytes) noexcept {
    if (!bytes)
        return false;
    for (u32 i = 0; i < bytes; ++i)
        if (data[i] < 0x20 || data[i] > 0x7E)
            return false;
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
    if ((!headers.data && headers.count) || headers.count > kRestExtraHeadersMaximumBytes)
        return lines;
    u32 at = 0;
    while (at < headers.count) {
        u32 colon = at;
        while (colon < headers.count && headers[colon] != ':')
            ++colon;
        if (colon + 2 >= headers.count || headers[colon + 1] != ' ')
            return lines;
        const char* const name = extra_header_name(headers.data + at, colon - at);
        if (!name)
            return lines;
        u32 end = colon + 2;
        while (end < headers.count && headers[end] != '\r')
            ++end;
        if (end + 1 >= headers.count || headers[end + 1] != '\n' ||
            !extra_header_value(headers.data + colon + 2, end - colon - 2))
            return lines;
        if (name == kExtraHeaderNames) {
            if (lines.context_bytes)
                return lines;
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
    if (method != RestMethod::get || !target.data)
        return 0;
    // The path segments after /api/v<n>, up to the query.
    ConstSlice<u8> segments[4]{};
    u32 count = 0, at = 0;
    while (at < target.count && target[at] == '/' && count < 6) {
        const u32 begin = ++at;
        while (at < target.count && target[at] != '/' && target[at] != '?')
            ++at;
        const ConstSlice<u8> segment{target.data + begin, at - begin};
        if (count >= 2)
            segments[count - 2] = segment;
        else if (!(count == 0 ? http_ascii_equal_case_insensitive(segment, "api")
                              : segment.count > 1 && segment[0] == 'v'))
            return 0;
        ++count;
    }
    if (count < 5 || (at < target.count && target[at] != '?'))
        return 0;
    const auto is = [&](u32 index, const char* literal) noexcept {
        return http_ascii_equal_case_insensitive(segments[index], literal);
    };
    const auto snowflake = [&](u32 index) noexcept {
        const ConstSlice<u8> value = segments[index];
        for (u32 i = 0; i < value.count; ++i)
            if (value[i] < '0' || value[i] > '9')
                return false;
        return value.count != 0;
    };
    const u32 depth = count - 2;
    if (depth == 3 && is(0, "users") && is(1, "@me"))
        return is(2, "mentions") ? 2 : 0;
    if (depth < 3 || depth > 4 || !is(0, "channels") || !snowflake(1))
        return 0;
    if (depth == 3)
        return is(2, "messages") || is(2, "pins") ? 2 : is(2, "invites") ? 3 : 0;
    return (is(2, "messages") && is(3, "pins")) || (is(2, "threads") && is(3, "search")) ? 2 : 0;
}

bool rest_multipart_boundary_valid(const ConstSlice<u8>& boundary) noexcept {
    if (!boundary.data || !boundary.count || boundary.count > kRestMultipartBoundaryMaximumBytes)
        return false;
    for (u32 i = 0; i < boundary.count; ++i) {
        const u8 c = boundary[i];
        if (!(ascii_is_alnum(c) || c == '-' || c == '_'))
            return false;
    }
    return true;
}

namespace {
void put_identity(Writer& writer, const RestUserRequestHeaders& page) noexcept {
    writer.put("X-Super-Properties: ", page.super_properties, "\r\n");
    if (page.fingerprint.bytes)
        writer.put("X-Fingerprint: ", page.fingerprint, "\r\n");
    if (page.installation_id.bytes)
        writer.put("X-Installation-ID: ", page.installation_id, "\r\n");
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
    if (request.json_body)
        writer.put("Content-Length: ", request.content_length, "\r\n");
    else if (request.method == RestMethod::post || request.method == RestMethod::put)
        writer.put("Content-Length: 0\r\n");
    if (page)
        writer.put("sec-ch-ua: ", Utf8View{kClientBrandList.text, kClientBrandList.bytes},
                   "\r\nsec-ch-ua-mobile: ?0\r\nsec-ch-ua-platform: ", kClientSecChUaPlatform, "\r\n");
    // The desktop client sets the request's own headers before its request
    // preparation adds the page's: the caller's (the experiments fetch's
    // identity, a CAPTCHA answer, an MFA token, an original MD5), then the
    // audit-log reason, the context properties and the failed tries.
    const u32 caller_headers_at = static_cast<u32>(writer.at);
    const bool caller_identity = page && request.caller_sets_identity;
    if (caller_identity)
        put_identity(writer, *page);
    const ConstSlice<u8> extra = request.extra_headers;
    const u32 after_context = lines.context_at + lines.context_bytes;
    if (extra.count)
        writer.put(ConstSlice<u8>{extra.data, lines.context_at},
                   ConstSlice<u8>{extra.data + after_context, extra.count - after_context});
    if (request.audit_reason.count || request.send_empty_audit_reason)
        writer.put("X-Audit-Log-Reason: ", request.audit_reason, "\r\n");
    if (lines.context_bytes)
        writer.put(ConstSlice<u8>{extra.data + lines.context_at, lines.context_bytes});
    if (request.failed_requests)
        writer.put("X-Failed-Requests: ", request.failed_requests, "\r\n");
    if (request.authorization != RestAuthorization::none)
        writer.put("Authorization: ", request.token, "\r\n");
    if (page) {
        // In the order the desktop client's request preparation sets them;
        // its default developer options leave only the bug reporter flag on.
        if (!caller_identity)
            put_identity(writer, *page);
        if (page->accept_language.bytes)
            writer.put("Accept-Language: ", page->accept_language, "\r\n");
        writer.put("X-Discord-Locale: ", page->locale, "\r\n");
        if (page->timezone.bytes)
            writer.put("X-Discord-Timezone: ", page->timezone, "\r\n");
        writer.put("X-Debug-Options: bugReporterEnabled\r\n");
    }
    writer.put("User-Agent: ", kClientUserAgent, "\r\n");
    if (request.json_body) {
        if (request.multipart_boundary.count)
            writer.put("Content-Type: multipart/form-data; boundary=", request.multipart_boundary, "\r\n");
        else
            writer.put("Content-Type: application/json\r\n");
    }
    // XMLHttpRequest's default; Discord's HTTP wrapper sets no Accept.
    writer.put("Accept: */*\r\n");
    if (page) {
        // Chromium sends the page origin on same-origin requests other than
        // GET and HEAD. The page sets no referrer policy, so the default
        // strict-origin-when-cross-origin sends its whole URL.
        if (request.method != RestMethod::get && request.method != RestMethod::head)
            writer.put("Origin: https://discord.com\r\n");
        writer.put("Sec-Fetch-Site: same-origin\r\nSec-Fetch-Mode: cors\r\nSec-Fetch-Dest: empty\r\n");
        if (request.authorization == RestAuthorization::normal_user)
            writer.put("Referer: https://discord.com/channels/@me\r\n");
        else
            writer.put("Referer: https://discord.com/login\r\n");
    }
    // Chromium offers gzip, deflate, br and zstd; the client decodes only the
    // first two and so advertises only those.
    if (request.accept_encoding)
        writer.put("Accept-Encoding: gzip, deflate\r\n");
    if (request.cookie.count)
        writer.put("Cookie: ", request.cookie, "\r\n");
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
    const ExtraHeaderLines lines = extra_header_lines(request.extra_headers);
    if (!method || (!output.data && output.count != 0) ||
        (!normal_user && request.token.count != 0) || (normal_user && !request.user_headers) ||
        (request.user_headers && !rest_user_headers_valid(*request.user_headers)) ||
        (!request.token.data && request.token.count != 0) ||
        (!request.json_body && request.content_length != 0) ||
        !rest_audit_reason_valid(request.audit_reason) ||
        (request.send_empty_audit_reason && request.method == RestMethod::get) ||
        !lines.valid ||
        (request.cookie.count && !request.user_headers) || request.cookie.count > kCookieHeaderMaximumBytes ||
        !http_field_value_valid(request.cookie))
        return RestRequestWriteResult{0, RestRequestError::invalid_input};
    if (!rest_target_valid(request.target))
        return RestRequestWriteResult{0, RestRequestError::invalid_target};
    if (request.authorization != RestAuthorization::none && !valid_token(request.token))
        return RestRequestWriteResult{0, RestRequestError::invalid_token};

    // The first pass measures; nothing is written unless the head fits.
    Writer writer{};
    emit_request_head(writer, request, lines);
    if (writer.at > output.count)
        return RestRequestWriteResult{0, RestRequestError::output_capacity};
    const u32 required = static_cast<u32>(writer.at);
    writer = Writer{output.data, 0};
    const u32 caller_headers_at = emit_request_head(writer, request, lines);
    return RestRequestWriteResult{required, RestRequestError::none, caller_headers_at};
}

RestHeadResult parse_rest_response_head(ConstSlice<u8> input, u32 maximum_header_bytes,
                                        u32 maximum_fields) noexcept {
    RateHeadContext context{};
    const HttpHeadResult parsed =
        http_parse_response_head(input, maximum_header_bytes, maximum_fields, visit_rate_header, &context);
    if (parsed.state == HttpParseState::need_more)
        return RestHeadResult{{}, {}, 0, HttpError::none, RestHeadError::none, HttpParseState::need_more};
    if (parsed.state == HttpParseState::error) {
        if (context.error != RestHeadError::none)
            return RestHeadResult{{}, context.rate, context.error_offset, parsed.error, context.error,
                                  HttpParseState::error};
        return RestHeadResult{{}, {}, parsed.error_offset, parsed.error, RestHeadError::http, HttpParseState::error};
    }
    const u32 fields = context.rate.fields;
    if (((fields & rate_limit_field_limit) != 0 && (fields & rate_limit_field_remaining) != 0 &&
         context.rate.remaining > context.rate.limit) ||
        ((fields & rate_limit_field_global) != 0 && context.rate.global && (fields & rate_limit_field_scope) != 0 &&
         context.rate.scope != RateLimitScope::global))
        return RestHeadResult{parsed.head, context.rate, 0, HttpError::none, RestHeadError::inconsistent_rate_fields,
                              HttpParseState::error};
    RestHeadResult result{parsed.head, context.rate, 0, HttpError::none, RestHeadError::none,
                          HttpParseState::complete};
    result.representation = context.representation;
    return result;
}

RestBodyKind rest_classify_body(ConstSlice<u8> body) noexcept {
    if (!body.data || body.count == 0)
        return RestBodyKind::empty;
    if (body.count >= 2 && body[0] == 0x1F && body[1] == 0x8B)
        return RestBodyKind::gzip;
    if (body.count >= 4 && body[0] == 0x28 && body[1] == 0xB5 && body[2] == 0x2F && body[3] == 0xFD)
        return RestBodyKind::zstd;
    if (body.count >= 2 && (body[0] & 0x0F) == 8 && (body[0] >> 4) <= 7 &&
        ((static_cast<u32>(body[0]) << 8) | body[1]) % 31 == 0)
        return RestBodyKind::zlib;

    u32 offset = body.count >= 3 && body[0] == 0xEF && body[1] == 0xBB && body[2] == 0xBF ? 3 : 0;
    while (offset < body.count && (body[offset] == ' ' || body[offset] == '\t' || body[offset] == '\r' || body[offset] == '\n'))
        ++offset;
    if (offset == body.count)
        return RestBodyKind::utf8_text;
    if (body[offset] == '{')
        return RestBodyKind::json_object;
    if (body[offset] == '[')
        return RestBodyKind::json_array;
    if (body[offset] == '<')
        return RestBodyKind::markup;
    return body[offset] >= 0x20 && body[offset] <= 0x7E ? RestBodyKind::utf8_text : RestBodyKind::binary;
}

static RateLimitBodyResult decode_retry_body(const Utf8View& body, const Slice<u32>& structural_scratch,
                                             u32 maximum_depth, bool retry_only) noexcept {
    if (!body.data || body.bytes == 0 || !structural_scratch.data || structural_scratch.count == 0 || maximum_depth == 0)
        return RateLimitBodyResult{0, RateLimitBodyError::invalid_input, false};
    const JsonScanResult scan = json_scan_structurals_avx1(body, structural_scratch);
    if (!scan.ok())
        return RateLimitBodyResult{0, RateLimitBodyError::scan_failed, false};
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

// Every owner gives its fixed tables: fewer entries than invalid_rate_index.
void rest_rate_scheduler_initialize(RestRateScheduler* scheduler, Slice<RestRateBucket> buckets,
                                    Slice<RestRateBinding> bindings) noexcept {
    for (u32 index = 0; index < buckets.count; ++index)
        reset_value<RestRateBucket>(&buckets[index]);
    for (u32 index = 0; index < bindings.count; ++index) {
        reset_value<RestRateBinding>(&bindings[index]);
        bindings[index].bucket_index = invalid_rate_index;
    }
    reset_value<RestRateScheduler>(scheduler);
    scheduler->buckets = buckets;
    scheduler->bindings = bindings;
}

// The owner initialized the scheduler, and submit refused a route rest_route_valid does not take.
RestRateAcquireResult rest_rate_acquire(RestRateScheduler* scheduler, const RestRouteKey& route, u64 now_ms) noexcept {
    if (scheduler->global_reset_at_ms != 0) {
        if (now_ms < scheduler->global_reset_at_ms) {
            return RestRateAcquireResult{{}, scheduler->global_reset_at_ms, RestRateAcquireKind::waiting,
                                         RestRateError::none};
        }
        scheduler->global_reset_at_ms = 0;
    }

    const u16 binding_index = acquire_binding_slot(scheduler, route, now_ms);
    if (binding_index == invalid_rate_index)
        return RestRateAcquireResult{{}, 0, RestRateAcquireKind::error, RestRateError::capacity};
    RestRateBinding& binding = scheduler->bindings[binding_index];
    if (binding.in_flight) {
        return RestRateAcquireResult{{}, 0, RestRateAcquireKind::busy, RestRateError::none};
    }

    RestRateBucket* bucket = resolve_bucket(scheduler, binding.bucket_index, binding.bucket_generation);
    if (!bucket) {
        binding.bucket_index = invalid_rate_index;
        binding.bucket_generation = 0;
    } else {
        if (bucket->reset_at_ms != 0 && now_ms >= bucket->reset_at_ms) {
            bucket->reset_at_ms = 0;
            if ((bucket->fields & rate_limit_field_limit) != 0) {
                bucket->remaining = bucket->limit;
                bucket->fields |= rate_limit_field_remaining;
            } else {
                // A 429 without X-RateLimit-Limit exhausted an unknown window;
                // once its deadline passes the next response teaches the limit.
                bucket->fields &= ~rate_limit_field_remaining;
            }
        }
        if ((bucket->fields & rate_limit_field_remaining) != 0 && bucket->remaining == 0) {
            if (bucket->reset_at_ms == 0)
                return RestRateAcquireResult{{}, 0, RestRateAcquireKind::error,
                                             RestRateError::incomplete_bucket_deadline};
            return RestRateAcquireResult{{}, bucket->reset_at_ms, RestRateAcquireKind::waiting, RestRateError::none};
        }
        if ((bucket->fields & rate_limit_field_remaining) != 0)
            --bucket->remaining;
        ++bucket->in_flight;
        bucket->last_used_ms = now_ms;
    }

    binding.in_flight = true;
    binding.last_used_ms = now_ms;
    return RestRateAcquireResult{
        RestRateLease{binding_index, binding.generation, binding.bucket_index, binding.bucket_generation, true}, 0,
        RestRateAcquireKind::acquired, RestRateError::none};
}

RestRateObservation rest_rate_observe(RestRateScheduler* scheduler, RestRateLease* lease,
                                      const RestHeadResult& response_head, const RateLimitBodyResult* rate_limit_body,
                                      u64 now_ms, u64 unix_time_ms) noexcept {
    // finalize_response observes the transaction's active lease with a complete head and, if any, a decoded body.
    RestRateBinding& binding = scheduler->bindings[lease->binding_index];
    if (!binding.used || binding.generation != lease->binding_generation || !binding.in_flight)
        return observation_error(RestRateError::stale_lease);

    const RestRouteKey route = binding.route;
    release_lease_bucket(scheduler, *lease);
    binding.in_flight = false;
    lease->active = false;

    const RateLimitHeaders& rate = response_head.rate;
    const bool limited = response_head.head.status_code == 429;
    const bool has_bucket = (rate.fields & rate_limit_field_bucket) != 0;
    constexpr u32 bucket_fields = rate_limit_field_bucket | rate_limit_field_limit | rate_limit_field_remaining |
                                  rate_limit_field_reset | rate_limit_field_reset_after;
    const bool has_rate_data = (rate.fields & bucket_fields) != 0 || limited;
    RestRateBucket* bucket = nullptr;
    u16 bucket_index = invalid_rate_index;
    if (has_rate_data) {
        if (!has_bucket) {
            bucket = resolve_bucket(scheduler, binding.bucket_index, binding.bucket_generation);
            if (bucket)
                bucket_index = binding.bucket_index;
        }
        if (!bucket)
            bucket_index = acquire_bucket_slot(scheduler, route, has_bucket ? &rate : nullptr, now_ms);
        if (bucket_index == invalid_rate_index)
            return observation_error(RestRateError::capacity);
        bucket = &scheduler->buckets[bucket_index];
        binding.bucket_index = bucket_index;
        binding.bucket_generation = bucket->generation;

        if ((rate.fields & rate_limit_field_limit) != 0) {
            bucket->limit = rate.limit;
            bucket->fields |= rate_limit_field_limit;
        }
        if ((rate.fields & rate_limit_field_remaining) != 0) {
            // Concurrent responses can arrive in reverse order. A late,
            // larger value must not refund reservations in the same window.
            const bool same_window = bucket->reset_at_ms > now_ms && (bucket->fields & rate_limit_field_remaining) != 0;
            bucket->remaining = same_window ? minimum(bucket->remaining, rate.remaining) : rate.remaining;
            bucket->fields |= rate_limit_field_remaining;
        }
        if ((rate.fields & rate_limit_field_reset_after) != 0) {
            // Another alias can complete after an exhausted/429 response.
            // Preserve its active floor as well as its remaining reservations.
            bucket->reset_at_ms = maximum(bucket->reset_at_ms, deadline_after(now_ms, rate.reset_after_ms));
            bucket->fields |= rate_limit_field_reset_after;
        } else if ((rate.fields & rate_limit_field_reset) != 0) {
            const u64 delay = rate.reset_epoch_ms > unix_time_ms ? rate.reset_epoch_ms - unix_time_ms : 0;
            bucket->reset_at_ms = maximum(bucket->reset_at_ms, deadline_after(now_ms, delay));
            bucket->fields |= rate_limit_field_reset;
        }
        bucket->last_used_ms = now_ms;
    }

    const bool has_retry_after = (rate.fields & rate_limit_field_retry_after) != 0;
    u64 retry_after_ms = has_retry_after ? rate.retry_after_ms : 0;
    if (rate_limit_body && rate_limit_body->retry_after_ms > retry_after_ms)
        retry_after_ms = rate_limit_body->retry_after_ms;
    const bool global =
        limited && (((rate.fields & rate_limit_field_global) != 0 && rate.global) ||
                    ((rate.fields & rate_limit_field_scope) != 0 && rate.scope == RateLimitScope::global) ||
                    (rate_limit_body && rate_limit_body->global));
    // A non-429 Retry-After is owner-scoped metadata, not a scheduler throttle.
    u64 retry_at_ms = has_retry_after ? deadline_after(now_ms, rate.retry_after_ms) : 0;
    if (limited) {
        if (!has_retry_after && !rate_limit_body)
            return observation_error(RestRateError::missing_retry_deadline);
        retry_at_ms = deadline_after(now_ms, retry_after_ms);
        if (global) {
            scheduler->global_reset_at_ms = maximum(scheduler->global_reset_at_ms, retry_at_ms);
            if (bucket && (bucket->fields & rate_limit_field_remaining) != 0 && bucket->remaining == 0)
                bucket->reset_at_ms = maximum(bucket->reset_at_ms, retry_at_ms);
        } else {
            if (!bucket)
                return observation_error(RestRateError::invalid_observation);
            bucket->reset_at_ms = maximum(bucket->reset_at_ms, retry_at_ms);
            bucket->remaining = 0;
            bucket->fields |= rate_limit_field_remaining;
        }
    }

    if (bucket && (bucket->fields & rate_limit_field_remaining) != 0 && bucket->remaining == 0 &&
        bucket->reset_at_ms == 0)
        return observation_error(RestRateError::incomplete_bucket_deadline);
    return RestRateObservation{retry_at_ms, RestRateError::none, limited, global};
}

bool rest_rate_cancel(RestRateScheduler* scheduler, RestRateLease* lease) noexcept {
    if (!lease->active)
        return false;
    RestRateBinding& binding = scheduler->bindings[lease->binding_index];
    if (!binding.used || binding.generation != lease->binding_generation || !binding.in_flight)
        return false;
    release_lease_bucket(scheduler, *lease);
    binding.in_flight = false;
    lease->active = false;
    return true;
}

namespace {

HttpHeadResult rest_response_head_parser(void* context, ConstSlice<u8> input, u32 maximum_header_bytes,
                                         u32 maximum_fields) noexcept {
    auto* response = static_cast<RestResponse*>(context);
    const RestHeadResult parsed =
        parse_rest_response_head(input, maximum_header_bytes, maximum_fields);
    response->parsed_head = parsed;
    if (response->cookies && parsed.state == HttpParseState::complete)
        cookie_jar_store_response(response->cookies, response->cookie_request,
                                  {input.data, parsed.head.header_bytes}, clock_unix_milliseconds());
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

RestResponseStep rest_response_feed(RestResponse* response, ConstSlice<u8> input,
                                    bool peer_closed) noexcept {
    return http_response_decoder_feed(&response->http, input, peer_closed);
}

} // namespace maicord
