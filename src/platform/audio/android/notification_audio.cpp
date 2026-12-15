// Notification sounds on Android: short PCM16 stereo clips mixed on a worker and played through AAudio streams with
// the notification usage (the system's notification volume and Do Not Disturb apply), one per source rate (44100 and
// 48000 Hz; AAudio converts to the device): the counterpart of src/platform/audio/pulse/notification_audio.cpp. Clip
// validation, request preparation and the offline mixer are shared (notification_audio_mixer.cpp).
//
// A voice is finished when the device has played past its end (aaudio::presented); once every written frame belongs
// to a voice, the stream's end is waited for as long as its buffer and a grace period.
#include "../audio_support.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "aaudio.hpp"

namespace maicord {
namespace {
using audio_detail::add;
using audio_detail::fail;

// How often the clock is read while a stream plays.
constexpr u32 kClockPollMs = 10;
constexpr u32 kBufferMs = 20;
constexpr u64 kDrainGraceMs = 500;
constexpr u32 kChannels = 2;
constexpr u32 kRates[]{kNotificationAudioRate, kNotificationAudioAlternateRate};

struct Runtime {
    SRWLOCK lock{};
    NotificationAudioConfig config{};
    Thread* thread{};
    Waitable command{}, stop{};
    NotificationAudioQueued requests[kNotificationAudioQueueCapacity]{};
    NotificationAudioMixer mixer{};
    NotificationAudioStatus status{}, last_notified{};
    u32 head{}, count{}, reserved{};
    bool stopping{}, wake_pending{};
    // Set under the lock with each failed request and at the worker's end; the status read clears it in its hold.
    volatile LONG attention{};
};
static_assert(sizeof(Runtime) <= 16 * 1024, "notification audio metadata remains bounded");
// One stream of one source rate.
struct Engine {
    AAudioStream* stream{};
    // Frames of this rate's timeline already played when the stream opened, and the frames written to it since.
    u64 anchor{}, written{};
    // The frames submitted when everything was queued: all of them are played once the end is over.
    u64 drain_target{};
    u64 drain_deadline_ms{};
    bool started{}, draining{};
};
struct Transport {
    Engine engines[2]{};
    i16 scratch[kNotificationAudioMixChunkFrames * kChannels]{};
};

} // namespace

#include "../notification_audio_shared.inc"

namespace {

void close_stream(Engine& e) noexcept {
    aaudio::close(&e.stream);
    e.started = e.draining = false;
}
void close_streams(Transport& t) noexcept {
    for (auto& e : t.engines) close_stream(e);
}
// Opens the stream of one rate; returns 0 or the native error.
u32 open_engine(Runtime& r, Engine& e, u32 rate) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    add(r.status.stream_open_attempts);
    // Whatever an earlier stream left submitted but unplayed is mixed again.
    notification_audio_mixer_rewind_rate(&r.mixer, rate);
    e.anchor = notification_audio_consumed(r.mixer, rate);
    ReleaseSRWLockExclusive(&r.lock);
    e.written = 0;
    u32 error = 0;
    e.stream = aaudio::open({kAAudioDirectionOutput, kAAudioFormatI16, rate, kChannels, kAAudioUsageNotification,
                             kAAudioContentSonification, 0, true, kBufferMs},
                            &error);
    return e.stream ? 0 : error;
}

void failed_audio(Runtime& r, Transport& t, NotificationAudioError error, u32 native) noexcept {
    close_streams(t);
    fail_queue(r, error, native);
}
// Retires the voices the stream has played, queues what the mixer still has for the stream and starts it; returns 0
// or the native error that makes the stream unusable.
u32 render_audio(Runtime& r, Transport& t, Engine& e, u32 rate) noexcept {
    if (!aaudio::alive(e.stream)) return aaudio::kErrorAAudio;
    const u64 submitted = notification_audio_submitted(r.mixer, rate);
    const u64 consumed = notification_audio_consumed(r.mixer, rate);
    u64 played = consumed, heard = 0;
    const bool known = e.started && aaudio::presented(e.stream, rate, &heard);
    if (e.draining && (clock_monotonic_milliseconds() >= e.drain_deadline_ms || (known && heard >= e.written))) {
        // The end is over: every frame submitted before it has been heard.
        played = e.drain_target;
        e.draining = false;
    } else if (known) {
        played = maximum(consumed, minimum(e.anchor + heard, submitted));
    }
    if (played > consumed)
        retire_played(r, static_cast<u32>(minimum<u64>(submitted - played, ~u32{0})), rate);
    const u32 needed = notification_audio_mixer_needed_rate(r.mixer, rate);
    const u32 frames = minimum(needed, aaudio::writable(e.stream));
    const u64 epoch = r.mixer.epoch;
    bool wrote = false, canceled = false;
    for (u32 offset = 0; offset < frames;) {
        if (!current(r, epoch)) {
            canceled = true;
            break;
        }
        const u32 n = minimum(kNotificationAudioMixChunkFrames, frames - offset);
        notification_audio_mixer_render_rate(&r.mixer, {t.scratch, n * kChannels}, rate);
        if (!aaudio::write(e.stream, t.scratch, n)) return aaudio::kErrorAAudio;
        e.written += n;
        wrote = true;
        offset += n;
    }
    if (canceled || !current(r, epoch)) return 0;
    if (wrote && !e.started) {
        if (AAudioStream_requestStart(e.stream) != kAAudioOk) return aaudio::kErrorAAudio;
        e.started = true;
    }
    // Everything the mixer holds for this rate is queued: wait for its end.
    if (e.started && !e.draining && frames == needed && notification_audio_mixer_needed_rate(r.mixer, rate) == 0 &&
        notification_audio_mixer_voices_rate(r.mixer, rate) &&
        notification_audio_submitted(r.mixer, rate) > notification_audio_consumed(r.mixer, rate)) {
        e.drain_target = notification_audio_submitted(r.mixer, rate);
        e.draining = true;
        e.drain_deadline_ms = clock_monotonic_milliseconds() + kBufferMs + kDrainGraceMs;
    }
    return 0;
}

u32 worker_main(void* pointer) noexcept {
    auto& r = *static_cast<Runtime*>(pointer);
    auto* transport = commit_pages<Transport>();
    if (!transport) {
        finish_worker(r);
        return 0;
    }
    Transport& t = *transport;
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
            if (notification_audio_mixer_voices_rate(r.mixer, rate) && !e.stream) {
                const u32 error = open_engine(r, e, rate);
                if (error) failed_audio(r, t, NotificationAudioError::device, error);
            }
            if (e.stream) {
                const u32 error = render_audio(r, t, e, rate);
                if (error) failed_audio(r, t, NotificationAudioError::stream, error);
                else if (!notification_audio_mixer_voices_rate(r.mixer, rate)) close_stream(e);
            }
        }
        const bool open = t.engines[0].stream || t.engines[1].stream;
        const bool started = t.engines[0].started || t.engines[1].started;
        AcquireSRWLockExclusive(&r.lock);
        r.status.stream_open = open;
        ReleaseSRWLockExclusive(&r.lock);
        publish(r);
        const Waitable events[]{r.stop, r.command};
        const u32 waited = wait_any(events, 2, started ? kClockPollMs : INFINITE);
        if (waited == WAIT_OBJECT_0) break;
        if (waited == WAIT_FAILED) {
            failed_audio(r, t, NotificationAudioError::wait, thread_last_error());
            break;
        }
    }
    close_streams(t);
    pages_release(transport, sizeof(Transport));
    finish_worker(r);
    return 0;
}
} // namespace
#include "../pulse/notification_audio_calls.inc"
} // namespace maicord
