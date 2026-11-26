#include "account/self_status.hpp"
#include "settings/user_settings.hpp"
#include "shell/state.hpp"
#include "maicord/core/time.hpp"
#include "../../support/account_module_fake.hpp"
#include "maicord/app/gateway/client.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "../../support/test_output.hpp"

namespace maicord::self_status_runtime_test {
using namespace app_detail;
GatewayClientSelfStatusSnapshot snapshot;
// The settings store's status group: the server's, and the edit that waits for its save.
u8 server[64], edit[64];
u32 server_bytes, edit_bytes, edits, observed;
bool loaded, saving;
u32 failures;
void check(bool value, const char* label) noexcept {
    test_check(&failures, value, label);
}
GatewayClientSelfStatusSnapshot WINAPI get(void*) noexcept {
    return snapshot;
}
// The session takes the group's status, as gateway_client_self_status_observe does.
bool WINAPI observe(void*, u64 profile, u64 self, ConstSlice<u8> group) noexcept {
    SelfStatusSettingsProjection projection{};
    check(profile == snapshot.profile_id && self == snapshot.self_user_id && self_status_settings_project(group, &projection),
          "self status frontend: the session takes a valid group of its own account");
    ++observed;
    snapshot.authoritative = projection.known;
    if (projection.known)
        snapshot.status = projection.status;
    ++snapshot.revision;
    return true;
}
GatewayUserStatus status_of(ConstSlice<u8> group) noexcept {
    SelfStatusSettingsProjection projection{};
    return self_status_settings_project(group, &projection) && projection.known ? projection.status
                                                                                 : GatewayUserStatus::unknown;
}
void run() noexcept {
    g_app.account.instance = reinterpret_cast<void*>(1);
    g_app.account.status.profile_id = 4;
    g_account_fake.self_status_snapshot = get;
    g_account_fake.self_status_observe = observe;
    snapshot.profile_id = 4;
    snapshot.self_user_id = 7;
    snapshot.available = true;
    snapshot.status = GatewayUserStatus::invisible;
    // The account panel's avatar takes its status from each frame (issue 32).
    check(application_self_presence(7) == UiPresence::online && application_self_presence(8) == UiPresence::unknown,
          "self status frontend: a status not yet saved shows Online for the session's own user only");
    check(!application_self_status_request(GatewayUserStatus::dnd) && !edits,
          "self status frontend: no choice is taken before the synced settings load");
    loaded = true;
    const auto saved = self_status_settings_write_status({}, GatewayUserStatus::invisible, 5, {server, sizeof(server)});
    server_bytes = saved.bytes;
    snapshot.authoritative = true;
    check(application_self_presence(7) == UiPresence::offline && application_self_status_request(GatewayUserStatus::invisible) &&
              !edits,
          "self status frontend: the saved status needs no edit");
    const u64 before = clock_unix_milliseconds();
    check(application_self_status_request(GatewayUserStatus::dnd) && edits == 1 && observed == 1 &&
              status_of({edit, edit_bytes}) == GatewayUserStatus::dnd && application_self_presence(7) == UiPresence::busy &&
              application_self_status_snapshot().pending,
          "self status frontend: a choice is a store edit of the status group that the session publishes at once");
    SelfStatusSettingsProjection sent{};
    check(self_status_settings_project({edit, edit_bytes}, &sent) && sent.created_at_ms >= before && !sent.expires_at_ms,
          "self status frontend: the edit stamps the creation time and drops the expiry, as desktop's request does");
    // The save is refused: the store gives the server's group back, and the presence follows it.
    saving = false;
    application_self_status_settled();
    check(observed == 2 && snapshot.status == GatewayUserStatus::invisible &&
              application_self_presence(7) == UiPresence::offline && !application_self_status_snapshot().pending,
          "self status frontend: a rejected status reverts the presence");
    snapshot.available = false;
    check(!application_self_status_request(GatewayUserStatus::online) && edits == 1,
          "self status frontend: a disconnected session takes no choice");
}
} // namespace maicord::self_status_runtime_test

namespace maicord::app_detail {
bool application_user_settings_group(u32 group, ConstSlice<u8>* bytes, bool* pending) noexcept {
    using namespace self_status_runtime_test;
    if (!loaded || group != user_settings_status)
        return false;
    if (bytes)
        *bytes = saving ? ConstSlice<u8>{edit, edit_bytes} : ConstSlice<u8>{server, server_bytes};
    if (pending)
        *pending = saving;
    return true;
}
bool application_user_settings_replace_group(u32 group, ConstSlice<u8> bytes) noexcept {
    using namespace self_status_runtime_test;
    if (!loaded || group != user_settings_status || bytes.count > sizeof(edit))
        return false;
    copy_bytes(edit, bytes.data, bytes.count);
    edit_bytes = bytes.count;
    saving = true;
    ++edits;
    return true;
}
} // namespace maicord::app_detail

extern "C" __declspec(noreturn) void WINAPI maicord_self_status_runtime_entry() noexcept {
    maicord::self_status_runtime_test::run();
    maicord::test_exit(maicord::self_status_runtime_test::failures, "self status frontend");
}
