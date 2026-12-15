// launch and the release calls, the same over PulseAudio and over AAudio (src/platform/audio/android/
// notification_audio.cpp): included inside namespace maicord by both, after the Runtime, worker_main, submit_check and
// enqueue they use.

namespace {

void free_runtime(Runtime* r) noexcept {
    if (r->thread) thread_close(r->thread);
    const Waitable* const waitables[]{&r->command, &r->stop, audio_detail::render_event(*r)};
    for (const Waitable* waitable : waitables)
        if (waitable && *waitable) waitable_close(*waitable);
    pages_release(r, sizeof(Runtime));
}

NotificationAudioResult launch(NotificationAudio& owner) noexcept {
    auto* r = commit_pages<Runtime>();
    if (!r) return fail(NotificationAudioError::memory, thread_last_error());
    // Pages are zeroed; every queue and voice slot is written in full on insertion.
    r->config = owner.config;
    r->status.desired_epoch = owner.epoch;
    r->status.enabled = owner.enabled;
    r->command = event_create(false, false);
    r->stop = event_create(true, false);
    Waitable* render = audio_detail::render_event(*r);
    if (render) *render = event_create(false, false);
    if (!r->command || !r->stop || (render && !*render)) {
        const u32 error = thread_last_error();
        free_runtime(r);
        return fail(NotificationAudioError::event, error);
    }
    u32 error = 0;
    r->thread = thread_start(worker_main, r, 256 * 1024, &error);
    if (!r->thread) {
        free_runtime(r);
        return fail(NotificationAudioError::thread, error);
    }
    owner.runtime = r;
    return {};
}

} // namespace

NotificationAudioResult notification_audio_submit(NotificationAudio* owner,
                                                  const NotificationAudioRequest& request) noexcept {
    auto result = submit_check(*owner, request);
    if (result.ok() && !owner->runtime) result = launch(*owner);
    return result.ok() ? enqueue(*static_cast<Runtime*>(owner->runtime), request) : result;
}
NotificationAudioResult notification_audio_release(NotificationAudio* owner, u32 timeout) noexcept {
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        reset_value(owner);
        return {};
    }
    AcquireSRWLockExclusive(&r->lock);
    r->stopping = true;
    r->status.enabled = false;
    owner->enabled = false;
    const bool signaled = event_set(r->stop);
    const u32 signal_error = signaled ? 0 : thread_last_error();
    ReleaseSRWLockExclusive(&r->lock);
    if (!signaled) return fail(NotificationAudioError::event, signal_error);
    if (!thread_wait(r->thread, timeout)) return fail(NotificationAudioError::join_pending, ERROR_TIMEOUT);
    free_runtime(r);
    reset_value(owner);
    return {};
}
