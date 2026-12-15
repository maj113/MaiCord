// The parts of media audio that are the same on every system, included inside namespace maicord by
// src/platform/audio/media_audio.cpp (WASAPI), pulse/media_audio.cpp (PulseAudio) and android/media_audio.cpp (AAudio)
// after their Runtime: the status notification, the failure of a play and the control calls. Each file defines the
// worker; launch, media_audio_write and media_audio_release come from the WASAPI file or pulse/media_audio_calls.inc.

namespace {

MediaAudioResult launch(MediaAudio& owner) noexcept;

void notify_locked(Runtime& r) noexcept {
    r.status.written_frames = r.ring.written;
    r.status.consumed_frames = r.ring.consumed;
    r.status.free_frames = media_audio_ring_free(r.ring);
    r.status.observed_epoch = r.observed;
    const auto& a = r.status;
    const auto& b = r.last_notified;
    const bool changed = a.desired_epoch != b.desired_epoch || a.observed_epoch != b.observed_epoch ||
                         a.error != b.error || a.native_error != b.native_error || a.playing != b.playing ||
                         a.paused != b.paused || a.buffering != b.buffering || a.ended != b.ended ||
                         a.stream_open != b.stream_open || a.worker_started != b.worker_started ||
                         a.worker_exited != b.worker_exited || a.clock_valid != b.clock_valid ||
                         a.desired_volume != b.desired_volume || a.applied_volume != b.applied_volume ||
                         a.volume_valid != b.volume_valid;
    if (!changed) return;
    if (r.config.status_event) event_set(r.config.status_event);
    if (!r.wake_pending && r.config.wake.window) r.wake_pending = window_post(r.config.wake, 0, 0);
    r.last_notified = r.status;
}

// The runtime's part of a failed stream, after the worker closed it: the play of `serial` in `epoch` fails, and the
// epoch's submitted frames are played again by the next stream.
__forceinline void fail_play(Runtime& r, u64 epoch, u64 serial, Error error, u32 native) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    if (r.ring.epoch == epoch) media_audio_ring_rewind(&r.ring);
    if (r.status.desired_epoch == epoch && r.command_serial == serial) {
        r.failed = true;
        r.status.error = error;
        r.status.native_error = native;
        r.status.playing = false;
        r.status.paused = false;
        r.status.stream_open = false;
        r.status.clock_valid = r.status.volume_valid = false;
        notify_locked(r);
    }
    ReleaseSRWLockExclusive(&r.lock);
}

// The worker's last step, after it closed its stream.
__forceinline void finish_worker(Runtime& r) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    r.status.worker_exited = true;
    r.status.stream_open = r.status.playing = false;
    r.status.clock_valid = r.status.volume_valid = false;
    notify_locked(r);
    ReleaseSRWLockExclusive(&r.lock);
}

// A clock snapshot's last step, under the lock: the ring gives up the frames the device has read (through `taken`),
// the presentation time moves to `content_time` and a refill is asked for once a write fits.
void publish_clock(Runtime& r, u64 taken, u64 content_time) noexcept {
    const u64 old = r.ring.consumed;
    r.ring.consumed = maximum(old, taken);
    r.status.clock_valid = true;
    r.status.presentation_time_100ns = r.origin + static_cast<i64>(content_time);
    if (r.ring.consumed > old && media_audio_ring_free(r.ring) >= kMediaAudioMaximumWriteFrames &&
        !r.refill_pending && r.config.refill_event)
        r.refill_pending = event_set(r.config.refill_event);
    notify_locked(r);
}

// The worker's part of a new epoch, after it closed its stream: the clock restarts at the origin and the stream is
// paused or about to play. A failure of the old epoch's stream stays out of the new one.
__forceinline void observe_epoch(Runtime& r, u64 epoch, bool playing) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    if (r.status.desired_epoch == epoch) {
        r.observed = epoch;
        r.status.clock_valid = false;
        r.status.presentation_time_100ns = r.origin;
        r.status.stream_open = false;
        r.status.playing = false;
        r.status.paused = !playing;
        r.status.ended = false;
        notify_locked(r);
    }
    ReleaseSRWLockExclusive(&r.lock);
}

MediaAudioResult command(MediaAudio* owner, u32 kind, float volume = 0) noexcept {
    if (!owner->initialized) return fail(Error::invalid_input);
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        if (kind == 1) return launch(*owner);
        if (kind == 3) owner->config.volume = volume;
        return {};
    }
    AcquireSRWLockExclusive(&r->lock);
    MediaAudioResult result{};
    if (r->stopping || r->status.worker_exited) result = fail(Error::stopped);
    else {
        if (kind == 1) {
            ++r->command_serial;
            r->desired_play = true;
            r->failed = false;
            r->status.error = Error::none;
            r->status.native_error = 0;
        } else if (kind == 2) r->desired_play = false;
        else {
            r->volume = volume;
            r->status.desired_volume = volume;
            owner->config.volume = volume;
        }
        if (!event_set(r->command)) result = fail(Error::event, thread_last_error());
    }
    ReleaseSRWLockExclusive(&r->lock);
    return result;
}

} // namespace

MediaAudioResult media_audio_initialize(MediaAudio* owner, const MediaAudioConfig& config) noexcept {
    if (owner->initialized || owner->runtime || !media_audio_gain_valid(config.volume) ||
        !media_audio_gain_valid(config.gain))
        return fail(Error::invalid_input);
    MediaAudioRing ring{};
    if (!media_audio_ring_initialize(&ring, config.pcm, config.sample_rate, config.channels, config.initial_epoch))
        return fail(Error::invalid_input);
    owner->config = config;
    owner->ring = ring;
    owner->epoch = config.initial_epoch;
    owner->initialized = true;
    return {};
}
MediaAudioResult media_audio_play(MediaAudio* owner) noexcept { return command(owner, 1); }
MediaAudioResult media_audio_pause(MediaAudio* owner) noexcept { return command(owner, 2); }
MediaAudioResult media_audio_volume(MediaAudio* owner, float volume) noexcept {
    return media_audio_gain_valid(volume) ? command(owner, 3, volume) : fail(Error::invalid_input);
}
MediaAudioResult media_audio_end(MediaAudio* owner, u64 epoch) noexcept {
    if (!owner->initialized) return fail(Error::invalid_input);
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        if (epoch != owner->epoch) return fail(Error::stale_epoch);
        owner->ring.ended = true;
        return {};
    }
    AcquireSRWLockExclusive(&r->lock);
    MediaAudioResult result{};
    if (r->stopping || r->status.worker_exited) result = fail(Error::stopped);
    else if (epoch != r->ring.epoch) result = fail(Error::stale_epoch);
    else {
        r->ring.ended = true;
        if (!event_set(r->command)) result = fail(Error::event, thread_last_error());
    }
    ReleaseSRWLockExclusive(&r->lock);
    return result;
}
MediaAudioResult media_audio_reset(MediaAudio* owner, u64 epoch, i64 origin) noexcept {
    if (!owner->initialized || !epoch) return fail(Error::invalid_input);
    if (epoch <= owner->epoch) return fail(Error::stale_epoch);
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        owner->ring.epoch = epoch;
        owner->ring.written = owner->ring.submitted = owner->ring.consumed = 0;
        owner->ring.ended = false;
        owner->epoch = epoch;
        owner->config.source_origin_100ns = origin;
        return {};
    }
    AcquireSRWLockExclusive(&r->lock);
    MediaAudioResult result{};
    if (r->stopping || r->status.worker_exited) result = fail(Error::stopped);
    else {
        r->ring.epoch = epoch;
        r->ring.written = r->ring.submitted = r->ring.consumed = 0;
        r->ring.ended = false;
        r->status.desired_epoch = epoch;
        r->origin = origin;
        r->failed = false;
        r->refill_pending = false;
        r->status.error = Error::none;
        r->status.native_error = 0;
        owner->epoch = epoch;
        owner->config.source_origin_100ns = origin;
        if (!event_set(r->command) || (r->config.refill_event && !event_set(r->config.refill_event)))
            result = fail(Error::event, thread_last_error());
    }
    ReleaseSRWLockExclusive(&r->lock);
    return result;
}
MediaAudioStatus media_audio_status(const MediaAudio* owner) noexcept {
    if (!owner->initialized) return {};
    auto* r = static_cast<Runtime*>(owner->runtime);
    if (!r) {
        MediaAudioStatus status{};
        status.desired_epoch = status.observed_epoch = owner->epoch;
        status.written_frames = owner->ring.written;
        status.free_frames = media_audio_ring_free(owner->ring);
        status.presentation_time_100ns = owner->config.source_origin_100ns;
        status.desired_volume = owner->config.volume;
        status.paused = true;
        status.ended = owner->ring.ended;
        return status;
    }
    AcquireSRWLockExclusive(&r->lock);
    notify_locked(*r);
    auto status = r->status;
    r->wake_pending = false;
    ReleaseSRWLockExclusive(&r->lock);
    return status;
}
