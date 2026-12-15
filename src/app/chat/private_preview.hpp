#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/app/net/rest_client.hpp"
#include "maicord/model/chat/private_preview.hpp"

namespace maicord {
struct GatewayClientEvent;
}

namespace maicord::app_detail {
// The touch DM list's previews (model/chat/private_preview.hpp): the store the conversation rows read; null without an
// account.
const PrivatePreviewStore* application_private_previews() noexcept;
// MESSAGE_CREATE, UPDATE and DELETE of a conversation note, edit or drop its preview.
void application_private_preview_gateway(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept;
// The opened conversation's newest loaded message shows as its preview.
void application_private_preview_synchronize() noexcept;
// The previews an account image kept (account_model_previews) replace the store's: a resumed start draws them in its
// first frame.
void application_private_preview_restore(ConstSlice<PrivatePreview> records) noexcept;
// DETAILS lane owner for Preload Messages (protocol/messages/preload.hpp): the conversations Home's list holds that
// show no preview yet, each asked once a session, up to 100 a request, one request at a time. A refused or failed
// request waits out its Retry-After (else 5 s) and asks again.
bool application_private_preview_pending(u64 now_ms) noexcept;
bool application_private_preview_submit(u64 request_id, u64 now_ms) noexcept;
bool application_private_preview_response(const RestClientResponse& response, Utf8View body) noexcept;
void application_private_preview_release() noexcept;
}
#endif
