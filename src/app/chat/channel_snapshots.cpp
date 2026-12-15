#include "channel_snapshots.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/core/memory.hpp"

#include "channel_authority.hpp"
#include "../shell/state.hpp"
#include "../shell/memory_summary.hpp"
#include "messages/history_decode.hpp"

#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"

#include "maicord/protocol/gateway/reaction_events.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"

namespace maicord::app_detail {
namespace {

MessageSnapshotCache g_snapshots;
ChannelPrefetch g_prefetch;
// A dispatch for the still-loaded channel arrived after selection moved away;
// the live window missed it, so it must not be retained.
bool g_active_missed;

MessageSnapshotCache& snapshots() noexcept {
    if (!g_snapshots.budget)
        message_snapshot_cache_initialize(&g_snapshots, kMessageSnapshotCacheBudgetBytes);
    return g_snapshots;
}

bool keep_readable(u64 channel_id) noexcept { return application_channel_readable(g_app, channel_id); }

}

void application_channel_snapshot_capture(u64 channel_id) noexcept {
    const bool missed = g_active_missed;
    g_active_missed = false;
    if (!channel_id || !g_app.account_ui) return;
    MessageSnapshotCache& cache = snapshots();
    if (system_memory_low()) {
        // The summary is rate-limited: a minute at least between two.
        application_memory_summary("memory_low");
        message_snapshot_cache_release(&cache);
        return;
    }
    message_snapshot_cache_prune(&cache, keep_readable);
    const MessageHistoryCatchup& catchup = g_app.message_catchup;
    const MessageHistoryOlder& older = g_app.message_older;
    const MessageTimeline& timeline = g_app.message_view.timeline;
    // The active channel never has an entry (restore consumes it), so an
    // incoherent or partial window is simply not retained.
    if (missed || !message_history_window_retainable(catchup, older, timeline, channel_id) ||
        g_app.message_pump.resync_required || g_app.pending_message_jump_message_id ||
        !application_channel_readable(g_app, channel_id))
        return;
    const bool exhausted = older.channel_id == channel_id && older.state == MessageHistoryOlderState::exhausted;
    if (!message_snapshot_cache_capture(&cache, timeline,
                                        {channel_id, exhausted ? older.cursor_before : 0, exhausted,
                                         !timeline.newer_refetch_required, false}))
        log_u64(LogLevel::info, "snapshot", "capture_skipped", channel_id);
}

bool application_channel_snapshot_restore(u64 channel_id) noexcept {
    if (!channel_id || !g_app.account_ui) return false;
    MessageSnapshotCache& cache = snapshots();
    if (!message_snapshot_cache_find(cache, channel_id)) return false;
    const auto& state = g_app.account_ui->chat_state;
    const auto* channel = chat_state_store_find_channel(state, channel_id);
    if (!channel || !application_channel_record_readable(state, *channel)) {
        message_snapshot_cache_drop(&cache, channel_id);
        return false;
    }
    const MessageSnapshotRestoreResult restored = message_snapshot_cache_restore(
        &cache, channel_id, channel->last_message_id, kMessageHistoryRequestLimit, &g_app.message_view.timeline);
    if (restored.status != MessageSnapshotRestoreStatus::restored) {
        log_u64(LogLevel::info, "snapshot", restored.status == MessageSnapshotRestoreStatus::gap
                                                ? "restore_gap" : "restore_failed", channel_id);
        return false;
    }
    if (restored.older_exhausted) {
        reset_value<MessageHistoryOlder>(&g_app.message_older);
        g_app.message_older.channel_id = channel_id;
        g_app.message_older.cursor_before = restored.older_cursor;
        g_app.message_older.state = MessageHistoryOlderState::exhausted;
    }
    return true;
}

void application_channel_snapshots_reset() noexcept {
    message_snapshot_cache_release(&g_snapshots);
    reset_value<ChannelPrefetch>(&g_prefetch);
    g_active_missed = false;
}

#if defined(MAICORD_ACCOUNT_IMAGE)
bool application_channel_snapshots_image(u8 page, AccountImage* image) noexcept {
    AccountUiRuntime* ui = g_app.account_ui;
    MessageSnapshotCache& cache = snapshots();
    const u64 channel_id = ui ? ui->active_channel_id : 0;
    const MessageHistoryOlder& older = g_app.message_older;
    const MessageTimeline& timeline = g_app.message_view.timeline;
    const bool exhausted = older.channel_id == channel_id && older.state == MessageHistoryOlderState::exhausted;
    const bool shown = channel_id && !g_active_missed && !g_app.message_pump.resync_required &&
                       !g_app.pending_message_jump_message_id &&
                       message_history_window_retainable(g_app.message_catchup, older, timeline, channel_id) &&
                       message_snapshot_cache_capture(&cache, timeline,
                                                      {channel_id, exhausted ? older.cursor_before : 0, exhausted,
                                                       !timeline.newer_refetch_required, false});
    const bool captured = account_pages_capture(cache, page, image);
    if (shown) message_snapshot_cache_drop(&cache, channel_id);
    return captured;
}

bool application_channel_snapshots_restore_image(const AccountImage& image, u8* page) noexcept {
    return account_pages_restore(image, &snapshots(), page);
}
#endif

void application_channel_snapshots_observe(void*, const GatewayClientEvent& event, ConstSlice<u8> payload,
                                           MessageContentAvailability availability) noexcept {
    AccountUiRuntime* ui = g_app.account_ui;
    if (!ui) return;
    u64 channel_id = event.message.channel_id;
    if (event.dispatch_kind == GatewayClientDispatchKind::message_reaction_add ||
        event.dispatch_kind == GatewayClientDispatchKind::message_reaction_remove ||
        event.dispatch_kind == GatewayClientDispatchKind::message_reaction_remove_all ||
        event.dispatch_kind == GatewayClientDispatchKind::message_reaction_remove_emoji) {
        GatewayMessageReactionEvent reaction{};
        channel_id = gateway_client_event_as_message_reaction(event, payload, &reaction) ? reaction.channel_id : 0;
    }
    if (channel_id && channel_id == ui->active_channel_id) g_active_missed = true;
    message_snapshot_cache_observe(&g_snapshots, event, payload, g_app.message_pump.bulk_id_scratch,
                                   ui->chat_state.self_user_id, availability);
}

void application_channel_prefetch_press(u64 channel_id) noexcept {
    channel_prefetch_press(&g_prefetch, channel_id, clock_monotonic_milliseconds());
}

u64 application_channel_prefetch_next_wake() noexcept {
    return g_app.account_ui ? channel_prefetch_next_wake(g_prefetch) : 0;
}

u64 application_channel_prefetch_take(u64 now_ms) noexcept {
    const u64 channel_id = channel_prefetch_due(g_prefetch, now_ms);
    AccountUiRuntime* ui = g_app.account_ui;
    if (!channel_id || !ui) return 0;
    if (channel_id == ui->active_channel_id || channel_id == ui->chat_state.selected_channel_id ||
        message_snapshot_cache_find(snapshots(), channel_id) || g_app.message_pump.resync_required ||
        !application_channel_readable(g_app, channel_id)) {
        channel_prefetch_skip(&g_prefetch);
        return 0;
    }
    return channel_id;
}

void application_channel_prefetch_submitted(u64 channel_id, u64 request_id, u64 now_ms) noexcept {
    channel_prefetch_submitted(&g_prefetch, channel_id, request_id, now_ms);
}

void application_channel_prefetch_skip() noexcept { channel_prefetch_skip(&g_prefetch); }

bool application_channel_prefetch_adopt(u64 request_id) noexcept {
    AccountUiRuntime* ui = g_app.account_ui;
    MessageHistoryCatchup& catchup = g_app.message_catchup;
    MessageHistoryQuery query{};
    if (!ui || !ui->active_channel_id || catchup.channel_id != ui->active_channel_id ||
        catchup.state != MessageHistoryCatchupState::request_required || catchup.cursor_after != 0 ||
        catchup.request_limit != kMessageHistoryRequestLimit ||
        !channel_prefetch_adopt(&g_prefetch, request_id, ui->active_channel_id))
        return false;
    return message_history_catchup_take_query(&catchup, &query);
}

bool application_channel_prefetch_response(const RestClientResponse& response, Utf8View body) noexcept {
    const u64 channel_id = g_prefetch.inflight_channel_id;
    const u64 now_ms = clock_monotonic_milliseconds();
    if (!channel_prefetch_complete(&g_prefetch, response.request_id, now_ms)) return true;
    AccountUiRuntime* ui = g_app.account_ui;
    if (!ui || !channel_id || channel_id == ui->active_channel_id || !response.transport_ok() ||
        response.status_code != 200 || !body.data || !body.bytes || body.bytes != response.body_bytes ||
        message_snapshot_cache_find(snapshots(), channel_id) || !application_channel_readable(g_app, channel_id))
        return true;
    MessageHistoryDecodeScratch scratch;
    if (!application_message_decode_scratch(*ui, &scratch, body)) return true;
    const MessageHistoryDecodeResult decoded = decode_message_history_page(
        body, scratch.page_structurals, scratch.maximum_depth, scratch.content,
        scratch.messages, scratch.self_user_id, scratch.mention_users, scratch.rich);
    if (!decoded.ok() || !decoded.page.count || decoded.page.channel_id != channel_id) return true;
    const ConstSlice<GatewayMessageEvent> messages{scratch.messages.data, decoded.page.count};
    if (!message_history_observe_page(&ui->user_store, &ui->guild_member_store, &ui->chat_state, messages))
        return true;
    if (!application_message_history_publish_polls(*ui, messages)) return true;
    if (!message_snapshot_cache_capture_page(&g_snapshots, channel_id, messages, &ui->chat_state,
                                             MessageContentAvailability::unknown,
                                             g_app.message_view.timeline.default_item_units,
                                             decoded.page.count < kMessageHistoryRequestLimit))
        log_u64(LogLevel::info, "snapshot", "prefetch_capture_skipped", channel_id);
    return true;
}

}
