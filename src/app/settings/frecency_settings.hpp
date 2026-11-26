#pragma once
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/protocol/user/settings_proto.hpp"

namespace maicord::app_detail {

// The open account's settings-proto/2 (FrecencyUserSettings) as GIF favorites, emoji preferences and command frecency
// read it: the groups of kFrecencySettingsGroups, each framed once, and their one data version. A GET or PATCH answer
// replaces every group. A USER_SETTINGS_PROTO_UPDATE of type 2 replaces the groups it carries, so a change on another
// device, and the echo of a save, cost no request. A READY starts a session whose missed updates never arrive: the
// copy stays for display but is no longer current until the next answer. Each change advances the revision, which the
// features compare to re-read their groups.
bool application_frecency_settings_current() noexcept;
u64 application_frecency_settings_revision() noexcept;
u32 application_frecency_settings_version() noexcept;
// The copy: an extracted message (user_settings_proto_group reads its groups); data is null when none is held.
ConstSlice<u8> application_frecency_settings_message() noexcept;
// A GET or PATCH answer, {"settings": <base64>, "out_of_date": bool}. False when it cannot be read. An answer
// older than the current copy (a GET that a later update overtook) leaves the copy.
bool application_frecency_settings_answer(Utf8View body, bool* out_of_date) noexcept;
void application_frecency_settings_gateway(const GatewayClientEvent&, ConstSlice<u8> payload) noexcept;
void application_frecency_settings_release() noexcept;

} // namespace maicord::app_detail
