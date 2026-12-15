#include "maicord/app/account/account_remote_auth.hpp"

#include "maicord/core/memory.hpp"

namespace maicord {
#if defined(MAICORD_TOUCH_SHELL)
static_assert(kRemoteAuthMobileMaximumTargetBytes <= kRestClientMaximumTargetBytes);
static_assert(kRemoteAuthMobileMaximumBodyBytes <= kRestClientMaximumRequestBodyBytes);

RestClientSubmitResult account_remote_auth_submit(RestClient* rest, const RemoteAuthMobileRequest* request,
                                                  u64 request_id) noexcept {
    char target[kRemoteAuthMobileMaximumTargetBytes];
    const auto path = remote_auth_mobile_write_target(request->step, {target, sizeof(target)});
    char body[kRemoteAuthMobileMaximumBodyBytes];
    const auto written = remote_auth_mobile_write_body(*request, {body, sizeof(body)});
    // A token too long or with a character a header cannot hold is never sent.
    u8 headers[kRemoteAuthMobileMaximumMfaBytes + 64];
    u32 header_bytes = 0;
    if (request->mfa.bytes) {
        header_bytes = request->mfa.bytes <= kRemoteAuthMobileMaximumMfaBytes
                           ? rest_append_extra_header({headers, sizeof(headers)}, 0,
                                                      utf8_literal("X-Discord-MFA-Authorization"),
                                                      {reinterpret_cast<const u8*>(request->mfa.data), request->mfa.bytes})
                           : ~0u;
    }
    if (!path.ok() || !written.ok() || header_bytes == ~0u) {
        secure_clear_bytes(body, sizeof(body));
        return {RestClientSubmitError::invalid_input};
    }
    RestClientRequest submit{{reinterpret_cast<const u8*>(target), path.bytes},
                             {reinterpret_cast<const u8*>(body), written.bytes},
                             remote_auth_mobile_route(request->step),
                             request_id,
                             kRestClientDefaultTimeoutMs,
                             true};
    submit.extra_headers = {headers, header_bytes};
    const auto result = rest_client_submit(rest, submit);
    secure_clear_bytes(body, written.bytes);
    secure_clear_bytes(headers, header_bytes);
    return result;
}
#endif
}
