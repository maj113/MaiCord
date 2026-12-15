#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"

namespace maicord {
#if defined(MAICORD_TOUCH_SHELL)
// Scan QR Code's three requests (protocol/auth/remote_auth.hpp) on the authenticated DETAILS owner. Target and body
// are copied synchronously and the body, which holds the handshake token, is erased; the response is taken later
// through rest_take.
RestClientSubmitResult account_remote_auth_submit(RestClient*, const RemoteAuthMobileRequest*,
                                                  u64 request_id) noexcept;
#endif
}
