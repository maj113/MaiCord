#include "../../../src/app/account/custom_status.cpp"
#include "../../../src/app/account/activity.hpp"
#include "../../support/account_module_fake.hpp"

namespace maicord::app_detail {
// The response fixture has no selected account view to repaint.
bool refresh_account_text(bool) noexcept {
    return true;
}
namespace {
// The settings store's status group as the custom status and "Share my activity" see it, and the groups they save.
u8 status_group[1024];
u32 status_group_bytes, publishes;
bool status_loaded;
bool WINAPI sharing_known(void*, const GatewayLocalPresence*, GatewayActivitySharing* output) noexcept {
    if (output) {
        output->known = true;
        output->share = true;
    }
    return true;
}
} // namespace
bool application_user_settings_group(u32 group, ConstSlice<u8>* bytes, bool* pending) noexcept {
    if (!status_loaded || group != user_settings_status)
        return false;
    if (bytes)
        *bytes = {status_group, status_group_bytes};
    if (pending)
        *pending = false;
    return true;
}
bool application_self_status_publish(ConstSlice<u8> group) noexcept {
    if (group.count > sizeof(status_group))
        return false;
    copy_bytes(status_group, group.data, group.count);
    status_group_bytes = group.count;
    ++publishes;
    return true;
}

// The custom status and "Share my activity" rewrite the status group, which the settings store saves; the store
// owns the retries the request lanes held before.
void test_custom_status_save(void (*check)(bool, const char*) noexcept) noexcept {
    const u8 idle[]{10, 6, 10, 4, 'i', 'd', 'l', 'e'};
    copy_bytes(status_group, idle, sizeof(idle));
    status_group_bytes = sizeof(idle);
    publishes = 0;
    SelfCustomStatus shown{};
    check(!application_custom_status_request(nullptr) && !application_custom_status_snapshot(&shown) && !publishes,
          "custom status: nothing is saved before the synced settings load");
    status_loaded = true;
    SelfCustomStatus away{};
    away.present = true;
    copy_bytes(away.text, "Away", 4);
    away.text_bytes = 4;
    away.expires_at_ms = 5000;
    SelfStatusSettingsProjection kept{};
    check(application_custom_status_request(&away) && publishes == 1 && application_custom_status_snapshot(&shown) &&
              self_custom_status_equal(shown, away) &&
              self_status_settings_project({status_group, status_group_bytes}, &kept) &&
              kept.status == GatewayUserStatus::idle,
          "custom status: a change rewrites the custom status and keeps the saved status");
    application_custom_status_tick(0);
    application_custom_status_tick(0);
    check(publishes == 2 && application_custom_status_snapshot(&shown) && !shown.present,
          "custom status: an expired status is cleared once");
    const auto old_instance = g_app.account.instance;
    const auto old_presence = g_account_fake.local_presence;
    g_app.account.instance = &publishes;
    g_account_fake.local_presence = sharing_known;
    bool saved = false, share = true;
    check(application_activity_settings_activate(SettingBinding::share_activity, false, 0, &saved) && saved &&
              publishes == 3 && self_status_settings_read_show_game({status_group, status_group_bytes}, &share) &&
              !share && self_status_settings_project({status_group, status_group_bytes}, &kept) &&
              kept.status == GatewayUserStatus::idle,
          "activity: Share my activity rewrites show_current_game and keeps the saved status");
    g_app.account.instance = old_instance;
    g_account_fake.local_presence = old_presence;
    status_loaded = false;
    request = {};
}
} // namespace maicord::app_detail
