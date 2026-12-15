#include "maicord/app/gateway/member_request_owner.hpp"
#include "maicord/app/guild/mention_member_query.hpp"
#include "maicord/app/chat/composer/message_composer_controller.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/gateway/commands.hpp"
#include "maicord/protocol/messages/create.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

// Opcode 8 member search: the official 200 ms shared debounce, limit 10, one
// request per guild/query a minute; its own queue slot beside author batches.
void test_member_query(Check check) noexcept {
    MentionMemberQueryOwner owner{};
    GatewayGuildMemberRequest request{};
    check(mention_member_query_note(&owner, 99, 7, utf8_literal("Al"), 1000) &&
              mention_member_query_next_wake(owner) == 1200 &&
              !mention_member_query_due(owner, 1199, &request) &&
              mention_member_query_note(&owner, 99, 7, utf8_literal("al"), 1100) &&
              mention_member_query_next_wake(owner) == 1200 &&
              mention_member_query_note(&owner, 99, 7, utf8_literal("Ali"), 1150) &&
              mention_member_query_next_wake(owner) == 1350,
          "member query: one trailing 200 ms timer restarts for a new query, not for the same one");
    const bool due = mention_member_query_due(owner, 1350, &request);
    check(due && request.guild_id == 99 && request.channel_id == 7 && request.user_count == 0 &&
              request.limit == 10 && utf8_equal({request.query, request.query_bytes}, utf8_literal("ali")) &&
              (request.nonce & kMentionMemberQueryNonceTag) == kMentionMemberQueryNonceTag &&
              gateway_guild_member_request_is_query(request) && gateway_guild_member_request_valid(request),
          "member query: the due request carries the lower-cased query and limit 10");
    mention_member_query_complete(&owner, request, 1350, true);
    check(!mention_member_query_next_wake(owner) && owner.requests == 1 &&
              !mention_member_query_note(&owner, 99, 9, utf8_literal("ALI"), 30'000) &&
              !mention_member_query_next_wake(owner) &&
              mention_member_query_note(&owner, 98, 9, utf8_literal("ali"), 30'000) &&
              mention_member_query_note(&owner, 99, 7, utf8_literal("ali"), 61'351),
          "member query: a guild/query pair is asked at most once a minute");
    mention_member_query_due(owner, 61'551, &request);
    mention_member_query_complete(&owner, request, 61'551, false);
    check(mention_member_query_note(&owner, 99, 7, utf8_literal("ali"), 61'600) &&
              !mention_member_query_note(&owner, 99, 7, {"\xC3", 1}, 61'700) &&
              mention_member_query_next_wake(owner) == 61'800,
          "member query: an unsent query is not remembered; undecodable queries are not asked");

    request = {};
    request.guild_id = 7;
    request.channel_id = 80;
    request.nonce = 12;
    request.limit = 10;
    const auto quoted = utf8_literal("a\"b");
    copy_bytes(request.query, quoted.data, quoted.bytes);
    request.query_bytes = quoted.bytes;
    u8 wire[512]{};
    const auto written = gateway_write_guild_member_request(request, {wire, sizeof(wire)});
    const auto expected =
        utf8_literal(R"({"op":8,"d":{"guild_id":"7","query":"a\"b","limit":10,"presences":false,"nonce":"12"}})");
    const auto fitted = gateway_write_guild_member_request(request, {wire, written.bytes});
    const auto short_output = gateway_write_guild_member_request(request, {wire, written.bytes - 1});
    request.query_bytes = 0;
    const auto empty = gateway_write_guild_member_request(request, {wire, sizeof(wire)});
    const auto empty_expected =
        utf8_literal(R"({"op":8,"d":{"guild_id":"7","query":"","limit":10,"presences":false,"nonce":"12"}})");
    check(written.ok() && fitted.ok() && !short_output.ok() && empty.ok() &&
              utf8_equal({reinterpret_cast<const char*>(wire), empty.bytes}, empty_expected) &&
              expected.bytes == written.bytes,
          "member query: opcode 8 sends guild_id, query, limit, presences false and the nonce");
    request.limit = 101;
    const bool too_many = !gateway_guild_member_request_valid(request);
    request.limit = 10;
    request.query_bytes = kGatewayGuildMemberQueryMaximumBytes + 1;
    check(too_many && !gateway_guild_member_request_valid(request), "member query: limits are validated");
    request.query_bytes = 1;

    GatewayGuildMemberRequest batch{};
    batch.guild_id = 7;
    batch.channel_id = 80;
    batch.nonce = 3;
    batch.user_count = 1;
    batch.user_ids[0] = 20;
    GatewayMemberRequestOwner queue{};
    check(gateway_member_request_admit(&queue, batch) && gateway_member_request_admit(&queue, request) &&
              gateway_member_request_next(queue) == &queue.query,
          "member query: a search queues beside a visible-author batch and goes first");
    gateway_member_request_cancel_batch(&queue);
    check(gateway_member_request_next(queue) == &queue.query && gateway_member_request_admit(&queue, batch),
          "member query: cancelling author batches keeps the search");
    gateway_member_request_sent(&queue);
    check(gateway_member_request_next(queue) == &queue.pending, "member query: the batch follows the search");
    gateway_member_request_sent(&queue);
    check(!gateway_member_request_next(queue), "member query: both slots drain");

    gateway_member_request_cancel_query(&queue);
    check(!queue.query_pending && !queue.query_current && queue.batch_current,
          "member query: typed query cancellation preserves author interest");
    ++request.nonce;
    check(gateway_member_request_admit(&queue, request),
          "member query: a new query supersedes cancelled query interest");
    gateway_member_request_sent(&queue);
    gateway_member_request_complete(&queue, {7, request.nonce, 0, 1});
    check(!queue.query_pending && !queue.query_current, "member query: the final chunk completes the name lookup");
}

void test_silent_send(Check check) noexcept {
    Utf8View rest{};
    check(message_silent_prefix(utf8_literal("@silent  hello \n"), &rest) &&
              utf8_equal(rest, utf8_literal("hello")) && message_silent_prefix(utf8_literal("@silent"), &rest) &&
              !rest.bytes && !message_silent_prefix(utf8_literal("@silently"), &rest) &&
              !message_silent_prefix(utf8_literal(" @silent hi"), &rest),
          "composer mentions: @silent prefix needs a following space or the end and trims the rest");
    u8 body[512]{};
    const auto written = write_message_create_body(utf8_literal("hello"), 5, 0, 0, {}, {}, {body, sizeof(body)},
                                                   true, kMessageFlagSuppressNotifications);
    const Utf8View json{reinterpret_cast<const char*>(body), written.bytes};
    const auto plain = write_message_create_body(utf8_literal("x"), 6, 0, 0, {}, {}, {body + 256, 256});
    check(written.ok() && test_contains(json, utf8_literal(R"("flags":4096)")) &&
              test_contains(json, utf8_literal(R"({"content":"hello")")) && plain.ok() &&
              test_contains({reinterpret_cast<const char*>(body + 256), plain.bytes}, utf8_literal(R"("flags":0,)")) &&
              !write_message_create_body(utf8_literal("x"), 7, 0, 0, {}, {}, {body, sizeof(body)}, true, 1)
                   .ok(),
          "composer mentions: message body writes SUPPRESS_NOTIFICATIONS and rejects other flags");

    MessageRecord records[8]{};
    u32 order[8]{}, heights[8]{};
    u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{};
    MessageDraftRecord draft_records[4]{};
    MessageStore store{};
    UiVariableList list{};
    MessageTimeline timeline{};
    MessageComposer composer{};
    MessageDraftStore drafts{};
    MessageComposerController controller{};
    const bool initialized =
        message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&controller, &composer, &drafts, &timeline,
                                               {request_text, sizeof(request_text)}) &&
        message_composer_controller_select_channel(&controller, 7).ok();
    check(initialized, "composer mentions: controller fixture initializes");
    if (!initialized) return;
    message_composer_insert_utf8(&composer, utf8_literal("@silent"));
    const auto empty = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 10);
    check(!empty.ok() && composer.bytes == 7 && !controller.request_count,
          "composer mentions: a bare @silent keeps the draft and sends nothing");
    message_composer_insert_utf8(&composer, utf8_literal("   quiet please "));
    const auto queued = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 11);
    MessageComposerSubmit submit{};
    const auto found = message_store_find(store, queued.nonce);
    check(queued.ok() && message_composer_controller_prepare_submit(&controller, 12, &submit).ok() &&
              submit.suppress_notifications && utf8_equal(submit.content, utf8_literal("quiet please")) && found.ok() &&
              utf8_equal(message_store_content(store, found.handle), utf8_literal("quiet please")),
          "composer mentions: @silent strips the prefix for the request and the local echo and marks the flag");
}

} // namespace

void test_composer_mentions(void (*check)(bool, const char*) noexcept) noexcept {
    test_member_query(check);
    test_silent_send(check);
}

} // namespace maicord
