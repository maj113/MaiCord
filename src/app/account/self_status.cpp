#include "self_status.hpp"
#include "../settings/user_settings.hpp"
#include "../shell/state.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "self_presence.hpp"

namespace maicord::app_detail {
namespace {
GatewayClientSelfStatusSnapshot backend() noexcept {
    return g_app.account.instance ? account_module_self_status_snapshot(g_app.account.instance)
                                  : GatewayClientSelfStatusSnapshot{};
}
// The session's status group, which the settings store holds.
void observe(const GatewayClientSelfStatusSnapshot& self, ConstSlice<u8> group) noexcept {
    account_module_self_status_observe(g_app.account.instance, self.profile_id, self.self_user_id, group);
}
} // namespace

GatewayClientSelfStatusSnapshot application_self_status_snapshot() noexcept {
    auto snapshot = backend();
    bool saving = false;
    // The status the session publishes waits for its save.
    if (application_user_settings_group(user_settings_status, nullptr, &saving) && saving)
        snapshot.pending = true;
    return snapshot;
}
UiPresence application_self_presence(u64 self_user_id) noexcept {
    return self_presence(application_self_status_snapshot(), g_app.account.status.profile_id, self_user_id);
}
// The callers (the account menu's four status items, the hub's online) give a settable status, never unknown.
bool application_self_status_request(GatewayUserStatus status) noexcept {
    const auto self = backend();
    if (!self.available)
        return false;
    if (self.authoritative && self.status == status)
        return true;
    ConstSlice<u8> group{};
    u8 output[kSelfStatusSettingsMaximumGroupBytes + 64];
    if (!application_user_settings_group(user_settings_status, &group))
        return false;
    const auto written =
        self_status_settings_write_status(group, status, clock_unix_milliseconds(), {output, sizeof(output)});
    return written.ok() && application_self_status_publish({output, written.bytes});
}
bool application_self_status_publish(ConstSlice<u8> group) noexcept {
    const auto self = backend();
    if (!self.available || group.count > kSelfStatusSettingsMaximumGroupBytes ||
        !application_user_settings_replace_group(user_settings_status, group))
        return false;
    observe(self, group);
    application_request_frame();
    return true;
}
void application_self_status_settled() noexcept {
    ConstSlice<u8> group{};
    if (g_app.account.instance && application_user_settings_group(user_settings_status, &group))
        observe(backend(), group);
    application_request_frame();
}
} // namespace maicord::app_detail
