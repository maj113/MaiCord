// The parts of notification audio that are the same on every system, included inside namespace maicord by
// src/platform/audio/notification_audio.cpp (WASAPI), pulse/notification_audio.cpp (PulseAudio) and
// android/notification_audio.cpp (AAudio) after their Runtime: the request queue with its counters and the control
// calls. Each file defines the worker; launch (which starts it), notification_audio_submit (submit_check, launch,
// enqueue) and notification_audio_release (which joins the worker) come from the WASAPI file or
// pulse/notification_audio_calls.inc.

namespace {

void notify_locked(Runtime& r) noexcept {
    if (bytes_equal(&r.status, &r.last_notified, sizeof(r.status))) return;
    if (!r.wake_pending && r.config.wake.window) r.wake_pending = window_post(r.config.wake, 0, 0);
    r.last_notified = r.status;
}
void publish(Runtime& r) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    r.status.queued = r.count;
    r.status.outstanding = r.reserved;
    r.status.active = r.mixer.count;
    notify_locked(r);
    ReleaseSRWLockExclusive(&r.lock);
}

bool current(Runtime& r, u64 epoch) noexcept {
    AcquireSRWLockShared(&r.lock);
    const bool same = !r.stopping && r.status.enabled && r.status.desired_epoch == epoch;
    ReleaseSRWLockShared(&r.lock);
    return same;
}

void retire_played(Runtime& r, u32 padding, u32 rate) noexcept {
    const u32 n = notification_audio_mixer_played_rate(&r.mixer, padding, rate);
    if (!n) return;
    AcquireSRWLockExclusive(&r.lock);
    r.reserved -= n;
    add(r.status.completed, n);
    ReleaseSRWLockExclusive(&r.lock);
}

// The queue's part of a stream failure, after the worker closed its streams. A failure of an old stream must not
// discard accepted new-epoch commands that arrived while it was closing.
__forceinline void fail_queue(Runtime& r, NotificationAudioError error, u32 native) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    if (r.mixer.epoch && r.mixer.epoch != r.status.desired_epoch) {
        const u32 old = r.mixer.count;
        r.reserved -= old;
        add(r.status.canceled, old);
        notification_audio_mixer_reset(&r.mixer, r.status.desired_epoch);
        r.status.observed_epoch = r.status.desired_epoch;
        r.status.stream_open = false;
        notify_locked(r);
        ReleaseSRWLockExclusive(&r.lock);
        return;
    }
    add(r.status.failed, r.reserved);
    r.attention = 1;
    clear_bytes(r.requests, sizeof(r.requests));
    r.head = r.count = r.reserved = 0;
    r.status.error = error;
    r.status.native_error = native;
    r.status.stream_open = false;
    notification_audio_mixer_reset(&r.mixer, r.status.desired_epoch);
    r.status.observed_epoch = r.status.desired_epoch;
    notify_locked(r);
    ReleaseSRWLockExclusive(&r.lock);
}

// The worker's part of a new epoch, after it closed its streams: the `old` clips the mixer held are canceled.
__forceinline void observe_epoch(Runtime& r, u64 desired, u32 old) noexcept {
    notification_audio_mixer_reset(&r.mixer, desired);
    AcquireSRWLockExclusive(&r.lock);
    r.reserved -= old;
    add(r.status.canceled, old);
    r.status.observed_epoch = desired;
    r.status.stream_open = false;
    ReleaseSRWLockExclusive(&r.lock);
}

void admit_requests(Runtime& r) noexcept {
    for (u32 i = 0; i < kNotificationAudioQueueCapacity; ++i) {
        AcquireSRWLockExclusive(&r.lock);
        if (!r.count || r.stopping || r.status.desired_epoch != r.mixer.epoch) {
            ReleaseSRWLockExclusive(&r.lock);
            break;
        }
        const NotificationAudioQueued queued = r.requests[r.head];
        const NotificationAudioRequest request{r.mixer.epoch, queued.clip_id, queued.gain, queued.clip};
        reset_value(&r.requests[r.head]);
        r.head = (r.head + 1) % kNotificationAudioQueueCapacity;
        --r.count;
        ReleaseSRWLockExclusive(&r.lock);
        NotificationAudioClip clip{};
        float gain{};
        const bool live = current(r, request.epoch);
        const auto prepared = live ? notification_audio_prepare_request(r.config, request, &clip, &gain)
                                   : fail(NotificationAudioError::stale_epoch);
        NotificationAudioResult admitted = fail(NotificationAudioError::stale_epoch);
        if (prepared.ok() && current(r, request.epoch))
            admitted = notification_audio_mixer_add(&r.mixer, request.epoch, clip, gain);
        if (!admitted.ok()) {
            AcquireSRWLockExclusive(&r.lock);
            --r.reserved;
            if (!live || r.status.desired_epoch != request.epoch || !r.status.enabled)
                add(r.status.canceled);
            else {
                add(r.status.failed);
                r.attention = 1;
                r.status.error = prepared.ok() ? admitted.error : prepared.error;
                r.status.native_error = 0;
            }
            ReleaseSRWLockExclusive(&r.lock);
        }
    }
}

// The worker's last step, after it closed its streams: what is left is canceled and the UI thread learns it ended.
__forceinline void finish_worker(Runtime& r) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    add(r.status.canceled, r.reserved);
    r.reserved = r.count = r.head = 0;
    clear_bytes(r.requests, sizeof(r.requests));
    notification_audio_mixer_reset(&r.mixer, r.status.desired_epoch);
    r.status.queued = r.status.outstanding = r.status.active = 0;
    r.status.stream_open = false;
    r.status.observed_epoch = r.status.desired_epoch;
    r.status.worker_exited = true;
    r.attention = 1;
    notify_locked(r);
    ReleaseSRWLockExclusive(&r.lock);
}

// The refusals of notification_audio_submit before it starts the worker.
__forceinline NotificationAudioResult submit_check(const NotificationAudio& owner,
                                                   const NotificationAudioRequest& request) noexcept {
    if (!owner.initialized || !notification_audio_gain_valid(request.gain) ||
        (request.clip.samples.count ? !notification_audio_clip_valid(request.clip)
                                    : !owner.config.resolve || !request.clip_id))
        return fail(NotificationAudioError::invalid_input);
    if (request.epoch != owner.epoch) return fail(NotificationAudioError::stale_epoch);
    if (!owner.enabled) return fail(NotificationAudioError::stopped);
    return {};
}

__forceinline NotificationAudioResult enqueue(Runtime& r, const NotificationAudioRequest& request) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    NotificationAudioResult result{};
    if (r.stopping || r.status.worker_exited) result = fail(NotificationAudioError::stopped);
    else if (r.count == kNotificationAudioQueueCapacity) result = fail(NotificationAudioError::full_queue);
    else if (r.reserved == kNotificationAudioVoiceCapacity)
        result = fail(NotificationAudioError::full_voices);
    else {
        r.requests[(r.head + r.count) % kNotificationAudioQueueCapacity] = {request.clip_id, request.gain,
                                                                           request.clip};
        ++r.count;
        ++r.reserved;
        if (!event_set(r.command)) {
            --r.count;
            --r.reserved;
            reset_value(&r.requests[(r.head + r.count) % kNotificationAudioQueueCapacity]);
            result = fail(NotificationAudioError::event, thread_last_error());
        } else {
            add(r.status.accepted);
            notify_locked(r);
        }
    }
    ReleaseSRWLockExclusive(&r.lock);
    return result;
}

} // namespace

NotificationAudioResult notification_audio_initialize(NotificationAudio* owner,
                                                      const NotificationAudioConfig& config) noexcept {
    if (owner->initialized || owner->runtime || !config.initial_epoch || config.wake.cause > wake_tray ||
        (!config.wake.window && config.wake.cause))
        return fail(NotificationAudioError::invalid_input);
    *owner = {config, nullptr, config.initial_epoch, true, config.enabled};
    return {};
}
bool notification_audio_can_accept(const NotificationAudio* owner, u32 needed) noexcept {
    if (!owner->initialized || !owner->enabled || !needed || needed > kNotificationAudioQueueCapacity)
        return false;
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) return true;
    AcquireSRWLockShared(&r->lock);
    const bool available = !r->stopping && !r->status.worker_exited && r->status.enabled &&
                           needed <= kNotificationAudioQueueCapacity - r->count &&
                           needed <= kNotificationAudioVoiceCapacity - r->reserved;
    ReleaseSRWLockShared(&r->lock);
    return available;
}
NotificationAudioResult notification_audio_reset(NotificationAudio* owner, u64 epoch, bool enabled) noexcept {
    if (!owner->initialized || !epoch) return fail(NotificationAudioError::invalid_input);
    if (epoch <= owner->epoch) return fail(NotificationAudioError::stale_epoch);
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (r) {
        AcquireSRWLockExclusive(&r->lock);
        if (r->stopping || r->status.worker_exited) {
            ReleaseSRWLockExclusive(&r->lock);
            return fail(NotificationAudioError::stopped);
        }
        add(r->status.canceled, r->count);
        r->reserved -= r->count;
        r->count = r->head = 0;
        clear_bytes(r->requests, sizeof(r->requests));
        r->status.desired_epoch = epoch;
        r->status.enabled = enabled;
        r->status.error = NotificationAudioError::none;
        r->status.native_error = 0;
        owner->epoch = epoch;
        owner->enabled = enabled;
        const bool signal = event_set(r->command);
        const u32 error = signal ? 0 : thread_last_error();
        notify_locked(*r);
        ReleaseSRWLockExclusive(&r->lock);
        return signal ? NotificationAudioResult{} : fail(NotificationAudioError::event, error);
    }
    owner->epoch = epoch;
    owner->enabled = enabled;
    return {};
}
NotificationAudioStatus notification_audio_status(const NotificationAudio* owner) noexcept {
    if (!owner->initialized) return {};
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        NotificationAudioStatus status{};
        status.desired_epoch = status.observed_epoch = owner->epoch;
        status.enabled = owner->enabled;
        return status;
    }
    AcquireSRWLockExclusive(&r->lock);
    auto status = r->status;
    status.queued = r->count;
    status.outstanding = r->reserved;
    status.worker_started = true;
    status.stopping = r->stopping;
    r->wake_pending = false;
    r->attention = 0;
    r->last_notified = r->status;
    ReleaseSRWLockExclusive(&r->lock);
    return status;
}
bool notification_audio_status_pending(const NotificationAudio* owner) noexcept {
    const auto* r = owner->initialized ? static_cast<const Runtime*>(owner->runtime) : nullptr;
    // Plain reads: the worker sets both words under the lock, and only this UI thread writes `stopping`.
    return r && (read_acquire(&r->attention) || *static_cast<const volatile bool*>(&r->wake_pending) || r->stopping);
}
