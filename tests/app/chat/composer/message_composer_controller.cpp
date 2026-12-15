#include "maicord/app/chat/composer/message_composer_controller.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/message_composer.hpp"

namespace maicord {
namespace {
struct ComposerFixture {
    MessageRecord records[8]{}; u32 order[8]{}, heights[8]{}; u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{}, source_text[128]{}; MessageDraftRecord draft_records[4]{};
    MessageStore store{}; UiVariableList list{}; MessageTimeline timeline{};
    MessageComposer composer{}, source{}; MessageDraftStore drafts{}; MessageComposerController controller{};
    bool initialize() noexcept {
        return message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
               ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
               message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
               message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
               message_composer_initialize(&source, {source_text, sizeof(source_text)}) &&
               message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
               message_composer_controller_initialize(&controller, &composer, &drafts, &timeline,
                                                      {request_text, sizeof(request_text)});
    }
};
void test_detached_text_send(void (*check)(bool, const char*) noexcept) noexcept {
    ComposerFixture f{};
    auto& controller = f.controller; auto& composer = f.composer; auto& source = f.source;
    const bool initialized = f.initialize() && message_composer_controller_select_channel(&controller, 7).ok() &&
                             message_composer_controller_set_reply(&controller, 70, false).ok();
    check(initialized, "detached send fixture initializes");
    if (!initialized) return;
    message_composer_insert_utf8(&composer, utf8_literal("draft"));
    const u32 revision = controller.reply_revision;
    message_composer_restore(&source, 8, utf8_literal("from plugin"), 11, 11);
    const auto active = message_composer_controller_queue_text(&controller, &composer, 11, 1725012296789ull, 10);
    const auto queued = message_composer_controller_queue_text(&controller, &source, 11, 1725012296789ull, 10, 80,
                                                               false, true);
    MessageComposerSubmit submit{};
    check(!active.ok() && queued.ok() && !source.bytes && composer.bytes == 5 && controller.reply_message_id == 70 &&
              controller.reply_revision == revision &&
              message_composer_controller_prepare_submit(&controller, 11, &submit).ok() && submit.channel_id == 8 &&
              submit.reply_message_id == 80 && !submit.mention_reply_author && submit.suppress_notifications &&
              utf8_equal(submit.content, utf8_literal("from plugin")),
          "detached text send carries its own reply and silence and leaves the active draft and reply alone");
    message_composer_restore(&source, 8, utf8_literal("@silent hi"), 10, 10);
    const auto prefixed = message_composer_controller_queue_text(&controller, &source, 11, 1725012296789ull, 12, 81);
    const MessageComposerRequest* second = nullptr;
    for (const auto& request : controller.requests)
        if (request.occupied && request.nonce == prefixed.nonce) second = &request;
    check(prefixed.ok() && second && second->reply_message_id == 81 && second->mention_reply_author &&
              second->suppress_notifications && second->text_bytes == 2,
          "detached text send pings the replied author by default and honours a typed @silent");
}
} // namespace
void test_message_composer_stickers(void (*check)(bool, const char*) noexcept) noexcept {
    test_detached_text_send(check);
    ComposerFixture f{};
    auto& controller = f.controller; auto& composer = f.composer; auto& drafts = f.drafts; auto& store = f.store;
    auto& timeline = f.timeline; auto& request_text = f.request_text;
    const bool initialized = f.initialize();
    check(initialized, "sticker composer fixture initializes");
    if (!initialized) return;
    // Bound the fixture's admitted bank after normal initialization to force
    // real compaction with a small, fully backed request allocation.
    controller.request_text_capacity = 4;
    message_composer_reset(&composer, 7, false);
    u64 first_id = 101, second_ids[]{202, 303, 404};
    const auto first = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 100,
        nullptr, {}, {}, nullptr, {&first_id, 1});
    check(message_composer_controller_set_reply(&controller, 88, false).ok(), "sticker reply acquires actual controller authority");
    auto reply = message_composer_controller_reply_snapshot(controller);
    const auto second = message_composer_controller_queue_send(&controller, true, 11, 1725012296790ull, 101,
        &reply, {}, {}, nullptr, {second_ids, 3});
    first_id = 999; second_ids[0] = 999;
    MessageComposerSubmit submit{};
    const auto local = message_store_find(store, first.nonce);
    const auto* record = local.ok() ? message_store_resolve(store, local.handle) : nullptr;
    const auto local_text = record ? message_store_content(store, local.handle) : Utf8View{};
    check(first.ok() && second.ok() && first.nonce != second.nonce && controller.request_text_used == 2 &&
        record && local_text.bytes == 9 && bytes_equal(local_text.data, "[Sticker]", 9) &&
        message_composer_controller_prepare_submit(&controller, 102, &submit).ok() &&
        !submit.content.bytes && submit.sticker_count == 1 && submit.sticker_ids[0] == 101 &&
        !submit.reply_message_id && !submit.mention_reply_author,
        "sticker-only queue owns IDs, retains empty wire content, and displays local placeholder");
    check(message_composer_controller_mark_submitted(&controller, first.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 400, MessageSendHttpDisposition::terminal_failure, 103).ok() &&
        message_composer_controller_discard_failed(&controller, first.nonce).ok() && controller.request_text_wasted == 1,
        "discarding sticker-only request releases its exact reserved bank slot");
    message_composer_insert_utf8(&composer, utf8_literal("abc"));
    check(message_composer_controller_set_reply(&controller, 99).ok(), "text and sticker reply acquires actual controller authority");
    const u64 third_id = 505;
    reply = message_composer_controller_reply_snapshot(controller);
    const auto third = message_composer_controller_queue_send(&controller, true, 11, 1725012296791ull, 104,
        &reply, {}, {}, nullptr, {&third_id, 1});
    check(third.ok() && controller.request_text_used == 4 &&
        !controller.request_text_wasted && message_composer_controller_prepare_submit(&controller, 105, &submit).ok() &&
        submit.nonce == second.nonce && !submit.content.bytes && submit.sticker_count == 3 &&
        submit.sticker_ids[0] == 202 && submit.sticker_ids[1] == 303 && submit.sticker_ids[2] == 404 &&
        submit.reply_message_id == 88 && !submit.mention_reply_author,
        "sticker-only request survives bank compaction alongside a text and sticker request");
    check(message_composer_controller_mark_submitted(&controller, second.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 429, MessageSendHttpDisposition::retry_wait, 106, 500).ok() &&
        message_composer_controller_select_channel(&controller, 8).ok() &&
        message_composer_controller_prepare_submit(&controller, 500, &submit).ok() &&
        submit.nonce == second.nonce && submit.channel_id == 7 && submit.sticker_count == 3 && submit.sticker_ids[0] == 202 &&
        submit.reply_message_id == 88 && !submit.mention_reply_author,
        "sticker retry preserves original nonce, channel, and IDs across channel switch");
    bool restored = false;
    check(message_timeline_reset(&timeline) && message_composer_controller_restore_local(&controller, 7, &restored) &&
        restored && store.count == 2 && controller.request_count == 2,
        "sticker outbox placeholder and text restore without requeueing");
    const u64 duplicate[]{606, 606};
    const auto requests = controller.request_count;
    check(!message_composer_controller_queue_send(&controller, true, 11, 1725012296792ull, 501,
        nullptr, {}, {}, nullptr, {duplicate, 2}).ok() &&
        !message_composer_controller_queue_send(&controller, false, 11, 1725012296792ull, 501,
        nullptr, {}, {}, nullptr, {&third_id, 1}).ok() && controller.request_count == requests,
        "invalid sticker selection and missing channel send permission leave queue unchanged");
    check(message_composer_controller_mark_submitted(&controller, second.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 400, MessageSendHttpDisposition::terminal_failure, 502).ok() &&
        message_composer_controller_retry(&controller, second.nonce, 503).ok() &&
        message_composer_controller_prepare_submit(&controller, 503, &submit).ok() &&
        submit.nonce == second.nonce && submit.reply_message_id == 88 && !submit.mention_reply_author,
        "manual retry preserves original reply target and disabled author mention after composer and channel changes");
    check(message_composer_controller_mark_submitted(&controller, second.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 400, MessageSendHttpDisposition::terminal_failure, 504).ok() &&
        message_composer_controller_discard_failed(&controller, second.nonce).ok() &&
        message_composer_controller_prepare_submit(&controller, 505, &submit).ok() && submit.nonce == third.nonce &&
        submit.content.bytes == 3 && bytes_equal(submit.content.data, "abc", 3) &&
        submit.sticker_count == 1 && submit.sticker_ids[0] == 505 &&
        submit.reply_message_id == 99 && submit.mention_reply_author,
        "text and sticker submit retains actual text after earlier sticker request is discarded");
    check(message_timeline_reset(&timeline) && message_composer_controller_initialize(&controller,
        &composer, &drafts, &timeline, {request_text, sizeof(request_text)}), "forward outbox fixture resets");
    message_composer_reset(&composer, 7, false);
    composer.focused = true;
    message_composer_insert_utf8(&composer, utf8_literal("active draft"));
    message_composer_controller_commit_draft(&controller);
    char caption[]{'n', 'o', 't', 'e'};
    const auto forward = message_composer_controller_queue_forward(&controller, 8, {caption, 4}, {80, 7, 6},
        11, 1725012296793ull, 600);
    const auto second_forward = message_composer_controller_queue_forward(&controller, 9, {}, {80, 7, 6},
        11, 1725012296793ull, 601);
    caption[0] = 'x';
    MessageDraftSnapshot active_draft{};
    check(forward.ok() && second_forward.ok() && forward.nonce != second_forward.nonce && !store.count &&
        composer.channel_id == 7 && composer.focused && message_composer_text(composer).bytes == 12 &&
        message_draft_store_snapshot(drafts, 7, &active_draft) && active_draft.text.bytes == 12 &&
        message_composer_controller_prepare_submit(&controller, 602, &submit).ok() &&
        submit.channel_id == 8 && submit.content.bytes == 4 && bytes_equal(submit.content.data, "note", 4) &&
        submit.forward_reference.message_id == 80 && submit.forward_reference.channel_id == 7 &&
        submit.forward_reference.guild_id == 6 && !submit.reply_message_id && !submit.mention_reply_author &&
        !submit.attachment_count && !submit.sticker_count,
        "forward owns caption and origin per destination without changing active draft or timeline");
    check(message_composer_controller_mark_submitted(&controller, forward.nonce).ok() &&
        !message_composer_controller_cancel_unsent(&controller, forward.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 429, MessageSendHttpDisposition::retry_wait, 603, 700).ok() &&
        message_composer_controller_prepare_submit(&controller, 700, &submit).ok() && submit.nonce == forward.nonce &&
        submit.channel_id == 8 && submit.forward_reference.message_id == 80 &&
        message_composer_controller_mark_submitted(&controller, forward.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 403, MessageSendHttpDisposition::terminal_failure, 701).ok() &&
        message_composer_controller_retry(&controller, forward.nonce, 702).ok() &&
        message_composer_controller_prepare_submit(&controller, 702, &submit).ok() &&
        submit.nonce == forward.nonce && submit.forward_reference.channel_id == 7 && submit.forward_reference.guild_id == 6,
        "forward automatic and manual retry preserve nonce and source while inflight cancellation is refused");
    check(message_composer_controller_cancel_unsent(&controller, forward.nonce).ok() &&
        controller.request_count == 1 &&
        message_composer_controller_prepare_submit(&controller, 703, &submit).ok() &&
        submit.nonce == second_forward.nonce && submit.channel_id == 9 && !submit.content.bytes &&
        submit.forward_reference.message_id == 80 &&
        !message_composer_controller_queue_forward(&controller, 8, {}, {0, 7, 6}, 11, 1725012296793ull, 704).ok() &&
        controller.request_count == 1,
        "unsent forward cancellation releases only its request and preserves empty-caption sibling");
    bool forward_restored = false;
    check(message_composer_controller_restore_local(&controller, 9, &forward_restored) && forward_restored && store.count == 1,
        "destination outbox can restore empty forward preview without fabricating a server snapshot");
    check(message_composer_controller_cancel_unsent(&controller, second_forward.nonce).ok() &&
        !store.count && !controller.request_count,
        "cancelling last unsent forward removes restored preview");
}
} // namespace maicord
