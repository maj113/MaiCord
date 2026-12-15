// The thread requests (src/app/chat/threads): each reaches the transport with the official client's exact target,
// method, route and body. One entry each.
#include "maicord/app/chat/threads/account_thread_actions.hpp"
#include "maicord/protocol/guild/channel_overview.hpp"
#include "maicord/app/chat/threads/account_thread_browser.hpp"
#include "maicord/app/chat/threads/account_thread_creation.hpp"
#include "maicord/app/chat/threads/account_forum_post.hpp"
#include "maicord/core/memory.hpp"
#include "../../../support/rest_submit_hook.hpp"
#include "../../../support/test_check.hpp"

namespace maicord {
namespace thread_action_test {
RestCapture capture;
bool exact(RestClient* rest, u64 request_id, u64 thread_id, RestMethod method,
           u64 route_id, Utf8View target, Utf8View body = {}) noexcept {
    return capture.safe && capture.client == rest && capture.request_id == request_id &&
        capture.route.method == method && capture.route.route_id == route_id &&
        capture.route.major_key == thread_id && capture.route.major == RestMajorParameter::channel &&
        utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, target) &&
        utf8_equal({reinterpret_cast<const char*>(capture.body), capture.body_bytes}, body) &&
        capture.json == (body.bytes != 0);
}
void run() noexcept {
    RestClient rest{};
    ThreadActionRequest request{20, 30, ThreadActionOperation::fetch_self, {}};
    check(account_thread_action_submit(&rest, &request, 101).ok() &&
        exact(&rest, 101, 20, RestMethod::get, kThreadMemberRouteId,
              utf8_literal("/api/v9/channels/20/thread-members/30")),
        "thread account: GET numeric self uses exact existing owner and no body/query");
    request.operation = ThreadActionOperation::join;
    check(account_thread_action_submit(&rest, &request, 102).ok() &&
        exact(&rest, 102, 20, RestMethod::post, kThreadMemberRouteId,
              utf8_literal("/api/v9/channels/20/thread-members/@me")),
        "thread account: native user Join POST @me has no automatic unarchive or optional analytics");
    request.operation = ThreadActionOperation::leave;
    check(account_thread_action_submit(&rest, &request, 103).ok() &&
        exact(&rest, 103, 20, RestMethod::delete_method, kThreadMemberRouteId,
              utf8_literal("/api/v9/channels/20/thread-members/@me")),
        "thread account: Leave uses DELETE own membership only");
    request.operation = ThreadActionOperation::unarchive;
    check(account_thread_action_submit(&rest, &request, 104).ok() &&
        exact(&rest, 104, 20, RestMethod::patch, kChannelOverviewRouteId,
              utf8_literal("/api/v9/channels/20"), utf8_literal("{\"archived\":false}")),
        "thread account: Unarchive PATCH contains only archived=false and cannot unlock");
    request = {~u64{0}, ~u64{0}, ThreadActionOperation::fetch_self, {}};
    check(account_thread_action_submit(&rest, &request, 105).ok() &&
        exact(&rest, 105, ~u64{0}, RestMethod::get, kThreadMemberRouteId,
        utf8_literal("/api/v9/channels/18446744073709551615/thread-members/18446744073709551615")),
        "thread account: full-width IDs remain exact numeric identities");
    ThreadMemberSnapshot member{};
    check(thread_member_decode(utf8_literal(
        R"({"id":"20","user_id":"30","join_timestamp":"2024-08-30T12:34:56.123456+00:00","flags":9,"future":{"value":[1,2]}})"),
        20, 30, &member).ok() && member.thread_id == 20 && member.user_id == 30 && member.flags == 9 &&
        member.join_timestamp_ms != 0 && member.fields == 15,
        "thread protocol: strict exact member receipt owns scalar metadata and skips valid unknown subtrees");
    check(thread_member_decode(utf8_literal(
        R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":0})"), 20, 30, &member).ok() &&
        member.thread_id == 20 && member.user_id == 30 && member.flags == 0 && member.fields == 12,
        "thread protocol: omitted IDs bind exact request without claiming wire presence");
    const char invalid_utf8[] = {'{', static_cast<char>(0xff), '}'};
    member = {99, 98, 97, 96, 95};
    check(!thread_member_decode({invalid_utf8, sizeof(invalid_utf8)}, 20, 30, &member).ok() &&
        !thread_member_decode({}, 20, 30, &member).ok() &&
        member.thread_id == 99 && member.flags == 96,
        "thread protocol: invalid UTF-8 and absent input refuse atomically");
    constexpr Utf8View invalid_members[] = {
        utf8_literal(R"({"id":"21","user_id":"30","join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"id":"20","user_id":"31","join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"id":20,"join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"id":null,"join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"id":"0","join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"id":"20","id":"20","join_timestamp":"2024-08-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"join_timestamp":"2024-02-30T12:34:56Z","flags":0})"),
        utf8_literal(R"({"join_timestamp":null,"flags":0})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z"})"),
        utf8_literal(R"({"flags":0})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":4294967296})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":-1})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":false})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":0,"flags":0})"),
        utf8_literal(R"({"join_timestamp":"2024-08-30T12:34:56Z","flags":0} trailing)"),
        utf8_literal("[]"),
    };
    for (Utf8View value : invalid_members) {
        member = {99, 98, 97, 96, 95};
        check(!thread_member_decode(value, 20, 30, &member).ok() &&
            member.thread_id == 99 && member.user_id == 98 && member.join_timestamp_ms == 97 &&
            member.flags == 96 && member.fields == 95,
            "thread protocol: foreign/malformed/duplicate/incomplete receipt preserves previous snapshot");
    }
}
} // namespace thread_action_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_thread_actions_test_entry() noexcept {
    maicord::rest_install_capture(maicord::thread_action_test::capture);
    maicord::thread_action_test::run();
    maicord::test_exit(maicord::g_failures, "thread actions protocol/account");
}

namespace maicord {
namespace thread_browser_account_test {
RestCapture capture;
bool exact(RestClient* rest, u64 request_id, u64 parent_id, Utf8View target) noexcept {
    return capture.safe && capture.client == rest && capture.request_id == request_id &&
           !capture.body_bytes && !capture.json && capture.route.method == RestMethod::get && capture.route.route_id == kThreadBrowserRouteId &&
           capture.route.major_key == parent_id && capture.route.major == RestMajorParameter::channel &&
           utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, target);
}
void transport() noexcept {
    RestClient details{};
    ThreadBrowserRequest request{20, 10, {}, 0, ThreadBrowserMode::archived, {}};
    check(
        account_thread_browser_submit(&details, &request, 101).ok() &&
            exact(&details, 101, 20,
                  utf8_literal(
                      "/api/v9/channels/20/threads/"
                      "search?archived=true&sort_by=last_message_time&sort_order=desc&limit=25&offset=0")),
        "thread browser account: archived GET uses exact supplied DETAILS owner and bodyless parent-major "
        "search route");
    request.parent_id = ~u64{0};
    request.offset = 9975;
    check(account_thread_browser_submit(&details, &request, 102).ok() &&
              exact(&details, 102, ~u64{0},
                    utf8_literal("/api/v9/channels/18446744073709551615/threads/"
                                 "search?archived=true&sort_by=last_message_time&sort_order=desc&limit=25&"
                                 "offset=9975")),
          "thread browser account: full-width parent and maximum archived offset retain exact numeric "
          "identity");
}
} // namespace thread_browser_account_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_thread_browser_test_entry() noexcept {
    maicord::rest_install_capture(maicord::thread_browser_account_test::capture);
    maicord::thread_browser_account_test::transport();
    maicord::test_exit(maicord::g_failures, "thread browser account transport");
}

namespace maicord {
namespace thread_creation_account_test {
RestCapture capture;
bool equal(const u8* value, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(value), bytes}, expected);
}
void transport() noexcept {
    RestClient details{};
    char name[] = "A \"thread\"";
    ThreadCreationRequest request{
        20, 10, 30, {name, sizeof(name) - 1}, 1440, 11, ThreadCreationOperation::from_message, {}};
    check(account_thread_creation_submit(&details, &request, 101).ok() && capture.safe &&
              capture.client == &details && capture.request_id == 101 && capture.json &&
              capture.route.route_id == kThreadCreationRouteId && capture.route.major_key == 20 &&
              capture.route.major == RestMajorParameter::channel &&
              capture.route.method == RestMethod::post &&
              equal(capture.target, capture.target_bytes,
                    utf8_literal("/api/v9/channels/20/messages/30/threads")),
          "thread creation: exact message-origin POST borrows supplied DETAILS owner");
    u8 expected[kThreadCreationMaximumBodyBytes]{};
    const auto body = thread_creation_write_body(request, {expected, sizeof(expected)});
    check(body.ok() && equal(capture.body, capture.body_bytes,
                             {reinterpret_cast<const char*>(expected), body.bytes}),
          "thread creation: actual protocol writer supplies escaped JSON without a transport body bank");
    request.name = utf8_literal("Reconcile");
    request.operation = ThreadCreationOperation::reconcile;
    request.source_message_id = ~u64{0};
    check(account_thread_creation_submit(&details, &request, 102).ok() && capture.safe &&
              capture.route.method == RestMethod::get && capture.route.major_key == ~u64{0} &&
              !capture.json && !capture.body_bytes &&
              equal(capture.target, capture.target_bytes,
                    utf8_literal("/api/v9/channels/18446744073709551615")),
          "thread creation: reconciliation is bodyless GET of captured source/thread identity");
}
} // namespace thread_creation_account_test
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_account_thread_creation_test_entry() noexcept {
    maicord::rest_install_capture(maicord::thread_creation_account_test::capture);
    maicord::thread_creation_account_test::transport();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}

namespace maicord {
namespace forum_account_test {
RestCapture capture;
bool equal(const u8* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(data), bytes}, expected);
}
void transport() noexcept {
    RestClient details{};
    ForumPostRequest request{};
    request.parent_id = 20;
    request.guild_id = 10;
    request.operation = ForumPostOperation::parent_metadata;
    check(account_forum_post_submit(&details, &request, 101).ok() && capture.safe &&
              capture.client == &details && capture.request_id == 101 &&
              capture.route.route_id == kForumPostRouteId && capture.route.major_key == 20 &&
              capture.route.major == RestMajorParameter::channel &&
              capture.route.method == RestMethod::get && !capture.json && !capture.body_bytes &&
              equal(capture.target, capture.target_bytes, utf8_literal("/api/v9/channels/20")),
          "forum account: canonical parent metadata GET is bodyless on supplied DETAILS owner");
    char title[] = "A \"post\"", content[] = "Body\nwith \\ escape";
    request.title = {title, sizeof(title) - 1};
    request.content = {content, sizeof(content) - 1};
    request.auto_archive_duration = 4320;
    request.operation = ForumPostOperation::create;
    request.tag_count = 2;
    request.applied_tag_ids[0] = 31;
    request.applied_tag_ids[1] = 32;
    check(account_forum_post_submit(&details, &request, 102).ok() && capture.safe && capture.json &&
              capture.route.method == RestMethod::post && capture.route.major_key == 20 &&
              equal(capture.target, capture.target_bytes,
                    utf8_literal("/api/v9/channels/20/threads?use_nested_fields=true")),
          "forum account: atomic nested-message POST preserves parent major and exact target");
    u8 expected[16384];
    const auto written = forum_post_write_body(request, {expected, sizeof(expected)});
    check(written.ok() && equal(capture.body, capture.body_bytes,
                                {reinterpret_cast<const char*>(expected), written.bytes}),
          "forum account: typed protocol JSON reaches authenticated transport intact");
    char titleMax[400], contentMax[8000];
    const auto fill = [](char* data, u32 bytes) noexcept {
        constexpr u8 scalar[]{0xF0, 0x9F, 0x98, 0x80};
        for (u32 i = 0; i < bytes; i += 4) copy_bytes(data + i, scalar, sizeof(scalar));
    };
    fill(titleMax, sizeof(titleMax));
    fill(contentMax, sizeof(contentMax));
    request.title = {titleMax, sizeof(titleMax)};
    request.content = {contentMax, sizeof(contentMax)};
    request.tag_count = 5;
    for (u32 i = 0; i < 5; ++i) request.applied_tag_ids[i] = ~u64{0} - i;
    check(account_forum_post_submit(&details, &request, 103).ok() && capture.body_bytes > 8000 &&
              capture.body_bytes <= kForumPostMaximumBodyBytes &&
              capture.body_bytes <= kRestClientMaximumRequestBodyBytes,
          "forum account: maximum Unicode scalar inputs and five full-width tags fit unchanged REST body "
          "budget");
    UploadedAttachment attachments[10]{};
    char filename[] = "A\".png", uploaded[] = "upload/A\".png", description[] = "Photo";
    attachments[0] = {{filename, sizeof(filename) - 1},
                      {uploaded, sizeof(uploaded) - 1},
                      {description, sizeof(description) - 1},
                      0,
                      true};
    attachments[1] = {utf8_literal("file.pdf"), utf8_literal("upload/file.pdf"), {}, 1, false};
    auto file_request = request;
    file_request.content = {};
    file_request.attachments = {attachments, 2};
    const auto file_body = forum_post_write_body(file_request, {expected, sizeof(expected)});
    check(file_body.ok() && account_forum_post_submit(&details, &file_request, 106).ok() && capture.safe &&
              capture.route.route_id == kForumPostRouteId && capture.route.major_key == 20 &&
              capture.json && capture.route.method == RestMethod::post &&
              capture.body_bytes == file_body.bytes && bytes_equal(capture.body, expected, file_body.bytes),
          "forum account: file-only atomic POST uses typed references on exact parent DETAILS route");
    ForumPostRequest upload{};
    upload.parent_id = 20;
    upload.guild_id = 10;
    upload.operation = ForumPostOperation::attachment_url;
    upload.upload_filename = utf8_literal("A\".png");
    upload.upload_bytes = ~u64{0};
    upload.upload_id = ~u32{0};
    u8 legacy_target[96], legacy_body[2304];
    const auto legacy = attachment_upload_write(upload.parent_id, upload.upload_id, upload.upload_filename,
                                                upload.upload_bytes, {legacy_target, sizeof(legacy_target)},
                                                {legacy_body, sizeof(legacy_body)});
    const auto route = attachment_upload_route(20);
    check(
        legacy.ok && account_forum_post_submit(&details, &upload, 107).ok() && capture.safe &&
            capture.json && capture.route.route_id == route.route_id &&
            capture.route.major_key == route.major_key && capture.route.major == route.major &&
            capture.route.method == route.method && capture.target_bytes == legacy.target_bytes &&
            bytes_equal(capture.target, legacy_target, legacy.target_bytes) &&
            capture.body_bytes == legacy.body_bytes &&
            bytes_equal(capture.body, legacy_body, legacy.body_bytes),
        "forum account: attachment URL operation preserves established upload endpoint and route identity");
    const u32 before_upload_invalid = capture.submissions;
    char quotes[4096];
    for (auto& c : quotes) c = '"';
    for (u32 at = 0; at < 10; ++at)
        attachments[at] = {{quotes, 1024}, {quotes, 4096}, {quotes, 1024}, at, false};
    file_request.attachments = {attachments, 10};
    const auto oversized = forum_post_body_bytes(file_request);
    check(forum_post_request_valid(file_request) &&
              oversized.error == ForumPostError::capacity &&
              oversized.bytes > kRestClientMaximumRequestBodyBytes &&
              account_forum_post_submit(&details, &file_request, 109).error ==
                  RestClientSubmitError::body_capacity &&
              capture.submissions == before_upload_invalid,
          "forum account: exact oversized metadata preflight refuses before allocation or transport "
          "without truncation");
}
} // namespace forum_account_test
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_account_forum_post_test_entry() noexcept {
    maicord::rest_install_capture(maicord::forum_account_test::capture);
    maicord::forum_account_test::transport();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
