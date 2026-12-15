// Media playback on Android: float32 PCM from the caller's ring through one AAudio media stream at the source rate
// (AAudio converts to the device), the counterpart of src/platform/audio/pulse/media_audio.cpp. The ring, the gain
// rule and the clock conversions are shared (media_audio_ring.cpp); this file is the worker.
//
// The audible position is the device's timestamp carried forward (aaudio::presented); the ring keeps a frame until
// the device has read it. AAudio streams have no volume of their own, so the user's volume multiplies the source gain
// as the worker renders (a change is heard after the 40 ms buffer). A stream whose device went away is closed and
// the ring's unread frames are played again by the next one, on the device now in use: unplugging headphones goes on
// through the speaker, as Android apps do (pausing on "audio becoming noisy" needs the Java adapter's broadcast).
#include "../audio_support.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "aaudio.hpp"

namespace maicord {
namespace {
using Error = MediaAudioError;
using audio_detail::fail;

// How often the clock is read while a stream plays.
constexpr u32 kClockPollMs = 10;
constexpr u32 kBufferMs = 40;
// How long the end of the ring is waited for past its last frame before the stream counts as finished anyway.
constexpr u64 kDrainGraceMs = 500;

struct Runtime {
    SRWLOCK lock{};
    MediaAudioConfig config{};
    MediaAudioRing ring{};
    MediaAudioStatus status{}, last_notified{};
    Thread* thread{};
    Waitable command{}, stop{};
    u64 observed{}, command_serial{};
    i64 origin{};
    float volume{};
    bool desired_play{}, stopping{}, failed{}, wake_pending{}, refill_pending{};
};
struct Engine {
    AAudioStream* stream{};
    // Frames of the source timeline already played when the stream opened, and the frames written to it since.
    u64 anchor{}, written{};
    bool started{}, draining{};
    u64 drain_deadline_ms{};
    float scratch[kMediaAudioMaximumWriteFrames * 2]{};
};
} // namespace

#include "../media_audio_shared.inc"
#include "../pulse/media_audio_calls.inc"

namespace {

void close_track(Engine& e) noexcept {
    aaudio::close(&e.stream);
    e.started = e.draining = false;
}

void failure(Runtime& r, Engine& e, u64 epoch, u64 serial, Error error, u32 native) noexcept {
    close_track(e);
    fail_play(r, epoch, serial, error, native);
}

// The stream closed without a failure (a lost device, or frames queued that a pause or reset took back): what it did
// not play is played again by the next stream.
void drop_track(Runtime& r, Engine& e, u64 epoch) noexcept {
    close_track(e);
    AcquireSRWLockExclusive(&r.lock);
    if (r.ring.epoch == epoch) {
        media_audio_ring_rewind(&r.ring);
        r.status.clock_valid = false;
    }
    ReleaseSRWLockExclusive(&r.lock);
}

// Opens the media stream and returns 0 or the native error.
u32 open(Runtime& r, Engine& e) noexcept {
    AcquireSRWLockExclusive(&r.lock);
    // Whatever an earlier stream left submitted but unread is submitted again.
    media_audio_ring_rewind(&r.ring);
    e.anchor = r.ring.consumed;
    ReleaseSRWLockExclusive(&r.lock);
    e.written = 0;
    u32 error = 0;
    e.stream = aaudio::open({kAAudioDirectionOutput, kAAudioFormatFloat, r.config.sample_rate, r.config.channels,
                             kAAudioUsageMedia, kAAudioContentMusic, 0, false, kBufferMs},
                            &error);
    return e.stream ? 0 : error;
}

// Moves ring.consumed to what the device has read and publishes the presentation time. True when the end of the ring
// has been heard (or its grace period is over).
bool clock_snapshot(Runtime& r, Engine& e, u64 epoch) noexcept {
    u64 heard = 0;
    const bool drained = e.draining && (clock_monotonic_milliseconds() >= e.drain_deadline_ms ||
                                        (aaudio::presented(e.stream, r.config.sample_rate, &heard) && heard >= e.written));
    if (!drained && (!e.started || !aaudio::presented(e.stream, r.config.sample_rate, &heard)))
        return false;
    const u64 read = static_cast<u64>(AAudioStream_getFramesRead(e.stream));
    const u32 rate = r.config.sample_rate;
    AcquireSRWLockExclusive(&r.lock);
    if (r.status.desired_epoch != epoch || r.ring.epoch != epoch) {
        ReleaseSRWLockExclusive(&r.lock);
        return drained;
    }
    const u64 submitted = r.ring.submitted;
    const u64 played = drained ? submitted : minimum(e.anchor + heard, submitted);
    u64 content_time{};
    if (!media_audio_clock_time(played, rate, &content_time) || content_time > static_cast<u64>(0x7fffffffffffffffll) ||
        r.origin > 0x7fffffffffffffffll - static_cast<i64>(content_time)) {
        ReleaseSRWLockExclusive(&r.lock);
        return drained;
    }
    publish_clock(r, drained ? submitted : minimum(e.anchor + read, submitted), content_time);
    ReleaseSRWLockExclusive(&r.lock);
    return drained;
}

// Fills the stream from the ring; 0, the native error that makes the stream unusable, or kLost when the stream was
// dropped and is to be opened again.
constexpr u32 kLost = 1;
u32 render(Runtime& r, Engine& e, u64 epoch, bool playing, float volume) noexcept {
    if (!aaudio::alive(e.stream)) {
        drop_track(r, e, epoch);
        return kLost;
    }
    if (clock_snapshot(r, e, epoch) && e.started) {
        // Everything written has been heard: the stream stops, as a WASAPI client does when its queue is empty.
        if (AAudioStream_requestPause(e.stream) != kAAudioOk) return aaudio::kErrorAAudio;
        e.started = e.draining = false;
    }
    if (!playing) {
        if (e.started) {
            if (AAudioStream_requestPause(e.stream) != kAAudioOk) return aaudio::kErrorAAudio;
            e.started = false;
        }
        return 0;
    }
    const u32 channels = r.config.channels;
    AcquireSRWLockShared(&r.lock);
    const bool live = r.status.desired_epoch == epoch && !r.stopping && r.desired_play;
    const u32 pending = live ? static_cast<u32>(minimum<u64>(r.ring.written - r.ring.submitted, ~u32{0})) : 0;
    ReleaseSRWLockShared(&r.lock);
    if (!live) return 0;
    const u32 frames = minimum(pending, aaudio::writable(e.stream));
    bool valid = true;
    for (u32 at = 0; valid && at < frames;) {
        const u32 chunk = minimum(kMediaAudioMaximumWriteFrames, frames - at);
        AcquireSRWLockExclusive(&r.lock);
        valid = !r.stopping && r.desired_play && r.status.desired_epoch == epoch && r.ring.epoch == epoch;
        if (valid)
            valid = media_audio_ring_render(&r.ring, {e.scratch, chunk * channels}, r.config.gain * volume) == chunk;
        ReleaseSRWLockExclusive(&r.lock);
        if (!valid) break;
        if (!aaudio::write(e.stream, e.scratch, chunk)) return aaudio::kErrorAAudio;
        e.written += chunk;
        at += chunk;
    }
    if (!valid) {
        // A pause or reset arrived while frames were being queued. They cannot be taken back, so the stream is
        // dropped and the retained PCM is played again from the position the device has read.
        drop_track(r, e, epoch);
        return 0;
    }
    AcquireSRWLockShared(&r.lock);
    const bool start = !e.started && r.desired_play && !r.stopping && r.status.desired_epoch == epoch &&
                       r.ring.submitted > r.ring.consumed;
    const bool finished = r.ring.ended && r.ring.written == r.ring.submitted;
    ReleaseSRWLockShared(&r.lock);
    if (start) {
        if (AAudioStream_requestStart(e.stream) != kAAudioOk) return aaudio::kErrorAAudio;
        e.started = true;
    }
    if (finished && e.started && !e.draining) {
        e.draining = true;
        e.drain_deadline_ms = clock_monotonic_milliseconds() + kBufferMs + kDrainGraceMs;
    }
    return 0;
}

u32 worker(void* pointer) noexcept {
    auto& r = *static_cast<Runtime*>(pointer);
    Engine* engine = start_worker(r);
    if (!engine) return 0;
    Engine& e = *engine;
    for (;;) {
        AcquireSRWLockShared(&r.lock);
        const bool stopping = r.stopping, playing = r.desired_play, failed = r.failed;
        const u64 epoch = r.status.desired_epoch, serial = r.command_serial;
        const float volume = r.volume;
        ReleaseSRWLockShared(&r.lock);
        if (stopping) break;
        if (r.observed != epoch) {
            close_track(e);
            observe_epoch(r, epoch, playing);
        }
        AcquireSRWLockShared(&r.lock);
        const bool current = r.status.desired_epoch == epoch && r.observed == epoch && !r.stopping;
        const bool available = r.ring.written != r.ring.consumed;
        ReleaseSRWLockShared(&r.lock);
        if (!current) continue;
        bool lost = false;
        if (playing && !failed && available && !e.stream) {
            const u32 opened = open(r, e);
            if (opened) failure(r, e, epoch, serial, Error::device, opened);
        }
        if (e.stream) {
            const u32 error = render(r, e, epoch, playing, volume);
            lost = error == kLost;
            if (error && !lost) failure(r, e, epoch, serial, Error::stream, error);
        }
        AcquireSRWLockExclusive(&r.lock);
        if (r.status.desired_epoch == epoch) {
            r.status.stream_open = e.stream != nullptr;
            r.status.playing = e.started;
            if (!e.stream) r.status.clock_valid = false;
            r.status.desired_volume = r.volume;
            r.status.applied_volume = volume;
            r.status.volume_valid = e.stream != nullptr;
            r.status.paused = !r.desired_play && !r.failed;
            r.status.buffering = r.desired_play && !e.started && !r.ring.ended && !r.failed;
            r.status.ended = r.ring.ended && r.ring.written == r.ring.consumed && !e.started;
            notify_locked(r);
        }
        const bool repeat = r.status.desired_epoch != epoch || r.stopping;
        ReleaseSRWLockExclusive(&r.lock);
        if (repeat) continue;
        const Waitable events[]{r.stop, r.command};
        // A lost stream is opened again after one poll interval, on the device now in use.
        const u32 waited = wait_any(events, 2, e.started || lost ? kClockPollMs : INFINITE);
        if (waited == WAIT_OBJECT_0) break;
        if (waited == WAIT_FAILED) {
            failure(r, e, epoch, serial, Error::wait, thread_last_error());
            break;
        }
    }
    close_track(e);
    pages_release(engine, sizeof(Engine));
    finish_worker(r);
    return 0;
}
} // namespace
} // namespace maicord
