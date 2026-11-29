#pragma once

namespace maicord::app_detail {

// Opens the official client's confirmation before a large @everyone/@here send in a guild
// channel when the active draft needs it; "Send now" calls
// application_message_send_confirmed(). True when the confirmation opened (the send waits for it).
bool application_mention_confirmation_request() noexcept;

} // namespace maicord::app_detail
