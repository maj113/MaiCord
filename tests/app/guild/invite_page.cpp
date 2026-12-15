// The touch invite page's Invite (app/guild/invite_page.hpp): the invite goes as an ordinary message,
// POST /channels/{id}/messages with the invite's URL as its content (Userdoccers).
#include "../../../src/app/guild/invite_page.hpp"
#include "../../support/test_check.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/protocol/messages/create.hpp"

namespace maicord::invite_page_test {
using namespace app_detail;
bool same(const u8* bytes, u32 count, Utf8View expected) noexcept {
    return utf8_equal({reinterpret_cast<const char*>(bytes), count}, expected);
}

// An Invite to a conversation: the outbox's request is POST /api/v9/channels/42/messages with the URL as content.
void test_send() noexcept {
    MessageRecord records[4]{};
    u32 order[4]{}, heights[4]{};
    u64 fenwick[4]{};
    u8 text[256]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[64]{};
    MessageDraftRecord draft_records[2]{};
    MessageStore store{};
    UiVariableList list{};
    MessageTimeline timeline{};
    MessageComposer composer{};
    MessageDraftStore drafts{};
    MessageComposerController outbox{};
    const bool initialized =
        message_store_initialize(&store, {records, 4}, {order, 4}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 4}, {fenwick, 4}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 2}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&outbox, &composer, &drafts, &timeline,
                                               {request_text, sizeof(request_text)}) &&
        message_composer_controller_select_channel(&outbox, 7).ok();
    const auto queued = invite_page_send(&outbox, 42, utf8_literal("VjBYxZa6"), 11, 1725012296789ull, 10);
    MessageComposerSubmit submit{};
    u8 target[96]{}, body[256]{};
    const bool prepared = initialized && queued.ok() &&
                          message_composer_controller_prepare_submit(&outbox, 11, &submit).ok() &&
                          submit.nonce == queued.nonce;
    const auto path = write_message_create_target(submit.channel_id, {target, sizeof(target)});
    const auto json = write_message_create_body(submit.content, submit.nonce, 0, submit.reply_message_id, {}, {},
                                                {body, sizeof(body)}, true, 0);
    char expected[224];
    u32 used = 0;
    const auto add = [&](Utf8View part) noexcept {
        for (u32 i = 0; i < part.bytes && used < sizeof(expected); ++i) expected[used++] = part.data[i];
    };
    char digits[24];
    u32 n = 0;
    for (u64 v = submit.nonce; v || !n; v /= 10) digits[n++] = static_cast<char>('0' + v % 10);
    add(utf8_literal("{\"content\":\"https://discord.gg/VjBYxZa6\",\"nonce\":\""));
    while (n) expected[used++] = digits[--n];
    add(utf8_literal("\",\"tts\":false,\"flags\":0,\"mobile_network_type\":\"unknown\",\"enforce_nonce\":true}"));
    check(prepared && submit.channel_id == 42 && !submit.reply_message_id && !submit.suppress_notifications &&
              !submit.tts && path.ok() && same(target, path.bytes, utf8_literal("/api/v9/channels/42/messages")) &&
              json.ok() && same(body, json.bytes, {expected, used}) && composer.bytes == 0,
          "invite send: POST /api/v9/channels/42/messages, the URL as an ordinary message's content");
    check(!invite_page_send(&outbox, 0, utf8_literal("VjBYxZa6"), 11, 1725012296789ull, 12).ok() &&
              !invite_page_send(&outbox, 42, {}, 11, 1725012296789ull, 12).ok(),
          "invite send: no conversation or no code queues nothing");
}
} // namespace maicord::invite_page_test

extern "C" __declspec(noreturn) void WINAPI maicord_guild_invite_page_entry() noexcept {
    using namespace maicord::invite_page_test;
    test_send();
    maicord::test_exit(maicord::g_failures, "guild invite page");
}
