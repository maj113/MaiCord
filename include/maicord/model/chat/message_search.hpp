#pragma once

#include "maicord/protocol/messages/search.hpp"

namespace maicord {

enum class MessageSearchState : u8 {
    empty,
    ready_to_submit,
    fetching,
    indexing,
    rate_limited,
    ready,
    failed,
    cancelled
};
struct MessageSearchToken {
    u64 account_id;
    u64 scope_id;
    u64 generation;
    u64 request_id;
};
struct MessageSearchController {
    MessageSearchQuery query;
    MessageSearchToken token;
    u64 retry_at_ms;
    u64 total_results;
    u32 loaded_groups;
    u8 indexing_retries;
    MessageSearchState state;
    // Set when the tabs endpoint was unavailable and the query moved to the legacy GET.
    bool endpoint_fallback;
};

bool message_search_begin(MessageSearchController*, u64 account_id, const MessageSearchQuery&) noexcept;
bool message_search_submit(MessageSearchController*, u64 request_id, u64 now_ms,
                           MessageSearchToken*) noexcept;
bool message_search_accepts(const MessageSearchController*, const MessageSearchToken&) noexcept;
// Busy admission waits for the existing REST owner's notification, not a timer.
bool message_search_submission_failed(MessageSearchController*, const MessageSearchToken&,
                                      bool busy) noexcept;
bool message_search_complete(MessageSearchController*, const MessageSearchToken&, u16 http_status,
                             bool transport_ok, bool decoded, const MessageSearchPage*, u64 now_ms,
                             u64 retry_after_ms) noexcept;
bool message_search_page(MessageSearchController*, u32 offset) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Asks again for the page of a failed request (the touch list's next page) with a new generation.
bool message_search_retry(MessageSearchController*) noexcept;
#endif
// Moves an in-flight tabs request to the legacy GET; all-DM search has no GET form.
bool message_search_fallback(MessageSearchController*, const MessageSearchToken&) noexcept;
void message_search_cancel(MessageSearchController*) noexcept;
u64 message_search_next_wake(const MessageSearchController*) noexcept;

} // namespace maicord
