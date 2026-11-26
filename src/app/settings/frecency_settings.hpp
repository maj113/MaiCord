#pragma once
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/protocol/user/settings_proto.hpp"

namespace maicord::app_detail {

// The open account's settings-proto/2 (FrecencyUserSettings) for GIF favorites, emoji preferences and command
// frecency: one copy of the groups they read (kFrecencySettingsGroups), each framed once, with one data version, and
// one request lane.
// - A GET or PATCH answer replaces every group. A USER_SETTINGS_PROTO_UPDATE of type 2 replaces the groups it carries,
//   so a change on another device, and the echo of a save, cost no request. A READY starts a session whose missed
//   updates never arrive: the copy stays for display but is no longer current until the next answer. Each change
//   advances the revision, which the features compare to read their groups again.
// - A feature (a client, named by its FrecencyWriter) that needs a current copy asks for one, and the owner GETs it:
//   once a session, again only after a READY or a failed request. A client with changes asks for a save. Every client
//   due then goes in one PATCH, written against the copy and its data version. An out_of_date answer carries the
//   newer copy: the owner writes the same changes on it once more.
enum class FrecencySaveOutcome : u8 {
    saved,
    // Out of date twice.
    conflict,
    // A failed request, or a 429 that did not clear in three attempts.
    failed,
    // The client could not write its change.
    rejected,
};
struct FrecencyWriter {
    // Writes the client's changed groups (framed top-level fields) against the copy into output when they fit and
    // returns their bytes: 0 when nothing is left to save, ~0u when the change cannot be written. It changes nothing
    // else: the owner measures with an empty output, then writes.
    u32 (*write)(Slice<u8> output) noexcept;
    // The answer to a save that carried the client's groups. The copy already holds the answer.
    void (*saved)(FrecencySaveOutcome) noexcept;
};
// The client needs a current copy from due_ms on (monotonic; 0 withdraws the wish).
void application_frecency_settings_want(const FrecencyWriter*, u64 due_ms) noexcept;
// The client has changes to save from due_ms on (0 withdraws them).
void application_frecency_settings_save(const FrecencyWriter*, u64 due_ms) noexcept;
bool application_frecency_settings_current() noexcept;
// The last GET failed, and no answer came since.
bool application_frecency_settings_failed() noexcept;
u64 application_frecency_settings_revision() noexcept;
u32 application_frecency_settings_version() noexcept;
// The copy: an extracted message (user_settings_proto_group reads its groups); data is null when none is held.
ConstSlice<u8> application_frecency_settings_message() noexcept;
void application_frecency_settings_gateway(const GatewayClientEvent&, ConstSlice<u8> payload) noexcept;
// The primary request lane (chat/messages/history.cpp) and the scheduler.
bool application_frecency_settings_pending(u64 now_ms) noexcept;
bool application_frecency_settings_submit(u64 request_id, u64 now_ms) noexcept;
bool application_frecency_settings_response(const RestClientResponse&, Utf8View body) noexcept;
u64 application_frecency_settings_next_wake() noexcept;
void application_frecency_settings_release() noexcept;

} // namespace maicord::app_detail
