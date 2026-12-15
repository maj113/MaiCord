#include "maicord/app/chat/messages/timeline.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/chat/messages/event_scratch.hpp"
#include "maicord/model/chat/message_rich_store.hpp"

namespace maicord {

// The decode arrays of every message event the UI thread applies (message_timeline_apply and the event pump). The
// pump's decoded message is last read before the inactive-channel observer's snapshot cache applies into them again.
MessageEventScratch g_message_event_scratch;

namespace {

MessageTimelineApplyResult timeline_error(MessageTimelineError error) noexcept {
    MessageTimelineApplyResult result{};
    result.error = error;
    return result;
}

// A call that the timeline refused before it changed a row. `validation` is the validate_timeline result.
MessageTimelineApplyResult reject_input(MessageTimelineError validation) noexcept {
    return timeline_error(validation != MessageTimelineError::none ? validation : MessageTimelineError::invalid_input);
}

// Drops the row at `index` of a message the store no longer holds: its rich record and its list item. An anchor on
// the row moves to the row that takes its place.
MessageTimelineError drop_row(MessageTimeline* timeline, UiScrollAnchor* anchor, u64 id, u32 index) noexcept {
    const bool removed_anchor = anchor->valid && anchor->index == index;
    if (timeline->rich_store && !message_rich_store_delete(timeline->rich_store, id))
        return MessageTimelineError::rich_store;
    if (!ui_variable_list_remove(timeline->list, index, 1, anchor))
        return MessageTimelineError::ui_mutation;
    if (removed_anchor && timeline->list->count != 0) {
        anchor->index = minimum(index, timeline->list->count - 1);
        anchor->within_item_units = 0;
        anchor->generation = timeline->list->generation;
        anchor->valid = true;
    }
    return MessageTimelineError::none;
}

// A deleted resident message a plugin keeps stays in the timeline as a tombstone; the row repaints in place.
bool retain_resident(MessageTimeline* timeline, const MessageRecord& record, MessageTimelineInvalidation* invalidation,
                     u32 order_index) noexcept {
    if (!timeline->retains) return false;
    const bool again = record.delivery == MessageDeliveryState::retained;
    if (!again && (!g_message_retain_query || record.delivery != MessageDeliveryState::authoritative ||
                   !g_message_retain_query(record.id) ||
                   !message_timeline_set_delivery(timeline, record.id, MessageDeliveryState::retained, invalidation)))
        return false;
    *invalidation = MessageTimelineInvalidation{order_index, 1, false, false};
    ++timeline->applied;
    return true;
}

MessageTimelineInvalidation structural_invalidation(u32 first, u32 old_count, u32 new_count,
                                                    bool scroll_changed) noexcept {
    const u32 end = maximum(old_count, new_count);
    return MessageTimelineInvalidation{
        first,
        first < end ? end - first : 1,
        true,
        scroll_changed,
    };
}

MessageTimelineError validate_timeline(MessageTimeline* timeline) noexcept {
    if (!timeline || !timeline->store || !timeline->list || !timeline->store->records ||
        !timeline->list->item_units || timeline->viewport_units == 0)
        return MessageTimelineError::invalid_input;
    return timeline->store->count == timeline->list->count ? MessageTimelineError::none
                                                           : MessageTimelineError::count_mismatch;
}

bool insertion_requires_eviction(const MessageTimeline& timeline, u32 content_bytes) noexcept {
    const MessageStore& store = *timeline.store;
    const u32 live_bytes = store.text_used - store.text_wasted;
    return timeline.list->count >= timeline.list->capacity || store.count >= store.capacity ||
           content_bytes > store.text_capacity - live_bytes;
}

bool update_requires_eviction(const MessageTimeline& timeline, const GatewayMessageEvent& message,
                              MessageHandle handle) noexcept {
    if ((message.fields & gateway_message_field_content) == 0) return false;
    const MessageStore& store = *timeline.store;
    const MessageRecord* record = message_store_resolve(store, handle);
    if (!record) return true;
    const u32 live_bytes = store.text_used - store.text_wasted;
    const u32 live_without_target = live_bytes - record->content_bytes;
    return message.content.bytes > store.text_capacity - live_without_target;
}

bool newer_than_resident(const MessageStore& store, u64 id) noexcept {
    if (store.count == 0) return false;
    const MessageHandle handle = message_store_ordered_handle(store, store.count - 1);
    const MessageRecord* record = message_store_resolve(store, handle);
    return record && id > record->id;
}

bool evict_resident_edge(MessageTimeline* timeline, UiScrollAnchor* anchor, u64 protected_id,
                         u32* first_changed) noexcept {
    if (timeline->list->count == 0) return false;
    const u32 last = timeline->list->count - 1;
    u32 removal_index = 0;
    if (!timeline->follow_bottom && anchor->valid) {
        const u32 distance_to_first = anchor->index;
        const u32 distance_to_last = last - minimum(anchor->index, last);
        removal_index = distance_to_last > distance_to_first ? last : 0;
    }
    MessageHandle handle = message_store_ordered_handle(*timeline->store, removal_index);
    const MessageRecord* record = message_store_resolve(*timeline->store, handle);
    if (!record) return false;
    if (record->id == protected_id) {
        if (last == 0) return false;
        removal_index = removal_index == 0 ? last : 0;
        handle = message_store_ordered_handle(*timeline->store, removal_index);
        record = message_store_resolve(*timeline->store, handle);
        if (!record || record->id == protected_id) return false;
    }
    const u64 id = record->id;
    if (!message_store_delete(timeline->store, id) ||
        drop_row(timeline, anchor, id, removal_index) != MessageTimelineError::none)
        return false;
    *first_changed = minimum(*first_changed, removal_index);
    ++timeline->evicted;
    return true;
}

__declspec(noinline) bool insert_local_attachments(
    MessageTimeline* timeline, const MessageInput& input, u32 revision,
    ConstSlice<GatewayMessageAttachment> attachments) noexcept {
    GatewayMessageEvent rich{};
    rich.id = input.id;
    rich.fields = gateway_message_field_attachments;
    rich.attachments = attachments;
    // A pending voice message keeps the voice presentation until it is confirmed.
    if (attachments.count == 1 && attachments[0].waveform.bytes && attachments[0].has_duration) {
        rich.fields |= gateway_message_field_flags;
        rich.flags = kGatewayMessageVoiceFlag;
    }
    return message_rich_store_apply(timeline->rich_store, input.id, revision, rich).ok();
}

// Fills an unknown same-channel reply quote from its resident target.
bool resolve_resident_reference(const MessageTimeline& timeline, u64 channel_id,
                                GatewayMessageReference* reference) noexcept {
    const auto target = message_store_find(*timeline.store, reference->message_id);
    const auto* referenced = target.ok() ? message_store_resolve(*timeline.store, target.handle) : nullptr;
    if (!referenced || referenced->channel_id != channel_id ||
        referenced->content_availability != MessageContentAvailability::available)
        return false;
    reference->author_id = referenced->author_id;
    reference->content = message_store_content(*timeline.store, target.handle);
    reference->state = GatewayMessageReferenceState::available;
    reference->message_type = static_cast<u8>(referenced->type < 256 ? referenced->type : 0);
    u8 content_flags = 0;
    if (referenced->flags & (1u << 13)) content_flags |= gateway_reference_voice_message;
    if (referenced->flags & (1u << 15)) content_flags |= gateway_reference_components_v2;
    if (const auto* rich = message_rich_store_find(*timeline.rich_store, referenced->id)) {
        if (rich->attachment_count) content_flags |= gateway_reference_attachments;
        if (rich->embed_count) content_flags |= gateway_reference_embeds;
        if (rich->sticker_count) content_flags |= gateway_reference_stickers;
        if (rich->interaction.id) content_flags |= gateway_reference_interaction;
        if (rich->voice_message) content_flags |= gateway_reference_voice_message;
        // A lone image/gifv link shows no text (its simple embed replaces it).
        const auto& embed = rich->embeds[0];
        const Utf8View url = message_rich_store_string(*timeline.rich_store, embed.url);
        if (rich->embed_count == 1 && !embed.title.bytes && !embed.description.bytes &&
            (embed.type == GatewayMessageEmbedType::image || embed.type == GatewayMessageEmbedType::gifv) &&
            utf8_equal(reference->content, url))
            reset_value(&reference->content);
        for (u32 i = 0; i < rich->component_count && !reference->content.bytes; ++i)
            if (rich->components[i].type == gateway_component_checkpoint_card) {
                reference->content = gateway_checkpoint_label(rich->components[i].style);
                content_flags |= gateway_reference_summary;
            }
    }
    reference->content_flags = content_flags;
    return true;
}
}

void message_timeline_settle_scroll(MessageTimeline* timeline, UiScrollAnchor* anchor, u64 previous_scroll) noexcept {
    if (timeline->follow_bottom) {
        message_timeline_restore_scroll(timeline, message_timeline_maximum_scroll(*timeline), true);
        return;
    }
    u64 restored = previous_scroll;
    if (anchor && anchor->valid && ui_variable_list_restore_anchor(*timeline->list, *anchor, &restored)) {
        message_timeline_restore_scroll(timeline, restored, false);
        return;
    }
    message_timeline_restore_scroll(timeline, previous_scroll, false);
}

UiScrollAnchor message_timeline_capture_anchor(const MessageTimeline& timeline) noexcept {
    return !timeline.follow_bottom && timeline.list
               ? ui_variable_list_capture_anchor(*timeline.list, timeline.scroll_units)
               : UiScrollAnchor{};
}

u64 message_timeline_maximum_scroll(const MessageTimeline& timeline) noexcept {
    if (!timeline.list || timeline.list->total_units <= timeline.viewport_units) return 0;
    return timeline.list->total_units - timeline.viewport_units;
}

const MessageRecord* message_timeline_authoritative_edge(const MessageStore& store, bool newest) noexcept {
    for (u32 i = 0; i < store.count; ++i) {
        const MessageRecord* record = message_store_ordered_record(store, newest ? store.count - 1 - i : i);
        if (record->delivery == MessageDeliveryState::authoritative) return record;
    }
    return nullptr;
}

bool message_timeline_initialize(MessageTimeline* timeline, MessageStore* store, UiVariableList* list,
                                 u32 default_item_units, u64 viewport_units, bool follow_bottom) noexcept {
    if (!timeline || !store || !list || !store->records || !list->item_units || !list->fenwick ||
        store->count != list->count || default_item_units == 0 ||
        default_item_units > kMaximumUiItemExtentUnits || viewport_units == 0)
        return false;
    reset_value<MessageTimeline>(timeline);
    timeline->store = store;
    timeline->list = list;
    timeline->default_item_units = default_item_units;
    timeline->viewport_units = viewport_units;
    timeline->follow_bottom = follow_bottom;
    if (follow_bottom) timeline->scroll_units = message_timeline_maximum_scroll(*timeline);
    return true;
}

bool message_timeline_bind_rich_store(MessageTimeline* timeline, MessageRichStore* rich_store) noexcept {
    if (!timeline || !timeline->store || !timeline->list || !rich_store || !rich_store->records ||
        !rich_store->order || !rich_store->text || rich_store->capacity < timeline->store->capacity ||
        rich_store->text_capacity < 2 || (rich_store->text_capacity & 1u) != 0)
        return false;
    timeline->rich_store = rich_store;
    return true;
}

bool message_timeline_reset(MessageTimeline* timeline) noexcept {
    if (!timeline || !timeline->store || !timeline->list || !timeline->store->records ||
        !timeline->store->order || !timeline->store->text || !timeline->list->item_units ||
        !timeline->list->fenwick || timeline->default_item_units == 0 || timeline->viewport_units == 0)
        return false;
    MessageStore* const store = timeline->store;
    Arena* const text_arena = store->text_arena;
    MessageRichStore* const rich_store = timeline->rich_store;
    UiVariableList* const list = timeline->list;
    const u32 record_capacity = store->capacity;
    const u32 text_capacity = store->text_capacity;
    const u32 list_capacity = list->capacity;
    const u32 default_item_units = timeline->default_item_units;
    const u64 viewport_units = timeline->viewport_units;
    const bool follow_bottom = timeline->follow_bottom;
    const u32 reset_generation = timeline->reset_generation + 1u;
    const bool retains = timeline->retains;
    if (!(text_arena ? message_store_initialize_growing(store, Slice<MessageRecord>{store->records, record_capacity},
                                                        Slice<u32>{store->order, record_capacity}, text_arena)
                     : message_store_initialize(store, Slice<MessageRecord>{store->records, record_capacity},
                                                Slice<u32>{store->order, record_capacity},
                                                Slice<u8>{store->text, text_capacity})) ||
        (rich_store && !message_rich_store_reset(rich_store)) ||
        !ui_variable_list_initialize(list, Slice<u32>{list->item_units, list_capacity},
                                     Slice<u64>{list->fenwick, list_capacity}, 0, default_item_units)) {
        return false;
    }
    if (!message_timeline_initialize(timeline, store, list, default_item_units, viewport_units,
                                     follow_bottom))
        return false;
    timeline->reset_generation = reset_generation;
    timeline->retains = retains;
    return !rich_store || message_timeline_bind_rich_store(timeline, rich_store);
}

bool message_timeline_set_viewport(MessageTimeline* timeline, u64 viewport_units) noexcept {
    if (!timeline || !timeline->list || viewport_units == 0) return false;
    timeline->viewport_units = viewport_units;
    return message_timeline_restore_scroll(timeline, timeline->scroll_units, timeline->follow_bottom);
}

bool message_timeline_set_scroll(MessageTimeline* timeline, u64 scroll_units, bool follow_bottom) noexcept {
    if (!timeline || !timeline->list || timeline->viewport_units == 0) return false;
    timeline->follow_bottom = follow_bottom;
    const u64 bottom = message_timeline_maximum_scroll(*timeline);
    timeline->scroll_units = follow_bottom ? bottom : minimum(scroll_units, bottom);
    return true;
}

bool message_timeline_restore_scroll(MessageTimeline* timeline, u64 scroll_units,
                                     bool follow_bottom) noexcept {
    if (!timeline) return false;
    const double previous = static_cast<double>(timeline->scroll_units);
    if (!message_timeline_set_scroll(timeline, scroll_units, follow_bottom)) return false;
    timeline->scroll_origin_units += static_cast<double>(timeline->scroll_units) - previous;
    return true;
}

bool message_timeline_scroll_by(MessageTimeline* timeline, i64 delta_units, u64 bottom_tolerance_units,
                                bool* changed) noexcept {
    *changed = false;
    if (!timeline || !timeline->list || timeline->viewport_units == 0) return false;
    const u64 previous = timeline->scroll_units;
    if (delta_units == 0) return true;
    u64 target = previous;
    if (delta_units < 0) {
        const u64 magnitude = static_cast<u64>(-(delta_units + 1)) + 1;
        target = magnitude > target ? 0 : target - magnitude;
    } else {
        const u64 magnitude = static_cast<u64>(delta_units);
        saturating_accumulate(target, magnitude);
    }
    if (!message_timeline_set_scroll(timeline, target, false)) return false;
    if (delta_units > 0 && message_timeline_is_at_bottom(*timeline, bottom_tolerance_units)) {
        timeline->follow_bottom = true;
        timeline->scroll_units = message_timeline_maximum_scroll(*timeline);
    }
    *changed = timeline->scroll_units != previous;
    return true;
}

bool message_timeline_scroll_to_edge(MessageTimeline* timeline, bool bottom, bool* changed) noexcept {
    *changed = false;
    if (!timeline) return false;
    const u64 previous = timeline->scroll_units;
    if (!message_timeline_set_scroll(timeline, 0, bottom)) return false;
    *changed = timeline->scroll_units != previous;
    return true;
}

bool message_timeline_is_at_bottom(const MessageTimeline& timeline, u64 tolerance_units) noexcept {
    if (!timeline.list || timeline.viewport_units == 0) return false;
    const u64 bottom = message_timeline_maximum_scroll(timeline);
    return timeline.scroll_units >= bottom || bottom - timeline.scroll_units <= tolerance_units;
}

bool message_timeline_set_item_height(MessageTimeline* timeline, u32 index, u32 item_units) noexcept {
    if (validate_timeline(timeline) != MessageTimelineError::none || index >= timeline->list->count)
        return false;
    const u64 previous_scroll = timeline->scroll_units;
    UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
    if (!ui_variable_list_set_height(timeline->list, index, item_units)) return false;
    message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
    return true;
}

static MessageTimelineApplyResult insert_resident(MessageTimeline* timeline, const MessageInput& input,
                                                  ConstSlice<GatewayMessageAttachment> attachments,
                                                  bool retained) noexcept {
    const MessageTimelineError validation = validate_timeline(timeline);
    if (validation != MessageTimelineError::none ||
        (retained ? input.delivery != MessageDeliveryState::retained
                  : input.delivery == MessageDeliveryState::authoritative || input.delivery == MessageDeliveryState::retained) ||
        (attachments.count &&
         (!timeline->rich_store || !message_rich_store_validate_attachments(attachments))))
        return reject_input(validation);
    const MessageStoreError input_error = message_store_validate_input(timeline->store, input);
    const MessageStoreResult existing = message_store_find(*timeline->store, input.id);
    if (input_error != MessageStoreError::none || existing.error != MessageStoreError::not_found ||
        input.content.bytes > timeline->store->text_capacity) {
        MessageTimelineApplyResult result = timeline_error(MessageTimelineError::reconcile);
        result.mutation.store_error = input_error != MessageStoreError::none ? input_error
                                      : existing.ok() ? MessageStoreError::invalid_input
                                                      : existing.error;
        result.mutation.error = MessageReconcileError::store_failure;
        return result;
    }

    MessageTimelineApplyResult result{};
    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;
    UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
    u32 first_changed = old_count;
    while (insertion_requires_eviction(*timeline, input.content.bytes)) {
        if (!evict_resident_edge(timeline, &anchor, 0, &first_changed)) {
            result.error = timeline->list->count >= timeline->list->capacity
                               ? MessageTimelineError::ui_capacity
                               : MessageTimelineError::reconcile;
            return result;
        }
        ++result.evicted;
    }

    const MessageStoreResult inserted = message_store_upsert(timeline->store, input);
    if (!inserted.ok() || !inserted.inserted) {
        result.mutation.store_error = inserted.error;
        result.mutation.error = MessageReconcileError::store_failure;
        result.error = MessageTimelineError::reconcile;
        return result;
    }
    result.mutation = MessageReconcileResult{inserted.handle, inserted.order_index, MessageStoreError::none,
                                             MessageReconcileError::none, true};
    const u32 revision = message_store_resolve(*timeline->store, inserted.handle)->revision;
    const bool rich_applied = !attachments.count || insert_local_attachments(timeline, input, revision, attachments);
    if (!rich_applied ||
        !ui_variable_list_insert(timeline->list, inserted.order_index, 1, timeline->default_item_units, &anchor)) {
        if (timeline->rich_store) message_rich_store_delete(timeline->rich_store, input.id);
        message_store_delete(timeline->store, input.id);
        result.error = rich_applied ? MessageTimelineError::ui_mutation : MessageTimelineError::rich_store;
        return result;
    }
    first_changed = minimum(first_changed, inserted.order_index);
    message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
    result.kind = GatewayMessageApplyKind::created;
    result.invalidation = structural_invalidation(first_changed, old_count, timeline->list->count,
                                                  timeline->scroll_units != previous_scroll);
    ++timeline->applied;
    return result;
}

MessageTimelineApplyResult message_timeline_insert_local(
    MessageTimeline* timeline, const MessageInput& input,
    const ConstSlice<GatewayMessageAttachment>& attachments) noexcept {
    return insert_resident(timeline, input, attachments, false);
}

MessageTimelineApplyResult message_timeline_insert_retained(MessageTimeline* timeline,
                                                            const MessageInput& input) noexcept {
    if (validate_timeline(timeline) != MessageTimelineError::none)
        return insert_resident(timeline, input, {}, true);
    const MessageRecord* first = message_timeline_authoritative_edge(*timeline->store, false);
    const MessageRecord* last = message_timeline_authoritative_edge(*timeline->store, true);
    const bool inside = first && last && input.id > first->id &&
                        (input.id < last->id || (timeline->follow_bottom && !timeline->newer_refetch_required));
    if (!inside || message_store_find(*timeline->store, input.id).ok()) return {};
    return insert_resident(timeline, input, {}, true);
}

MessageTimelineApplyResult message_timeline_remove_local(MessageTimeline* timeline,
                                                         u64 message_id) noexcept {
    const MessageTimelineError validation = validate_timeline(timeline);
    if (validation != MessageTimelineError::none || message_id == 0) return reject_input(validation);
    const MessageStoreResult found = message_store_find(*timeline->store, message_id);
    if (found.error == MessageStoreError::not_found) return MessageTimelineApplyResult{};
    if (!found.ok()) return timeline_error(MessageTimelineError::reconcile);
    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;
    UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
    if (!message_store_delete(timeline->store, message_id) ||
        drop_row(timeline, &anchor, message_id, found.order_index) != MessageTimelineError::none)
        return timeline_error(MessageTimelineError::ui_mutation);
    message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
    MessageTimelineApplyResult result{};
    result.kind = GatewayMessageApplyKind::deleted;
    result.invalidation = structural_invalidation(found.order_index, old_count, timeline->list->count,
                                                  timeline->scroll_units != previous_scroll);
    ++timeline->applied;
    return result;
}

bool message_timeline_set_delivery(MessageTimeline* timeline, u64 message_id, MessageDeliveryState delivery,
                                   MessageTimelineInvalidation* invalidation) noexcept {
    if (invalidation) reset_value<MessageTimelineInvalidation>(invalidation);
    if (validate_timeline(timeline) != MessageTimelineError::none || !invalidation || message_id == 0)
        return false;
    const MessageStoreResult found = message_store_find(*timeline->store, message_id);
    const MessageRecord* record = found.ok() ? message_store_resolve(*timeline->store, found.handle) : nullptr;
    if (!record) return false;
    const bool changed = record->delivery != delivery;
    const u32 previous_revision = record->revision;
    if (!message_store_set_delivery(timeline->store, message_id, delivery)) return false;
    if (changed) {
        if (timeline->rich_store)
            message_rich_store_advance_revision(timeline->rich_store, message_id, previous_revision,
                                                record->revision);
        *invalidation = MessageTimelineInvalidation{found.order_index, 1, false, false};
    }
    return true;
}

bool message_timeline_set_local_reply(MessageTimeline* timeline, u64 message_id, u64 reply_message_id) noexcept {
    if (validate_timeline(timeline) != MessageTimelineError::none || !message_id || !reply_message_id ||
        message_id == reply_message_id)
        return false;
    const MessageRecord* record = message_store_find_record(*timeline->store, message_id);
    if (!record || record->delivery == MessageDeliveryState::authoritative) return false;
    if (!timeline->rich_store) return true;
    GatewayMessageEvent rich{};
    rich.id = message_id;
    rich.reference.message_id = reply_message_id;
    rich.reference.channel_id = record->channel_id;
    rich.reference.state = GatewayMessageReferenceState::unknown;
    // An unresolved quote would draw "could not be loaded" until the echo.
    if (!resolve_resident_reference(*timeline, record->channel_id, &rich.reference)) return true;
    rich.fields = gateway_message_field_message_reference | gateway_message_field_referenced_message;
    return message_rich_store_apply(timeline->rich_store, message_id, record->revision, rich).ok();
}

bool message_timeline_set_local_interaction(MessageTimeline* timeline, u64 message_id,
                                            const GatewayMessageInteraction& interaction) noexcept {
    if (validate_timeline(timeline) != MessageTimelineError::none || !message_id || !interaction.user_id ||
        !interaction.command_name.bytes)
        return false;
    const MessageRecord* record = message_store_find_record(*timeline->store, message_id);
    if (!record || record->delivery == MessageDeliveryState::authoritative) return false;
    if (!timeline->rich_store) return true;
    GatewayMessageEvent rich{};
    rich.id = message_id;
    rich.interaction = interaction;
    rich.fields = gateway_message_field_interaction;
    return message_rich_store_apply(timeline->rich_store, message_id, record->revision, rich).ok();
}

static MessageTimelineApplyResult apply_decoded_message(
    MessageTimeline* timeline, const GatewayMessageEvent& message, bool create,
    MessageContentAvailability content_availability) noexcept {
    const auto validation = validate_timeline(timeline);
    if (validation != MessageTimelineError::none) return reject_input(validation);
    MessageTimelineApplyResult result{};
    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;
    const MessageStoreResult existing = message_store_find(*timeline->store, message.id);
    const bool inserting = create && existing.error == MessageStoreError::not_found;
    // A restored/clamped viewport can reach the live edge without another
    // positive wheel sample. Decide before insertion moves the bottom.
    if (inserting && old_count && message_timeline_maximum_scroll(*timeline) &&
        !timeline->newer_refetch_required && newer_than_resident(*timeline->store, message.id) &&
        message_timeline_is_at_bottom(*timeline, ui_extent_units(1.0f)))
        timeline->follow_bottom = true;
    const bool create_pressure = inserting && insertion_requires_eviction(*timeline, message.content.bytes);
    const bool update_pressure =
        !create && existing.ok() && update_requires_eviction(*timeline, message, existing.handle);
    const bool validate_create = create_pressure || (inserting && timeline->newer_refetch_required);
    if (validate_create || update_pressure) {
        result.mutation = validate_create
                              ? message_reconcile_validate_create(timeline->store, message, content_availability)
                              : message_reconcile_validate_update(timeline->store, message, content_availability);
        // An update has pressure only when it carries content, so both paths can compare the content size.
        if (!result.mutation.ok() || message.content.bytes > timeline->store->text_capacity) {
            if (result.mutation.ok()) {
                result.mutation.store_error = MessageStoreError::text_capacity;
                result.mutation.error = MessageReconcileError::store_failure;
            }
            result.error = MessageTimelineError::reconcile;
            return result;
        }
    }
    if (inserting && (timeline->newer_refetch_required || (create_pressure && !timeline->follow_bottom)) &&
        newer_than_resident(*timeline->store, message.id)) {
        result.kind = GatewayMessageApplyKind::deferred;
        ++timeline->deferred;
        timeline->newer_refetch_required = true;
        return result;
    }

    UiScrollAnchor anchor = inserting || update_pressure ? message_timeline_capture_anchor(*timeline) : UiScrollAnchor{};
    u32 first_changed = old_count;
    while (inserting && insertion_requires_eviction(*timeline, message.content.bytes)) {
        if (!evict_resident_edge(timeline, &anchor, 0, &first_changed)) {
            result.error = timeline->list->count >= timeline->list->capacity
                               ? MessageTimelineError::ui_capacity
                               : MessageTimelineError::reconcile;
            return result;
        }
        ++result.evicted;
    }
    while (!create && update_pressure && update_requires_eviction(*timeline, message, existing.handle)) {
        if (!evict_resident_edge(timeline, &anchor, message.id, &first_changed)) {
            result.error = MessageTimelineError::reconcile;
            return result;
        }
        ++result.evicted;
    }

    result.kind = create ? GatewayMessageApplyKind::created : GatewayMessageApplyKind::updated;
    result.mutation = create ? message_reconcile_create(timeline->store, message, content_availability)
                             : message_reconcile_update(timeline->store, message, content_availability);
    if (!result.mutation.ok()) {
        result.error = MessageTimelineError::reconcile;
        return result;
    }
    if (result.mutation.inserted) {
        if (!ui_variable_list_insert(timeline->list, result.mutation.order_index, 1,
                                     timeline->default_item_units, &anchor)) {
            result.error = MessageTimelineError::ui_mutation;
            return result;
        }
    }
    first_changed = minimum(first_changed, result.mutation.order_index);
    if (timeline->rich_store &&
        ((message.fields &
          (gateway_message_field_message_reference | gateway_message_field_referenced_message |
           gateway_message_field_reactions | gateway_message_field_attachments |
           gateway_message_field_embeds | gateway_message_field_sticker_items |
           gateway_message_field_components | gateway_message_field_interaction |
           gateway_message_field_message_snapshots | gateway_message_field_flags)) != 0 ||
         message.rich_truncations != 0)) {
        const MessageRecord* resident = message_store_resolve(*timeline->store, result.mutation.handle);
        const GatewayMessageEvent* applied = &message;
        GatewayMessageEvent enriched;
        const auto* cached = message_rich_store_find(*timeline->rich_store, message.id);
        const bool known_quote = cached && cached->reference.message_id == message.reference.message_id &&
                                 cached->reference.channel_id == message.reference.channel_id &&
                                 (cached->reference.state == GatewayMessageReferenceState::available ||
                                  cached->reference.state == GatewayMessageReferenceState::deleted);
        if (message.reference.state == GatewayMessageReferenceState::unknown && !known_quote &&
            message.reference.message_id != message.id && message.reference.channel_id == message.channel_id) {
            enriched = message;
            if (resolve_resident_reference(*timeline, message.channel_id, &enriched.reference)) {
                enriched.fields |= gateway_message_field_referenced_message;
                applied = &enriched;
            }
        }
        if (!resident ||
            !message_rich_store_apply(timeline->rich_store, message.id, resident->revision, *applied)
                 .ok()) {
            result.error = MessageTimelineError::rich_store;
            return result;
        }
    } else if (timeline->rich_store && !result.mutation.inserted) {
        const auto* resident = message_store_resolve(*timeline->store, result.mutation.handle);
        const auto* rich = message_rich_store_find(*timeline->rich_store, message.id);
        if (resident && rich)
            message_rich_store_advance_revision(timeline->rich_store, message.id, rich->message_revision,
                                                resident->revision);
    }
    if (result.evicted != 0 || result.mutation.inserted) {
        message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
        result.invalidation = structural_invalidation(first_changed, old_count, timeline->list->count,
                                                      timeline->scroll_units != previous_scroll);
    } else {
        result.invalidation = MessageTimelineInvalidation{result.mutation.order_index, 1, false, false};
    }
    ++timeline->applied;
    return result;
}

MessageTimelineApplyResult message_timeline_apply_created(
    MessageTimeline* timeline, const GatewayMessageEvent& message,
    MessageContentAvailability content_availability) noexcept {
    return apply_decoded_message(timeline, message, true, content_availability);
}
MessageTimelineApplyResult message_timeline_apply_updated(
    MessageTimeline* timeline, const GatewayMessageEvent& message,
    MessageContentAvailability content_availability) noexcept {
    return apply_decoded_message(timeline, message, false, content_availability);
}

MessageTimelineApplyResult message_timeline_apply(
    MessageTimeline* timeline, const GatewayClientEvent& event, const ConstSlice<u8>& payload,
    Slice<u64> bulk_ids, MessageContentAvailability content_availability) noexcept {
    const MessageTimelineError validation = validate_timeline(timeline);
    if (validation != MessageTimelineError::none || (!payload.data && payload.count != 0) ||
        (!bulk_ids.data && bulk_ids.count != 0))
        return reject_input(validation);

    MessageTimelineApplyResult result{};
    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;

    if (event.dispatch_kind == GatewayClientDispatchKind::message_create ||
        event.dispatch_kind == GatewayClientDispatchKind::message_update) {
        GatewayMessageEvent message;
        const GatewayMessageRichScratch rich_scratch = g_message_event_scratch.view();
        GatewayMessageNamedUser system_target;
        const bool decoded = (timeline->rich_store
                                  ? gateway_client_event_as_message(event, payload, rich_scratch, &message)
                                  : gateway_client_event_as_message(event, payload, &message)) &&
                             gateway_client_event_message_system_target(event, payload, &message, &system_target);
        if (!decoded) return timeline_error(MessageTimelineError::invalid_payload);
        return apply_decoded_message(timeline, message,
                                     event.dispatch_kind == GatewayClientDispatchKind::message_create,
                                     content_availability);
    }

    if (event.dispatch_kind == GatewayClientDispatchKind::message_delete) {
        GatewayMessageDeleteEvent message{};
        if (!gateway_client_event_as_message_delete(event, payload, &message))
            return timeline_error(MessageTimelineError::invalid_payload);
        UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
        const MessageStoreResult found = message_store_find(*timeline->store, message.id);
        if (found.ok()) {
            const MessageRecord* resident = message_store_resolve(*timeline->store, found.handle);
            if (resident && retain_resident(timeline, *resident, &result.invalidation, found.order_index)) {
                result.kind = GatewayMessageApplyKind::updated;
                return result;
            }
        }
        result.kind = GatewayMessageApplyKind::deleted;
        result.mutation = message_reconcile_delete(timeline->store, message);
        if (!result.mutation.ok()) {
            result.error = MessageTimelineError::reconcile;
            return result;
        }
        result.error = drop_row(timeline, &anchor, message.id, result.mutation.order_index);
        if (!result.ok()) return result;
        message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
        result.invalidation =
            structural_invalidation(result.mutation.order_index, old_count, timeline->list->count,
                                    timeline->scroll_units != previous_scroll);
        ++timeline->applied;
        return result;
    }

    if (event.dispatch_kind == GatewayClientDispatchKind::message_bulk_delete) {
        GatewayMessageBulkDeleteEvent message{};
        if (!gateway_client_event_as_message_bulk_delete(event, payload, bulk_ids, &message))
            return timeline_error(MessageTimelineError::invalid_payload);
        result.kind = GatewayMessageApplyKind::bulk_deleted;
        UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
        u32 first_changed = old_count, retained = 0;
        for (u32 id_index = 0; id_index < message.id_count; ++id_index) {
            const MessageStoreResult found = message_store_find(*timeline->store, bulk_ids[id_index]);
            if (found.error == MessageStoreError::not_found) continue;
            if (!found.ok()) {
                result.error = MessageTimelineError::reconcile;
                result.bulk.error = MessageReconcileError::store_failure;
                return result;
            }
            const MessageRecord* record = message_store_resolve(*timeline->store, found.handle);
            if (!record) {
                result.error = MessageTimelineError::reconcile;
                result.bulk.error = MessageReconcileError::store_failure;
                return result;
            }
            if (record->channel_id != message.channel_id) continue;
            if (retain_resident(timeline, *record, &result.invalidation, found.order_index)) {
                first_changed = minimum(first_changed, found.order_index);
                ++retained;
                continue;
            }
            const MessageReconcileResult deleted = message_reconcile_delete(
                timeline->store, GatewayMessageDeleteEvent{bulk_ids[id_index], message.channel_id});
            if (!deleted.ok() ||
                drop_row(timeline, &anchor, bulk_ids[id_index], deleted.order_index) != MessageTimelineError::none) {
                result.error =
                    deleted.ok() ? MessageTimelineError::ui_mutation : MessageTimelineError::reconcile;
                result.bulk.error = deleted.error;
                return result;
            }
            first_changed = minimum(first_changed, deleted.order_index);
            ++result.bulk.deleted;
        }
        if (result.bulk.deleted != 0 || retained != 0) {
            message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
            result.invalidation = structural_invalidation(first_changed, old_count, timeline->list->count,
                                                          timeline->scroll_units != previous_scroll);
        }
        ++timeline->applied;
        return result;
    }

    return timeline_error(MessageTimelineError::unsupported_event);
}

#if defined(MAICORD_ACCOUNT_IMAGE)
namespace {
// Whether a page message has text, an edit time or reactions that the resident row does not have.
bool page_row_differs(const MessageTimeline& timeline, MessageHandle handle, const GatewayMessageEvent& message) noexcept {
    const MessageRecord* record = message_store_resolve(*timeline.store, handle);
    if (!record || record->edited_timestamp_ms != message.edited_timestamp_ms ||
        !utf8_equal(message_store_content(*timeline.store, handle), message.content))
        return true;
    const MessageRichRecord* rich =
        timeline.rich_store ? message_rich_store_find(*timeline.rich_store, message.id) : nullptr;
    const u32 resident = rich ? rich->reaction_count : 0;
    if (resident != message.reactions.count) return true;
    for (u32 index = 0; index < resident; ++index) {
        const MessageRichReaction& have = rich->reactions[index];
        const GatewayMessageReaction& want = message.reactions[index];
        if (have.emoji_id != want.emoji_id || have.count != want.count || have.normal_count != want.normal_count ||
            have.burst_count != want.burst_count ||
            (have.flags & 3u) != ((want.me ? 1u : 0u) | (want.me_burst ? 2u : 0u)) ||
            !utf8_equal(message_rich_store_string(*timeline.rich_store, have.name), want.name))
            return true;
    }
    return false;
}
}

MessageTimelineApplyResult message_timeline_reconcile_page(MessageTimeline* timeline,
                                                           ConstSlice<GatewayMessageEvent> page, bool reaches_start,
                                                           u64 through,
                                                           MessageContentAvailability content_availability) noexcept {
    const MessageTimelineError validation = validate_timeline(timeline);
    if (validation != MessageTimelineError::none || (!page.data && page.count != 0))
        return reject_input(validation);
    // Ordered and of the window's channel, like a page the history apply admits, before the first change.
    for (u32 index = 1; index < page.count; ++index)
        if (page[index].id >= page[index - 1].id || page[index].channel_id != page[0].channel_id)
            return timeline_error(MessageTimelineError::invalid_payload);
    for (u32 index = 0; page.count && index < timeline->store->count; ++index) {
        const MessageRecord* record = message_store_ordered_record(*timeline->store, index);
        if (!record || record->channel_id != page[0].channel_id)
            return timeline_error(MessageTimelineError::invalid_payload);
    }
    MessageStore& store = *timeline->store;
    MessageTimelineApplyResult result{};
    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;
    // An empty page says that the channel holds no message. A row the window held when the page was asked for and
    // the page lacks is gone, even above the page's newest message (a deleted newest message).
    const u64 newest = page.count ? maximum(page[0].id, through) : ~0ull;
    const u64 oldest = page.count && !reaches_start ? page[page.count - 1].id : 0;
    const auto held = [&](u64 id) noexcept {
        u32 low = 0, high = page.count; // the ids fall
        while (low < high) {
            const u32 middle = (low + high) / 2;
            if (page[middle].id == id) return true;
            if (page[middle].id > id) low = middle + 1;
            else high = middle;
        }
        return false;
    };
    UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
    u32 first_changed = old_count;
    // From the newest row down: a removal moves no row below it.
    for (u32 index = store.count; index != 0; --index) {
        const MessageRecord* record = message_store_ordered_record(store, index - 1);
        if (!record) {
            result.error = MessageTimelineError::reconcile;
            return result;
        }
        if (record->delivery != MessageDeliveryState::authoritative || record->id > newest || held(record->id))
            continue;
        const GatewayMessageDeleteEvent gone{record->id, record->channel_id};
        MessageTimelineInvalidation kept{};
        if (gone.id >= oldest && retain_resident(timeline, *record, &kept, index - 1)) {
            first_changed = minimum(first_changed, index - 1);
            continue;
        }
        const MessageReconcileResult deleted = message_reconcile_delete(&store, gone);
        if (!deleted.ok() || drop_row(timeline, &anchor, gone.id, deleted.order_index) != MessageTimelineError::none) {
            result.error = deleted.ok() ? MessageTimelineError::ui_mutation : MessageTimelineError::reconcile;
            return result;
        }
        first_changed = minimum(first_changed, deleted.order_index);
        ++result.bulk.deleted;
    }
    if (result.bulk.deleted != 0) message_timeline_settle_scroll(timeline, &anchor, previous_scroll);
    for (u32 index = 0; index < page.count; ++index) {
        const MessageStoreResult found = message_store_find(store, page[index].id);
        if (!found.ok() || !page_row_differs(*timeline, found.handle, page[index])) continue;
        // A REST message without reactions has none left.
        GatewayMessageEvent message = page[index];
        message.fields |= gateway_message_field_reactions;
        const MessageTimelineApplyResult updated =
            message_timeline_apply_updated(timeline, message, content_availability);
        if (!updated.ok()) return updated;
        first_changed = minimum(first_changed, updated.invalidation.first);
        result.evicted += updated.evicted;
    }
    if (first_changed != old_count || timeline->list->count != old_count)
        result.invalidation = structural_invalidation(first_changed, old_count, timeline->list->count,
                                                      timeline->scroll_units != previous_scroll);
    ++timeline->applied;
    return result;
}
#endif

}
