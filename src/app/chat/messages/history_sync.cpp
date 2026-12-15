#include "maicord/app/chat/messages/history_sync.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/chat/message_rich_store.hpp"
#include "maicord/model/user/store.hpp"

namespace maicord {
namespace {

#if defined(MAICORD_ACCOUNT_IMAGE)
static_assert(sizeof(MessageHistoryCatchup) == 48); // the reconcile's flag and the window's newest message
#else
static_assert(sizeof(MessageHistoryCatchup) == 40);
#endif
static_assert(sizeof(MessageHistoryOlder) == 32);
static_assert(sizeof(AttachmentRefresh) == 40);

inline bool history_transient_failure(const RestClientResponse& response) noexcept {
    if (api_rejection_requires_action(response.rejection)) return false;
    switch (response.error) {
    case RestClientError::resolve:
    case RestClientError::connect:
    case RestClientError::tls:
    case RestClientError::send:
    case RestClientError::receive:
    case RestClientError::timeout: return true;
    case RestClientError::none:
        return response.status_code == 408 || response.status_code == 500 ||
               response.status_code == 502 || response.status_code == 503 || response.status_code == 504;
    default: return false;
    }
}

inline u64 history_retry_deadline(u8* retries, const RestClientResponse& response, u64 now_ms) noexcept {
    // Read-only pages are safe to replay. Keep the cursor and resident window,
    // let the failed transport reconnect, and cap offline polling at once/30s.
    const u64 delay_ms = minimum(500ull << minimum(static_cast<u32>(*retries), 6u), 30'000ull);
    if (*retries < 6) ++*retries;
    const u64 local = deadline_after(now_ms, delay_ms);
    // Only a completed HTTP response can supply a trusted server wait.
    return response.transport_ok() ? maximum(local, response.retry_at_ms) : local;
}

inline constexpr u32 kHistoryRichFieldMask =
    gateway_message_field_message_reference | gateway_message_field_referenced_message |
    gateway_message_field_reactions | gateway_message_field_attachments | gateway_message_field_embeds |
    gateway_message_field_sticker_items | gateway_message_field_components | gateway_message_field_interaction |
    gateway_message_field_message_snapshots | gateway_message_field_thread;

MessageHistoryApplyResult apply_error(MessageHistoryApplyError error, bool destructive = false) noexcept {
    MessageHistoryApplyResult result{};
    result.error = error;
    result.destructive_failure = destructive;
    return result;
}

inline MessageContentAvailability resolved_availability(const GatewayMessageEvent& message,
                                                 MessageContentAvailability empty_availability) noexcept {
    // REST message objects distinguish an absent content field from a present
    // empty string. The latter is normal for rich-only messages.
    return (message.fields & gateway_message_field_content) != 0 ? MessageContentAvailability::available
                                                                 : empty_availability;
}

bool page_matches_summary(const MessageHistoryPage& page,
                          ConstSlice<GatewayMessageEvent> messages) noexcept {
    if (page.count != messages.count) return false;
    if (messages.count == 0) {
        return page.channel_id == 0 && page.newest_id == 0 && page.oldest_id == 0 &&
               page.content_bytes == 0;
    }
    u64 content_bytes = 0;
    for (u32 index = 0; index < messages.count; ++index) content_bytes += messages[index].content.bytes;
    return page.channel_id == messages[0].channel_id && page.newest_id == messages[0].id &&
           page.oldest_id == messages[messages.count - 1].id && content_bytes == page.content_bytes;
}

bool observe_history_users(UserStore* users, ConstSlice<GatewayMessageEvent> messages) noexcept {
    if (!users) return true;
    for (u32 message_index = 0; message_index < messages.count; ++message_index) {
        const GatewayMessageEvent& message = messages[message_index];
        if (message.interaction.user_name.bytes != 0) {
            const auto& interaction = message.interaction;
            if (!user_store_upsert(users, interaction.user_id, interaction.user_name).ok() ||
                (interaction.user_avatar_hash.bytes != 0 &&
                 !user_store_set_avatar(users, interaction.user_id, interaction.user_avatar_hash)))
                return false;
        }
        if (message.author_name.bytes != 0 &&
            (message.author_id == 0 ||
             !user_store_upsert(users, message.author_id, message.author_name).ok()))
            return false;
        // user_store_set_avatar fails for a zero id and for a user the store does not hold.
        if (message.author_avatar_hash.bytes != 0 &&
            !user_store_set_avatar(users, message.author_id, message.author_avatar_hash))
            return false;
        if (message.reference.author_name.bytes != 0 &&
            (message.reference.author_id == 0 ||
             !user_store_upsert(users, message.reference.author_id, message.reference.author_name)
                  .ok()))
            return false;
        if (message.reference.author_avatar_hash.bytes != 0 &&
            !user_store_set_avatar(users, message.reference.author_id,
                                   message.reference.author_avatar_hash))
            return false;
        for (u32 user_index = 0; user_index < message.mention_users.count; ++user_index) {
            const GatewayMessageNamedUser& user = message.mention_users[user_index];
            if (!user_store_upsert(users, user.id, user.name).ok()) return false;
        }
        // Quoted mentions supply display names, but do not participate in the
        // outer message's unread/notification mention policy.
        for (u32 user_index = 0; user_index < message.snapshot.mention_users.count; ++user_index) {
            const auto& user = message.snapshot.mention_users[user_index];
            if (!user_store_upsert(users, user.id, user.name).ok()) return false;
        }
    }
    return true;
}

bool observe_history_members(GuildMemberStore* members, ChatStateStore* state,
                             ConstSlice<GatewayMessageEvent> messages) noexcept {
    if (!members && !state) return true;
    if (!members || !state) return false;
    for (u32 index = 0; index < messages.count; ++index) {
        const GatewayMessageEvent& message = messages[index];
        if ((message.fields & gateway_message_field_member) == 0) continue;
        const ChannelRecord* channel = chat_state_store_find_channel(*state, message.channel_id);
        // Roles resolve against the guild's role table; before READY delivers
        // it (a startup shell guild) they stay unknown and keep the shown colour.
        const bool roles_resolvable =
            channel && (!state->roles || chat_state_store_find_role(*state, channel->guild_id, channel->guild_id));
        if (!channel || channel->guild_id == 0 || message.author_id == 0 ||
            !guild_member_store_upsert(members, *state, channel->guild_id, message.author_id,
                                               message.member_nick, message.member_roles,
                                               !message.member_roles_partial && roles_resolvable,
                                               GuildMemberStatus::unknown)
                 .ok()) {
            return false;
        }
    }
    return true;
}

bool history_message_mentions_current_member(const ChatStateStore& state,
                                             const GatewayMessageEvent& message) noexcept {
    if (message.mention_everyone || message.mentions_current_user) return true;
    for (u32 index = 0; index < message.mention_users.count; ++index) {
        if (message.mention_users[index].id == state.self_user_id) return true;
    }
    const Utf8View content = message.content;
    for (u32 offset = 0; offset + 4u <= content.bytes; ++offset) {
        if (content.data[offset] != '<' || content.data[offset + 1u] != '@') continue;
        u32 cursor = offset + 2u;
        bool role = false;
        if (cursor < content.bytes && content.data[cursor] == '!') {
            ++cursor;
        } else if (cursor < content.bytes && content.data[cursor] == '&') {
            role = true;
            ++cursor;
        }
        const u32 digits = cursor;
        while (cursor < content.bytes && content.data[cursor] >= '0' && content.data[cursor] <= '9')
            ++cursor;
        u64 id = 0;
        if (cursor >= content.bytes || content.data[cursor] != '>' ||
            !decimal_parse_padded(Utf8View{content.data + digits, cursor - digits}, &id) || id == 0)
            continue;
        const ChannelRecord* channel = role ? chat_state_store_find_channel(state, message.channel_id) : nullptr;
        if (role ? channel && channel->guild_id != 0 && chat_state_store_self_has_role(state, channel->guild_id, id)
                 : id == state.self_user_id)
            return true;
        offset = cursor;
    }
    return false;
}

MessageHistoryDecodeResult decode_page(const Utf8View& body,
                                       const MessageHistoryDecodeScratch& scratch) noexcept {
    return decode_message_history_page(body, scratch.page_structurals, scratch.maximum_depth, scratch.content,
                                       scratch.messages, scratch.self_user_id, scratch.mention_users, scratch.rich);
}

// The two paged loads (catch-up and older) share these fields and four state values, so retry, tick, fail and the
// REST completion have one body each: awaiting_page, waiting_retry, request_required and failed.
struct PageLoad {
    u8* state;
    u64* retry_at_ms;
    u8* transient_retries;
    MessageHistoryCatchupFailure* last_failure;
};
constexpr u8 kPageRequestRequired = 1, kPageAwaiting = 2, kPageWaitingRetry = 3, kPageFailed = 5;
template <class State> constexpr bool page_states_match() noexcept {
    return static_cast<u8>(State::request_required) == kPageRequestRequired &&
           static_cast<u8>(State::awaiting_page) == kPageAwaiting &&
           static_cast<u8>(State::waiting_retry) == kPageWaitingRetry && static_cast<u8>(State::failed) == kPageFailed;
}
static_assert(page_states_match<MessageHistoryCatchupState>() && page_states_match<MessageHistoryOlderState>());
template <class Machine> PageLoad page_load(Machine* machine) noexcept {
    return {reinterpret_cast<u8*>(&machine->state), &machine->retry_at_ms, &machine->transient_retries,
            &machine->last_failure};
}

bool page_retry(const PageLoad& load, MessageHistoryCatchupFailure failure, u64 retry_at_ms) noexcept {
    if (*load.state != kPageAwaiting || failure == MessageHistoryCatchupFailure::none ||
        failure == MessageHistoryCatchupFailure::apply || retry_at_ms == 0)
        return false;
    *load.last_failure = failure;
    *load.retry_at_ms = retry_at_ms;
    *load.state = kPageWaitingRetry;
    return true;
}

bool page_tick(const PageLoad& load, u64 now_ms) noexcept {
    if (*load.state != kPageWaitingRetry || now_ms < *load.retry_at_ms) return false;
    *load.retry_at_ms = 0;
    *load.state = kPageRequestRequired;
    return true;
}

bool page_fail(const PageLoad& load, MessageHistoryCatchupFailure failure) noexcept {
    if (*load.state != kPageAwaiting || failure == MessageHistoryCatchupFailure::none) return false;
    *load.last_failure = failure;
    *load.state = kPageFailed;
    return true;
}
template <class Machine> bool page_fail(Machine* machine, MessageHistoryCatchupFailure failure) noexcept {
    return machine && page_fail(page_load(machine), failure);
}

// Shared REST completion of a catch-up or older page: transient failures retry, other failures
// end the load, and a decoded page goes to the apply of its load. `catchup` is null for an older page.
MessageHistoryRestResult accept_page_rest(MessageHistoryCatchup* catchup, MessageEventPump* pump,
                                          MessageHistoryOlder* older, MessageTimeline* timeline, UserStore* users,
                                          GuildMemberStore* members, ChatStateStore* state,
                                          const RestClientResponse& response, Utf8View body,
                                          const MessageHistoryDecodeScratch& scratch,
                                          MessageContentAvailability availability, u64 now_ms) noexcept {
    const PageLoad load = catchup ? page_load(catchup) : page_load(older);
    MessageHistoryRestResult result{};
    result.disposition = MessageHistoryRestDisposition::failed;
    if ((catchup && !timeline) || *load.state != kPageAwaiting || (!body.data && body.bytes != 0) ||
        response.body_bytes != body.bytes) {
        result.error = MessageHistoryRestError::invalid_input;
        return result;
    }
    if (history_transient_failure(response)) {
        page_retry(load,
                   response.transport_ok() ? MessageHistoryCatchupFailure::http_status
                                           : MessageHistoryCatchupFailure::transport,
                   history_retry_deadline(load.transient_retries, response, now_ms));
        result.disposition = MessageHistoryRestDisposition::retry_scheduled;
        return result;
    }
    if (!response.transport_ok()) {
        page_fail(load, MessageHistoryCatchupFailure::transport);
        result.error = MessageHistoryRestError::transport;
        return result;
    }
    if (response.status_code == 429) {
        if (api_rejection_requires_action(response.rejection) || !response.rate_limited ||
            response.retry_at_ms == 0 ||
            !page_retry(load, MessageHistoryCatchupFailure::rate_limited, response.retry_at_ms)) {
            page_fail(load, MessageHistoryCatchupFailure::rate_limited);
            result.error = MessageHistoryRestError::rate_limit;
            return result;
        }
        result.disposition = MessageHistoryRestDisposition::retry_scheduled;
        return result;
    }
    if (response.status_code != 200) {
        page_fail(load, MessageHistoryCatchupFailure::http_status);
        result.error = MessageHistoryRestError::http_status;
        return result;
    }
    result.decode = decode_page(body, scratch);
    const ConstSlice<GatewayMessageEvent> decoded{scratch.messages.data, result.decode.page.count};
    if (!result.decode.ok() || !observe_history_users(users, decoded) ||
        !observe_history_members(members, state, decoded)) {
        page_fail(load, MessageHistoryCatchupFailure::decode);
        result.error = MessageHistoryRestError::decode;
        return result;
    }
    if (catchup) {
        const ChannelRecord* channel = state ? chat_state_store_find_channel(*state, catchup->channel_id) : nullptr;
        result.apply = message_history_catchup_apply_page(catchup, pump, result.decode.page, decoded, availability,
                                                          channel ? channel->last_message_id : 0);
    } else {
        result.apply = message_history_older_apply_page(older, timeline, result.decode.page, decoded, availability);
    }
    if (!result.apply.ok() || !message_history_apply_mention_flags(timeline, state, decoded)) {
        result.error = MessageHistoryRestError::apply;
        return result;
    }
    result.disposition = MessageHistoryRestDisposition::applied;
    return result;
}

}

bool message_history_observe_page(UserStore* users, GuildMemberStore* members,
                                  ChatStateStore* state,
                                  const ConstSlice<GatewayMessageEvent>& messages) noexcept {
    return observe_history_users(users, messages) && observe_history_members(members, state, messages);
}

bool message_history_apply_mention_flags(MessageTimeline* timeline, const ChatStateStore* state,
                                         ConstSlice<GatewayMessageEvent> messages) noexcept {
    if (!timeline || !timeline->store) return false;
    if (!state) return true;
    for (u32 index = 0; index < messages.count; ++index) {
        const MessageStoreResult found = message_store_find(*timeline->store, messages[index].id);
        if (found.error == MessageStoreError::not_found) continue;
        const auto* record = found.ok() ? message_store_resolve(*timeline->store, found.handle) : nullptr;
        if (!record) return false;
        const u32 flags = (record->presentation_flags & ~message_presentation_mentions_current_user) |
                          (history_message_mentions_current_member(*state, messages[index])
                               ? message_presentation_mentions_current_user : 0u);
        if (flags != record->presentation_flags &&
            !message_store_set_presentation_flags(timeline->store, found.handle, flags))
            return false;
    }
    return true;
}

MessageHistoryApplyResult message_timeline_apply_history_page(
    MessageTimeline* timeline, ConstSlice<GatewayMessageEvent> messages, MessageHistoryDirection direction,
    MessageContentAvailability empty_content_availability, bool fill_below_newest) noexcept {
    if (!timeline || !timeline->store || !timeline->list || !timeline->store->records ||
        !timeline->store->order || !timeline->store->text || !timeline->list->item_units ||
        !timeline->list->fenwick || timeline->store->count != timeline->list->count ||
        (!messages.data && messages.count != 0) || messages.count > kMessageHistoryMaximumMessages) {
        return apply_error(timeline && timeline->store && timeline->list &&
                                   timeline->store->count != timeline->list->count
                               ? MessageHistoryApplyError::count_mismatch
                               : MessageHistoryApplyError::invalid_input);
    }
    if (messages.count == 0) return MessageHistoryApplyResult{};

    MessageStore& store = *timeline->store;
    const u64 channel_id = messages[0].channel_id;
    u64 previous_id = ~0ull;
    // Page structure (identity, order, storage aliasing) is validated as a
    // whole. A single message the store cannot admit is left out instead: one
    // unexpected field must never make a channel's history unloadable.
    u8 kept[kMessageHistoryMaximumMessages];
    u32 kept_count = 0;
    for (u32 index = 0; index < messages.count; ++index) {
        const GatewayMessageEvent& message = messages[index];
        if (message.channel_id != channel_id)
            return apply_error(MessageHistoryApplyError::channel_mismatch);
        if (message.id >= previous_id || message_store_content_overlaps(store, message.content))
            return apply_error(MessageHistoryApplyError::invalid_page);
        previous_id = message.id;
        const MessageReconcileResult validation = message_reconcile_validate_create(
            &store, message, resolved_availability(message, empty_content_availability));
        if (validation.ok()) kept[kept_count++] = static_cast<u8>(index);
    }
    const u32 skipped = messages.count - kept_count;
    const auto page_message = [&](u32 index) noexcept -> const GatewayMessageEvent& {
        return messages[kept[index]];
    };
    for (u32 index = 0; index < store.count; ++index) {
        const MessageRecord* record = message_store_ordered_record(store, index);
        if (!record || record->channel_id != channel_id)
            return apply_error(MessageHistoryApplyError::channel_mismatch);
    }

    u32 selected_begin = 0;
    u32 selected_count = kept_count;
    if (const MessageRecord* first = message_timeline_authoritative_edge(store, false)) {
        const MessageRecord* last = message_timeline_authoritative_edge(store, true);
        if (direction == MessageHistoryDirection::newer) {
            selected_count = 0;
            while (selected_count < kept_count && page_message(selected_count).id > last->id)
                ++selected_count;
        } else {
            while (selected_begin < kept_count && page_message(selected_begin).id >= first->id)
                ++selected_begin;
            selected_count = kept_count - selected_begin;
        }
    }
    // A live create or confirmed send that landed in the empty window while
    // the latest page was in flight must not hide the page under it.
    u8 gap[kMessageHistoryMaximumMessages];
    u32 gap_count = 0;
    u32 resident = 0;
    for (u32 index = 0; index < kept_count; ++index) {
        if (index >= selected_begin && index < selected_begin + selected_count) continue;
        if (message_store_find(store, page_message(index).id).ok()) ++resident;
        else if (fill_below_newest && direction == MessageHistoryDirection::newer)
            gap[gap_count++] = static_cast<u8>(index);
    }
    if (selected_count == 0 && gap_count == 0) {
        MessageHistoryApplyResult result{};
        result.skipped = skipped;
        result.resident = resident;
        ++timeline->history_pages;
        return result;
    }
    const u32 incoming_count = selected_count + gap_count;
    const u32 resident_capacity = minimum(store.capacity, timeline->list->capacity);
    if (resident_capacity == 0 || incoming_count > resident_capacity)
        return apply_error(MessageHistoryApplyError::capacity);
    u64 incoming_bytes = 0;
    for (u32 index = 0; index < incoming_count; ++index) {
        incoming_bytes += page_message(index < selected_count ? selected_begin + index : gap[index - selected_count])
                              .content.bytes;
        if (incoming_bytes > store.text_capacity) return apply_error(MessageHistoryApplyError::capacity);
    }

    // Local sends are a derived outbox projection, not server history anchors.
    // The controller restores them after this validated, contiguous merge.
    const u32 before_local_removal = store.count;
    const u64 before_local_scroll = timeline->scroll_units;
    u32 removed_locals = 0;
    for (u32 i = store.count; i != 0; --i) {
        const auto* record = message_store_ordered_record(store, i - 1);
        if (record && record->delivery != MessageDeliveryState::authoritative &&
            record->delivery != MessageDeliveryState::retained) {
            if (!message_timeline_remove_local(timeline, record->id).ok()) return apply_error(MessageHistoryApplyError::reconcile, true);
            ++removed_locals;
        }
    }
    const u32 overflow = store.count + incoming_count > resident_capacity
                             ? store.count + incoming_count - resident_capacity
                             : 0;
    u32 eviction_count = 0;
    u64 live_after = store.text_used - store.text_wasted;
    while (eviction_count < overflow || incoming_bytes > store.text_capacity - live_after) {
        if (eviction_count >= store.count) return apply_error(MessageHistoryApplyError::capacity);
        const u32 victim =
            direction == MessageHistoryDirection::newer ? eviction_count : store.count - 1 - eviction_count;
        const MessageRecord* record = message_store_ordered_record(store, victim);
        if (!record || record->content_bytes > live_after)
            return apply_error(MessageHistoryApplyError::reconcile);
        live_after -= record->content_bytes;
        ++eviction_count;
    }

    const u32 old_count = timeline->list->count;
    const u64 previous_scroll = timeline->scroll_units;
    UiScrollAnchor anchor = message_timeline_capture_anchor(*timeline);
    u32 rich_skipped = 0;
    for (u32 index = 0; index < eviction_count; ++index) {
        const u32 victim = direction == MessageHistoryDirection::newer ? 0 : store.count - 1;
        const MessageRecord* record = message_store_ordered_record(store, victim);
        if (!record) return apply_error(MessageHistoryApplyError::reconcile, true);
        const u64 evicted_id = record->id;
        if (!message_store_delete(&store, evicted_id) ||
            (timeline->rich_store && !message_rich_store_delete(timeline->rich_store, evicted_id)))
            return apply_error(MessageHistoryApplyError::reconcile, true);
    }
    const auto insert = [&](const GatewayMessageEvent& message, u32* order_index) noexcept {
        const MessageReconcileResult inserted = message_reconcile_create(
            &store, message, resolved_availability(message, empty_content_availability));
        if (!inserted.ok() || !inserted.inserted) return false;
        *order_index = inserted.order_index;
        if (timeline->rich_store &&
            (((message.fields & kHistoryRichFieldMask) != 0) || message.rich_truncations != 0)) {
            const MessageRecord* record = message_store_resolve(store, inserted.handle);
            if (!record) return false;
            // The message itself is resident; rich data the bounded rich store
            // rejects only degrades to the plain message, never fails the page.
            if (!message_rich_store_apply(timeline->rich_store, message.id, record->revision, message).ok())
                ++rich_skipped;
        }
        return true;
    };
    for (u32 index = selected_count; index != 0; --index) {
        u32 order_index = 0;
        if (!insert(page_message(selected_begin + index - 1), &order_index))
            return apply_error(MessageHistoryApplyError::reconcile, true);
    }

    const u32 removal_index =
        direction == MessageHistoryDirection::newer ? 0 : timeline->list->count - eviction_count;
    if (eviction_count != 0 &&
        !ui_variable_list_remove(timeline->list, removal_index, eviction_count, &anchor))
        return apply_error(MessageHistoryApplyError::ui_mutation, true);
    const u32 insertion_index = direction == MessageHistoryDirection::older ? 0 : timeline->list->count;
    if (selected_count != 0 && !ui_variable_list_insert(timeline->list, insertion_index, selected_count,
                                                        timeline->default_item_units, &anchor))
        return apply_error(MessageHistoryApplyError::ui_mutation, true);
    if (store.count != timeline->list->count)
        return apply_error(MessageHistoryApplyError::count_mismatch, true);
    for (u32 index = gap_count; index != 0; --index) {
        u32 order_index = 0;
        if (!insert(page_message(gap[index - 1]), &order_index))
            return apply_error(MessageHistoryApplyError::reconcile, true);
        if (!ui_variable_list_insert(timeline->list, order_index, 1, timeline->default_item_units, &anchor))
            return apply_error(MessageHistoryApplyError::ui_mutation, true);
    }
    if (store.count != timeline->list->count)
        return apply_error(MessageHistoryApplyError::count_mismatch, true);
    message_timeline_settle_scroll(timeline, &anchor, previous_scroll);

    MessageHistoryApplyResult result{};
    result.inserted = incoming_count;
    result.skipped = skipped;
    result.resident = resident;
    result.rich_skipped = rich_skipped;
    result.evicted = eviction_count + removed_locals;
    const u32 first_changed = direction == MessageHistoryDirection::older || eviction_count != 0 ||
                                      removed_locals || gap_count
                                  ? 0
                                  : old_count;
    const u32 changed_end = maximum(maximum(old_count, before_local_removal), timeline->list->count);
    result.invalidation = MessageTimelineInvalidation{
        first_changed, first_changed < changed_end ? changed_end - first_changed : 1, true,
        timeline->scroll_units != previous_scroll || timeline->scroll_units != before_local_scroll};
    timeline->evicted += eviction_count + removed_locals;
    ++timeline->history_pages;
    return result;
}

MessageHistoryApplyResult message_history_refresh_attachment(
    MessageTimeline* timeline, const GatewayMessageEvent& message, u64 expected_message_id,
    u64 expected_channel_id, u32 expected_message_revision, u64 expected_attachment_id,
    MessageContentAvailability empty_content_availability) noexcept {
    if (!timeline || !timeline->store || !timeline->rich_store || !timeline->list ||
        timeline->store->count != timeline->list->count || expected_message_id == 0 ||
        expected_channel_id == 0 || expected_message_revision == 0 || expected_attachment_id == 0 ||
        message.id != expected_message_id ||
        message.channel_id != expected_channel_id ||
        (message.fields & gateway_message_field_attachments) == 0) {
        return apply_error(MessageHistoryApplyError::invalid_input);
    }
    const MessageStoreResult found = message_store_find(*timeline->store, expected_message_id);
    if (found.error == MessageStoreError::not_found)
        return apply_error(MessageHistoryApplyError::not_found);
    const MessageRecord* existing =
        found.ok() ? message_store_resolve(*timeline->store, found.handle) : nullptr;
    if (!found.ok() || !existing || existing->channel_id != expected_channel_id)
        return apply_error(MessageHistoryApplyError::reconcile);
    if (existing->revision != expected_message_revision)
        return apply_error(MessageHistoryApplyError::stale_revision);
    bool attachment_present = false;
    for (u32 index = 0; index < message.attachments.count; ++index)
        attachment_present = attachment_present || message.attachments[index].id == expected_attachment_id;
    if (!attachment_present) return apply_error(MessageHistoryApplyError::attachment_missing);
    const MessageReconcileResult validation = message_reconcile_validate_create(
        timeline->store, message, resolved_availability(message, empty_content_availability));
    if (!validation.ok()) return apply_error(MessageHistoryApplyError::reconcile);
    const MessageReconcileResult updated = message_reconcile_create(
        timeline->store, message, resolved_availability(message, empty_content_availability));
    if (!updated.ok() || updated.inserted) return apply_error(MessageHistoryApplyError::reconcile, true);
    const MessageRecord* resident = message_store_resolve(*timeline->store, updated.handle);
    if (!resident ||
        !message_rich_store_apply(timeline->rich_store, message.id, resident->revision, message).ok())
        return apply_error(MessageHistoryApplyError::rich_store, true);
    MessageHistoryApplyResult result{};
    result.invalidation = MessageTimelineInvalidation{updated.order_index, 1, false, false};
    ++timeline->applied;
    return result;
}

void message_history_attachment_reset(AttachmentRefresh* refresh) noexcept {
    if (refresh) reset_value<AttachmentRefresh>(refresh);
}

bool message_history_attachment_tick(AttachmentRefresh* refresh, u64 now_ms) noexcept {
    if (refresh->state == AttachmentRefreshState::waiting_retry && now_ms >= refresh->retry_at_ms) {
        refresh->retry_at_ms = 0;
        refresh->state = AttachmentRefreshState::request_required;
    }
    return true;
}

bool message_history_attachment_queue(AttachmentRefresh* refresh, u64 channel_id, u64 message_id,
                                      u32 message_revision, u64 attachment_id) noexcept {
    if (channel_id == 0 || message_id == 0 || message_revision == 0 || attachment_id == 0) return false;
    if (refresh->state != AttachmentRefreshState::idle) {
        return refresh->channel_id == channel_id && refresh->message_id == message_id &&
               refresh->attachment_id == attachment_id;
    }
    refresh->channel_id = channel_id;
    refresh->message_id = message_id;
    refresh->attachment_id = attachment_id;
    refresh->source_message_revision = message_revision;
    refresh->state = AttachmentRefreshState::request_required;
    return true;
}

MessageHistoryRestResult message_history_jump_accept_rest(
    MessageTimeline* timeline, UserStore* users, GuildMemberStore* members,
    ChatStateStore* state, const RestClientResponse& response, Utf8View body,
    u64 target_channel_id, u64 target_message_id, const MessageHistoryDecodeScratch& scratch,
    MessageContentAvailability empty_content_availability) noexcept {
    MessageHistoryRestResult result{};
    result.disposition = MessageHistoryRestDisposition::failed;
    if (target_channel_id == 0 || target_message_id == 0 ||
        (!body.data && body.bytes != 0) || response.body_bytes != body.bytes) {
        result.error = MessageHistoryRestError::invalid_input;
        return result;
    }
    if (!response.transport_ok()) {
        result.error = MessageHistoryRestError::transport;
        return result;
    }
    if (response.status_code == 429) {
        result.error = MessageHistoryRestError::rate_limit;
        return result;
    }
    if (response.status_code != 200) {
        result.error = MessageHistoryRestError::http_status;
        return result;
    }
    result.decode = decode_page(body, scratch);
    const ConstSlice<GatewayMessageEvent> decoded{scratch.messages.data, result.decode.page.count};
    bool target_present = false;
    for (u32 index = 0; result.decode.ok() && index < decoded.count; ++index) {
        target_present = target_present || (decoded[index].id == target_message_id &&
                                            decoded[index].channel_id == target_channel_id);
    }
    if (!result.decode.ok() || !target_present) {
        result.error = MessageHistoryRestError::decode;
        return result;
    }
    if (!message_history_observe_page(users, members, state, decoded)) {
        result.error = MessageHistoryRestError::apply;
        return result;
    }
    if (!message_timeline_reset(timeline)) {
        result.apply = apply_error(MessageHistoryApplyError::ui_mutation, true);
        result.error = MessageHistoryRestError::apply;
        return result;
    }
    result.apply = message_timeline_apply_history_page(timeline, decoded, MessageHistoryDirection::newer,
                                                       empty_content_availability);
    if (!result.apply.ok() || !message_history_apply_mention_flags(timeline, state, decoded)) {
        if (result.apply.ok()) result.apply = apply_error(MessageHistoryApplyError::ui_mutation, true);
        result.error = MessageHistoryRestError::apply;
        return result;
    }
    result.disposition = MessageHistoryRestDisposition::applied;
    return result;
}

MessageHistoryJumpEdges message_history_jump_edges(ConstSlice<GatewayMessageEvent> page, u64 target_message_id,
                                                   u32 request_limit, u64 channel_last_message_id) noexcept {
    MessageHistoryJumpEdges edges{true, true};
    if (!page.data || page.count == 0 || target_message_id == 0 || request_limit == 0) return edges;
    // Pages are newest first. The official client sorts [target, ...page] ascending and
    // takes the target's index: the rows strictly older than it.
    u32 older = 0;
    for (u32 index = 0; index < page.count; ++index) older += page[index].id < target_message_id ? 1u : 0u;
    const u32 after_half = request_limit / 2u;
    const u32 before_half = after_half + request_limit % 2u;
    if (older + 1u < before_half) edges.more_before = false;
    if (page.count - older < after_half) edges.more_after = false;
    const u64 newest = page[0].id;
    if (edges.more_after && channel_last_message_id != 0 && newest == channel_last_message_id)
        edges.more_after = false;
    // A create observed after the server built this page is newer than its
    // newest row; reaching the present must still fetch it.
    if (!edges.more_after && channel_last_message_id > newest) edges.more_after = true;
    return edges;
}

bool message_history_jump_settle(MessageHistoryCatchup* catchup, MessageHistoryOlder* older,
                                 MessageEventPump* pump, u64 channel_id,
                                 ConstSlice<GatewayMessageEvent> page, MessageHistoryJumpEdges edges) noexcept {
    if (!pump->timeline || channel_id == 0 || (!page.data && page.count)) return false;
    MessageTimeline& timeline = *pump->timeline;
    // Browsing stays ready (older paging, attachment and reply refreshes): a
    // detached window waits paused for the reader to approach its bottom.
    reset_value<MessageHistoryCatchup>(catchup);
    catchup->channel_id = channel_id;
    catchup->deferred_mark = timeline.deferred;
    catchup->incremental = edges.more_after;
    catchup->state = edges.more_after ? MessageHistoryCatchupState::paused : MessageHistoryCatchupState::complete;
    reset_value<MessageHistoryOlder>(older);
    older->channel_id = channel_id;
    if (!edges.more_before && page.count) {
        older->cursor_before = page[page.count - 1].id;
        older->state = MessageHistoryOlderState::exhausted;
    }
    timeline.newer_refetch_required = edges.more_after;
    pump->catchup_required = false;
    if (edges.more_after) timeline.follow_bottom = false;
    return true;
}

bool message_history_jump_to_present(MessageHistoryCatchup* catchup, MessageHistoryOlder* older,
                                     MessageEventPump* pump, u64 channel_id, u32 request_limit) noexcept {
    if (!pump->timeline || !pump->timeline->store || channel_id == 0 ||
        request_limit == 0)
        return false;
    MessageTimeline& timeline = *pump->timeline;
    if (!timeline.newer_refetch_required || timeline.store->count == 0 ||
        !(catchup->incremental || message_history_browsing_ready(catchup->state)))
        return false;
    // An in-flight page for the old window no longer matches its owner state
    // (catch-up request_required, older idle) and is discarded as stale.
    if (!message_timeline_reset(&timeline) || !message_timeline_set_scroll(&timeline, 0, true))
        return false;
    reset_value<MessageHistoryOlder>(older);
    pump->catchup_required = true;
    timeline.newer_refetch_required = true;
    return message_history_catchup_begin(catchup, pump, channel_id, request_limit);
}

MessageHistoryRestResult message_history_attachment_accept_rest(
    AttachmentRefresh* refresh, MessageTimeline* timeline, const RestClientResponse& response,
    Utf8View body, const MessageHistoryDecodeScratch& scratch,
    MessageContentAvailability empty_content_availability) noexcept {
    MessageHistoryRestResult result{};
    result.disposition = MessageHistoryRestDisposition::failed;
    if (refresh->state != AttachmentRefreshState::awaiting_response ||
        (!body.data && body.bytes != 0) || response.body_bytes != body.bytes) {
        result.error = MessageHistoryRestError::invalid_input;
        return result;
    }
    if (!response.transport_ok()) {
        result.error = MessageHistoryRestError::transport;
        message_history_attachment_reset(refresh);
        return result;
    }
    if (response.status_code == 429) {
        if (response.rate_limited && response.retry_at_ms != 0) {
            refresh->retry_at_ms = response.retry_at_ms;
            refresh->state = AttachmentRefreshState::waiting_retry;
            result.disposition = MessageHistoryRestDisposition::retry_scheduled;
            return result;
        }
        result.error = MessageHistoryRestError::rate_limit;
        message_history_attachment_reset(refresh);
        return result;
    }
    if (response.status_code != 200) {
        result.error = MessageHistoryRestError::http_status;
        message_history_attachment_reset(refresh);
        return result;
    }
    result.decode = decode_page(body, scratch);
    if (!result.decode.ok() || result.decode.page.count != 1) {
        result.error = MessageHistoryRestError::decode;
        message_history_attachment_reset(refresh);
        return result;
    }
    result.apply = message_history_refresh_attachment(timeline, scratch.messages[0], refresh->message_id,
                                                      refresh->channel_id, refresh->source_message_revision,
                                                      refresh->attachment_id, empty_content_availability);
    const bool superseded = result.apply.error == MessageHistoryApplyError::not_found ||
                            result.apply.error == MessageHistoryApplyError::stale_revision ||
                            result.apply.error == MessageHistoryApplyError::attachment_missing;
    if (!result.apply.ok() && !superseded) {
        result.error = MessageHistoryRestError::apply;
    } else {
        result.disposition = MessageHistoryRestDisposition::applied;
    }
    message_history_attachment_reset(refresh);
    return result;
}

bool message_history_reply_queue(ReplyReferenceRefresh* refresh, const MessageTimeline& timeline,
                                 u64 channel_id, u64 now_ms) noexcept {
    if (!channel_id || !timeline.store || !timeline.rich_store) return false;
    if (refresh->channel_id != channel_id) *refresh = {channel_id};
    if (refresh->state == AttachmentRefreshState::waiting_retry && now_ms >= refresh->retry_at_ms) {
        refresh->state = AttachmentRefreshState::request_required;
        refresh->retry_at_ms = 0;
    }
    if (refresh->state != AttachmentRefreshState::idle) return true;
    // Each change to a message or its quote raises one of these counts. A timeline reset sets them to zero
    // and raises the generation. While all of them and the completed mark stay, a scan that found no quote
    // to refresh finds none again.
    const MessageStore& store = *timeline.store;
    const u64 mutations = u64{store.created} + store.updated + store.deleted + timeline.rich_store->updated +
                          timeline.rich_store->deleted + 1;
    if (refresh->quiet_mutations == mutations && refresh->quiet_generation == timeline.reset_generation &&
        refresh->quiet_through_id == refresh->completed_through_id) return true;
    for (u32 i = 0; i < store.count; ++i) {
        const auto* record = message_store_ordered_record(store, i);
        if (!record || record->channel_id != channel_id || record->id <= refresh->completed_through_id ||
            record->content_availability != MessageContentAvailability::available ||
            record->delivery != MessageDeliveryState::authoritative) continue;
        const auto* rich = message_rich_store_find(*timeline.rich_store, record->id);
        if (!rich || rich->message_revision != record->revision ||
            rich->reference.state != GatewayMessageReferenceState::unknown || !rich->reference.message_id) continue;
        refresh->message_id = record->id;
        refresh->reference_id = rich->reference.message_id;
        refresh->state = AttachmentRefreshState::request_required;
        return true;
    }
    refresh->quiet_mutations = mutations;
    refresh->quiet_through_id = refresh->completed_through_id;
    refresh->quiet_generation = timeline.reset_generation;
    return true;
}

MessageHistoryRestResult message_history_reply_accept_rest(
    ReplyReferenceRefresh* refresh, MessageTimeline* timeline, UserStore* users,
    const RestClientResponse& response, Utf8View body,
    const MessageHistoryDecodeScratch& scratch) noexcept {
    MessageHistoryRestResult result{};
    result.disposition = MessageHistoryRestDisposition::applied;
    if (!timeline->store || !timeline->rich_store ||
        refresh->state != AttachmentRefreshState::awaiting_response || response.body_bytes != body.bytes) {
        result.error = MessageHistoryRestError::invalid_input;
        return result;
    }
    if (response.status_code == 429 && response.rate_limited && response.retry_at_ms) {
        refresh->state = AttachmentRefreshState::waiting_retry;
        refresh->retry_at_ms = response.retry_at_ms;
        result.disposition = MessageHistoryRestDisposition::retry_scheduled;
        return result;
    }
    // A failed passive quote refresh must not reset the channel or loop forever.
    refresh->state = AttachmentRefreshState::idle;
    refresh->completed_through_id = maximum(refresh->completed_through_id, refresh->message_id);
    if (!response.transport_ok() || response.status_code != 200) return result;
    result.decode = decode_page(body, scratch);
    if (!result.decode.ok()) { result.error = MessageHistoryRestError::decode; return result; }
    for (u32 i = 0; i < result.decode.page.count; ++i) {
        const auto& source = scratch.messages[i];
        if (source.id != refresh->message_id || source.channel_id != refresh->channel_id ||
            source.reference.message_id != refresh->reference_id ||
            !(source.fields & gateway_message_field_referenced_message)) continue;
        const auto found = message_store_find(*timeline->store, source.id);
        const auto* record = found.ok() ? message_store_resolve(*timeline->store, found.handle) : nullptr;
        const auto* rich = message_rich_store_find(*timeline->rich_store, source.id);
        if (!record || record->channel_id != refresh->channel_id) break;
        result.apply.resident = 1;
        if (!rich || rich->message_revision != record->revision ||
            rich->reference.message_id != refresh->reference_id ||
            rich->reference.state != GatewayMessageReferenceState::unknown)
            break;
        GatewayMessageEvent quote{};
        quote.id = source.id;
        quote.fields = gateway_message_field_message_reference | gateway_message_field_referenced_message;
        quote.reference = source.reference;
        if (!observe_history_users(users, {&quote, 1}) ||
            !message_rich_store_apply(timeline->rich_store, source.id, record->revision, quote).ok()) {
            result.error = MessageHistoryRestError::apply;
            break;
        }
        result.apply.invalidation = {found.order_index, 1, false, false};
        break;
    }
    return result;
}

bool message_history_catchup_begin(MessageHistoryCatchup* catchup, MessageEventPump* pump, u64 channel_id,
                                   u32 request_limit) noexcept {
    if (!catchup || !pump || !pump->timeline || !pump->timeline->store || channel_id == 0 ||
        request_limit == 0 || request_limit > kMessageHistoryMaximumMessages ||
        (!pump->catchup_required && !pump->timeline->newer_refetch_required))
        return false;
    reset_value<MessageHistoryCatchup>(catchup);
    catchup->channel_id = channel_id;
    const MessageStore& store = *pump->timeline->store;
    const u32 resident_capacity = minimum(store.capacity, pump->timeline->list->capacity);
    if (resident_capacity == 0) return false;
    catchup->request_limit = minimum(request_limit, resident_capacity);
    // A window shown away from its newest rows (a restored reading position) waits paused, as a jump's
    // does, until the reader nears them; paging toward older messages stays open meanwhile.
    if (!pump->timeline->follow_bottom && !message_history_newer_prefetch_needed(*pump->timeline)) {
        catchup->state = MessageHistoryCatchupState::paused;
        return false;
    }
    catchup->incremental = !pump->timeline->follow_bottom;
    catchup->deferred_mark = pump->timeline->deferred;
    for (u32 i = store.count; i != 0; --i) {
        const MessageRecord* last = message_store_ordered_record(store, i - 1);
        if (!last || last->channel_id != channel_id) {
            catchup->state = MessageHistoryCatchupState::failed;
            catchup->last_failure = MessageHistoryCatchupFailure::apply;
            return false;
        }
        if (last->delivery != MessageDeliveryState::authoritative) continue;
        catchup->cursor_after = last->id;
        break;
    }
    pump->catchup_required = true;
    pump->timeline->newer_refetch_required = true;
    catchup->state = MessageHistoryCatchupState::request_required;
    return true;
}

void message_history_catchup_complete(MessageHistoryCatchup* catchup, MessageEventPump* pump) noexcept {
    catchup->state = MessageHistoryCatchupState::complete;
    pump->catchup_required = false;
    pump->resync_required = false;
    pump->timeline->newer_refetch_required = false;
}

#if defined(MAICORD_ACCOUNT_IMAGE)
bool message_history_catchup_begin_reconcile(MessageHistoryCatchup* catchup, MessageEventPump* pump, u64 channel_id,
                                             u32 request_limit) noexcept {
    if (!pump || !pump->timeline) return false;
    pump->catchup_required = true;
    // A plain begin checks the window; its cursor and its pause for a reading position do not apply.
    if (!message_history_catchup_begin(catchup, pump, channel_id, request_limit) &&
        catchup->state != MessageHistoryCatchupState::paused)
        return false;
    catchup->cursor_after = 0;
    catchup->incremental = false;
    catchup->deferred_mark = pump->timeline->deferred;
    catchup->reconcile = true;
    const MessageRecord* newest = message_timeline_authoritative_edge(*pump->timeline->store, true);
    catchup->reconcile_through = newest ? newest->id : 0;
    pump->catchup_required = true;
    pump->timeline->newer_refetch_required = true;
    catchup->state = MessageHistoryCatchupState::request_required;
    return true;
}
#endif

bool message_history_catchup_take_query(MessageHistoryCatchup* catchup,
                                        MessageHistoryQuery* query) noexcept {
    if (catchup->state != MessageHistoryCatchupState::request_required) return false;
    *query = MessageHistoryQuery{catchup->cursor_after, catchup->request_limit,
                                 catchup->cursor_after == 0 ? MessageHistoryPosition::latest
                                                                   : MessageHistoryPosition::after};
    catchup->state = MessageHistoryCatchupState::awaiting_page;
    return true;
}

bool message_history_catchup_tick(MessageHistoryCatchup* catchup, u64 now_ms) noexcept {
    return catchup && page_tick(page_load(catchup), now_ms);
}

bool message_history_catchup_fail(MessageHistoryCatchup* catchup,
                                  MessageHistoryCatchupFailure failure) noexcept {
    return page_fail(catchup, failure);
}

MessageHistoryApplyResult message_history_catchup_apply_page(
    MessageHistoryCatchup* catchup, MessageEventPump* pump, const MessageHistoryPage& page,
    ConstSlice<GatewayMessageEvent> messages, MessageContentAvailability empty_content_availability,
    u64 channel_last_message_id) noexcept {
    if (!catchup || !pump || !pump->timeline ||
        catchup->state != MessageHistoryCatchupState::awaiting_page ||
        !page_matches_summary(page, messages) ||
        (messages.count != 0 && page.channel_id != catchup->channel_id)) {
        page_fail(catchup, MessageHistoryCatchupFailure::decode);
        return apply_error(MessageHistoryApplyError::invalid_page);
    }
    // Browsing forward extends the loaded window without jumping to its new
    // bottom, even if a wheel gesture reached the old edge during the request.
    if (catchup->incremental) pump->timeline->follow_bottom = false;
    catchup->latest_short = catchup->cursor_after == 0 && messages.count != 0 &&
                            messages.count < catchup->request_limit;
#if defined(MAICORD_ACCOUNT_IMAGE)
    // The latest page decides the window it answers for; the apply below adds its other messages.
    if (catchup->reconcile) {
        catchup->reconcile = false;
        const MessageTimelineApplyResult reconciled = message_timeline_reconcile_page(
            pump->timeline, messages, messages.count < catchup->request_limit, catchup->reconcile_through,
            empty_content_availability);
        if (!reconciled.ok()) {
            page_fail(catchup, MessageHistoryCatchupFailure::apply);
            pump->resync_required = true;
            return apply_error(MessageHistoryApplyError::reconcile, true);
        }
    }
#endif
    // A latest page (no resident cursor) is the whole newest window; anything
    // resident arrived during the request.
    const MessageHistoryApplyResult applied =
        message_timeline_apply_history_page(pump->timeline, messages, MessageHistoryDirection::newer,
                                            empty_content_availability, catchup->cursor_after == 0);
    if (!applied.ok()) {
        page_fail(catchup, MessageHistoryCatchupFailure::apply);
        if (applied.destructive_failure) pump->resync_required = true;
        return applied;
    }
    catchup->transient_retries = 0;
    const bool deferred_since_basis = pump->timeline->deferred != catchup->deferred_mark;
    catchup->deferred_mark = pump->timeline->deferred;
    // A full page that holds the channel's last message is its tail, as Discord's client reads it.
    const bool tail_reached = messages.count < catchup->request_limit ||
                              (channel_last_message_id && page.newest_id >= channel_last_message_id);
    if (tail_reached && deferred_since_basis) {
        // The tail moved while this page was in flight: its deferred rows are
        // newer than the page, so the gap is not closed yet.
        if (messages.count) catchup->cursor_after = page.newest_id;
        catchup->state = MessageHistoryCatchupState::request_required;
    } else if (tail_reached) {
        message_history_catchup_complete(catchup, pump);
    } else {
        catchup->cursor_after = page.newest_id;
        catchup->state = catchup->incremental ? MessageHistoryCatchupState::paused : MessageHistoryCatchupState::request_required;
        if (catchup->incremental) pump->catchup_required = false;
    }
    return applied;
}

bool message_history_older_prefetch_needed(const MessageTimeline& timeline) noexcept {
    // A pane its messages don't fill has nothing to scroll toward the start, so it is always near it.
    return timeline.list && timeline.viewport_units != 0 && timeline.list->count != 0 &&
           (timeline.list->total_units <= timeline.viewport_units ||
            timeline.scroll_units <= ui_extent_units(500.0f));
}

bool message_history_newer_prefetch_needed(const MessageTimeline& timeline) noexcept {
    if (!timeline.newer_refetch_required || !timeline.list || !timeline.list->count || !timeline.viewport_units) return false;
    const u64 maximum = timeline.list->total_units > timeline.viewport_units ? timeline.list->total_units - timeline.viewport_units : 0;
    return maximum - minimum(maximum, timeline.scroll_units) <= ui_extent_units(500.0f);
}

bool message_history_window_retainable(const MessageHistoryCatchup& catchup, const MessageHistoryOlder& older,
                                       const MessageTimeline& timeline, u64 channel_id) noexcept {
    if (!channel_id || !timeline.store || catchup.channel_id != channel_id ||
        !message_history_browsing_ready(catchup.state))
        return false;
    if (older.channel_id == channel_id && older.state == MessageHistoryOlderState::exhausted) return true;
    u32 rows = 0;
    for (u32 index = 0; index < timeline.store->count; ++index) {
        const MessageRecord* record = message_store_ordered_record(*timeline.store, index);
        if (record && record->delivery == MessageDeliveryState::authoritative) ++rows;
    }
    return rows >= catchup.request_limit;
}

bool message_history_older_demand(MessageHistoryOlder* older, const MessageTimeline* timeline,
                                  u64 channel_id, u32 request_limit) noexcept {
    if (!timeline->store || !timeline->list || channel_id == 0 ||
        request_limit == 0 || request_limit > kMessageHistoryMaximumMessages ||
        (older->channel_id != 0 && older->channel_id != channel_id))
        return false;
    if (older->state == MessageHistoryOlderState::exhausted) {
        const auto* first = message_timeline_authoritative_edge(*timeline->store, false);
        if (first && older->cursor_before && first->id > older->cursor_before) older->state = MessageHistoryOlderState::idle;
    }
    if (older->state != MessageHistoryOlderState::idle) return true;
    const MessageStore& store = *timeline->store;
    const u32 resident_capacity = minimum(store.capacity, timeline->list->capacity);
    if (resident_capacity == 0 || store.count != timeline->list->count) return false;
    older->channel_id = channel_id;
    older->request_limit = minimum(request_limit, resident_capacity);
    if (store.count == 0) {
        older->state = MessageHistoryOlderState::exhausted;
        return true;
    }
    const MessageRecord* first = message_timeline_authoritative_edge(store, false);
    if (!first) { older->state = MessageHistoryOlderState::idle; older->cursor_before = 0; return true; }
    if (first->channel_id != channel_id || first->id == 0) {
        older->state = MessageHistoryOlderState::failed;
        older->last_failure = MessageHistoryCatchupFailure::apply;
        return false;
    }
    older->cursor_before = first->id;
    older->state = MessageHistoryOlderState::request_required;
    return true;
}

bool message_history_older_take_query(MessageHistoryOlder* older,
                                      MessageHistoryQuery* query) noexcept {
    if (older->cursor_before == 0 ||
        older->state != MessageHistoryOlderState::request_required)
        return false;
    *query = MessageHistoryQuery{older->cursor_before, older->request_limit,
                                 MessageHistoryPosition::before};
    older->state = MessageHistoryOlderState::awaiting_page;
    return true;
}

bool message_history_older_tick(MessageHistoryOlder* older, u64 now_ms) noexcept {
    return older && page_tick(page_load(older), now_ms);
}

bool message_history_older_fail(MessageHistoryOlder* older, MessageHistoryCatchupFailure failure) noexcept {
    return page_fail(older, failure);
}

MessageHistoryApplyResult message_history_older_apply_page(
    MessageHistoryOlder* older, MessageTimeline* timeline, const MessageHistoryPage& page,
    ConstSlice<GatewayMessageEvent> messages,
    MessageContentAvailability empty_content_availability) noexcept {
    if (!older || !timeline || older->state != MessageHistoryOlderState::awaiting_page ||
        !page_matches_summary(page, messages) || messages.count > older->request_limit ||
        (messages.count != 0 &&
         (page.channel_id != older->channel_id || page.newest_id >= older->cursor_before))) {
        page_fail(older, MessageHistoryCatchupFailure::decode);
        return apply_error(MessageHistoryApplyError::invalid_page);
    }
    const MessageHistoryApplyResult applied = message_timeline_apply_history_page(
        timeline, messages, MessageHistoryDirection::older, empty_content_availability);
    if (!applied.ok()) {
        page_fail(older, MessageHistoryCatchupFailure::apply);
        return applied;
    }
    older->transient_retries = 0;
    // Older paging is a sliding resident window. If the tail was evicted,
    // remember that the resident newest edge is incomplete. The catch-up
    // scheduler waits until the user returns to the bottom before refilling
    // that edge, so scrolling backward never permanently loses newer rows.
    if (applied.evicted != 0) timeline->newer_refetch_required = true;
    if (messages.count == 0 || messages.count < older->request_limit) {
        if (messages.count) older->cursor_before = page.oldest_id;
        older->state = MessageHistoryOlderState::exhausted;
    } else {
        older->cursor_before = page.oldest_id;
        older->state = MessageHistoryOlderState::idle;
    }
    return applied;
}

MessageHistoryRestResult message_history_catchup_accept_rest(
    MessageHistoryCatchup* catchup, MessageEventPump* pump, const RestClientResponse& response,
    const Utf8View& body, const MessageHistoryDecodeScratch& scratch,
    MessageContentAvailability empty_content_availability, u64 now_ms) noexcept {
    return accept_page_rest(catchup, pump, nullptr, pump->timeline, pump->users, pump->members, pump->state, response,
                            body, scratch, empty_content_availability, now_ms);
}

MessageHistoryRestResult message_history_older_accept_rest(
    MessageHistoryOlder* older, MessageTimeline* timeline, UserStore* users,
    ChatStateStore* state, GuildMemberStore* members, const RestClientResponse& response,
    Utf8View body, const MessageHistoryDecodeScratch& scratch,
    MessageContentAvailability empty_content_availability, u64 now_ms) noexcept {
    return accept_page_rest(nullptr, nullptr, older, timeline, users, members, state, response, body, scratch,
                            empty_content_availability, now_ms);
}

}
