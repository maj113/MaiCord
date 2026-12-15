#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/protocol/messages/saved.hpp"

namespace maicord {
// For Later's requests (protocol/messages/saved.hpp) on the borrowed DETAILS owner, which copies target and body
// synchronously.
RestClientSubmitResult account_saved_messages_submit(RestClient*, const SavedMessagesRequest*,
                                                     u64 request_id) noexcept;
}
