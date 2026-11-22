#pragma once
#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/http/rest.hpp"
namespace maicord {
enum class AccountRequirement : u8 {
    none,
    captcha,
    verify_email,
    verify_phone,
    reverify_email,
    reverify_phone,
    email_or_phone,
    reverify_email_or_phone,
    email_or_reverify_phone,
    reverify_either,
    agreements,
    safety_flows,
    other,
};
AccountRequirement decode_account_requirement(JsonValue value) noexcept;
bool account_requirement_update(JsonValue data, Slice<u32> scratch, AccountRequirement* output) noexcept;
Utf8View account_requirement_notice(AccountRequirement value) noexcept;
constexpr bool account_request_allowed(AccountRequirement requirement, RestMethod method) noexcept {
    return requirement == AccountRequirement::none || method == RestMethod::get ||
           method == RestMethod::head;
}
struct ApiRejection {
    u32 code;
    bool has_code;
    bool captcha;
};
__declspec(noinline) constexpr bool api_rejection_requires_action(ApiRejection value) noexcept {
    return value.captcha ||
           (value.has_code && (value.code == 40002 || value.code == 40004 || value.code == 20026));
}
// A 429 of the channel's own limit: slowmode (20016) or the edit limit of a
// crossposted message (20022). The desktop client fails the message and does
// not send it again; other 429s it sends again after Retry-After.
constexpr bool api_rejection_channel_limit(ApiRejection value) noexcept {
    return value.has_code && (value.code == 20016 || value.code == 20022);
}
// Discord refused the request as too large: HTTP 413, or JSON code 40005 ("Request entity too large") or 50045
// ("File uploaded exceeds the maximum size").
constexpr bool api_rejection_too_large(u16 status_code, ApiRejection value) noexcept {
    return status_code == 413 || (value.has_code && (value.code == 40005 || value.code == 50045));
}
// Retain only numeric codes and challenge presence. Never retain error prose,
// captcha material, or nested validation values from the response body.
bool api_rejection_decode(Utf8View body, Slice<u32> scratch, ApiRejection* output) noexcept;
// Recognizes only a complete 60003 error with a nonempty MFA ticket and method
// list. Visits bounded JSON without retaining any ticket or challenge material.
bool api_rejection_is_mfa_challenge(Utf8View body, Slice<u32> scratch) noexcept;
Utf8View api_rejection_notice(ApiRejection value) noexcept;
} // namespace maicord
