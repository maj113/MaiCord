#pragma once
#include "maicord/app/account/account_module_api.hpp"

namespace maicord {
enum class UiPresence : u8;
} // namespace maicord
namespace maicord::app_detail {
// The status (settings-proto/1 group 11: status, custom status, shared game) is a whole-group edit of the settings
// store. The session publishes an edit at once; when its save settles, the session takes the group the server
// holds, so a refused status gives the presence back.
GatewayClientSelfStatusSnapshot application_self_status_snapshot() noexcept;
// The status of the account's own user as every view shows it: the status that the session publishes
// (self_presence in self_presence.hpp). Unknown unless `self_user_id` is the session's user.
UiPresence application_self_presence(u64 self_user_id) noexcept;
bool application_self_status_request(GatewayUserStatus) noexcept;
// Saves a rewritten status group and publishes it in the session; false while the session or the synced settings
// are not ready.
bool application_self_status_publish(ConstSlice<u8> group) noexcept;
// The save of the status group settled (user_settings.cpp).
void application_self_status_settled() noexcept;
} // namespace maicord::app_detail
