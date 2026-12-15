// Notification sounds on Linux: short PCM16 stereo clips mixed on a worker and played through PulseAudio playback
// streams, one per source rate (44100 and 48000 Hz; the server converts to the device), the counterpart of the WASAPI
// worker in src/platform/audio/notification_audio.cpp. Clip validation, request preparation and the offline mixer are
// shared (notification_audio_mixer.cpp); this file is the worker and the control calls.
//
// A voice is finished when the stream has played past its end. The stream timeline (track_time) gives that while it
// advances; it stops short of the last frames by the device latency, so once every written frame belongs to a voice
// the stream is drained and the drain's completion (or its grace period: some sinks never answer) finishes the rest.
#include "../audio_support.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "pulse.hpp"
#include "timing.hpp"

namespace maicord {
namespace {
using audio_detail::add;
using audio_detail::fail;

constexpr u32 kServerTimeoutMs = 3000;
// How often the clock is read while a stream plays (a write request also reads it).
constexpr u32 kClockPollMs = 10;
constexpr u32 kChannels = 2;
constexpr u32 kFrameBytes = kChannels * sizeof(i16);
constexpr u32 kPulseFlags = pulse::kStreamStartCorked | pulse::kStreamInterpolateTiming |
                            pulse::kStreamAutoTimingUpdate | pulse::kStreamAdjustLatency;
constexpr u32 kRates[]{kNotificationAudioRate, kNotificationAudioAlternateRate};

struct Runtime {
    SRWLOCK lock{};
    NotificationAudioConfig config{};
    Thread* thread{};
    Waitable command{}, stop{}, render{};
    NotificationAudioQueued requests[kNotificationAudioQueueCapacity]{};
    NotificationAudioMixer mixer{};
    NotificationAudioStatus status{}, last_notified{};
    u32 head{}, count{}, reserved{};
    bool stopping{}, wake_pending{};
    // Set under the lock with each failed request and at the worker's end; the status read clears it in its hold.
    volatile LONG attention{};
};
static_assert(sizeof(Runtime) <= 16 * 1024, "notification audio metadata remains bounded");
// One playback stream of one source rate.
struct Engine {
    pulse::Track track{};
    // Frames of this rate's timeline already played when the stream started.
    u64 anchor{};
    // The frames submitted when the pending drain was requested: all of them are played once it completes.
    u64 drain_target{};
    // When the pending drain stops being waited for (the monotonic millisecond clock).
    u64 drain_deadline_ms{};
    bool started{}, drain_requested{};
};
// What the worker owns besides the runtime: one connection and the two streams.
struct Transport {
    pulse::Session session{};
    Engine engines[2]{};
};

} // namespace

#include "../notification_audio_shared.inc"

namespace {

void close_stream(Engine& e) noexcept {
    pulse::track_close(&e.track);
    e.started = false;
    e.drain_requested = false;
}
void close_streams(Transport& t) noexcept {
    for (auto& e : t.engines) close_stream(e);
}
void close_transport(Transport& t) noexcept {
    close_streams(t);
    pulse::session_close(&t.session);
}
// Opens the stream of one rate on the default sink (which the server keeps following); returns 0 or the native error.
u32 open_engine(Runtime& r, Transport& t, Engine& e, u32 rate) noexcept {
    u32 error = 0;
    if (t.session.loop && !pulse::session_ready(t.session)) pulse::session_close(&t.session);
    if (!pulse::session_ready(t.session)) {
        AcquireSRWLockExclusive(&r.lock);
        add(r.status.device_open_attempts);
        ReleaseSRWLockExclusive(&r.lock);
        if (!pulse::session_open(&t.session, r.render, "MaiCord", AudioFlow::render, true, r.stop, kServerTimeoutMs,
                                 &error))
            return error;
    }
    AcquireSRWLockExclusive(&r.lock);
    add(r.status.stream_open_attempts);
    // Whatever an earlier stream left submitted but unplayed is mixed again.
    notification_audio_mixer_rewind_rate(&r.mixer, rate);
    e.anchor = notification_audio_consumed(r.mixer, rate);
    ReleaseSRWLockExclusive(&r.lock);
    const pulse::TrackConfig config{
        "MaiCord notification",
        "event",
        {pulse::kSampleS16LE, rate, kChannels},
        nullptr,
        pulse::playback_attributes(rate, kFrameBytes, pulse::kNotificationBufferMs, pulse::kVoicePeriodMs),
        kPulseFlags,
        // The clip gain is the mixer's; the server's stream-restore database must not change it.
        1.0f};
    if (!pulse::track_open_playback(&t.session, &e.track, config, &error) ||
        !pulse::track_wait_ready(&e.track, r.stop, kServerTimeoutMs, &error)) {
        pulse::track_close(&e.track);
        return error;
    }
    return 0;
}

void failed_audio(Runtime& r, Transport& t, NotificationAudioError error, u32 native) noexcept {
    close_streams(t);
    fail_queue(r, error, native);
}
// Retires the voices the stream has played, queues what the mixer still has for the stream and starts it; returns 0
// or the native error that makes the stream unusable.
u32 render_audio(Runtime& r, Transport& t, Engine& e, u32 rate) noexcept {
    if (!pulse::track_alive(e.track)) return pulse::kErrorPulse;
    const u64 submitted = notification_audio_submitted(r.mixer, rate);
    const u64 consumed = notification_audio_consumed(r.mixer, rate);
    u64 played = consumed;
    if (pulse::drain_finished(e.drain_requested, ReadAcquire(&e.track.drained) != 0,
                              e.drain_deadline_ms, clock_monotonic_milliseconds())) {
        // The drain is over: every frame submitted before it was requested has been heard.
        played = e.drain_target;
        e.drain_requested = false;
    } else {
        u64 microseconds = 0;
        if (e.started && pulse::track_time(&e.track, &microseconds))
            played = pulse::played_frames(e.anchor, microseconds, rate, submitted, consumed);
    }
    if (played > consumed)
        retire_played(r, static_cast<u32>(minimum<u64>(submitted - played, ~u32{0})), rate);
    const u32 needed = notification_audio_mixer_needed_rate(r.mixer, rate);
    // All of the request (timing.hpp: request_frames). The stream has no prebuffer, and the server's first cycle reads
    // a whole quantum: a fill shorter than the server asked for loses the audio that the cycle reads past.
    const u32 frames = minimum(needed, pulse::request_frames(pulse::track_writable(&e.track), kFrameBytes));
    const u64 epoch = r.mixer.epoch;
    bool wrote = false, canceled = false;
    for (u32 offset = 0; offset < frames;) {
        if (!current(r, epoch)) {
            canceled = true;
            break;
        }
        usize bytes = minimum(kNotificationAudioMixChunkFrames, frames - offset) * kFrameBytes;
        pulse::Lock lock(t.session);
        auto* pcm = static_cast<i16*>(pulse::track_write_begin(&e.track, &bytes));
        const u32 n = static_cast<u32>(bytes / kFrameBytes);
        if (!pcm) return pulse::kErrorPulse;
        notification_audio_mixer_render_rate(&r.mixer, {pcm, n * kChannels}, rate);
        if (!pulse::track_write(&e.track, pcm, bytes)) return pulse::kErrorPulse;
        wrote = true;
        offset += n;
    }
    if (canceled || !current(r, epoch)) return 0;
    if (wrote && !e.started) {
        if (!pulse::track_cork(&e.track, false)) return pulse::kErrorPulse;
        e.started = true;
    }
    // Everything the mixer holds for this rate is queued: ask for its end to be confirmed.
    if (e.started && !e.drain_requested && frames == needed &&
        notification_audio_mixer_needed_rate(r.mixer, rate) == 0 &&
        notification_audio_mixer_voices_rate(r.mixer, rate) &&
        notification_audio_submitted(r.mixer, rate) > notification_audio_consumed(r.mixer, rate)) {
        e.drain_target = notification_audio_submitted(r.mixer, rate);
        e.drain_requested = pulse::track_drain(&e.track);
        e.drain_deadline_ms = clock_monotonic_milliseconds() + pulse::kDrainGraceMs;
    }
    return 0;
}

u32 worker_main(void* pointer) noexcept {
    auto& r = *static_cast<Runtime*>(pointer);
    Transport t{};
    thread_boost_realtime();
    for (;;) {
        AcquireSRWLockShared(&r.lock);
        const bool stopping = r.stopping;
        const u64 desired = r.status.desired_epoch;
        ReleaseSRWLockShared(&r.lock);
        if (stopping) break;
        if (r.mixer.epoch != desired) {
            const u32 old = r.mixer.count;
            close_streams(t);
            observe_epoch(r, desired, old);
        }
        // A change of the default sink needs no work: the server moves streams that follow it. It is counted.
        if (t.session.loop && (pulse::session_take_dirty(&t.session) & kAudioEndpointDefaultChanged))
            for (auto& e : t.engines)
                if (e.track.stream) {
                    AcquireSRWLockExclusive(&r.lock);
                    add(r.status.switches);
                    ReleaseSRWLockExclusive(&r.lock);
                }
        admit_requests(r);
        AcquireSRWLockShared(&r.lock);
        const bool epoch_changed = r.status.desired_epoch != r.mixer.epoch || r.stopping;
        ReleaseSRWLockShared(&r.lock);
        if (epoch_changed) {
            publish(r);
            continue;
        }
        for (u32 index = 0; index < 2; ++index) {
            Engine& e = t.engines[index];
            const u32 rate = kRates[index];
            if (notification_audio_mixer_voices_rate(r.mixer, rate) && !e.track.stream) {
                const u32 error = open_engine(r, t, e, rate);
                if (error) failed_audio(r, t, NotificationAudioError::device, error);
            }
            if (e.track.stream) {
                const u32 error = pulse::session_ready(t.session) ? render_audio(r, t, e, rate) : pulse::kErrorPulse;
                if (error) failed_audio(r, t, NotificationAudioError::stream, error);
                else if (!notification_audio_mixer_voices_rate(r.mixer, rate)) close_stream(e);
            }
        }
        const bool open = t.engines[0].track.stream || t.engines[1].track.stream;
        const bool started = t.engines[0].started || t.engines[1].started;
        AcquireSRWLockExclusive(&r.lock);
        r.status.stream_open = open;
        ReleaseSRWLockExclusive(&r.lock);
        publish(r);
        // The clock is read between write requests too, while audio plays: the wait times out after kClockPollMs.
        const Waitable events[]{r.stop, r.command, r.render};
        const u32 waited = wait_any(events, open ? 3u : 2u, started ? kClockPollMs : INFINITE);
        if (waited == WAIT_OBJECT_0) break;
        if (waited == WAIT_FAILED) {
            failed_audio(r, t, NotificationAudioError::wait, thread_last_error());
            break;
        }
    }
    close_transport(t);
    finish_worker(r);
    return 0;
}
} // namespace
#include "notification_audio_calls.inc"
} // namespace maicord
