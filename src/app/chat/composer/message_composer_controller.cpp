#include "maicord/app/chat/composer/message_composer_controller.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/time.hpp"
#include "maicord/app/chat/composer/message_attachment_storage.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/protocol/gateway/message_data.hpp"

namespace maicord {
namespace {
constexpr Utf8View kStickerPlaceholder = utf8_literal("[Sticker]");
constexpr Utf8View kForwardPlaceholder = utf8_literal("[Forwarded message]");

u32 request_storage_bytes(const MessageComposerRequest& request) noexcept {
    const u32 bytes = request.text_bytes + request.attachment_bytes;
    // Keep physical offsets distinct for empty-content sticker requests.
    return bytes ? bytes : 1;
}

// Local cards contain display metadata only. Signed upload URLs and source
// paths never enter message rendering or the CDN media scheduler. A pending
// voice message renders as one (waveform and duration, Ogg audio).
void local_attachments(ConstSlice<UploadedAttachment> attachments, ConstSlice<u64> sizes,
                       GatewayMessageAttachment* local) noexcept {
    for (u32 i = 0; i < attachments.count; ++i) {
        const auto& source = attachments[i];
        reset_value(&local[i]);
        local[i].id = i + 1;
        local[i].filename = source.filename;
        local[i].description = source.description;
        local[i].size = sizes.count ? sizes[i] : 0;
        if (attachment_upload_is_voice(source)) {
            local[i].waveform = source.waveform;
            local[i].duration_ms = source.duration_ms;
            local[i].has_duration = true;
            local[i].content_type = utf8_literal("audio/ogg");
        }
    }
}

MessageComposerControllerResult controller_error(MessageComposerControllerError error) noexcept {
    return MessageComposerControllerResult{{}, 0, error, false};
}

__declspec(noinline) bool restore_request(MessageComposerController* controller,
    const MessageComposerRequest& request) noexcept {
    UploadedAttachment references[kAttachmentUploadMaximumCount];
    u64 sizes[kAttachmentUploadMaximumCount];
    GatewayMessageAttachment local[kAttachmentUploadMaximumCount];
    u32 count = 0;
    if (request.text_offset > controller->request_text_used ||
        request_storage_bytes(request) > controller->request_text_used - request.text_offset ||
        !request.author_id || !request.created_at_ms) return false;
    if (request.attachment_bytes && !message_attachment_storage_read(
        {controller->request_text + request.text_offset + request.text_bytes, request.attachment_bytes},
        {references, kAttachmentUploadMaximumCount}, &count, {sizes, kAttachmentUploadMaximumCount})) return false;
    local_attachments({references, count}, {sizes, count}, local);
    if (!message_timeline_insert_local(controller->timeline,
        {request.nonce, request.channel_id, request.author_id, request.created_at_ms, 0,
            !request.text_bytes && request.forward_reference.message_id ? kForwardPlaceholder :
            !request.text_bytes && request.sticker_count ? kStickerPlaceholder :
                Utf8View{reinterpret_cast<const char*>(controller->request_text + request.text_offset), request.text_bytes}, 0,
            MessageContentAvailability::available, request.phase == MessageComposerRequestPhase::failed ?
                MessageDeliveryState::failed : MessageDeliveryState::pending},
        controller->timeline->rich_store ? ConstSlice<GatewayMessageAttachment>{local, count} : ConstSlice<GatewayMessageAttachment>{}).ok())
        return false;
    if (request.reply_message_id)
        message_timeline_set_local_reply(controller->timeline, request.nonce, request.reply_message_id);
    return true;
}

// A free request is all zero (erase_request) and a queued one has a nonzero nonce, so the nonce alone finds it.
MessageComposerRequest* find_request(MessageComposerController* controller, u64 nonce) noexcept {
    if (nonce == 0) return nullptr;
    for (MessageComposerRequest& request : controller->requests)
        if (request.nonce == nonce) return &request;
    return nullptr;
}

// The send time as a snowflake with a sequence, which no request or resident message holds.
u64 next_nonce(MessageComposerController* controller, u64 now_unix_ms) noexcept {
    const u64 epoch_ms =
        now_unix_ms > kSnowflakeEpochMilliseconds ? now_unix_ms - kSnowflakeEpochMilliseconds : now_unix_ms;
    for (u32 attempt = 0; attempt < kMessageComposerRequestCapacity + 1; ++attempt) {
        if (!++controller->nonce_sequence) ++controller->nonce_sequence;
        u64 nonce = (epoch_ms << 22) | (controller->nonce_sequence & 0x3FFFFFu);
        if (nonce == 0) nonce = controller->nonce_sequence;
        if (!find_request(controller, nonce) &&
            message_store_find(*controller->timeline->store, nonce).error == MessageStoreError::not_found)
            return nonce;
    }
    return 0;
}

// Inserts the pending local row of a new send and returns its nonce, 0 on failure.
u64 begin_send(MessageComposerController* controller, u64 channel_id, u64 author_id, Utf8View content,
    u64 now_unix_ms, MessageTimelineInvalidation* invalidation,
    ConstSlice<GatewayMessageAttachment> local = {}) noexcept {
    const u64 nonce = next_nonce(controller, now_unix_ms);
    if (!nonce) return 0;
    const auto inserted = message_timeline_insert_local(controller->timeline,
        {nonce, channel_id, author_id, now_unix_ms, 0, content, 0, MessageContentAvailability::available,
            MessageDeliveryState::pending}, local);
    *invalidation = inserted.invalidation;
    return inserted.ok() ? nonce : 0;
}

__declspec(noinline) u64 begin_attachment_send(MessageComposerController* controller, u64 author_id,
    Utf8View content, u64 now_unix_ms, ConstSlice<UploadedAttachment> attachments, ConstSlice<u64> sizes,
    MessageTimelineInvalidation* invalidation) noexcept {
    GatewayMessageAttachment local[kAttachmentUploadMaximumCount];
    local_attachments(attachments, sizes, local);
    return begin_send(controller, controller->composer->channel_id, author_id, content, now_unix_ms, invalidation,
        {local, attachments.count});
}

// A delivered send, or no request: a late transport answer only releases the transport.
bool delivery_completed(const MessageComposerRequest* request) noexcept {
    return !request || request->phase == MessageComposerRequestPhase::confirmed;
}

// Delivered: take_completion reports it and releases the request.
void finish_send(MessageComposerRequest* request) noexcept {
    request->phase = MessageComposerRequestPhase::confirmed;
    request->retry_at_ms = 0;
    request->deadline_ms = 0;
}

u64 elapsed(u64 start, u64 finish) noexcept {
    return finish >= start ? finish - start : 0;
}

// Shows `delivery` on the send's local row when the row is resident.
bool show_delivery(MessageComposerController* controller, u64 nonce, MessageDeliveryState delivery,
                   MessageTimelineInvalidation* invalidation) noexcept {
    return message_timeline_set_delivery(controller->timeline, nonce, delivery, invalidation) ||
        message_store_find(*controller->timeline->store, nonce).error == MessageStoreError::not_found;
}

MessageComposerRequest* empty_request(MessageComposerController* controller) noexcept {
    for (u32 index = 0; index < kMessageComposerRequestCapacity; ++index) {
        if (!controller->requests[index].occupied) {
            return &controller->requests[index];
        }
    }
    return nullptr;
}

// Whether bytes at `data` lie in the request bank: compaction would move them.
bool overlaps_bank(const MessageComposerController* controller, const void* data, usize bytes) noexcept {
    const u64 begin = reinterpret_cast<u64>(data), bank = reinterpret_cast<u64>(controller->request_text);
    return bytes && begin < bank + controller->request_text_capacity && begin + bytes > bank;
}

bool compact_requests(MessageComposerController* controller) noexcept {
    u32 write_offset = 0;
    u32 previous_source = 0;
    bool has_previous = false;
    for (u32 processed = 0; processed < controller->request_count; ++processed) {
        MessageComposerRequest* selected = nullptr;
        u32 selected_source = ~0u;
        for (u32 index = 0; index < kMessageComposerRequestCapacity; ++index) {
            MessageComposerRequest& request = controller->requests[index];
            if (!request.occupied || (has_previous && request.text_offset <= previous_source) ||
                request.text_offset >= selected_source) {
                continue;
            }
            selected = &request;
            selected_source = request.text_offset;
        }
        if (!selected || selected->text_offset > controller->request_text_used ||
            request_storage_bytes(*selected) > controller->request_text_used - selected->text_offset) {
            return false;
        }
        copy_bytes(controller->request_text + write_offset,
                   controller->request_text + selected->text_offset, request_storage_bytes(*selected));
        selected->text_offset = write_offset;
        write_offset += request_storage_bytes(*selected);
        previous_source = selected_source;
        has_previous = true;
    }
    clear_bytes(controller->request_text + write_offset, controller->request_text_used - write_offset);
    controller->request_text_used = write_offset;
    controller->request_text_wasted = 0;
    ++controller->compactions;
    return true;
}

// Room for `bytes` more request text, compacting the bank when only erased requests are in the way.
bool reserve_request_text(MessageComposerController* controller, u32 bytes) noexcept {
    const u32 capacity = controller->request_text_capacity;
    return bytes <= capacity - (controller->request_text_used - controller->request_text_wasted) &&
           (bytes <= capacity - controller->request_text_used || compact_requests(controller));
}

void erase_request(MessageComposerController* controller, MessageComposerRequest* request) noexcept {
    clear_bytes(controller->request_text + request->text_offset, request_storage_bytes(*request));
    controller->request_text_wasted += request_storage_bytes(*request);
    reset_value<MessageComposerRequest>(request);
    if (controller->request_count != 0) {
        --controller->request_count;
    }
    if (controller->request_count == 0) {
        clear_bytes(controller->request_text, controller->request_text_used);
        controller->request_text_used = 0;
        controller->request_text_wasted = 0;
    }
}

// A send that will not be delivered: its local row and its request go.
MessageComposerControllerResult drop_request(MessageComposerController* controller,
                                             MessageComposerRequest* request) noexcept {
    const u64 nonce = request->nonce;
    const MessageTimelineApplyResult removed = message_timeline_remove_local(controller->timeline, nonce);
    if (!removed.ok()) return controller_error(MessageComposerControllerError::delivery);
    erase_request(controller, request);
    return {removed.invalidation, nonce, MessageComposerControllerError::none, true};
}

// The transport's answer (or failure, status 0) for a send: its phase, deadline and local row.
MessageComposerControllerResult observe_transport(MessageComposerController* controller,
    MessageComposerRequest* request, u16 http_status, MessageSendHttpDisposition disposition, u64 now_monotonic_ms,
    u64 retry_at_ms) noexcept {
    const bool retry = disposition == MessageSendHttpDisposition::retry_wait;
    const bool failed = disposition == MessageSendHttpDisposition::terminal_failure;
    if (retry && retry_at_ms && retry_at_ms < now_monotonic_ms)
        return controller_error(MessageComposerControllerError::delivery);
    MessageTimelineInvalidation invalidation{};
    // After a Gateway echo the send has no local row.
    if ((failed || request->phase == MessageComposerRequestPhase::failed) && !request->message_id &&
        !show_delivery(controller, request->nonce,
            failed ? MessageDeliveryState::failed : MessageDeliveryState::pending, &invalidation))
        return controller_error(MessageComposerControllerError::delivery);
    if (controller->inflight_nonce == request->nonce) controller->inflight_nonce = 0;
    request->http_status = http_status;
    if (retry) {
        request->phase = MessageComposerRequestPhase::retry_wait;
        request->retry_at_ms = retry_at_ms;
        request->deadline_ms = deadline_after(retry_at_ms ? retry_at_ms : now_monotonic_ms, kMessageSendTimeoutMs);
    } else {
        request->phase = failed ? MessageComposerRequestPhase::failed : MessageComposerRequestPhase::awaiting_gateway;
        request->retry_at_ms = 0;
        request->http_observed = true;
        request->http_at_ms = now_monotonic_ms;
        // A failed send waits for the user's retry or discard, not for a second failure by timeout.
        if (failed) request->deadline_ms = 0;
        else if (!request->deadline_ms) request->deadline_ms = deadline_after(now_monotonic_ms, kMessageSendTimeoutMs);
        if (request->message_id) finish_send(request);
    }
    return {invalidation, request->nonce, MessageComposerControllerError::none, invalidation.count != 0};
}

void advance_reply_revision(MessageComposerController* controller) noexcept {
    if (!++controller->reply_revision) ++controller->reply_revision;
}
void clear_reply(MessageComposerController* controller) noexcept {
    controller->reply_message_id = 0;
    controller->mention_reply_author = true;
    advance_reply_revision(controller);
}

bool reply_snapshot_matches(const MessageComposerController& controller,
                            const MessageComposerReplySnapshot& snapshot) noexcept {
    return snapshot.channel_id == controller.composer->channel_id &&
        snapshot.message_id == controller.reply_message_id &&
        snapshot.revision == controller.reply_revision &&
        snapshot.mention_reply_author == controller.mention_reply_author;
}

MessageComposerControllerResult save_active_draft(MessageComposerController* controller) noexcept {
    MessageComposer& composer = *controller->composer;
    if (composer.channel_id == 0) {
        return MessageComposerControllerResult{};
    }
    const MessageDraftStoreResult saved = message_draft_store_save(
        controller->drafts, MessageDraftInput{composer.channel_id, message_composer_text(composer),
            composer.anchor, composer.caret, controller->reply_message_id, controller->mention_reply_author});
    if (!saved.ok()) {
        return controller_error(MessageComposerControllerError::draft);
    }
    return MessageComposerControllerResult{{}, 0, MessageComposerControllerError::none, saved.changed};
}

} // namespace

bool message_composer_controller_initialize(MessageComposerController* controller,
                                            MessageComposer* composer, MessageDraftStore* drafts,
                                            MessageTimeline* timeline, Slice<u8> request_text) noexcept {
    reset_value<MessageComposerController>(controller);
    controller->mention_reply_author = true;
    controller->composer = composer;
    controller->drafts = drafts;
    controller->timeline = timeline;
    controller->request_text = request_text.data;
    controller->request_text_capacity = request_text.count;
    controller->reply_revision = 1;
    return true;
}

MessageComposerControllerResult message_composer_controller_commit_draft(
    MessageComposerController* controller) noexcept {
    return save_active_draft(controller);
}

MessageComposerControllerResult message_composer_controller_select_channel(
    MessageComposerController* controller, u64 channel_id) noexcept {
    if (controller->composer->channel_id == channel_id) {
        return MessageComposerControllerResult{};
    }
    const MessageComposerControllerResult saved = save_active_draft(controller);
    if (!saved.ok()) {
        return saved;
    }
    if (channel_id == 0) {
        message_composer_reset(controller->composer, 0, false);
        controller->reply_message_id = 0;
        controller->mention_reply_author = true;
    } else {
        MessageDraftSnapshot draft{};
        if (message_draft_store_snapshot(*controller->drafts, channel_id, &draft)) {
            if (!message_composer_restore(controller->composer, channel_id, draft.text, draft.anchor,
                                          draft.caret)) {
                return controller_error(MessageComposerControllerError::draft);
            }
            controller->reply_message_id = draft.reply_message_id;
            controller->mention_reply_author = !draft.reply_message_id || draft.mention_reply_author;
        } else if (message_draft_store_find(*controller->drafts, channel_id).error !=
                   MessageDraftStoreError::not_found) {
            return controller_error(MessageComposerControllerError::draft);
        } else {
            message_composer_reset(controller->composer, channel_id, false);
            controller->reply_message_id = 0;
            controller->mention_reply_author = true;
        }
    }
    advance_reply_revision(controller);
    return MessageComposerControllerResult{{}, 0, MessageComposerControllerError::none, true};
}

MessageComposerControllerResult message_composer_controller_set_reply(
    MessageComposerController* controller, u64 reply_message_id, bool mention_reply_author) noexcept {
    if (!controller->composer->channel_id)
        return controller_error(MessageComposerControllerError::invalid_input);
    mention_reply_author = !reply_message_id || mention_reply_author;
    const auto& composer = *controller->composer;
    const auto saved = message_draft_store_save(controller->drafts,
        {composer.channel_id, message_composer_text(composer), composer.anchor, composer.caret,
            reply_message_id, mention_reply_author});
    if (!saved.ok()) return controller_error(MessageComposerControllerError::draft);
    const bool changed = controller->reply_message_id != reply_message_id ||
        controller->mention_reply_author != mention_reply_author;
    controller->reply_message_id = reply_message_id;
    controller->mention_reply_author = mention_reply_author;
    if (changed) advance_reply_revision(controller);
    return {{}, 0, MessageComposerControllerError::none, changed || saved.changed};
}

bool message_composer_controller_reply_snapshot(const MessageComposerController& controller,
    MessageComposerReplySnapshot* snapshot) noexcept {
    reset_value(snapshot);
    if (!controller.composer->channel_id) return false;
    *snapshot = {controller.composer->channel_id, controller.reply_message_id,
        controller.reply_revision, controller.mention_reply_author};
    return true;
}

MessageComposerControllerResult message_composer_controller_clear_reply(
    MessageComposerController* controller, u64 channel_id, u64 reply_message_id) noexcept {
    if (!channel_id || !reply_message_id)
        return controller_error(MessageComposerControllerError::invalid_input);
    const auto cleared = message_draft_store_clear_reply(controller->drafts, channel_id, reply_message_id);
    if (!cleared.ok()) return controller_error(MessageComposerControllerError::draft);
    bool changed = cleared.changed;
    if (controller->composer->channel_id == channel_id && controller->reply_message_id == reply_message_id) {
        clear_reply(controller);
        changed = true;
    }
    for (auto& request : controller->requests) {
        if (!request.occupied || request.channel_id != channel_id || request.reply_message_id != reply_message_id ||
            request.reply_unavailable || request.phase == MessageComposerRequestPhase::confirmed) continue;
        request.reply_unavailable = true;
        changed = true;
    }
    return {{}, 0, MessageComposerControllerError::none, changed};
}

namespace {
// detached: a separate source with its own explicit reply target; the active
// draft's reply is neither required nor consumed. silent forces
// SUPPRESS_NOTIFICATIONS.
MessageComposerControllerResult queue_send(
    MessageComposerController* controller, bool channel_allows_send, u64 author_id, u64 now_unix_ms,
    u64 now_monotonic_ms, u64 reply_message_id, ConstSlice<UploadedAttachment> attachments,
    const ConstSlice<u64>& attachment_sizes, MessageComposer* source, ConstSlice<u64> sticker_ids,
    bool mention_reply_author, const MessageComposerReplySnapshot* reply_snapshot, bool detached,
    bool silent, bool suppress_embeds, bool tts = false) noexcept {
    auto* composer = source ? source : controller->composer;
    if ((source && attachments.count) || author_id == 0 || now_unix_ms == 0 || now_monotonic_ms == 0 ||
        (attachment_sizes.count && (!attachment_sizes.data || attachment_sizes.count != attachments.count)) ||
        sticker_ids.count > kMessageCreateMaximumStickerCount || (!sticker_ids.data && sticker_ids.count) ||
        // The composer gates the account's own limit; this is the longest any account may send.
        !message_composer_can_send(*composer, channel_allows_send,
            kMessageComposerPremiumMaximumCodepoints, attachments.count != 0 || sticker_ids.count != 0)) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    const bool active_source = composer == controller->composer;
    if (detached && (active_source || reply_snapshot))
        return controller_error(MessageComposerControllerError::invalid_input);
    // The active draft is the source of truth. A separate producer must capture it
    // first before it can consume a reply choice.
    if (!detached && ((active_source && (reply_message_id != controller->reply_message_id ||
            (reply_message_id && mention_reply_author != controller->mention_reply_author))) ||
        (reply_snapshot && (!reply_snapshot_matches(*controller, *reply_snapshot) ||
            reply_message_id != reply_snapshot->message_id ||
            (reply_message_id && mention_reply_author != reply_snapshot->mention_reply_author))) ||
        (!active_source && reply_message_id && (!reply_snapshot || composer->channel_id != reply_snapshot->channel_id ||
            reply_message_id != reply_snapshot->message_id || mention_reply_author != reply_snapshot->mention_reply_author))))
        return controller_error(MessageComposerControllerError::invalid_input);
    u64 retained_stickers[kMessageCreateMaximumStickerCount]{};
    for (u32 i = 0; i < sticker_ids.count; ++i) {
        if (!sticker_ids[i]) return controller_error(MessageComposerControllerError::invalid_input);
        for (u32 j = 0; j < i; ++j)
            if (sticker_ids[i] == retained_stickers[j])
                return controller_error(MessageComposerControllerError::invalid_input);
        retained_stickers[i] = sticker_ids[i];
    }
    const u32 attachment_bytes = attachments.count ? message_attachment_storage_bytes(attachments, attachment_sizes) : 0;
    if (attachments.count && !attachment_bytes)
        return controller_error(MessageComposerControllerError::invalid_input);
    // prepare_submit views borrow this bank; reject them as new send inputs
    // before compaction can invalidate a source pointer.
    if (overlaps_bank(controller, attachment_sizes.data, attachment_sizes.count * sizeof(u64)))
        return controller_error(MessageComposerControllerError::invalid_input);
    for (u32 i = 0; i < attachments.count; ++i) {
        const Utf8View strings[]{attachments[i].filename, attachments[i].uploaded_filename, attachments[i].description,
                                 attachments[i].waveform};
        for (const auto text : strings)
            if (overlaps_bank(controller, text.data, text.bytes))
                return controller_error(MessageComposerControllerError::invalid_input);
    }
    MessageComposerRequest* const request = empty_request(controller);
    Utf8View content = message_composer_text(*composer);
    // A leading "@silent" is stripped and sent as SUPPRESS_NOTIFICATIONS.
    const bool suppress_notifications = message_silent_prefix(content, &content) || silent;
    if (suppress_notifications && !content.bytes && !attachments.count && !sticker_ids.count)
        return controller_error(MessageComposerControllerError::invalid_input);
    if (overlaps_bank(controller, content.data, content.bytes))
        return controller_error(MessageComposerControllerError::invalid_input);
    if (!request) {
        return controller_error(MessageComposerControllerError::request_capacity);
    }
    const u32 payload_bytes = content.bytes + attachment_bytes;
    const u32 storage_bytes = payload_bytes ? payload_bytes : 1;
    if (!reserve_request_text(controller, storage_bytes))
        return controller_error(MessageComposerControllerError::text_capacity);
    const Utf8View display_content = !content.bytes && sticker_ids.count ? kStickerPlaceholder : content;
    if (!active_source && !detached && reply_message_id) {
        const auto saved = save_active_draft(controller);
        if (!saved.ok()) return saved;
    }
    MessageTimelineInvalidation invalidation{};
    const u64 nonce = attachments.count && controller->timeline->rich_store ?
        begin_attachment_send(controller, author_id, display_content, now_unix_ms, attachments, attachment_sizes,
            &invalidation) :
        begin_send(controller, composer->channel_id, author_id, display_content, now_unix_ms, &invalidation);
    if (!nonce) return controller_error(MessageComposerControllerError::delivery);
    // Best effort: the send is committed; an unquoted preview only loses its header early.
    if (reply_message_id)
        message_timeline_set_local_reply(controller->timeline, nonce, reply_message_id);
    if (!++controller->request_sequence) ++controller->request_sequence;
    *request = MessageComposerRequest{
        nonce,
        composer->channel_id,
        reply_message_id,
        0,
        controller->request_text_used,
        content.bytes,
        controller->request_sequence,
        0,
        MessageComposerRequestPhase::queued,
        true,
        attachment_bytes,
        MessageSendConfirmation::none,
        author_id,
        now_unix_ms,
    };
    request->sticker_count = static_cast<u8>(sticker_ids.count);
    request->mention_reply_author = reply_message_id != 0 && mention_reply_author;
    request->suppress_notifications = suppress_notifications;
    request->suppress_embeds = suppress_embeds;
    request->tts = tts;
    request->deadline_ms = deadline_after(now_monotonic_ms, kMessageSendTimeoutMs);
    request->started_at_ms = now_monotonic_ms;
    for (u32 i = 0; i < sticker_ids.count; ++i) request->sticker_ids[i] = retained_stickers[i];
    copy_bytes(controller->request_text + controller->request_text_used,
               reinterpret_cast<const u8*>(content.data), content.bytes);
    if (!payload_bytes) controller->request_text[controller->request_text_used] = 0;
    if (attachment_bytes) {
        // Already validated and capacity-checked before the local row went in.
        message_attachment_storage_write(attachments,
            {controller->request_text + controller->request_text_used + content.bytes, attachment_bytes}, attachment_sizes);
    }
    controller->request_text_used += storage_bytes;
    ++controller->request_count;
    ++controller->queued;
    const u64 channel_id = composer->channel_id;
    const bool focused = composer->focused;
    message_composer_clear(composer);
    composer->channel_id = channel_id;
    composer->focused = focused;
    // The request now lives in the request bank. The validated
    // store makes this deletion idempotent, so it must not report a send
    // failure after the send was committed.
    if (active_source) {
        message_draft_store_delete(controller->drafts, channel_id);
        clear_reply(controller);
    } else if (reply_message_id && !detached) {
        message_draft_store_clear_reply(controller->drafts, channel_id, reply_message_id);
        clear_reply(controller);
    }
    return MessageComposerControllerResult{invalidation, nonce, MessageComposerControllerError::none, true};
}
} // namespace

MessageComposerControllerResult message_composer_controller_queue_send(
    MessageComposerController* controller, bool channel_allows_send, u64 author_id, u64 now_unix_ms,
    u64 now_monotonic_ms, u64 reply_message_id, const ConstSlice<UploadedAttachment>& attachments,
    const ConstSlice<u64>& attachment_sizes, MessageComposer* source, const ConstSlice<u64>& sticker_ids,
    bool mention_reply_author, const MessageComposerReplySnapshot* reply_snapshot, bool suppress_embeds,
    bool tts) noexcept {
    return queue_send(controller, channel_allows_send, author_id, now_unix_ms, now_monotonic_ms, reply_message_id,
                      attachments, attachment_sizes, source, sticker_ids, mention_reply_author, reply_snapshot, false,
                      false, suppress_embeds, tts);
}

MessageComposerControllerResult message_composer_controller_queue_text(
    MessageComposerController* controller, MessageComposer* source, u64 author_id, u64 now_unix_ms,
    u64 now_monotonic_ms, u64 reply_message_id, bool mention_reply_author, bool silent, bool suppress_embeds) noexcept {
    if (controller && source == controller->composer)
        return controller_error(MessageComposerControllerError::invalid_input);
    return queue_send(controller, true, author_id, now_unix_ms, now_monotonic_ms, reply_message_id, {}, {}, source,
                      {}, reply_message_id != 0 && mention_reply_author, nullptr, true, silent, suppress_embeds);
}

namespace {
// 0 none, 1 @everyone, 2 @here: the first mention outside code spans.
u32 first_global_mention(Utf8View content) noexcept {
    constexpr Utf8View everyone = utf8_literal("@everyone"), here = utf8_literal("@here");
    for (u32 index = 0; content.data && index < content.bytes;) {
        const char value = content.data[index];
        if (value == '\\') {
            index += 2;
            continue;
        }
        if (value == '`') {
            u32 run = 0;
            while (index + run < content.bytes && content.data[index + run] == '`')
                ++run;
            // A code span closes on the next run of the same length.
            u32 close = index + run;
            bool closed = false;
            while (close < content.bytes) {
                if (content.data[close] != '`') {
                    ++close;
                    continue;
                }
                u32 length = 0;
                while (close + length < content.bytes && content.data[close + length] == '`')
                    ++length;
                if (length == run) {
                    closed = true;
                    break;
                }
                close += length;
            }
            index = closed ? close + run : index + run;
            continue;
        }
        if (value == '@') {
            const u32 remaining = content.bytes - index;
            if (remaining >= everyone.bytes && bytes_equal(content.data + index, everyone.data, everyone.bytes))
                return 1;
            if (remaining >= here.bytes && bytes_equal(content.data + index, here.data, here.bytes))
                return 2;
        }
        ++index;
    }
    return 0;
}
} // namespace

u32 message_mention_warning_round(u32 count) noexcept {
    u32 scale = 1;
    while (count / scale >= 10)
        scale *= 10;
    return count / scale * scale;
}

MessageMentionWarning message_mention_warning_evaluate(const MessageMentionWarningInput& input) noexcept {
    MessageMentionWarning warning{};
    if (!input.guild_channel || !input.can_mention_everyone)
        return warning;
    const u32 mention = first_global_mention(input.content);
    if (!mention)
        return warning;
    const u32 people = input.place != MessageMentionWarningPlace::channel ? input.thread_member_count
                       : mention == 1                                    ? input.member_count
                                                                         : input.online_count;
    if (people <= kMessageMentionWarningThreshold)
        return warning;
    warning.required = true;
    warning.here = mention == 2;
    warning.count = message_mention_warning_round(people);
    return warning;
}

u32 message_mention_warning_body(const MessageMentionWarning& warning, MessageMentionWarningPlace place,
                                 Slice<char> output) noexcept {
    if (!warning.required)
        return 0;
    char digits[16];
    TextWriter writer{output};
    writer.add("By using ");
    writer.add(warning.here ? utf8_literal("@here") : utf8_literal("@everyone"));
    writer.add(", you are about to mention ");
    writer.add(digits, decimal_write_grouped(digits, warning.count));
    writer.add(place == MessageMentionWarningPlace::thread       ? utf8_literal("+ people in this thread.")
               : place == MessageMentionWarningPlace::forum_post ? utf8_literal("+ people in this post.")
                                                                 : utf8_literal("+ people."));
    writer.add(" Are you sure?");
    return writer.finish();
}

MessageComposerControllerResult message_composer_controller_queue_forward(
    MessageComposerController* controller, u64 destination_channel_id, Utf8View caption,
    MessageForwardReference source, u64 author_id, u64 now_unix_ms,
    u64 now_monotonic_ms) noexcept {
    if (!destination_channel_id || !author_id || !now_unix_ms ||
        !now_monotonic_ms || !message_forward_reference_valid(source) ||
        (!caption.data && caption.bytes) || caption.bytes > kMessageComposerMaximumBytes)
        return controller_error(MessageComposerControllerError::invalid_input);
    const auto validation = utf8_validate(caption);
    if (!validation.valid || validation.codepoints > kMessageComposerDefaultMaximumCodepoints)
        return controller_error(MessageComposerControllerError::invalid_input);
    // Compaction must not invalidate a caption borrowed from an older submit.
    if (overlaps_bank(controller, caption.data, caption.bytes))
        return controller_error(MessageComposerControllerError::invalid_input);
    auto* request = empty_request(controller);
    if (!request) return controller_error(MessageComposerControllerError::request_capacity);
    const u32 storage_bytes = caption.bytes ? caption.bytes : 1;
    if (!reserve_request_text(controller, storage_bytes))
        return controller_error(MessageComposerControllerError::text_capacity);
    const u64 nonce = next_nonce(controller, now_unix_ms);
    if (!nonce) return controller_error(MessageComposerControllerError::delivery);
    if (!++controller->request_sequence) ++controller->request_sequence;
    reset_value(request);
    request->nonce = nonce;
    request->channel_id = destination_channel_id;
    request->text_offset = controller->request_text_used;
    request->text_bytes = caption.bytes;
    request->sequence = controller->request_sequence;
    request->phase = MessageComposerRequestPhase::queued;
    request->occupied = true;
    request->author_id = author_id;
    request->created_at_ms = now_unix_ms;
    request->forward_reference = source;
    request->deadline_ms = deadline_after(now_monotonic_ms, kMessageSendTimeoutMs);
    request->started_at_ms = now_monotonic_ms;
    copy_bytes(controller->request_text + request->text_offset, caption.data, caption.bytes);
    if (!caption.bytes) controller->request_text[request->text_offset] = 0;
    controller->request_text_used += storage_bytes;
    ++controller->request_count;
    ++controller->queued;
    return {{}, nonce, MessageComposerControllerError::none, true};
}

MessageComposerControllerResult message_composer_controller_cancel_unsent(
    MessageComposerController* controller, u64 nonce) noexcept {
    if (!nonce)
        return controller_error(MessageComposerControllerError::invalid_input);
    auto* request = find_request(controller, nonce);
    if (!request || (request->phase != MessageComposerRequestPhase::queued &&
        request->phase != MessageComposerRequestPhase::retry_wait))
        return controller_error(MessageComposerControllerError::not_found);
    if (controller->inflight_nonce == nonce)
        return controller_error(MessageComposerControllerError::busy);
    // An echoed send was delivered whatever its answer says.
    if (request->message_id) return controller_error(MessageComposerControllerError::delivery);
    return drop_request(controller, request);
}

MessageComposerControllerResult message_composer_controller_prepare_submit(
    MessageComposerController* controller, u64 now_monotonic_ms, MessageComposerSubmit* submit) noexcept {
    const auto clear_submit = [submit]() noexcept {
        reset_value(&submit->content);
        submit->nonce = submit->channel_id = submit->reply_message_id = 0;
        submit->attachment_count = 0;
        submit->sticker_count = 0;
        submit->mention_reply_author = false;
        submit->suppress_notifications = false;
        submit->suppress_embeds = false;
        submit->tts = false;
        reset_value(&submit->forward_reference);
    };
    clear_submit();
    if (now_monotonic_ms == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    if (controller->inflight_nonce != 0) {
        return MessageComposerControllerResult{
            {}, controller->inflight_nonce, MessageComposerControllerError::busy, false};
    }
    MessageComposerRequest* selected = nullptr;
    for (u32 index = 0; index < kMessageComposerRequestCapacity; ++index) {
        MessageComposerRequest& request = controller->requests[index];
        const bool ready =
            request.occupied && (request.phase == MessageComposerRequestPhase::queued ||
                                 (request.phase == MessageComposerRequestPhase::retry_wait &&
                                  request.retry_at_ms != 0 && now_monotonic_ms >= request.retry_at_ms));
        if (ready && (!selected || request.sequence < selected->sequence)) {
            selected = &request;
        }
    }
    if (!selected) {
        return MessageComposerControllerResult{{}, 0, MessageComposerControllerError::not_found, false};
    }
    if (selected->reply_unavailable) {
        const auto failed = message_composer_controller_submit_failed(controller, selected->nonce, now_monotonic_ms);
        if (!failed.ok()) return failed;
        return {failed.invalidation, selected->nonce, MessageComposerControllerError::reply_unavailable, failed.changed};
    }
    if (selected->text_offset > controller->request_text_used ||
        request_storage_bytes(*selected) > controller->request_text_used - selected->text_offset ||
        selected->sticker_count > kMessageCreateMaximumStickerCount) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    submit->content = {reinterpret_cast<const char*>(controller->request_text + selected->text_offset), selected->text_bytes};
    submit->nonce = selected->nonce;
    submit->channel_id = selected->channel_id;
    submit->reply_message_id = selected->reply_message_id;
    submit->forward_reference = selected->forward_reference;
    submit->mention_reply_author = selected->reply_message_id != 0 && selected->mention_reply_author;
    submit->suppress_notifications = selected->suppress_notifications;
    submit->suppress_embeds = selected->suppress_embeds;
    submit->tts = selected->tts;
    submit->sticker_count = selected->sticker_count;
    for (u32 i = 0; i < selected->sticker_count; ++i) submit->sticker_ids[i] = selected->sticker_ids[i];
    if (selected->attachment_bytes && !message_attachment_storage_read(
        {controller->request_text + selected->text_offset + selected->text_bytes, selected->attachment_bytes},
        {submit->attachments, kAttachmentUploadMaximumCount}, &submit->attachment_count)) {
        clear_submit();
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    return MessageComposerControllerResult{
        {}, selected->nonce, MessageComposerControllerError::none, false};
}

MessageComposerControllerResult message_composer_controller_mark_submitted(
    MessageComposerController* controller, u64 nonce) noexcept {
    if (nonce == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    if (controller->inflight_nonce != 0) {
        return controller_error(MessageComposerControllerError::busy);
    }
    MessageComposerRequest* const request = find_request(controller, nonce);
    if (!request || (request->phase != MessageComposerRequestPhase::queued &&
                     request->phase != MessageComposerRequestPhase::retry_wait)) {
        return controller_error(MessageComposerControllerError::not_found);
    }
    if (request->reply_unavailable)
        return controller_error(MessageComposerControllerError::reply_unavailable);
    request->phase = MessageComposerRequestPhase::submitting;
    request->retry_at_ms = 0;
    controller->inflight_nonce = nonce;
    return MessageComposerControllerResult{{}, nonce, MessageComposerControllerError::none, true};
}

MessageComposerControllerResult message_composer_controller_submit_failed(
    MessageComposerController* controller, u64 nonce, u64 now_monotonic_ms) noexcept {
    if (nonce == 0 || now_monotonic_ms == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    MessageComposerRequest* const request = find_request(controller, nonce);
    if (delivery_completed(request)) {
        if (controller->inflight_nonce != nonce) return controller_error(MessageComposerControllerError::not_found);
        controller->inflight_nonce = 0;
        return MessageComposerControllerResult{{}, nonce, MessageComposerControllerError::none, false};
    }
    return observe_transport(controller, request, 0, MessageSendHttpDisposition::terminal_failure, now_monotonic_ms, 0);
}

MessageComposerControllerResult message_composer_controller_observe_http(
    MessageComposerController* controller, u16 http_status, MessageSendHttpDisposition disposition,
    u64 now_monotonic_ms, u64 retry_at_ms) noexcept {
    if (controller->inflight_nonce == 0 || now_monotonic_ms == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    const u64 nonce = controller->inflight_nonce;
    MessageComposerRequest* const request = find_request(controller, nonce);
    // Delivery may already have completed through history, or through a
    // Gateway echo followed by the send deadline. Consume the old
    // transport response without assigning it to a subsequent send.
    if (delivery_completed(request)) {
        controller->inflight_nonce = 0;
        return MessageComposerControllerResult{{}, nonce, MessageComposerControllerError::none, false};
    }
    if (request->phase != MessageComposerRequestPhase::submitting &&
        request->phase != MessageComposerRequestPhase::failed) {
        return controller_error(MessageComposerControllerError::not_found);
    }
    return observe_transport(controller, request, http_status, disposition, now_monotonic_ms, retry_at_ms);
}

MessageComposerControllerResult message_composer_controller_retry(MessageComposerController* controller,
                                                                  u64 nonce,
                                                                  u64 now_monotonic_ms) noexcept {
    if (nonce == 0 || now_monotonic_ms == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    MessageComposerRequest* const request = find_request(controller, nonce);
    if (!request || request->phase != MessageComposerRequestPhase::failed) {
        return controller_error(MessageComposerControllerError::not_found);
    }
    if (controller->inflight_nonce == nonce) {
        return controller_error(MessageComposerControllerError::busy);
    }
    if (request->reply_unavailable)
        return controller_error(MessageComposerControllerError::reply_unavailable);
    MessageTimelineInvalidation invalidation{};
    if (!show_delivery(controller, nonce, MessageDeliveryState::pending, &invalidation))
        return controller_error(MessageComposerControllerError::delivery);
    request->phase = MessageComposerRequestPhase::queued;
    request->http_status = 0;
    request->retry_at_ms = 0;
    request->http_observed = false;
    request->deadline_ms = deadline_after(now_monotonic_ms, kMessageSendTimeoutMs);
    return MessageComposerControllerResult{invalidation, nonce, MessageComposerControllerError::none, true};
}

MessageComposerControllerResult message_composer_controller_discard_failed(
    MessageComposerController* controller, u64 nonce) noexcept {
    if (nonce == 0) {
        return controller_error(MessageComposerControllerError::invalid_input);
    }
    MessageComposerRequest* const request = find_request(controller, nonce);
    if (!request || request->phase != MessageComposerRequestPhase::failed ||
        controller->inflight_nonce == nonce) {
        return controller_error(MessageComposerControllerError::not_found);
    }
    return drop_request(controller, request);
}

MessageComposerControllerResult message_composer_controller_observe_response(MessageComposerController* controller,
    u64 nonce, const GatewayMessageEvent& message, u64 active_channel_id) noexcept {
    if (!nonce)
        return controller_error(MessageComposerControllerError::invalid_input);
    auto* request = find_request(controller, nonce);
    // Gateway completion, including a subsequent edit/delete, wins over an
    // older POST response. Do not recreate a message from that stale body.
    if (delivery_completed(request))
        return MessageComposerControllerResult{{}, nonce, MessageComposerControllerError::none, false};
    if (request->phase != MessageComposerRequestPhase::awaiting_gateway || !message.id ||
        message.channel_id != request->channel_id || message.author_id != request->author_id ||
        (message.nonce && message.nonce != nonce) ||
        !message_reconcile_validate_create(controller->timeline->store, message,
            MessageContentAvailability::available).ok())
        return controller_error(MessageComposerControllerError::invalid_input);
    MessageTimelineInvalidation invalidation{};
    if (active_channel_id == message.channel_id) {
        const auto applied = message_timeline_apply_created(controller->timeline, message);
        if (!applied.ok()) return controller_error(MessageComposerControllerError::delivery);
        invalidation = applied.invalidation;
    }
    const MessageTimelineApplyResult removed = message_timeline_remove_local(controller->timeline, nonce);
    if (!removed.ok()) return controller_error(MessageComposerControllerError::delivery);
    request->confirmation = MessageSendConfirmation::response;
    finish_send(request);
    // The local removal and server-confirmed insertion can change different
    // indices; invalidate the resulting loaded list as one commit.
    if (removed.invalidation.count) invalidation = {0, controller->timeline->store->count, true, true};
    return MessageComposerControllerResult{invalidation, nonce, MessageComposerControllerError::none, true};
}

bool message_composer_controller_observe_history(MessageComposerController* controller,
    ConstSlice<GatewayMessageEvent> messages, bool* changed) noexcept {
    *changed = false;
    if (!messages.data && messages.count) return false;
    constexpr u64 required = gateway_message_field_id | gateway_message_field_channel_id |
        gateway_message_field_author_id | gateway_message_field_nonce;
    for (u32 i = 0; i < messages.count; ++i) {
        const auto& message = messages[i];
        if ((message.fields & required) != required || !message.id || !message.nonce) continue;
        auto* request = find_request(controller, message.nonce);
        if (delivery_completed(request) || request->channel_id != message.channel_id ||
            request->author_id != message.author_id) continue;
        // A Gateway echo of another message holds this nonce.
        if ((request->message_id && request->message_id != message.id) ||
            !message_timeline_remove_local(controller->timeline, message.nonce).ok()) return false;
        request->confirmation = MessageSendConfirmation::history;
        finish_send(request);
        *changed = true;
    }
    return true;
}

bool message_composer_controller_restore_local(MessageComposerController* controller, u64 channel_id, bool* changed) noexcept {
    *changed = false;
    if (!controller->timeline->list) return false;
    if (!channel_id || !controller->request_count || !controller->timeline->follow_bottom) return true;
    const MessageComposerRequest* selected[kMessageComposerRequestCapacity]{};
    u32 count = 0;
    for (const auto& request : controller->requests) {
        // An echoed send has its server row; a delivered one is no longer local.
        if (!request.occupied || request.channel_id != channel_id || request.message_id ||
            request.phase == MessageComposerRequestPhase::confirmed) continue;
        u32 at = count;
        while (at && selected[at - 1]->sequence > request.sequence) {
            selected[at] = selected[at - 1]; --at;
        }
        selected[at] = &request; ++count;
    }
    const auto& store = *controller->timeline->store;
    const u32 capacity = minimum(store.capacity, controller->timeline->list->capacity);
    u32 first = count > capacity ? count - capacity : 0;
    u64 text_bytes = 0;
    for (u32 i = first; i < count; ++i) text_bytes += selected[i]->text_bytes;
    while (first < count && text_bytes > store.text_capacity) text_bytes -= selected[first++]->text_bytes;
    for (u32 i = first; i < count; ++i) {
        const auto& request = *selected[i];
        const auto found = message_store_find(store, request.nonce);
        if (found.ok()) {
            const auto* record = message_store_resolve(store, found.handle);
            if (!record || record->channel_id != channel_id || record->delivery == MessageDeliveryState::authoritative) return false;
            MessageTimelineInvalidation invalidation{};
            if (!message_timeline_set_delivery(controller->timeline, request.nonce,
                request.phase == MessageComposerRequestPhase::failed ? MessageDeliveryState::failed :
                    MessageDeliveryState::pending, &invalidation)) return false;
            *changed = *changed || invalidation.count != 0;
        } else if (found.error != MessageStoreError::not_found || !restore_request(controller, request)) return false;
        else *changed = true;
    }
    return true;
}

MessageComposerControllerResult message_composer_controller_observe_gateway(MessageComposerController* controller,
    u64 nonce, u64 channel_id, u64 author_id, u64 message_id, u64 now_monotonic_ms) noexcept {
    if (!channel_id || !author_id || !message_id || !now_monotonic_ms)
        return controller_error(MessageComposerControllerError::invalid_input);
    MessageComposerRequest* const request = find_request(controller, nonce);
    if (delivery_completed(request) || request->channel_id != channel_id || request->author_id != author_id ||
        request->message_id)
        return MessageComposerControllerResult{{}, nonce, MessageComposerControllerError::none, false};
    const MessageTimelineApplyResult removed = message_timeline_remove_local(controller->timeline, nonce);
    if (!removed.ok()) return controller_error(MessageComposerControllerError::delivery);
    request->message_id = message_id;
    request->gateway_at_ms = now_monotonic_ms;
    if (request->http_observed) finish_send(request);
    return {removed.invalidation, nonce, MessageComposerControllerError::none, removed.invalidation.count != 0};
}

bool message_composer_controller_tick(MessageComposerController* controller, u64 now_monotonic_ms,
                                      bool* changed) noexcept {
    *changed = false;
    if (!now_monotonic_ms) return false;
    for (auto& request : controller->requests) {
        if (!request.deadline_ms || now_monotonic_ms < request.deadline_ms) continue;
        if (request.message_id) {
            finish_send(&request);
            continue;
        }
        MessageTimelineInvalidation invalidation{};
        if (!show_delivery(controller, request.nonce, MessageDeliveryState::failed, &invalidation)) return false;
        *changed = *changed || invalidation.count != 0;
        // The send stays for the user's retry or discard, without a deadline.
        request.phase = MessageComposerRequestPhase::failed;
        request.retry_at_ms = 0;
        request.deadline_ms = 0;
        request.expired = true;
    }
    return true;
}

u64 message_composer_controller_next_wake_at(const MessageComposerController& controller) noexcept {
    u64 wake_at = 0;
    // Only a rate-limited send has a retry time; a free slot has neither time.
    for (const MessageComposerRequest& request : controller.requests)
        wake_at = earliest_deadline(earliest_deadline(wake_at, request.retry_at_ms), request.deadline_ms);
    return wake_at;
}

bool message_composer_controller_take_completion(MessageComposerController* controller,
                                                 MessageSendCompletion* completion) noexcept {
    for (MessageComposerRequest& request : controller->requests) {
        if (!request.expired && request.phase != MessageComposerRequestPhase::confirmed) continue;
        // An expiry reports no Gateway echo or REST confirmation: the send had neither at its deadline.
        const bool expired = request.expired, gateway = request.message_id && !expired;
        *completion = {request.nonce, request.channel_id,
            request.http_observed ? elapsed(request.started_at_ms, request.http_at_ms) : 0,
            gateway ? elapsed(request.started_at_ms, request.gateway_at_ms) : 0, request.http_status,
            expired ? MessageSendCompletionKind::expired : MessageSendCompletionKind::accepted,
            request.http_observed, gateway, !expired && request.confirmation == MessageSendConfirmation::history,
            !expired && request.confirmation == MessageSendConfirmation::response};
        if (expired) request.expired = false;
        else erase_request(controller, &request);
        return true;
    }
    return false;
}

} // namespace maicord
