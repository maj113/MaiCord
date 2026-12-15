// The account requests of src/app/account: relationships and message ACKs, notes, reports and message flags, and the
// mobile remote sign-in. Each reaches the transport with the official client's exact target, method, route and body.
// One entry each.
#include "maicord/app/account/account_relationships.hpp"
#include "maicord/app/chat/messages/account_message_ack.hpp"
#include "maicord/app/account/account_user_social.hpp"
#include "maicord/app/account/account_remote_auth.hpp"
#include "../../support/rest_submit_hook.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace relationship_account_test {
struct Submission {
    RestClient* client;
    RestRouteKey route;
    u64 request_id;
    u32 timeout_ms, target_bytes, body_bytes, header_bytes, calls, response_capacity;
    bool json_body, copied;
    u8 target[128], body[256], headers[128];
} submitted{};
bool captured(RestClient* client, Utf8View target, Utf8View body, RestMethod method,
              u64 request_id, bool json, Utf8View headers = {}) noexcept {
    return submitted.client == client && submitted.copied && submitted.request_id == request_id &&
           submitted.route.route_id == kRelationshipsRouteId && submitted.route.major_key == 0 &&
           submitted.route.major == RestMajorParameter::none && submitted.route.method == method &&
           submitted.timeout_ms == kRestClientDefaultTimeoutMs && submitted.json_body == json &&
           utf8_equal({reinterpret_cast<const char*>(submitted.target), submitted.target_bytes}, target) &&
           utf8_equal({reinterpret_cast<const char*>(submitted.body), submitted.body_bytes}, body) &&
           utf8_equal({reinterpret_cast<const char*>(submitted.headers), submitted.header_bytes}, headers);
}
void test_transport() noexcept {
    // This is a real caller-owned client object; the boundary seam never starts
    // a REST worker and does not require fabricated runtime/credential pointers.
    RestClient client{};
    const u32 untouched = submitted.calls;
    check(account_relationship_submit(&client, RelationshipOperation::request, 0, {}, 1).error ==
                  RestClientSubmitError::invalid_input &&
              submitted.calls == untouched,
          "relationships: a friend request without a username never publishes transport work");

    check(account_relationship_submit(&client, RelationshipOperation::list, 0, {}, 101).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships"), {},
                       RestMethod::get, 101, false) &&
              submitted.response_capacity == kRelationshipsMaximumBytes,
          "relationships: list uses authenticated account owner, existing mailbox request ID and bodyless "
          "normalized GET, with a response of up to the decoder's cap");
    check(account_relationship_submit(&client, RelationshipOperation::request, 0, utf8_literal("friend.name"), 102)
                  .ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships"),
                       utf8_literal("{\"username\":\"friend.name\",\"discriminator\":null}"),
                       RestMethod::post, 102, true),
          "relationships: a username request is one POST of the username");
    check(account_relationship_submit(&client, RelationshipOperation::accept, 42, {}, 103).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"), utf8_literal("{}"),
                       RestMethod::put, 103, true),
          "relationships: accept addresses target user and omits optional relationship type in JSON body");
    check(account_relationship_submit(&client, RelationshipOperation::accept, 42, {}, 115,
                                      RelationshipLocation::friends).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"), utf8_literal("{}"),
                       RestMethod::put, 115, true,
                       utf8_literal("X-Context-Properties: eyJsb2NhdGlvbiI6IkZyaWVuZHMifQ==\r\n")),
          "relationships: an accept from Friends adds X-Context-Properties of {\"location\":\"Friends\"}");
    check(account_relationship_submit(&client, RelationshipOperation::remove, 42, {}, 116,
                                      RelationshipLocation::spam_requests).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"), {}, RestMethod::delete_method,
                       116, false,
                       utf8_literal("X-Context-Properties: eyJsb2NhdGlvbiI6IlNwYW0gcmVxdWVzdHMgbW9kYWwifQ==\r\n")),
          "relationships: a decline from the spam requests dialog names that dialog");
    check(account_relationship_submit(&client, RelationshipOperation::accept_stranger, 42, {}, 110)
                  .ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"),
                       utf8_literal("{\"confirm_stranger_request\":true}"), RestMethod::put, 110,
                       true),
          "relationships: explicit consent uses existing account lane and copies exact stranger flag "
          "without relationship type");
    check(account_relationship_submit(&client, RelationshipOperation::remove, 42, {}, 104).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"), {},
                       RestMethod::delete_method, 104, false),
          "relationships: remove/decline/cancel/unblock uses bodyless DELETE through shared mutation "
          "scheduler");
    check(account_relationship_submit(&client, RelationshipOperation::block, 42, {}, 105).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42"),
                       utf8_literal("{\"type\":2}"), RestMethod::put, 105, true),
          "relationships: block uses PUT type 2 and shares normalized user relationship route with accept");
    check(account_relationship_submit(&client, RelationshipOperation::ignore, 42, {}, 111).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42/ignore"), {},
                       RestMethod::put, 111, false),
          "relationships: ignoring user uses bodyless PUT on exact ignore subroute without fabricating "
          "JSON consent");
    check(account_relationship_submit(&client, RelationshipOperation::unignore, 42, {}, 112).ok() &&
              captured(&client, utf8_literal("/api/v9/users/@me/relationships/42/ignore"), {},
                       RestMethod::delete_method, 112, false),
          "relationships: unignore uses bodyless DELETE on exact ignore subroute");
    check(
        account_relationship_submit(&client, RelationshipOperation::clear_incoming, 0, {}, 113)
                .ok() &&
            captured(&client, utf8_literal("/api/v9/users/@me/relationships?relationship_type=3"), {},
                     RestMethod::delete_method, 113, false),
        "relationships: clear incoming addresses collection query with no identity parameter or JSON body");
    check(
        account_relationship_submit(&client, RelationshipOperation::clear_hidden, 0, {}, 114).ok() &&
            captured(&client, utf8_literal("/api/v9/users/@me/relationships?relationship_type=3"),
                     utf8_literal("{\"filters\":[1,2]}"), RestMethod::delete_method, 114, true),
        "relationships: clear hidden sends exact spam and ignored filter JSON over collection DELETE");
    const u32 before_invalid = submitted.calls;
    check(account_relationship_submit(&client, RelationshipOperation::request, 0,
                                      utf8_literal("user\"name"), 106)
                      .error == RestClientSubmitError::invalid_input &&
              submitted.calls == before_invalid,
          "relationships: an invalid username cannot reach transport");
    constexpr auto maximum_name = utf8_literal("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    check(
        maximum_name.bytes == kRelationshipUsernameMaximumBytes &&
            account_relationship_submit(&client, RelationshipOperation::request, 0, maximum_name,
                                        109)
                .ok() &&
            captured(
                &client, utf8_literal("/api/v9/users/@me/relationships"),
                utf8_literal("{\"username\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"discriminator\":null}"),
                RestMethod::post, 109, true),
        "relationships: largest valid username fits bounded adapter without truncating serialized request");
}
static bool acked(const MessageAckRequest& request, u64 message_id, u64 request_id, Utf8View target,
                  Utf8View body) noexcept {
    RestClient client{};
    u8 bytes[128]{};
    const auto written = write_message_ack_body(request, {bytes, sizeof(bytes)});
    const u32 before = submitted.calls;
    return written.ok() && account_message_ack_submit(&client, 7, message_id, {bytes, written.bytes}, request_id).ok() &&
           submitted.calls == before + 1 && submitted.client == &client && submitted.copied &&
           submitted.request_id == request_id && submitted.route.route_id == kMessageAckRouteId &&
           submitted.route.major_key == 7 && submitted.route.major == RestMajorParameter::channel &&
           submitted.route.method == RestMethod::post && submitted.timeout_ms == kRestClientDefaultTimeoutMs &&
           submitted.json_body &&
           utf8_equal({reinterpret_cast<const char*>(submitted.target), submitted.target_bytes}, target) &&
           utf8_equal({reinterpret_cast<const char*>(submitted.body), submitted.body_bytes}, body);
}
static void test_message_ack_transport() noexcept {
    MessageAckRequest request{};
    request.last_viewed = 123;
    request.flags = 0;
    request.last_viewed_known = request.flags_known = true;
    check(acked(request, 99, 202, utf8_literal("/api/v9/channels/7/messages/99/ack"),
                utf8_literal("{\"token\":null,\"last_viewed\":123,\"flags\":0}")),
          "message ACK: one exact JSON POST, channel major route, request ID and body");
    // The raw account adapter does not infer ordinary/manual semantics from
    // caller JSON. The host rejects ordinary zero cursors; manual beginning
    // boundaries are legal and share this target writer and transport owner.
    MessageAckRequest manual{};
    manual.manual = true;
    check(acked(manual, 0, 204, utf8_literal("/api/v9/channels/7/messages/0/ack"), utf8_literal("{\"manual\":true}")),
          "message ACK: manual zero route, exact body and account request identity");
}
} // namespace relationship_account_test

// Only this executable supplies the transport seam. Production account DLL
// links the real submit implementation and retains its authentication, scheduler,
// mutation-lease, bounded mailbox and completion-response behavior.
static RestClientSubmitResult submit_stub(RestClient* client,
                                          const RestClientRequest& request) noexcept {
    auto& capture = relationship_account_test::submitted;
    ++capture.calls;
    capture.client = client;
    capture.route = request.route;
    capture.request_id = request.request_id;
    capture.timeout_ms = request.timeout_ms;
    capture.target_bytes = request.target.count;
    capture.body_bytes = request.body.count;
    capture.header_bytes = request.extra_headers.count;
    capture.json_body = request.json_body;
    capture.copied =
        request.target.count <= sizeof(capture.target) && request.body.count <= sizeof(capture.body) &&
        request.extra_headers.count <= sizeof(capture.headers) &&
        (!request.target.count || request.target.data) && (!request.body.count || request.body.data) &&
        (!request.extra_headers.count || request.extra_headers.data);
    if (!capture.copied) return {RestClientSubmitError::invalid_input};
    for (u32 i = 0; i < request.target.count; ++i) capture.target[i] = request.target[i];
    for (u32 i = 0; i < request.body.count; ++i) capture.body[i] = request.body[i];
    for (u32 i = 0; i < request.extra_headers.count; ++i) capture.headers[i] = request.extra_headers[i];
    return {};
}
static RestClientSubmitResult submit_large_response_stub(RestClient* client, const RestClientRequest& request,
                                                         u32 response_capacity) noexcept {
    relationship_account_test::submitted.response_capacity = response_capacity;
    return submit_stub(client, request);
}
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_friends_account_entry() noexcept {
    maicord::rest_install_hooks(
        {.submit = maicord::submit_stub, .submit_large_response = maicord::submit_large_response_stub});
    using namespace maicord::relationship_account_test;
    test_transport();
    test_message_ack_transport();
    maicord::test_exit(maicord::g_failures, "Friends account transport");
}

// Capture-the-submission: notes, report menus and submissions, and message
// flag edits reach the transport with the official client's target, method,
// bucket and body. Report bodies are built from a captured-shape menu.
namespace maicord {
namespace user_social_account_test {
RestCapture capture;
u32 structurals[16384];

bool same(const u8* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(data), bytes}, expected);
}
bool submitted(const UserSocialRequest& r, RestMethod method, RestMajorParameter major, u64 major_key,
               Utf8View target, Utf8View body) noexcept {
    RestClient* rest = reinterpret_cast<RestClient*>(&capture);
    const u32 before = capture.submissions;
    if (!account_user_social_submit(rest, &r, 41).ok() || capture.submissions != before + 1) return false;
    return capture.request_id == 41 && capture.route.method == method && capture.route.major == major &&
           capture.route.major_key == major_key && (capture.route.route_id >> 16) == (kUserSocialRouteBase >> 16) &&
           capture.json == (body.bytes != 0) && same(capture.target, capture.target_bytes, target) &&
           same(capture.body, capture.body_bytes, body);
}

void test_notes() noexcept {
    using M = RestMethod;
    using P = RestMajorParameter;
    UserSocialRequest get{};
    get.operation = UserSocialOperation::note_get;
    get.user_id = 80351110224678912ull;
    check(submitted(get, M::get, P::none, 0, utf8_literal("/api/v9/users/@me/notes/80351110224678912"), {}),
          "user social: a note is read from the user's notes route");
    UserSocialRequest put = get;
    put.operation = UserSocialOperation::note_put;
    put.text = utf8_literal("Met at \"Rust\" meetup\nlikes tea");
    check(submitted(put, M::put, P::none, 0, utf8_literal("/api/v9/users/@me/notes/80351110224678912"),
                    utf8_literal(R"({"note":"Met at \"Rust\" meetup\nlikes tea"})")),
          "user social: saving a note PUTs the escaped note");
    put.text = {};
    check(submitted(put, M::put, P::none, 0, utf8_literal("/api/v9/users/@me/notes/80351110224678912"),
                    utf8_literal(R"({"note":""})")),
          "user social: an empty note clears it");
    UserNoteRecord note{};
    check(user_note_decode(utf8_literal(R"({"user_id":"1","note_user_id":"42","note":"hi é"})"),
                           {structurals, 16384}, false, &note) &&
              note.user_id == 42 && utf8_equal({note.text, note.bytes}, utf8_literal("hi \xC3\xA9")),
          "user social: the note response names its user and decodes escapes");
    check(user_note_decode(utf8_literal(R"({"id":"42","note":null})"), {structurals, 16384}, true, &note) &&
              note.user_id == 42 && note.bytes == 0,
          "user social: USER_NOTE_UPDATE with a null note clears it");
    check(!user_note_decode(utf8_literal(R"({"id":"42","note":"x"})"), {structurals, 16384}, false, &note),
          "user social: a REST response without note_user_id is rejected");
}

void test_message_flags() noexcept {
    UserSocialRequest flags{};
    flags.operation = UserSocialOperation::message_flags;
    flags.channel_id = 20;
    flags.message_id = 30;
    flags.flags = 4 | 32;
    check(submitted(flags, RestMethod::patch, RestMajorParameter::channel, 20,
                    utf8_literal("/api/v9/channels/20/messages/30"), utf8_literal(R"({"flags":36})")),
          "user social: Remove embeds PATCHes the complete flags with SUPPRESS_EMBEDS set");
}

// Shape of GET /reporting/menu/message: nodes keyed by ID, child options as
// [label, target] tuples and checkbox data as [value, label, description].
constexpr char kMenu[] = R"({"name":"message","variant":"6","version":"1.0","language":"en",
"postback_url":"/reporting/message","root_node_id":1,"success_node_id":100,"fail_node_id":101,
"nodes":{
 "1":{"id":1,"key":"start","header":"What's going on?","subheader":"Pick the closest match.","info":null,
      "button":null,"elements":[{"name":"message_preview","type":"message_preview","data":null,"should_submit_data":false}],
      "report_type":null,"children":[["Spam",2],["Something else",3]],"is_multi_select_required":false,"is_auto_submit":false},
 "2":{"id":2,"key":"spam","header":"What kind of spam?","subheader":null,"info":"Select all that apply.",
      "button":{"type":"submit","target":100},
      "elements":[{"name":"spam_kind","type":"checkbox","should_submit_data":true,
                   "data":[["ads","Advertising","Promotions or links"],["scam","Scam \"giveaway\"",null],["bots","Bot messages"]]},
                  {"name":"details","type":"free_text","should_submit_data":true,"data":null}],
      "children":[],"is_multi_select_required":true,"is_auto_submit":false},
 "3":{"id":3,"key":"other","header":"Tell us more","button":{"type":"next","target":4},"elements":[{"name":"note","type":"text","data":{"header":"Heads up","body":"Discord reviews every report."}}],"children":[]},
 "4":{"id":4,"key":"other_submit","header":"Submit","button":{"type":"submit"},"elements":[],"children":[],"is_auto_submit":true},
 "100":{"id":100,"key":"success","header":"Thanks for the report","button":{"type":"done"},"elements":[{"name":"success","type":"success","data":null}],"children":[]},
 "101":{"id":101,"key":"fail","header":"Something went wrong","button":{"type":"cancel"},"elements":[],"children":[]}
}})";

void test_report_menu() noexcept {
    using M = RestMethod;
    using P = RestMajorParameter;
    UserSocialRequest menu_request{};
    menu_request.operation = UserSocialOperation::report_menu;
    menu_request.report = ReportMenuName::message;
    check(submitted(menu_request, M::get, P::none, 0, utf8_literal("/api/v9/reporting/menu/message"), {}),
          "user social: the message report menu is fetched by name");
    menu_request.report = ReportMenuName::user;
    check(submitted(menu_request, M::get, P::none, 0, utf8_literal("/api/v9/reporting/menu/user"), {}),
          "user social: the user report menu is fetched by name");

    ReportMenu menu{};
    check(report_menu_decode({kMenu, sizeof(kMenu) - 1}, {structurals, 16384}, &menu) && menu.node_count == 6 &&
              menu.root_node_id == 1 && menu.success_node_id == 100 && menu.fail_node_id == 101,
          "user social: the report menu decodes its nodes, root and terminal nodes");
    const auto* root = report_menu_node(menu, 1);
    const auto* spam = report_menu_node(menu, 2);
    const auto* other = report_menu_node(menu, 3);
    const auto* final_node = report_menu_node(menu, 4);
    check(root && root->child_count == 2 && utf8_equal(menu.children[root->child_first].label, utf8_literal("Spam")) &&
              menu.children[root->child_first + 1].target == 3 && root->button == ReportButtonKind::none &&
              root->element_count == 1 && menu.elements[root->element_first].kind == ReportElementKind::message_preview,
          "user social: child options keep their labels and targets");
    check(spam && spam->button == ReportButtonKind::submit && spam->button_target == 100 &&
              spam->multi_select_required && spam->element_count == 2 &&
              menu.elements[spam->element_first].kind == ReportElementKind::checkbox &&
              menu.elements[spam->element_first].option_count == 3 &&
              utf8_equal(menu.options[menu.elements[spam->element_first].option_first + 1].label,
                         utf8_literal("Scam \"giveaway\"")) &&
              utf8_equal(menu.options[menu.elements[spam->element_first].option_first].description,
                         utf8_literal("Promotions or links")) &&
              menu.elements[spam->element_first + 1].kind == ReportElementKind::free_text &&
              utf8_equal(spam->info, utf8_literal("Select all that apply.")),
          "user social: checkbox groups decode values, labels and descriptions");
    check(other && other->button == ReportButtonKind::next && other->button_target == 4 &&
              utf8_equal(menu.elements[other->element_first].header, utf8_literal("Heads up")) && final_node &&
              final_node->auto_submit,
          "user social: text blocks, next buttons and auto-submit nodes decode");

    const u32 path[]{1, 2};
    const ReportAnswer answers[]{{spam->element_first, 0b101, {}},
                                 {spam->element_first + 1, 0, utf8_literal("They post \"free nitro\" links")}};
    ReportSubmission submission{ReportMenuName::message, 20, 30, 0, 0, {path, 2}, {answers, 2}};
    u8 body[kUserSocialMaximumBodyBytes];
    const auto written = report_write_submit(menu, submission, {body, sizeof(body)});
    const auto expected = utf8_literal(
        R"({"version":"1.0","variant":"6","language":"en","breadcrumbs":[1,2],"elements":{"spam_kind":["ads","bots"],"details":"They post \"free nitro\" links"},"channel_id":"20","message_id":"30","name":"message"})");
    check(written.ok() && same(body, written.bytes, expected),
          "user social: a message report lists the path, selected values and the message");
    UserSocialRequest submit{};
    submit.operation = UserSocialOperation::report_submit;
    submit.report = ReportMenuName::message;
    submit.text = {reinterpret_cast<const char*>(body), written.bytes};
    check(submitted(submit, M::post, P::none, 0, utf8_literal("/api/v9/reporting/message"), expected),
          "user social: the report POSTs the built body to the menu's postback");

    const u32 user_path[]{1, 3, 4};
    ReportSubmission user{ReportMenuName::user, 0, 0, 77, 10, {user_path, 3}, {}};
    const auto user_written = report_write_submit(menu, user, {body, sizeof(body)});
    check(user_written.ok() &&
              same(body, user_written.bytes,
                   utf8_literal(R"({"version":"1.0","variant":"6","language":"en","breadcrumbs":[1,3,4],"elements":{},"guild_id":"10","user_id":"77","name":"user"})")),
          "user social: a user report names the contextual server before the user");
    // Report Server (the touch shell's server sheet): GET /reporting/menu/guild, then POST /reporting/guild naming the
    // server alone; without a server the body is refused (https://docs.discord.food/topics/reports).
    menu_request.report = ReportMenuName::guild;
    check(submitted(menu_request, M::get, P::none, 0, utf8_literal("/api/v9/reporting/menu/guild"), {}),
          "user social: the server report menu is fetched by name");
    ReportSubmission guild{ReportMenuName::guild, 0, 0, 0, 10, {user_path, 3}, {}};
    const auto guild_written = report_write_submit(menu, guild, {body, sizeof(body)});
    const auto guild_body = utf8_literal(
        R"({"version":"1.0","variant":"6","language":"en","breadcrumbs":[1,3,4],"elements":{},"guild_id":"10","name":"guild"})");
    submit.report = ReportMenuName::guild;
    submit.text = {reinterpret_cast<const char*>(body), guild_written.bytes};
    guild.guild_id = 0;
    check(guild_written.ok() && same(body, guild_written.bytes, guild_body) &&
              submitted(submit, M::post, P::none, 0, utf8_literal("/api/v9/reporting/guild"), guild_body) &&
              !report_write_submit(menu, guild, {body, sizeof(body)}).ok(),
          "user social: a server report POSTs the server and no user");
    report_menu_release(&menu);
    check(!report_menu_decode(utf8_literal(R"({"nodes":{}})"), {structurals, 16384}, &menu),
          "user social: a menu without a root node is rejected");
}
} // namespace user_social_account_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_user_social_entry() noexcept {
    maicord::rest_install_capture(maicord::user_social_account_test::capture);
    using namespace maicord::user_social_account_test;
    test_notes();
    test_message_flags();
    test_report_menu();
    maicord::test_exit(maicord::g_failures, "user social requests");
}

// Scan QR Code (https://docs.discord.food/remote-authentication/mobile): which scanned texts are login links, as
// Discord's app reads them, and the three requests' exact targets, methods, routes and bodies, and the session's
// answer.
namespace maicord {
namespace remote_auth_account_test {
RestCapture capture;
u32 structurals[256];

bool same(const void* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({static_cast<const char*>(data), bytes}, expected);
}

constexpr char kFingerprint[] = "w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE";
// Userdoccers' example handshake token.
constexpr char kToken[] =
    ".eJwVkcmSokAARP_Fq0MrICIdExNRYOECsigt4GUCpCgKZC9A6Jh_H_qWkS_z9L4XRRmhxeeiQXlJERN0NGFwQNEQjEzVREwekILBYk8XvxYViebl7_UHy0nb"
    "D4Hjtn9-2i58keffDI0zvJxO8ikFhoyzOsnIQRrWMrChCoCpAHsHfriCtTlD0Efmmm6yIp0IyU3Xqh_x-7gStVU3VncD0YPlbZUq13bQTZ5Vfuv5UociKa9o4tsr"
    "pW0YxlN5o8hJ3mxgIs3NuDxrB5t04uT52zwAV2cP-4to-ZrFtkF8O661rsKm8CBRYZPaIJCeVff4bNG46YYG5KEEy57FUFar4LDVAOxPHvsKRzGwJQrfkn69Z"
    "Vjodc5MdyvNp1ZZi6p98KaXEeovaADgAGq4S8vBUTRekH6_sRKHU37ZjpMAqnOw11Ez8nIb5piEvhBmPZryM1ajJnf5DutdXTzEOnoWp7sq6Ks0lvda7bylOG-"
    "Mwq2VFCciai8edFvS3Aek1PoxvTRLtnv1fKoNpz2wgTx7iUmBUVM1pKCzmC_iHGiQbiNlE2mGs4OR5COg7_ma7mJmCr0g4fBd9ouv9fztUdOSslh8cv_-A8M"
    "ft7I.ZSQp6A.dPkJdzlOjDn1hIxolxZfDu2595k";

bool fingerprint(const char* text, const char* expected) noexcept {
    return utf8_equal(remote_auth_link_fingerprint({text, c_string_length(text)}), {expected, c_string_length(expected)});
}

void test_links() noexcept {
    check(fingerprint("https://discord.com/ra/w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE", kFingerprint),
          "remote auth: the desktop's login link names its fingerprint");
    check(fingerprint("https://ptb.discord.com/ra/ab_-9?x=1#top", "ab_-9") &&
              fingerprint("HTTPS://Canary.DiscordApp.COM/ra/A", "A") &&
              fingerprint("http://discordmerch.com:8443/ra/x", "x") &&
              fingerprint("https://user@discord.com/ra/x", "x"),
          "remote auth: subdomains, discordapp.com and discordmerch.com, any case, scheme, port, query and fragment");
    const char* refused[]{"https://discord.com/ra/x/", "https://discord.com/ra/", "https://discord.com/ra/a%20b",
                          "https://discord.com/RA/x", "https://discord.gg/ra/x", "https://notdiscord.com/ra/x",
                          "https://discord.com.example.net/ra/x", "https://discord.com@example.net/ra/x",
                          "discord.com/ra/x", "https://discord.com/login/ra/x", "Join us at discord.com/ra/x"};
    bool none = true;
    for (const char* text : refused)
        none = none && !remote_auth_link_fingerprint({text, c_string_length(text)}).bytes;
    check(none, "remote auth: other hosts, paths and texts are not login links");
}

bool submitted(RemoteAuthMobileStep step, Utf8View value, Utf8View target, Utf8View body) noexcept {
    RestClient* rest = reinterpret_cast<RestClient*>(&capture);
    const u32 before = capture.submissions;
    const RemoteAuthMobileRequest request{step, value};
    if (!account_remote_auth_submit(rest, &request, 77).ok() || capture.submissions != before + 1)
        return false;
    return capture.request_id == 77 && capture.route.method == RestMethod::post &&
           capture.route.major == RestMajorParameter::none && !capture.route.major_key &&
           capture.route.route_id == kRemoteAuthMobileRouteBase + 1 + static_cast<u64>(step) && capture.json &&
           same(capture.target, capture.target_bytes, target) && same(capture.body, capture.body_bytes, body) &&
           !capture.header_bytes;
}

void test_requests() noexcept {
    const Utf8View token{kToken, sizeof(kToken) - 1};
    check(submitted(RemoteAuthMobileStep::session, utf8_literal("w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE"),
                    utf8_literal("/api/v9/users/@me/remote-auth"),
                    utf8_literal(R"({"fingerprint":"w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE"})")),
          "remote auth: Create Remote Auth Session POSTs the fingerprint");
    char body[kRemoteAuthMobileMaximumBodyBytes];
    const u32 prefix = 20, bytes = prefix + token.bytes + 2;
    copy_bytes(body, R"({"handshake_token":")", prefix);
    copy_bytes(body + prefix, token.data, token.bytes);
    copy_bytes(body + prefix + token.bytes, "\"}", 2);
    check(submitted(RemoteAuthMobileStep::finish, token, utf8_literal("/api/v9/users/@me/remote-auth/finish"),
                    {body, bytes}),
          "remote auth: Log in POSTs the handshake token to finish, without temporary_token as Discord's app sends it");
    check(submitted(RemoteAuthMobileStep::cancel, token, utf8_literal("/api/v9/users/@me/remote-auth/cancel"),
                    {body, bytes}),
          "remote auth: Cancel POSTs the handshake token to cancel");
    const u32 before = capture.submissions;
    RestClient* rest = reinterpret_cast<RestClient*>(&capture);
    const RemoteAuthMobileRequest quoted{RemoteAuthMobileStep::finish, utf8_literal("a\"b")};
    const RemoteAuthMobileRequest slash{RemoteAuthMobileStep::session, utf8_literal("a/b")};
    const RemoteAuthMobileRequest empty{RemoteAuthMobileStep::cancel, {}};
    check(account_remote_auth_submit(rest, &quoted, 1).error == RestClientSubmitError::invalid_input &&
              account_remote_auth_submit(rest, &slash, 1).error == RestClientSubmitError::invalid_input &&
              account_remote_auth_submit(rest, &empty, 1).error == RestClientSubmitError::invalid_input &&
              capture.submissions == before,
          "remote auth: a value that is not a fingerprint or token is never sent");
    // Discord asked for MFA verification (401, code 60003): Log in goes again with the token /mfa/finish gave
    // (docs.discord.food/authentication#mfa-verification), the same target and body.
    const Utf8View jwt = utf8_literal("eyJhbGciOiJIUzI1NiJ9.eyJ0aWNrZXQiOiJ0ayJ9.c2lnbmF0dXJl");
    const RemoteAuthMobileRequest verified{RemoteAuthMobileStep::finish, token, jwt};
    check(account_remote_auth_submit(rest, &verified, 78).ok() && capture.submissions == before + 1 &&
              capture.request_id == 78 &&
              capture.route.route_id == kRemoteAuthMobileRouteBase + 1 +
                                            static_cast<u64>(RemoteAuthMobileStep::finish) &&
              same(capture.target, capture.target_bytes, utf8_literal("/api/v9/users/@me/remote-auth/finish")) &&
              same(capture.body, capture.body_bytes, {body, bytes}) &&
              same(capture.headers, capture.header_bytes,
                   utf8_literal("X-Discord-MFA-Authorization: "
                                "eyJhbGciOiJIUzI1NiJ9.eyJ0aWNrZXQiOiJ0ayJ9.c2lnbmF0dXJl\r\n")),
          "remote auth: after MFA verification Log in carries its token in X-Discord-MFA-Authorization");
    const RemoteAuthMobileRequest injected{RemoteAuthMobileStep::finish, token, utf8_literal("a\r\nX-Evil: 1")};
    check(account_remote_auth_submit(rest, &injected, 79).error == RestClientSubmitError::invalid_input &&
              capture.submissions == before + 1,
          "remote auth: an MFA token a header cannot hold is never sent");
}

void test_answer() noexcept {
    char answer[3000];
    const u32 prefix = 20;
    copy_bytes(answer, R"({"handshake_token":")", prefix);
    copy_bytes(answer + prefix, kToken, sizeof(kToken) - 1);
    copy_bytes(answer + prefix + sizeof(kToken) - 1, R"(","extra":{"a":[1,2]}})", 22);
    char token[kRemoteAuthMaximumHandshakeBytes];
    u32 token_bytes = 0;
    const auto decoded = remote_auth_decode_handshake({answer, prefix + static_cast<u32>(sizeof(kToken)) - 1 + 22},
                                                      {structurals, 256}, 8, {token, sizeof(token)}, &token_bytes);
    check(decoded.ok() && same(token, token_bytes, {kToken, sizeof(kToken) - 1}),
          "remote auth: the session's answer gives its handshake token, other fields skipped");
    check(remote_auth_decode_handshake(utf8_literal(R"({"fingerprint":"x"})"), {structurals, 256}, 8,
                                       {token, sizeof(token)}, &token_bytes)
                  .error == RemoteAuthError::missing_field &&
              remote_auth_decode_handshake(utf8_literal(R"({"handshake_token":"a\"b"})"), {structurals, 256}, 8,
                                           {token, sizeof(token)}, &token_bytes)
                      .error == RemoteAuthError::invalid_field &&
              remote_auth_decode_handshake(utf8_literal(R"({"handshake_token":1})"), {structurals, 256}, 8,
                                           {token, sizeof(token)}, &token_bytes)
                      .error == RemoteAuthError::invalid_field &&
              remote_auth_decode_handshake(utf8_literal(R"({"handshake_token":"a","handshake_token":"b"})"),
                                           {structurals, 256}, 8, {token, sizeof(token)}, &token_bytes)
                      .error == RemoteAuthError::duplicate_field &&
              remote_auth_decode_handshake(utf8_literal(R"({"handshake_token":"abcd"})"), {structurals, 256}, 8,
                                           {token, 3}, &token_bytes)
                      .error == RemoteAuthError::output_too_small,
          "remote auth: an answer without one plain string token is refused");
}
} // namespace remote_auth_account_test
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_account_remote_auth_entry) {
    maicord::rest_install_capture(maicord::remote_auth_account_test::capture);
    using namespace maicord::remote_auth_account_test;
    test_links();
    test_requests();
    test_answer();
    maicord::test_exit(maicord::g_failures, "remote auth requests");
}
