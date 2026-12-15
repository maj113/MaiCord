// The worker's start, launch and the release calls, the same over PulseAudio and over AAudio (src/platform/audio/
// android/media_audio.cpp): included inside namespace maicord by both, after their Runtime, Engine and
// ../media_audio_shared.inc. Each file defines the worker. A Runtime with a render event (PulseAudio) has it created
// and closed with the others.

namespace {

u32 worker(void* pointer) noexcept;

// The worker's engine once the command start gate opens: the gate publishes the creator's thread handle before any
// worker snapshot uses it. Null when the worker is to exit (stop also wakes a failed launch before it opens a
// stream); the status then says why.
Engine* start_worker(Runtime& r) noexcept {
    auto* engine = commit_pages<Engine>();
    const Waitable startup[]{r.stop, r.command};
    const u32 started = wait_any(startup, 2, INFINITE);
    if (started == WAIT_OBJECT_0 + 1 && engine) {
        thread_boost_realtime();
        return engine;
    }
    AcquireSRWLockExclusive(&r.lock);
    r.status.worker_exited = true;
    if (started == WAIT_FAILED) {
        r.status.error = Error::wait;
        r.status.native_error = thread_last_error();
    } else if (started == WAIT_OBJECT_0 + 1) {
        r.status.error = Error::memory;
    }
    if (r.config.status_event) event_set(r.config.status_event);
    ReleaseSRWLockExclusive(&r.lock);
    if (engine) pages_release(engine, sizeof(Engine));
    return nullptr;
}

MediaAudioResult free_runtime(MediaAudio& owner) noexcept {
    auto& r = *static_cast<Runtime*>(owner.runtime);
    if (r.thread) {
        thread_close(r.thread);
        r.thread = nullptr;
    }
    Waitable* const waitables[]{&r.command, &r.stop, audio_detail::render_event(r)};
    for (Waitable* waitable : waitables)
        if (waitable && *waitable) {
            waitable_close(*waitable);
            *waitable = nullptr;
        }
    if (!pages_release(&r, sizeof(Runtime))) return fail(Error::release, thread_last_error());
    owner.runtime = nullptr;
    return {};
}

MediaAudioResult launch(MediaAudio& owner) noexcept {
    auto* r = commit_pages<Runtime>();
    if (!r) return fail(Error::memory, thread_last_error());
    owner.runtime = r;
    r->config = owner.config;
    r->ring = owner.ring;
    r->observed = owner.epoch;
    r->status.desired_epoch = r->status.observed_epoch = owner.epoch;
    r->origin = owner.config.source_origin_100ns;
    r->volume = owner.config.volume;
    r->status.desired_volume = r->volume;
    r->desired_play = true;
    r->command_serial = 1;
    r->status.worker_started = true;
    r->command = event_create(false, false);
    r->stop = event_create(true, false);
    Waitable* render = audio_detail::render_event(*r);
    if (render) *render = event_create(false, false);
    if (!r->command || !r->stop || (render && !*render)) {
        const u32 error = thread_last_error();
        r->status.worker_exited = true;
        free_runtime(owner);
        return fail(Error::event, error);
    }
    u32 error = 0;
    r->thread = thread_start(worker, r, 256 * 1024, &error);
    if (!r->thread) {
        r->status.worker_exited = true;
        free_runtime(owner);
        return fail(Error::thread, error);
    }
    if (!event_set(r->command) || (r->config.refill_event && !event_set(r->config.refill_event)))
        return fail(Error::event, thread_last_error());
    return {};
}

} // namespace

MediaAudioResult media_audio_write(MediaAudio* owner, u64 epoch, ConstSlice<float> pcm) noexcept {
    if (!owner->initialized || pcm.count > 4096) return fail(Error::invalid_input);
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) return media_audio_ring_write(&owner->ring, epoch, pcm);
    AcquireSRWLockExclusive(&r->lock);
    MediaAudioResult result =
        r->stopping || r->status.worker_exited ? fail(Error::stopped) : media_audio_ring_write(&r->ring, epoch, pcm);
    if (result.ok()) {
        r->refill_pending = false;
        if (!event_set(r->command)) result = fail(Error::event, thread_last_error());
    }
    ReleaseSRWLockExclusive(&r->lock);
    return result;
}
MediaAudioResult media_audio_release(MediaAudio* owner, u32 timeout) noexcept {
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        reset_value(owner);
        return {};
    }
    if (r->thread) {
        AcquireSRWLockExclusive(&r->lock);
        r->stopping = true;
        r->desired_play = false;
        const bool signaled = event_set(r->stop);
        const u32 error = signaled ? 0 : thread_last_error();
        ReleaseSRWLockExclusive(&r->lock);
        if (!signaled) return fail(Error::event, error);
        if (!thread_wait(r->thread, timeout)) return fail(Error::join_pending, ERROR_TIMEOUT);
    }
    const auto result = free_runtime(*owner);
    if (result.ok()) reset_value(owner);
    return result;
}
