#pragma once

#include "maicord/protocol/http/cookie_jar.hpp"
#include "maicord/protocol/http/http1.hpp"

namespace maicord {
struct GatewayUserProperties;

inline constexpr u32 kRestMaximumHeaderBytes = 32 * 1024;
inline constexpr u32 kRestMaximumHeaderFields = 128;
inline constexpr u32 kRestUserSuperPropertiesMaximumBytes = 2 * 1024;
inline constexpr u32 kRestUserLocaleMaximumBytes = 32;
inline constexpr u32 kRestUserTimezoneMaximumBytes = 64;
inline constexpr u32 kRestUserAcceptLanguageMaximumBytes = 256;
// The experiments fingerprint ("<snowflake>.<base64url>", 47 bytes today).
inline constexpr u32 kRestUserFingerprintMaximumBytes = 64;
// The installation ID the experiments answer or READY gives (the fingerprint's shape).
inline constexpr u32 kRestUserInstallationMaximumBytes = 64;
// Moderation reason recorded in the guild audit log: at most 512 characters (the service limit), each
// up to four UTF-8 bytes, so the percent-encoded header is bounded by three times that.
inline constexpr u32 kRestAuditReasonMaximumCodepoints = 512;
inline constexpr u32 kRestAuditReasonMaximumBytes = kRestAuditReasonMaximumCodepoints * 4;
inline constexpr u32 kRestAuditReasonMaximumEncodedBytes = kRestAuditReasonMaximumBytes * 3;
// Preformatted "Name: value\r\n" lines for per-request headers: CAPTCHA
// retries (X-Captcha-Key/-Rqtoken/-Session-Id), X-Context-Properties and
// X-Discord-Original-MD5.
inline constexpr u32 kRestExtraHeadersMaximumBytes = 9 * 1024;

enum class RestMethod : u8 { get, post, put, patch, delete_method, head };

enum class RestAuthorization : u8 { none, normal_user };

// Normal-user requests use the session token verbatim and attach client
// metadata headers. The timezone is optional because a native Windows zone name
// must not be mislabeled as an IANA zone; an empty Accept-Language is omitted.
// locale is the Discord interface locale (X-Discord-Locale). fingerprint is
// the signed-out experiments fingerprint (X-Fingerprint), sent only until
// sign-in; empty sends none. installation_id is the client installation's ID
// (X-Installation-ID), sent before and after sign-in once known; empty sends none.
struct RestUserRequestHeaders {
    ConstSlice<u8> super_properties;
    Utf8View locale;
    Utf8View timezone;
    Utf8View accept_language;
    Utf8View fingerprint{};
    Utf8View installation_id{};
};
// True when super_properties is canonical padded base64 and every other field is graphic ASCII within its bound.
bool rest_user_headers_valid(const RestUserRequestHeaders& headers) noexcept;

struct RestRequestHead {
    ConstSlice<u8> target;
    ConstSlice<u8> token;
    u64 content_length;
    RestMethod method;
    RestAuthorization authorization;
    // False sends no Content-Type; a bodyless POST or PUT still carries
    // Content-Length: 0.
    bool json_body;
    const RestUserRequestHeaders* user_headers;
    // Advertises the content codings the client decodes (gzip, deflate).
    bool accept_encoding;
    // Already percent-encoded (rest_encode_audit_reason); empty omits
    // the X-Audit-Log-Reason header unless send_empty_audit_reason is set.
    ConstSlice<u8> audit_reason;
    // Must satisfy rest_extra_headers_valid. The lines go out in their order,
    // X-Context-Properties after the audit-log reason and the others before it.
    ConstSlice<u8> extra_headers;
    // Non-empty with a body selects multipart/form-data with this boundary
    // instead of application/json (rest_multipart_boundary_valid).
    ConstSlice<u8> multipart_boundary;
    // An empty reason still sends "X-Audit-Log-Reason: " with no value (a null
    // reason sends nothing). Never on GET.
    bool send_empty_audit_reason = false;
    // The Cookie header value (cookie_jar_header); empty sends none. Only on
    // requests with user_headers.
    ConstSlice<u8> cookie{};
    // Sent as X-Failed-Requests when nonzero: the failed tries so far of a retried request.
    u8 failed_requests = 0;
    // The experiments fetch sets X-Super-Properties, X-Fingerprint and
    // X-Installation-ID itself, so they come first, before its context.
    bool caller_sets_identity = false;
    // The desktop client's add-account login sets "authorization" to "" as its
    // own first header, so that the signed-in account's token does not go out:
    // an empty authorization header. Only with RestAuthorization::none.
    bool send_empty_authorization = false;
    // A signed-out request from the signed-in app's page (the add-account
    // login): its Referer is the app's, as on a normal-user request.
    bool app_page = false;
};

// RFC 2046 boundary restricted to [A-Za-z0-9_-], 1..70 bytes.
inline constexpr u32 kRestMultipartBoundaryMaximumBytes = 70;
bool rest_multipart_boundary_valid(const ConstSlice<u8>& boundary) noexcept;

enum class RestRequestError : u8 { none, invalid_input, invalid_target, invalid_token, output_capacity };

struct RestRequestWriteResult {
    u32 bytes;
    RestRequestError error;
    // Where a CAPTCHA answer goes: the start of the request's own headers,
    // after an empty authorization header.
    u32 caller_headers_at;

    constexpr bool ok() const noexcept { return error == RestRequestError::none; }
};

struct RestAuditReasonResult {
    u32 bytes;
    bool ok;
};

// Percent-encodes a UTF-8 reason exactly as encodeURIComponent does (letters,
// digits and -_.!~*'() pass through), for the X-Audit-Log-Reason header or a
// reason query parameter. Empty input yields zero bytes. Rejects invalid
// UTF-8, control characters and reasons over 512 characters; output is
// untouched on failure.
RestAuditReasonResult rest_encode_audit_reason(const Utf8View& reason, const Slice<u8>& output) noexcept;
// Accepts only output shaped like rest_encode_audit_reason's.
bool rest_audit_reason_valid(const ConstSlice<u8>& encoded) noexcept;
// Only the allowlisted names, at most one X-Context-Properties line; values
// are visible ASCII without CR/LF.
bool rest_extra_headers_valid(const ConstSlice<u8>& headers) noexcept;
// Appends one allowlisted header line; returns the new length, or ~0u when it
// does not fit or the value is invalid. The output is unchanged on failure.
u32 rest_append_extra_header(const Slice<u8>& output, u32 used, const Utf8View& name,
                             const ConstSlice<u8>& value) noexcept;

// How many times the client retries a GET on a transport failure or a 502, 504, 507, 598, 599, 522,
// 523 or 524 (its `retries` option, backed off, with X-Failed-Requests counting the failed tries):
// message history, pins, recent mentions, a channel's invites and thread search. 0 for anything else.
u8 rest_retry_budget(RestMethod method, ConstSlice<u8> target) noexcept;
constexpr bool rest_retryable_status(u16 status) noexcept {
    return status == 502 || status == 504 || status == 507 || status == 598 || status == 599 ||
           (status >= 522 && status <= 524);
}

// Writes one complete Discord HTTP/1.1 request head for discord.com, in
// Chromium's field order. Requests with user_headers are the https://discord.com
// page's XMLHttpRequests: they also carry the client hints, fetch metadata,
// Origin (other than on GET and HEAD) and the page as Referer, the app's
// https://discord.com/channels/@me for a normal user and
// https://discord.com/login before sign-in. Capacity is checked before any
// byte (including a credential) is copied to output.
// The caller owns secure erasure of the plaintext output after TLS framing.
RestRequestWriteResult write_rest_request_head(const RestRequestHead& request,
                                               const Slice<u8>& output) noexcept;
// The same head for a request whose parts passed those checks where they entered the client: the REST client's
// submit (target, method, body, audit reason, extra headers, boundary), its configuration and session metadata (user
// headers), its credential and the cookie jar. Nothing is checked again but the extra header lines, which a client
// joins from two checked parts; a head that does not fit is refused as above.
RestRequestWriteResult rest_write_checked_request_head(const RestRequestHead& request,
                                                       const Slice<u8>& output) noexcept;

enum class RestUserPropertiesError : u8 {
    none,
    invalid_input,
    invalid_properties,
    json_capacity,
    output_capacity,
};

using RestUserPropertiesResult = ByteResult<RestUserPropertiesError>;

// Writes base64(JSON(properties)) for X-Super-Properties. The property schema
// is shared with the normal-user Gateway Identify; callers provide scratch so
// this stays allocation-free.
RestUserPropertiesResult write_rest_user_super_properties(const GatewayUserProperties& properties,
                                                          const Slice<u8>& json_scratch,
                                                          const Slice<u8>& output) noexcept;

enum RateLimitField : u32 { rate_limit_field_retry_after = 1u << 0, rate_limit_field_global = 1u << 1 };

// The rate-limit fields of a head that the client acts on: Retry-After and
// X-RateLimit-Global (a global 429). Like Discord's clients, the client
// schedules nothing from the other X-RateLimit-* fields.
struct RateLimitHeaders {
    u64 retry_after_ms;
    u32 fields;
    bool global;
};

// Coarse response representation metadata. These values do not keep header text,
// so they are safe to include in diagnostics.
enum class RestContentType : u8 { missing, json, html, text, other };

enum class RestContentEncoding : u8 { missing, identity, gzip, deflate, brotli, zstd, other };

enum class RestBodyKind : u8 {
    empty,
    json_object,
    json_array,
    markup,
    utf8_text,
    gzip,
    zlib,
    zstd,
    binary,
};

struct RestRepresentation {
    RestContentType content_type;
    RestContentEncoding content_encoding;
};

enum class RestHeadError : u8 { none, http, duplicate_rate_field, invalid_rate_value };

struct RestHeadResult {
    HttpResponseHead head;
    RateLimitHeaders rate;
    u32 error_offset;
    HttpError http_error;
    RestHeadError error;
    HttpParseState state;
    RestRepresentation representation;

    constexpr bool ok() const noexcept {
        return state == HttpParseState::complete && error == RestHeadError::none;
    }
};

// Parses one complete/partial response head and captures the rate-limit
// fields the client acts on. Decimal second values are rounded upward to
// milliseconds so a deadline is never scheduled early.
RestHeadResult parse_rest_response_head(
    ConstSlice<u8> input, u32 maximum_header_bytes = kRestMaximumHeaderBytes,
    u32 maximum_fields = kRestMaximumHeaderFields) noexcept;

// Inspects only fixed leading-byte classes. It does not parse, copy, or retain
// the body and is suitable for secret-safe failure diagnostics.
RestBodyKind rest_classify_body(ConstSlice<u8> body) noexcept;

enum class RateLimitBodyError : u8 {
    none,
    invalid_input,
    scan_failed,
    invalid_json,
    duplicate_field,
    invalid_retry_after,
    invalid_global,
    missing_required_field,
    invalid_code,
};

struct RateLimitBodyResult {
    u64 retry_after_ms;
    RateLimitBodyError error;
    bool global;

    constexpr bool ok() const noexcept { return error == RateLimitBodyError::none; }
};

RateLimitBodyResult decode_rate_limit_body(Utf8View body, Slice<u32> structural_scratch,
                                           u32 maximum_depth) noexcept;

// Reads search indexing retry_after seconds, rounded up to milliseconds. An
// omitted retry_after requires code 110000; a supplied code must also be 110000.
// Valid missing/zero delays permit a short retry. Global never establishes a
// 429 rate-limit scope through this decoder.
RateLimitBodyResult decode_search_indexing_body(const Utf8View& body, const Slice<u32>& structural_scratch,
                                            u32 maximum_depth) noexcept;

enum class RestMajorParameter : u8 { none, channel, guild, webhook };

// route_id names a normalized endpoint template owned by the caller. major_key
// is the channel/guild ID or a stable webhook-ID+token hash. Diagnostics name
// the route; the method tells a mutation from a read.
struct RestRouteKey {
    u64 route_id;
    u64 major_key;
    RestMethod method;
    RestMajorParameter major;
};
// A nonzero route id with a known method whose major key matches its major parameter.
bool rest_route_valid(const RestRouteKey& route) noexcept;
// An origin-form request target: one leading '/', visible ASCII only, no '#'.
bool rest_target_valid(ConstSlice<u8> target) noexcept;

// How long an answer holds its endpoint, as Discord's clients take it. A 429
// or 503 holds the request's path for Retry-After, else the body's
// retry_after, else 5 s; a 429 that names the global limit (body `global` or
// X-RateLimit-Global) holds every request until then. Another answer with a
// Retry-After only reports that deadline to its owner.
struct RestRatePause {
    // Absolute monotonic deadline, saturating; zero when the answer names none.
    u64 retry_at_ms;
    // A 429 or 503: the endpoint waits until retry_at_ms.
    bool hold;
    // A 429.
    bool rate_limited;
    bool global;
};
inline constexpr u64 kRestDefaultRetryAfterMs = 5000;
RestRatePause rest_rate_pause(const RestHeadResult& head, const RateLimitBodyResult* body, u64 now_ms) noexcept;

struct RestResponse {
    HttpResponseDecoder http;
    RestHeadResult parsed_head;
    // Optional: each complete head's Set-Cookie fields are stored here for
    // cookie_request (set after rest_response_initialize).
    CookieJar* cookies;
    CookieRequest cookie_request;
};
void rest_response_initialize(RestResponse* response, Slice<u8> input_storage,
                              Slice<u8> body_output,
                              RestMethod request_method = RestMethod::get) noexcept;

// Feeds decrypted HTTP bytes. One-byte fragmentation, interim 1xx heads,
// content-length and chunked bodies are supported. until-close bodies complete
// only when peer_closed is true and make the connection non-reusable.
HttpResponseDecoderStep rest_response_feed(RestResponse* response, ConstSlice<u8> input,
                                           bool peer_closed = false) noexcept;

} // namespace maicord
