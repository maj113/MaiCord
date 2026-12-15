#pragma once

#include "maicord/model/chat/message_reconcile.hpp"
#include "maicord/ui/layout/virtual_list.hpp"

namespace maicord {

struct GatewayMessageAttachment;
struct GatewayMessageInteraction;
struct MessageRichStore;

struct GatewayClientEvent;

enum class GatewayMessageApplyKind : u8 { none, created, updated, deleted, bulk_deleted, deferred };

enum class MessageTimelineError : u8 {
    none,
    invalid_input,
    count_mismatch,
    ui_capacity,
    invalid_payload,
    unsupported_event,
    reconcile,
    ui_mutation,
    rich_store,
};

struct MessageTimelineInvalidation {
    u32 first;
    u32 count;
    bool structural;
    bool scroll_changed;
};

struct MessageTimelineApplyResult {
    MessageReconcileResult mutation;
    MessageBulkReconcileResult bulk;
    MessageTimelineInvalidation invalidation;
    u32 evicted;
    GatewayMessageApplyKind kind;
    MessageTimelineError error;

    constexpr bool ok() const noexcept { return error == MessageTimelineError::none; }
};

// Whether a deleted message stays on screen as a tombstone (plugins that keep deletions); null when none do.
inline bool (*g_message_retain_query)(u64 message_id) noexcept = nullptr;

struct MessageTimeline {
    MessageStore* store;
    MessageRichStore* rich_store;
    UiVariableList* list;
    u64 scroll_units;
    // Cumulative coordinate translation caused by layout/history anchoring,
    // excluding deliberate scrolling. Animations follow this translation.
    double scroll_origin_units;
    u64 viewport_units;
    u32 default_item_units;
    u32 applied;
    u32 evicted;
    u32 deferred;
    u32 history_pages;
    u32 reset_generation;
    bool follow_bottom;
    bool newer_refetch_required;
    // The live timeline asks g_message_retain_query before it forgets a deleted message; scratch
    // timelines never do. message_timeline_reset keeps it.
    bool retains;
};

bool message_timeline_initialize(MessageTimeline* timeline, MessageStore* store, UiVariableList* list,
                                 u32 default_item_units, u64 viewport_units, bool follow_bottom) noexcept;
bool message_timeline_bind_rich_store(MessageTimeline* timeline,
                                      MessageRichStore* rich_store) noexcept;
bool message_timeline_reset(MessageTimeline* timeline) noexcept;
bool message_timeline_set_viewport(MessageTimeline* timeline, u64 viewport_units) noexcept;
bool message_timeline_set_scroll(MessageTimeline* timeline, u64 scroll_units, bool follow_bottom) noexcept;
bool message_timeline_restore_scroll(MessageTimeline* timeline, u64 scroll_units, bool follow_bottom) noexcept;
// The scroll anchor to preserve across a list mutation: none while following the bottom.
UiScrollAnchor message_timeline_capture_anchor(const MessageTimeline& timeline) noexcept;
// Restores the scroll after a list mutation: the bottom when following, else the anchor, else `previous_scroll`.
void message_timeline_settle_scroll(MessageTimeline* timeline, UiScrollAnchor* anchor, u64 previous_scroll) noexcept;
// The bottom scroll offset: content height beyond the viewport, or 0.
u64 message_timeline_maximum_scroll(const MessageTimeline& timeline) noexcept;
// The oldest (or newest) confirmed message resident in `store`; null when it holds only local rows.
const MessageRecord* message_timeline_authoritative_edge(const MessageStore& store, bool newest) noexcept;
bool message_timeline_scroll_by(MessageTimeline* timeline, i64 delta_units, u64 bottom_tolerance_units,
                                bool* changed) noexcept;
// Scrolls to the start, or to the bottom and follows it.
bool message_timeline_scroll_to_edge(MessageTimeline* timeline, bool bottom, bool* changed) noexcept;
bool message_timeline_is_at_bottom(const MessageTimeline& timeline, u64 tolerance_units) noexcept;
bool message_timeline_set_item_height(MessageTimeline* timeline, u32 index, u32 item_units) noexcept;
MessageTimelineApplyResult message_timeline_insert_local(
    MessageTimeline* timeline, const MessageInput& input,
    const ConstSlice<GatewayMessageAttachment>& attachments = {}) noexcept;
MessageTimelineApplyResult message_timeline_remove_local(
    MessageTimeline* timeline, u64 message_id) noexcept;
// Puts a kept deleted message back as a tombstone (delivery retained), at its place in time, when
// it lies inside the resident window; reports inserted == false when it does not.
MessageTimelineApplyResult message_timeline_insert_retained(MessageTimeline* timeline, const MessageInput& input) noexcept;
bool message_timeline_set_delivery(MessageTimeline* timeline, u64 message_id,
                                   MessageDeliveryState delivery,
                                   MessageTimelineInvalidation* invalidation) noexcept;
// Gives a local preview the reply quote its echo will carry, so it groups and
// measures like the confirmed message. A non-resident target is left unquoted.
// False only for invalid input, a missing or confirmed record, or a rich-store failure.
bool message_timeline_set_local_reply(MessageTimeline* timeline, u64 message_id, u64 reply_message_id) noexcept;
// Gives a local command echo the "<user> used <command>" attribution its
// interaction response will carry. False for invalid input, a missing or
// confirmed record, or a rich-store failure.
bool message_timeline_set_local_interaction(MessageTimeline* timeline, u64 message_id,
                                            const GatewayMessageInteraction& interaction) noexcept;
// Applies a fully decoded authoritative create without a Gateway envelope or
// sequence. Shares resident eviction, rich content and layout with live events.
MessageTimelineApplyResult message_timeline_apply_created(
    MessageTimeline* timeline, const GatewayMessageEvent& message,
    MessageContentAvailability content_availability = MessageContentAvailability::available) noexcept;
MessageTimelineApplyResult message_timeline_apply_updated(
    MessageTimeline* timeline, const GatewayMessageEvent& message,
    MessageContentAvailability content_availability = MessageContentAvailability::available) noexcept;
MessageTimelineApplyResult message_timeline_apply(
    MessageTimeline* timeline, const GatewayClientEvent& event, const ConstSlice<u8>& payload,
    Slice<u64> bulk_ids,
    MessageContentAvailability content_availability = MessageContentAvailability::available) noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The resident window against a latest history page (newest first; it reaches the channel start when shorter than a
// page). Authoritative rows that it does not hold leave if they are at or below its newest message or `through`, the
// window's newest message when the page was asked for: inside its range they were deleted (a message a plugin keeps
// stays as a tombstone, as a live delete leaves it), below a full page they are unverified. Rows it holds take its
// content and reactions where they differ. Newer rows arrived while it was in flight and stay; the page's other
// messages are left to message_timeline_apply_history_page.
MessageTimelineApplyResult message_timeline_reconcile_page(
    MessageTimeline* timeline, ConstSlice<GatewayMessageEvent> page, bool reaches_start, u64 through,
    MessageContentAvailability content_availability = MessageContentAvailability::available) noexcept;
#endif

}
