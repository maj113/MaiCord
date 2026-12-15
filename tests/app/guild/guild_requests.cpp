// The guild requests of src/app/guild: each reaches the transport with the official client's exact target, method,
// route and body. One entry each.
#include "maicord/app/guild/account_channel_overview.hpp"
#include "maicord/app/guild/account_guild_community.hpp"
#include "../../support/rest_submit_hook.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace channel_overview_account_test {
RestCapture submission;
bool captured(RestClient* client, u64 channel, u64 request, RestMethod method, Utf8View target,
              Utf8View body, bool json) noexcept {
    return submission.safe && submission.client == client && submission.request_id == request &&
           submission.route.route_id == kChannelOverviewRouteId && submission.route.major_key == channel &&
           submission.route.major == RestMajorParameter::channel && submission.route.method == method &&
           submission.json == json &&
           utf8_equal({reinterpret_cast<const char*>(submission.target), submission.target_bytes},
                      target) &&
           utf8_equal({reinterpret_cast<const char*>(submission.body), submission.body_bytes}, body);
}
void test_transport() noexcept {
    RestClient client{};
    ChannelOverviewPatch patch{utf8_literal("general"), {}, 0, channel_overview_name, false};
    check(
        account_channel_overview_submit(&client, ChannelOverviewOperation::fetch, 20, nullptr, 101).ok() &&
            captured(&client, 20, 101, RestMethod::get, utf8_literal("/api/v9/channels/20"), {}, false),
        "channel overview account: GET uses exact channel-major route bodyless JSON admission and caller "
        "request identity");
    char topic[] = "quote \"\\\n";
    patch = {{}, {topic, sizeof(topic) - 1}, 0, channel_overview_topic, false};
    check(account_channel_overview_submit(&client, ChannelOverviewOperation::update, 20, &patch, 102).ok(),
          "channel overview account: typed topic PATCH is admitted once");
    for (u32 i = 0; i < sizeof(topic) - 1; ++i) topic[i] = 'x';
    check(captured(&client, 20, 102, RestMethod::patch, utf8_literal("/api/v9/channels/20"),
                   utf8_literal("{\"topic\":\"quote \\\"\\\\\\n\"}"), true),
          "channel overview account: dirty-only escaped PATCH is copied before adapter stack and caller "
          "strings are reused");
    patch = {{}, {}, 21600, static_cast<u8>(channel_overview_slowmode | channel_overview_nsfw), true};
    check(account_channel_overview_submit(&client, ChannelOverviewOperation::update, ~u64{0}, &patch, 103)
                  .ok() &&
              captured(&client, ~u64{0}, 103, RestMethod::patch,
                       utf8_literal("/api/v9/channels/18446744073709551615"),
                       utf8_literal("{\"rate_limit_per_user\":21600,\"nsfw\":true}"), true),
          "channel overview account: full snowflake and exact boolean slowmode JSON retain channel-major "
          "rate ownership");
    const ChannelOverviewPatch invalid[]{{{}, {}, 0, channel_overview_name, false},
                                         {utf8_literal("bad\nname"), {}, 0, channel_overview_name, false},
                                         {{}, utf8_literal("\xC0\xAF"), 0, channel_overview_topic, false}};
    const u32 before_invalid = submission.submissions;
    bool rejected = true;
    for (const auto& input : invalid)
        rejected =
            account_channel_overview_submit(&client, ChannelOverviewOperation::update, 20, &input, 104)
                    .error == RestClientSubmitError::invalid_input &&
            rejected;
    check(rejected && submission.submissions == before_invalid,
          "channel overview account: missing names, line breaks and invalid UTF-8 never reach REST");
    char name[100]{}, longest_topic[1024]{};
    for (auto& byte : name) byte = 'n';
    for (auto& byte : longest_topic) byte = '\1';
    patch = {
        {name, sizeof(name)}, {longest_topic, sizeof(longest_topic)}, 21600, channel_overview_all, true};
#if defined(MAICORD_TOUCH_SHELL)
    // The touch fields at their longest: a week and a 20-digit category.
    patch.archive_minutes = 10080;
    patch.parent_id = ~u64{0};
#endif
    check(
        account_channel_overview_submit(&client, ChannelOverviewOperation::update, 20, &patch, 105).ok() &&
            submission.safe && submission.body_bytes > sizeof(longest_topic) * 6 &&
            submission.body_bytes <= kChannelOverviewMaximumBodyBytes &&
            submission.submissions == before_invalid + 1,
        "channel overview account: maximum fields with six-byte JSON escaping fit ordinary bounded "
        "transport without truncation");
}
} // namespace channel_overview_account_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_channel_overview_account_entry() noexcept {
    maicord::rest_install_capture(maicord::channel_overview_account_test::submission);
    using namespace maicord::channel_overview_account_test;
    test_transport();
    maicord::test_exit(maicord::g_failures, "Channel Overview account transport");
}

namespace maicord::guild_community_account_test {
RestCapture capture;

bool sent(GuildCommunityOperation op, u64 event_id, RestMethod method, u64 route_id, bool guild_bucket,
          Utf8View target, Utf8View body) noexcept {
    capture = {};
    rest_install_capture(capture);
    GuildCommunityRequest request{};
    request.operation = op;
    request.guild_id = 10;
    request.event_id = event_id;
    RestClient client{};
    return account_guild_community_submit(&client, &request, 7, {}).ok() && capture.safe &&
           capture.submissions == 1 && capture.request_id == 7 && capture.route.method == method &&
           capture.route.route_id == route_id &&
           capture.route.major == (guild_bucket ? RestMajorParameter::guild : RestMajorParameter::none) &&
           capture.route.major_key == (guild_bucket ? 10u : 0u) && capture.json == (body.bytes != 0) &&
           utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, target) &&
           utf8_equal({reinterpret_cast<const char*>(capture.body), capture.body_bytes}, body);
}

void test_guide() noexcept {
    check(sent(GuildCommunityOperation::guide_get, 0, RestMethod::get, kGuildGuideRouteId, true,
               utf8_literal("/api/v9/guilds/10/new-member-welcome"), {}) &&
              sent(GuildCommunityOperation::guide_progress, 0, RestMethod::get, kGuildGuideProgressRouteId, true,
                   utf8_literal("/api/v9/guilds/10/new-member-actions"), {}) &&
              sent(GuildCommunityOperation::guide_complete, 55, RestMethod::post, kGuildGuideCompleteRouteId, true,
                   utf8_literal("/api/v9/guilds/10/new-member-action/55"), {}),
          "community account: the Server Guide's GETs and its body-less POST go out on the guild's bucket");
    check(sent(GuildCommunityOperation::consent_grant, 0, RestMethod::post, kUserConsentRouteId, false,
               utf8_literal("/api/v9/users/@me/consent"), utf8_literal(R"({"grant":["personalization"],"revoke":[]})")),
          "community account: a consent stays a user route with its body");
}
} // namespace maicord::guild_community_account_test

extern "C" __declspec(noreturn) void WINAPI maicord_account_guild_community_entry() noexcept {
    using namespace maicord::guild_community_account_test;
    test_guide();
    maicord::test_exit(maicord::g_failures, "community account requests");
}
