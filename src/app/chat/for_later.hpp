#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/app/net/rest_client.hpp"
#include "maicord/ui/chat/inbox_scene.hpp"

namespace maicord {
struct GatewayClientEvent;
}

namespace maicord::app_detail {
// For Later on touch: Discord's bookmarks and reminders (protocol/messages/saved.hpp). The account's saved messages
// load after each READY, as Discord's client asks them after each connection, and SAVED_MESSAGE_CREATE and
// SAVED_MESSAGE_DELETE keep them current. The message sheet bookmarks a message and opens Remind Me; the
// Notifications page lists the bookmarks (25 a page, as Discord asks them) and
// the reminders, each card with its options. A reminder that comes due while MaiCord runs shows a toast.

// The message sheet's rows: whether the message is bookmarked, and its reminder's due time (0: none).
bool application_for_later_bookmarked(u64 message_id) noexcept;
u64 application_for_later_due(u64 message_id) noexcept;
void application_for_later_bookmark(u64 channel_id, u64 message_id) noexcept;
bool application_for_later_remind(u64 channel_id, u64 message_id, const UiRect& anchor) noexcept;
// A For Later card's options at `anchor`: Jump to Message, Edit or Snooze Reminder, Remove Bookmark or Reminder.
bool application_for_later_options(u64 channel_id, u64 message_id, const UiRect& anchor) noexcept;
// A row of For Later's sheets (PopupOwnerKind::for_later).
bool application_for_later_popup_action(u32 action) noexcept;

// The Notifications page's lists: the bookmarks (the newest saved first) and the reminders (the soonest due first).
// Opening the bookmarks asks their first page once; closing the list lets its pages go.
void application_for_later_list(bool open, bool bookmarks) noexcept;
u32 application_for_later_count(bool bookmarks) noexcept;
bool application_for_later_row(bool bookmarks, u32 index, UiInboxRow* row) noexcept;
// Changes with the rows and their texts.
u32 application_for_later_revision() noexcept;
UiInboxPhase application_for_later_phase(bool bookmarks) noexcept;
bool application_for_later_has_more() noexcept;
bool application_for_later_loading_more() noexcept;
// Load more, or Try again after a failed page.
void application_for_later_load_more() noexcept;
// The cards' times follow the clock (a minute at a time), and a reminder due by `now_ms` (Unix) shows its toast.
void application_for_later_tick(u64 now_ms) noexcept;

void application_for_later_gateway(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept;
// The DETAILS lane's For Later owner: one request at a time, the user's saves in their order.
bool application_for_later_pending(u64 now_ms) noexcept;
bool application_for_later_submit(u64 request_id, u64 now_ms) noexcept;
bool application_for_later_response(const RestClientResponse& response, Utf8View body) noexcept;
u64 application_for_later_next_wake() noexcept;
// The next due reminder's toast, and while a list shows the next minute.
u64 application_for_later_clock_wake() noexcept;
void application_for_later_release() noexcept;
}
#endif
