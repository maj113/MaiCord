#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/protocol/messages/preload.hpp"

namespace maicord {
// The touch DM list's Preload Messages request on the borrowed DETAILS owner, which copies target and body
// synchronously.
RestClientSubmitResult account_preload_messages_submit(RestClient*, const PreloadMessagesRequest*,
                                                       u64 request_id) noexcept;
}
