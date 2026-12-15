#pragma once
#include "maicord/app/media/account_media_worker.hpp"

#include "maicord/core/time.hpp"
#include "account_media_video_internal.hpp"

namespace maicord {
namespace account_media_worker_detail {}
using namespace account_media_worker_detail;
namespace account_media_worker_detail {

constexpr LONG phase_value(AccountMediaWorkerPhase phase) noexcept { return static_cast<LONG>(phase); }

__forceinline AccountMediaWorkerPhase load_phase(const AccountMediaWorkerLane* lane) noexcept {
    return static_cast<AccountMediaWorkerPhase>(ReadAcquire(&lane->phase));
}

__forceinline bool frame_available(const AccountMediaWorkerLane* lane) noexcept {
    return ReadAcquire(&lane->phase) == phase_value(AccountMediaWorkerPhase::output_ready) &&
           lane->command.kind != AccountMediaWorkKind::collection_title &&
           !(lane->command.kind == AccountMediaWorkKind::local_draft_preview &&
             ReadAcquire(&lane->local_retired)) &&
           lane->completed_result.state == AccountMediaRequestState::ready;
}

// A release store: what the lane wrote before reaches the thread that reads the phase. The poster admission
// handshake (finish_poster_release, queue) orders through its own exchanges of poster_admission_waiter.
__forceinline void store_phase(AccountMediaWorkerLane* lane, AccountMediaWorkerPhase phase) noexcept {
    WriteRelease(&lane->phase, phase_value(phase));
}
__forceinline bool poster_phase(AccountMediaWorkerPhase phase) noexcept {
    return phase == AccountMediaWorkerPhase::poster_present_pending ||
           phase == AccountMediaWorkerPhase::poster_fence_wait ||
           phase == AccountMediaWorkerPhase::poster_release_ready ||
           phase == AccountMediaWorkerPhase::poster_releasing;
}
AccountMediaRequestResult request_result(AccountMediaRequestState state,
                                         AccountMediaError error = AccountMediaError::none) noexcept;
bool exact_local_request(const AccountMediaLocalPreviewRequest& request, bool uploaded) noexcept;
bool exact_local_owner(const AccountMediaWorkItem& work, const AccountMediaLocalPreviewRequest& request) noexcept;
AccountMediaRequestResult retry_wait_until(u64 retry_at_ms) noexcept;
AccountMediaRequestResult retry_wait_for(const AccountMediaFailure& retry) noexcept;
AccountMediaRequestResult retry_answer(AccountMediaFailure& retry) noexcept;
bool same_work(const AccountMediaWorkItem& left, const AccountMediaWorkItem& right) noexcept;
AccountMediaRequestResult initialize_lane_media(AccountMediaWorker* worker,
                                                AccountMediaWorkerLane& lane) noexcept;
AccountMediaRequestResult start_lane(AccountMediaWorker* worker, AccountMediaWorkerLane& lane) noexcept;
AccountMedia* collection_title_owner(AccountMediaWorker* worker, const AccountMediaCollectionTitleRequest& request,
    MediaTrackTitle* title, MediaTrackId* id, u64* retry) noexcept;
void collect_collection_titles(AccountMediaWorker* worker) noexcept;
AccountMediaRequestResult queue(AccountMediaWorker* worker, const AccountMediaWorkItem& work) noexcept;

}
}
