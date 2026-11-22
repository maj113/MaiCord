#include "maicord/app/notifications/account_notification_settings.hpp"
#include "../../support/rest_submit_hook.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace notification_settings_account_test {
u32 failures;
RestCapture capture;
void check(bool valid, const char* label) noexcept {
    test_check(&failures, valid, label);
}
bool equal(const u8* value, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(value), bytes}, expected);
}
void transport() noexcept {
    RestClient details{};
    UserGuildSettingsPatch patch{10, 0, 0, 0, user_guild_settings_level};
    patch.level = MessageNotificationLevel::mentions;
    check(account_guild_settings_submit(&details, &patch, 41).ok() && capture.safe && capture.client == &details &&
              capture.request_id == 41 && capture.json && capture.route.route_id == kUserGuildSettingsRouteId &&
              capture.route.method == RestMethod::patch &&
              equal(capture.target, capture.target_bytes, utf8_literal("/api/v9/users/@me/guilds/settings")) &&
              equal(capture.body, capture.body_bytes,
                    utf8_literal(R"({"guilds":{"10":{"message_notifications":1}}})")),
          "guild settings: captured PATCH matches the client's bulk guild settings body");
    UserGuildSettingsPatch hide{10, 0, 0, 0, user_guild_settings_hide_muted};
    hide.hide_muted_channels = true;
    check(account_guild_settings_submit(&details, &hide, 45).ok() &&
              equal(capture.target, capture.target_bytes, utf8_literal("/api/v9/users/@me/guilds/settings")) &&
              equal(capture.body, capture.body_bytes, utf8_literal(R"({"guilds":{"10":{"hide_muted_channels":true}}})")),
          "guild settings: Hide muted channels is the guild settings hide_muted_channels body");
    UserGuildSettingsPatch opt_in{10, 0, 0, 0, user_guild_settings_flags};
    opt_in.flags = kUserGuildOptInChannelsOn | 2048;
    check(account_guild_settings_submit(&details, &opt_in, 46).ok() &&
              equal(capture.body, capture.body_bytes, utf8_literal(R"({"guilds":{"10":{"flags":18432}}})")),
          "guild settings: channel opt-in writes the whole guild flags word");
    MessageNotificationSetting projected{};
    projected = user_guild_settings_project(projected, hide);
    projected = user_guild_settings_project(projected, opt_in);
    check((projected.fields & notification_hide_muted) && projected.hide_muted_channels &&
              (projected.fields & notification_flags) && projected.flags == 18432,
          "guild settings: the optimistic projection carries hide_muted_channels and flags");
    const u32 before = capture.submissions;
    const UserGuildSettingsPatch invalid{0, 0, 0, 0, user_guild_settings_muted};
    check(!account_guild_settings_submit(&details, &invalid, 43).ok() && capture.submissions == before,
          "guild settings: invalid patches never reach transport");
    const MentionsQuery query{900, 10, kMentionsPageLimit, true, false};
    check(account_mentions_submit(&details, &query, 44).ok() && !capture.json &&
              capture.route.route_id == kMentionsRouteId && capture.route.method == RestMethod::get &&
              !capture.body_bytes &&
              equal(capture.target, capture.target_bytes,
                    utf8_literal("/api/v9/users/@me/mentions?limit=25&roles=true&everyone=false&guild_id=10&before=900")),
          "mentions: GET carries filters and the before cursor without a body");
}
} // namespace notification_settings_account_test
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_account_notification_settings_test_entry() noexcept {
    maicord::rest_install_capture(maicord::notification_settings_account_test::capture);
    maicord::notification_settings_account_test::transport();
    maicord::test_process_exit(maicord::notification_settings_account_test::failures ? 1 : 0);
}
