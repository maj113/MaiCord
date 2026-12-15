#pragma once

#include "maicord/protocol/guild/channel_overview.hpp"

namespace maicord {
struct ChannelOverviewScope {
    u64 account_scope, profile_id, self_user_id, guild_id, channel_id;
    u16 channel_generation;
};
enum class ChannelOverviewPhase : u8 {
    empty,
    loading,
    ready,
    saving,
    failed,
    refetch,
    conflict,
    permission_lost,
    retired
};
enum class ChannelOverviewFailure : u8 {
    none,
    input,
    permissions,
    response,
    rejected,
    ambiguous,
    rate_limited,
    cancelled,
    conflict
};
enum class ChannelOverviewCompletionKind : u8 {
    success,
    rejected,
    permission_lost,
    ambiguous,
    rate_limited,
    cancelled
};
struct ChannelOverviewCompletion {
    ChannelOverviewCompletionKind kind;
    u64 retry_at_ms;
};
struct ChannelOverviewRequest {
    ChannelOverviewScope scope;
    ChannelOverviewPatch patch; // Borrows the locked draft until the request is accepted.
    ChannelOverviewOperation operation;
    bool ready;
};
// Two copied banks only. Saving locks edits, so no third bank is needed.
// Cancelled responses must be taken before the controller can be rebound.
struct ChannelOverviewController {
    static constexpr bool kZeroDefault = true; // Every member defaults to zero: reset_value clears bytes.
    ChannelOverviewSnapshot baseline, draft;
    ChannelOverviewScope scope;
    u64 revision, remote_revision, request_id, submitted_remote_revision, retry_at_ms;
    ChannelOverviewOperation operation;
    ChannelOverviewPhase phase;
    ChannelOverviewFailure failure;
    u8 dirty_fields, rate_attempts, conflict_fields;
    bool active, available, can_manage, authoritative, has_baseline, queued,
        permission_denied;
};
// Every field of the snapshot as one patch would be sent (a zero Hide After Inactivity is left out).
bool channel_overview_snapshot_fields_valid(const ChannelOverviewSnapshot&) noexcept;
bool channel_overview_scope_equal(ChannelOverviewScope, ChannelOverviewScope) noexcept;
// Opens with no request out, online and with the right to manage the channel (the caller checks all three).
bool channel_overview_controller_open(ChannelOverviewController*, ChannelOverviewScope) noexcept;
// A different scope cancels without overwriting the outstanding request ID.
void channel_overview_controller_authority(ChannelOverviewController*, ChannelOverviewScope, bool available,
                                           bool can_manage) noexcept;
// Only a fresh permission observation may clear a known server denial.
void channel_overview_controller_reauthorize(ChannelOverviewController*, ChannelOverviewScope,
                                             bool available, bool can_manage) noexcept;
bool channel_overview_controller_edit(ChannelOverviewController*, const ChannelOverviewPatch&) noexcept;
bool channel_overview_controller_save(ChannelOverviewController*) noexcept;
bool channel_overview_controller_reset(ChannelOverviewController*) noexcept;
bool channel_overview_controller_reload(ChannelOverviewController*) noexcept;
bool channel_overview_controller_rebase(ChannelOverviewController*) noexcept;
ChannelOverviewRequest channel_overview_controller_request(const ChannelOverviewController&,
                                                           u64 now_ms) noexcept;
// The two calls below take the request channel_overview_controller_request returned just before, with no other
// controller call between: the submission of that request under a request_id that is not zero, or its failure.
void channel_overview_controller_submitted(ChannelOverviewController*, u64 request_id) noexcept;
// A busy result leaves the queued request intact. Another synchronous failure is
// a rejection: it cancels the request and keeps the editable draft.
void channel_overview_controller_admission_failed(ChannelOverviewController*) noexcept;
// Mailbox channel updates currently omit overview fields. Invalidate on their
// update of the open controller's own channel and fetch; never attempt to decode
// binary mailbox data as JSON.
void channel_overview_controller_invalidate(ChannelOverviewController*) noexcept;
// Reports response consumption, separate from server mutation success.
bool channel_overview_controller_complete(ChannelOverviewController*, ChannelOverviewScope, u64 request_id,
                                          ChannelOverviewCompletion, const ChannelOverviewSnapshot*,
                                          u64 now_ms) noexcept;
void channel_overview_controller_cancel(ChannelOverviewController*) noexcept;
u64 channel_overview_controller_next_wake(const ChannelOverviewController&) noexcept;
static_assert(sizeof(ChannelOverviewScope) == 48);
#if defined(MAICORD_TOUCH_SHELL)
// The baseline and the draft each hold the touch fields (16 bytes).
static_assert(sizeof(ChannelOverviewController) == 9'192);
#else
static_assert(sizeof(ChannelOverviewController) == 9'160);
#endif
}
