#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/ui/layout/scroll_host.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord {
struct GatewayMessageEvent;
enum class MessageMarkdownEntityKind : u8;
}

namespace maicord::app_detail {
// What application_mention_name needs to name the tags of a message's excerpt: the message and its server.
struct MentionScope {
    const GatewayMessageEvent* message;
    u64 guild_id;
};
// The name of a tag of an excerpt (message_markdown_mention_text's callback; `context` is a MentionScope).
Utf8View application_mention_name(void* context, MessageMarkdownEntityKind kind, u64 id) noexcept;
// Inbox popout from the header toolbar: recent mentions (paged with Load more,
// filtered by server, roles and @everyone) and unread channels by server.
bool application_inbox_available() noexcept;
bool application_inbox_active() noexcept;
bool application_inbox_toggle() noexcept;
void application_inbox_close() noexcept;
void application_inbox_release() noexcept;
// Releases the popout's storage once it is closed with no request in
// flight; tab, filters, open count and scroll position carry to the next open.
void application_inbox_trim() noexcept;
bool application_inbox_synchronize() noexcept;
bool application_inbox_window_event(const WindowEvent&) noexcept;
bool application_inbox_input(UiInputKind, u32, bool repeated) noexcept;
bool application_inbox_pending(u64 now_ms) noexcept;
bool application_inbox_submit(u64 request_id, u64 now_ms) noexcept;
bool application_inbox_response(const RestClientResponse&, Utf8View) noexcept;
u64 application_inbox_next_wake() noexcept;
bool application_inbox_scroll_range(UiScrollRange*) noexcept;
bool application_inbox_scroll_to(double offset) noexcept;
// Changes on each open; keys the popout entrance motion.
u64 application_inbox_opens() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The Notifications page's For Later lists (from the page's Bookmarks and Reminders buttons): the open page shows the
// bookmarks or the reminders, and its back returns to Recent Activity.
bool application_inbox_for_later(bool bookmarks) noexcept;
bool application_inbox_for_later_shown() noexcept;
void application_inbox_recent_activity() noexcept;
#endif
}
