#include "maicord/app/chat/composer/message_composer_controller.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/protocol/gateway/message_data.hpp"

namespace maicord {
namespace {
void test_reply_draft_authority(void (*check)(bool, const char*) noexcept) noexcept {
    MessageRecord records[8]{}; u32 order[8]{}, heights[8]{}; u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{}, source_text[128]{}; MessageDraftRecord draft_records[4]{};
    MessageStore store{}; UiVariableList list{}; MessageTimeline timeline{};
    MessageComposer composer{}, source{}; MessageDraftStore drafts{}; MessageComposerController controller{};
    const bool initialized = message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_composer_initialize(&source, {source_text, sizeof(source_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&controller, &composer, &drafts, &timeline, {request_text, sizeof(request_text)}) &&
        message_composer_controller_select_channel(&controller, 7).ok();
    check(initialized, "reply draft authority fixture initializes");
    if (!initialized) return;
    MessageComposerReplySnapshot captured{}, restored{}; MessageDraftSnapshot draft{};
    check(message_composer_controller_set_reply(&controller, 70, false).ok() &&
        message_composer_controller_reply_snapshot(controller, &captured) &&
        message_composer_controller_select_channel(&controller, 8).ok() && !controller.reply_message_id &&
        message_draft_store_snapshot(drafts, 7, &draft) && !draft.text.bytes && draft.reply_message_id == 70 &&
        !draft.mention_reply_author && message_composer_controller_select_channel(&controller, 7).ok() &&
        message_composer_controller_reply_snapshot(controller, &restored) && restored.message_id == 70 &&
        !restored.mention_reply_author && restored.revision != captured.revision,
        "empty reply and disabled mention survive channel navigation with retired producer scope");
    message_composer_insert_utf8(&composer, utf8_literal("keep"));
    message_composer_move(&composer, MessageComposerMove::previous, true);
    check(message_composer_controller_select_channel(&controller, 8).ok() &&
        message_composer_controller_set_reply(&controller, 80).ok() &&
        message_composer_controller_clear_reply(&controller, 7, 70).ok() && controller.reply_message_id == 80 &&
        message_composer_controller_select_channel(&controller, 7).ok() && !controller.reply_message_id &&
        composer.bytes == 4 && composer.anchor == 4 && composer.caret == 3 &&
        message_draft_store_snapshot(drafts, 7, &draft) && !draft.reply_message_id,
        "authoritative deletion clears inactive channel reply while preserving selection text and another reply");
    check(message_composer_controller_set_reply(&controller, 71, false).ok() &&
        message_composer_controller_reply_snapshot(controller, &captured) &&
        message_composer_controller_set_reply(&controller, 0).ok() &&
        message_composer_controller_set_reply(&controller, 71, false).ok(), "same reply reselect creates fresh authority");
    message_composer_restore(&source, 7, utf8_literal("separate"), 8, 8);
    const auto stale = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 10,
        71, {}, {}, &source, {}, false, &captured);
    const auto bypass = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 10);
    check(!stale.ok() && !bypass.ok() && !controller.request_count && source.bytes == 8 && composer.bytes == 4 &&
        controller.reply_message_id == 71 && !controller.mention_reply_author,
        "stale separate producer and ordinary active send cannot bypass authoritative reply choice");
    message_composer_controller_reply_snapshot(controller, &captured);
    const auto denied = message_composer_controller_queue_send(&controller, false, 11, 1725012296789ull, 10,
        71, {}, {}, nullptr, {}, false, &captured);
    const u32 capacity = controller.request_text_capacity;
    controller.request_text_capacity = 1;
    const auto full = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 10,
        71, {}, {}, nullptr, {}, false, &captured);
    controller.request_text_capacity = capacity;
    check(!denied.ok() && full.error == MessageComposerControllerError::text_capacity && composer.bytes == 4 &&
        controller.reply_message_id == 71 && controller.reply_revision == captured.revision,
        "send permission and request capacity failures retain text target ping and producer authority");
    const auto separate = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 11,
        71, {}, {}, &source, {}, false, &captured);
    MessageComposerSubmit submit{};
    check(separate.ok() && !source.bytes && composer.bytes == 4 && !controller.reply_message_id &&
        message_draft_store_snapshot(drafts, 7, &draft) && draft.text.bytes == 4 && !draft.reply_message_id &&
        message_composer_controller_prepare_submit(&controller, 12, &submit).ok() && submit.reply_message_id == 71 &&
        !submit.mention_reply_author && submit.content.bytes == 8,
        "separate producer consumes matching reply but preserves active text and immutable disabled-ping request");
    check(message_composer_controller_set_reply(&controller, 72).ok() &&
        message_composer_controller_mark_submitted(&controller, separate.nonce).ok() &&
        message_composer_controller_observe_http(&controller, 400, MessageSendHttpDisposition::terminal_failure, 13).ok() &&
        controller.reply_message_id == 72 && controller.mention_reply_author && composer.bytes == 4 &&
        message_composer_controller_retry(&controller, separate.nonce, 14).ok() &&
        message_composer_controller_prepare_submit(&controller, 15, &submit).ok() && submit.reply_message_id == 71 &&
        !submit.mention_reply_author,
        "late request failure and retry preserve newer composer choice and original queued reply policy");
    const auto removed = message_composer_controller_clear_reply(&controller, 7, 71);
    check(removed.ok() && removed.changed && controller.reply_message_id == 72 && composer.bytes == 4 &&
        message_composer_controller_mark_submitted(&controller, separate.nonce).error == MessageComposerControllerError::reply_unavailable &&
        message_composer_controller_prepare_submit(&controller, 16, &submit).error == MessageComposerControllerError::reply_unavailable &&
        !submit.reply_message_id && !submit.mention_reply_author &&
        message_composer_controller_retry(&controller, separate.nonce, 17).error == MessageComposerControllerError::reply_unavailable &&
        message_composer_controller_discard_failed(&controller, separate.nonce).ok(),
        "deleted source blocks admitted unsent reply and manual retry without changing newer reply or converting payload");
    message_composer_controller_reply_snapshot(controller, &captured);
    const auto active = message_composer_controller_queue_send(&controller, true, 11, 1725012296790ull, 18,
        72, {}, {}, nullptr, {}, true, &captured);
    check(active.ok() && !composer.bytes && !controller.reply_message_id && controller.mention_reply_author &&
        message_draft_store_find(drafts, 7).error == MessageDraftStoreError::not_found &&
        message_composer_controller_set_reply(&controller, 73, false).ok() &&
        message_composer_controller_prepare_submit(&controller, 19, &submit).ok() && submit.reply_message_id == 72 &&
        submit.mention_reply_author && controller.reply_message_id == 73 && !controller.mention_reply_author,
        "successful active queue clears only its draft while newer empty reply cannot alter queued ping policy");
    check(message_composer_controller_mark_submitted(&controller, active.nonce).ok() &&
        message_composer_controller_clear_reply(&controller, 7, 72).ok() && controller.inflight_nonce == active.nonce &&
        message_composer_controller_observe_http(&controller, 429, MessageSendHttpDisposition::retry_wait, 20, 25).ok() &&
        message_composer_controller_prepare_submit(&controller, 25, &submit).error == MessageComposerControllerError::reply_unavailable &&
        message_composer_controller_retry(&controller, active.nonce, 26).error == MessageComposerControllerError::reply_unavailable &&
        controller.reply_message_id == 73 && message_composer_controller_discard_failed(&controller, active.nonce).ok(),
        "deletion during inflight transport preserves receipt ownership but blocks subsequent automatic and manual retry");
    message_composer_restore(&source, 8, utf8_literal("ordinary"), 8, 8);
    const auto ordinary = message_composer_controller_queue_send(&controller, true, 11, 1725012296791ull, 27,
        0, {}, {}, &source);
    check(ordinary.ok() && controller.reply_message_id == 73 && !controller.mention_reply_author &&
        message_composer_controller_prepare_submit(&controller, 28, &submit).ok() && submit.channel_id == 8 &&
        !submit.reply_message_id && !submit.mention_reply_author &&
        message_composer_controller_cancel_unsent(&controller, ordinary.nonce).ok(),
        "ordinary independent producer cannot borrow or consume active channel reply and always disables reply-author policy");
    message_composer_insert_utf8(&composer, utf8_literal("again"));
    message_composer_controller_reply_snapshot(controller, &captured);
    const auto admitted = message_composer_controller_queue_send(&controller, true, 11, 1725012296792ull, 29,
        73, {}, {}, nullptr, {}, false, &captured);
    check(admitted.ok() && message_composer_controller_prepare_submit(&controller, 30, &submit).ok() &&
        message_composer_controller_mark_submitted(&controller, admitted.nonce).ok() &&
        message_composer_controller_set_reply(&controller, 74).ok() &&
        message_composer_controller_clear_reply(&controller, 7, 73).ok() &&
        message_composer_controller_observe_http(&controller, 200, MessageSendHttpDisposition::success, 31).ok() &&
        message_composer_controller_observe_gateway(&controller, admitted.nonce, 7, 11, 900, 32).ok(),
        "source deletion does not prevent successful response from already admitted transport");
    MessageSendCompletion completion{};
    check(message_composer_controller_take_completion(&controller, &completion) && completion.nonce == admitted.nonce &&
        completion.kind == MessageSendCompletionKind::accepted && !controller.request_count && controller.reply_message_id == 74,
        "accepted deleted-source request completion preserves newer reply choice");
    check(message_composer_controller_select_channel(&controller, 9).ok() &&
        message_composer_controller_reply_snapshot(controller, &captured), "empty third channel acquires ordinary authority");
    const u32 draft_capacity = drafts.capacity;
    drafts.capacity = 2;
    check(message_composer_controller_set_reply(&controller, 90, false).error == MessageComposerControllerError::draft &&
        !controller.reply_message_id && controller.mention_reply_author && controller.reply_revision == captured.revision &&
        !composer.bytes, "reply acquisition capacity failure cannot partially change active target policy or revision");
    drafts.capacity = draft_capacity;
}
// Plugin sends: explicit reply and silence, active draft and its reply untouched.
void test_detached_text_send(void (*check)(bool, const char*) noexcept) noexcept {
    MessageRecord records[8]{}; u32 order[8]{}, heights[8]{}; u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{}, source_text[128]{}; MessageDraftRecord draft_records[4]{};
    MessageStore store{}; UiVariableList list{}; MessageTimeline timeline{};
    MessageComposer composer{}, source{}; MessageDraftStore drafts{}; MessageComposerController controller{};
    const bool initialized = message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_composer_initialize(&source, {source_text, sizeof(source_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&controller, &composer, &drafts, &timeline, {request_text, sizeof(request_text)}) &&
        message_composer_controller_select_channel(&controller, 7).ok() &&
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
// One send from queue to outcome: the local row, the HTTP and Gateway order, retries, the expiry and the echo identity.
void test_send_record(void (*check)(bool, const char*) noexcept) noexcept {
    MessageRecord records[8]{}; u32 order[8]{}, heights[8]{}; u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{}; MessageDraftRecord draft_records[4]{};
    MessageStore store{}; UiVariableList list{}; MessageTimeline timeline{};
    MessageComposer composer{}; MessageDraftStore drafts{}; MessageComposerController controller{};
    const bool initialized = message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&controller, &composer, &drafts, &timeline, {request_text, sizeof(request_text)});
    check(initialized, "send record fixture initializes");
    if (!initialized) return;
    message_composer_reset(&composer, 7, false);
    MessageTimelineInvalidation queued{};
    // Queues one message by `author` at monotonic time `now` and submits it.
    const auto send = [&](u64 author, u64 now) noexcept {
        message_composer_insert_utf8(&composer, utf8_literal("hello"));
        const auto result = message_composer_controller_queue_send(&controller, true, author, 1725012296789ull, now);
        queued = result.invalidation;
        return result.ok() && message_composer_controller_mark_submitted(&controller, result.nonce).ok() ? result.nonce : 0;
    };
    // A Gateway MESSAGE_CREATE echo as the event pump gives it, received at monotonic time `now`.
    const auto gateway = [&](u64 nonce, u64 channel_id, u64 author_id, u64 id, u64 now = 1) noexcept {
        return message_composer_controller_observe_gateway(&controller, nonce, channel_id, author_id, id, now).ok();
    };
    const auto http = [&](u16 status, MessageSendHttpDisposition disposition, u64 now, u64 retry_at = 0) noexcept {
        return message_composer_controller_observe_http(&controller, status, disposition, now, retry_at).ok();
    };
    const auto shows = [&](u64 nonce, MessageDeliveryState delivery) noexcept {
        const auto* record = message_store_find_record(store, nonce);
        return record && record->delivery == delivery;
    };
    MessageSendCompletion completion{};
    const auto completed = [&](u64 nonce, MessageSendCompletionKind kind) noexcept {
        return message_composer_controller_take_completion(&controller, &completion) && completion.nonce == nonce &&
            completion.kind == kind && !message_composer_controller_take_completion(&controller, &completion);
    };
    constexpr auto accepted = MessageSendCompletionKind::accepted;
    u64 nonce = send(11, 100);
    check(nonce && queued.structural && store.count == 1 && list.count == 1 &&
        shows(nonce, MessageDeliveryState::pending) && http(200, MessageSendHttpDisposition::success, 110) &&
        message_composer_controller_retry(&controller, nonce, 111).error == MessageComposerControllerError::not_found &&
        shows(nonce, MessageDeliveryState::pending) && !message_composer_controller_take_completion(&controller, &completion),
        "an answered send keeps its pending row until its Gateway echo");
    check(gateway(nonce, 7, 11, 900, 115) && !store.count && !list.count && completed(nonce, accepted) &&
        completion.http_observed && completion.api_elapsed_ms == 10 && completion.gateway_observed &&
        completion.gateway_elapsed_ms == 15 && !completion.history_observed && !completion.response_observed &&
        !controller.request_count, "the Gateway echo after the answer removes the local row and delivers the send");
    nonce = send(11, 200);
    check(gateway(nonce, 7, 11, 901, 205) && !store.count &&
        !message_composer_controller_take_completion(&controller, &completion) &&
        http(200, MessageSendHttpDisposition::success, 215) && completed(nonce, accepted) &&
        completion.api_elapsed_ms == 15 && completion.gateway_elapsed_ms == 5 && !controller.request_count,
        "a Gateway echo before the answer removes the local row and the answer delivers the send");
    nonce = send(11, 300);
    check(http(400, MessageSendHttpDisposition::terminal_failure, 310) && shows(nonce, MessageDeliveryState::failed) &&
        message_composer_controller_retry(&controller, nonce, 320).ok() && shows(nonce, MessageDeliveryState::pending),
        "a terminal answer shows the row failed and a retry shows it pending");
    bool changed = false;
    check(message_composer_controller_tick(&controller, 320 + kMessageSendTimeoutMs - 1, &changed) && !changed &&
        message_composer_controller_next_wake_at(controller) == 320 + kMessageSendTimeoutMs &&
        message_composer_controller_tick(&controller, 320 + kMessageSendTimeoutMs, &changed) && changed &&
        shows(nonce, MessageDeliveryState::failed) && completed(nonce, MessageSendCompletionKind::expired) &&
        !completion.http_observed && !completion.gateway_observed && controller.request_count == 1 &&
        !message_composer_controller_next_wake_at(controller),
        "a send without an outcome 30 s after its retry expires once and stays for the user");
    check(message_composer_controller_retry(&controller, nonce, 30400).ok() && shows(nonce, MessageDeliveryState::pending) &&
        message_composer_controller_mark_submitted(&controller, nonce).ok() &&
        http(503, MessageSendHttpDisposition::terminal_failure, 30410) && !message_composer_controller_next_wake_at(controller) &&
        message_composer_controller_discard_failed(&controller, nonce).ok() && !store.count && !controller.request_count,
        "an expired send can be retried, fail again without a timeout and be discarded with its row");
    nonce = send(11, 40000);
    MessageComposerSubmit submit{};
    check(http(429, MessageSendHttpDisposition::retry_wait, 40010, 100000) &&
        message_composer_controller_tick(&controller, 129999, &changed) && !changed &&
        !message_composer_controller_take_completion(&controller, &completion) &&
        message_composer_controller_next_wake_at(controller) == 100000 && shows(nonce, MessageDeliveryState::pending) &&
        gateway(nonce, 7, 11, 902) && !store.count && !message_composer_controller_take_completion(&controller, &completion) &&
        message_composer_controller_prepare_submit(&controller, 100000, &submit).ok() && submit.nonce == nonce &&
        message_composer_controller_mark_submitted(&controller, nonce).ok() &&
        http(200, MessageSendHttpDisposition::success, 100020) && completed(nonce, accepted),
        "a rate-limited send expires only 30 s after its retry time; the echo and the next answer deliver it");
    nonce = send(11, 100200);
    check(gateway(44, 7, 11, 903) && gateway(nonce, 8, 11, 904) && gateway(nonce, 7, 12, 904) &&
        shows(nonce, MessageDeliveryState::pending) && message_timeline_reset(&timeline) &&
        gateway(nonce, 7, 12, 904) && controller.request_count == 1 &&
        !message_composer_controller_take_completion(&controller, &completion),
        "an echo of another nonce, channel or author is not this send's echo, also after its row leaves the timeline");
    GatewayMessageEvent page{}; page.id = 905; page.channel_id = 7; page.author_id = 12; page.nonce = nonce;
    page.fields = gateway_message_field_id | gateway_message_field_channel_id | gateway_message_field_author_id |
        gateway_message_field_nonce;
    bool confirmed = false;
    check(gateway(nonce, 7, 11, 904, 100210) && gateway(nonce, 7, 11, 904, 100220) && gateway(nonce, 7, 11, 905, 100225) &&
        message_composer_controller_observe_history(&controller, {&page, 1}, &confirmed) && !confirmed,
        "the first echo fixes the message id: a replay or another id changes nothing, nor does another author's page");
    page.author_id = 11;
    check(!message_composer_controller_observe_history(&controller, {&page, 1}, &confirmed) &&
        !message_composer_controller_take_completion(&controller, &completion) &&
        http(200, MessageSendHttpDisposition::success, 100230) && completed(nonce, accepted) &&
        completion.gateway_elapsed_ms == 10 && completion.api_elapsed_ms == 30,
        "the first echo's time stays; another message id on a history page fails and the answer delivers the send");
    nonce = send(12, 100300);
    GatewayMessageEvent response{}; response.id = 906; response.channel_id = 7; response.author_id = 12;
    response.nonce = nonce; response.content = utf8_literal("hello"); response.timestamp_ms = 1725012296790ull;
    response.fields = page.fields | gateway_message_field_content | gateway_message_field_timestamp;
    check(gateway(nonce, 7, 11, 906) && shows(nonce, MessageDeliveryState::pending) &&
        http(200, MessageSendHttpDisposition::success, 100310) &&
        message_composer_controller_observe_response(&controller, nonce, response, 7).changed &&
        completed(nonce, accepted) && completion.response_observed && completion.api_elapsed_ms == 10 &&
        !completion.gateway_observed && store.count == 1 && message_store_find(store, 906).ok(),
        "each send keeps its own author: another author's echo is not its echo and its POST response confirms it");
}
} // namespace
void test_message_composer_stickers(void (*check)(bool, const char*) noexcept) noexcept {
    test_reply_draft_authority(check);
    test_detached_text_send(check);
    test_send_record(check);
    MessageRecord records[8]{}; u32 order[8]{}, heights[8]{}; u64 fenwick[8]{};
    u8 text[512]{}, draft_text[128]{}, request_text[kMessageComposerMaximumBytes]{};
    char composer_text[128]{};
    MessageDraftRecord draft_records[4]{};
    MessageStore store{}; UiVariableList list{}; MessageTimeline timeline{};
    MessageComposer composer{}; MessageDraftStore drafts{}; MessageComposerController controller{};
    const bool initialized = message_store_initialize(&store, {records, 8}, {order, 8}, {text, sizeof(text)}) &&
        ui_variable_list_initialize(&list, {heights, 8}, {fenwick, 8}, 0, 100) &&
        message_timeline_initialize(&timeline, &store, &list, 100, 100, true) &&
        message_composer_initialize(&composer, {composer_text, sizeof(composer_text)}) &&
        message_draft_store_initialize(&drafts, {draft_records, 4}, {draft_text, sizeof(draft_text)}) &&
        message_composer_controller_initialize(&controller, &composer, &drafts, &timeline, {request_text, sizeof(request_text)});
    check(initialized, "sticker composer fixture initializes");
    if (!initialized) return;
    // Bound the fixture's admitted bank after normal initialization to force
    // real compaction with a small, fully backed request allocation.
    controller.request_text_capacity = 4;
    message_composer_reset(&composer, 7, false);
    u64 first_id = 101, second_ids[]{202, 303, 404};
    const auto first = message_composer_controller_queue_send(&controller, true, 11, 1725012296789ull, 100,
        0, {}, {}, nullptr, {&first_id, 1});
    check(message_composer_controller_set_reply(&controller, 88, false).ok(), "sticker reply acquires actual controller authority");
    const auto second = message_composer_controller_queue_send(&controller, true, 11, 1725012296790ull, 101,
        88, {}, {}, nullptr, {second_ids, 3}, false);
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
    const auto third = message_composer_controller_queue_send(&controller, true, 11, 1725012296791ull, 104,
        99, {}, {}, nullptr, {&third_id, 1});
    check(third.ok() && controller.compactions == 1 && controller.request_text_used == 4 &&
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
        0, {}, {}, nullptr, {duplicate, 2}).ok() &&
        !message_composer_controller_queue_send(&controller, false, 11, 1725012296792ull, 501,
        0, {}, {}, nullptr, {&third_id, 1}).ok() && controller.request_count == requests,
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
    // Separate fixture state from the preceding ordinary sends.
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
