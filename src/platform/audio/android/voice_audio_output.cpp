// Voice output on Android: an AAudio stream of 48 kHz stereo PCM16 for voice communication (Android routes it to the
// earpiece, speaker or headset the call uses and ducks other apps), written from its own thread: the counterpart of
// src/platform/audio/pulse/voice_audio_output.cpp. Android chooses the device, so the endpoint ID is not used.
#include "maicord/platform/audio/voice_audio_output.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "aaudio.hpp"

namespace maicord {
namespace {
constexpr u32 kRate = 48000, kChannels = 2, kPeriodFrames = 480;

struct Runtime {
    VoiceAudioRender render;
    void* context;
    Thread* thread;
    Waitable stop;
    volatile LONG stopping; // set with stop; the thread reads it at each period (a poll of stop is a system call)
};

AAudioStream* open_stream() noexcept {
    u32 error = 0;
    AAudioStream* stream = aaudio::open({kAAudioDirectionOutput, kAAudioFormatI16, kRate, kChannels,
                                         kAAudioUsageVoiceCommunication, kAAudioContentSpeech, 0, true, 20},
                                        &error);
    if (stream && AAudioStream_requestStart(stream) != kAAudioOk) aaudio::close(&stream);
    return stream;
}

// Each write of one 10 ms period waits while the buffer is full, which paces the loop at the device's rate.
u32 audio_thread(void* parameter) noexcept {
    auto& r = *static_cast<Runtime*>(parameter);
    thread_boost_realtime();
    AAudioStream* stream = nullptr;
    i16 pcm[kPeriodFrames * kChannels];
    for (;;) {
        if (!aaudio::alive(stream)) {
            // The device went away or the stream was never open: start over, at most once a second.
            aaudio::close(&stream);
            stream = open_stream();
            if (!stream) {
                if (wait_any(&r.stop, 1, 1000) == WAIT_OBJECT_0) break;
                continue;
            }
        }
        if (read_acquire(&r.stopping)) break;
        r.render(r.context, {pcm, kPeriodFrames * kChannels}, clock_now_microseconds());
        if (!aaudio::write(stream, pcm, kPeriodFrames)) aaudio::close(&stream);
    }
    aaudio::close(&stream);
    return 0;
}

void free_runtime(Runtime* r) noexcept {
    if (r->thread) thread_close(r->thread);
    if (r->stop) waitable_close(r->stop);
    pages_release(r, sizeof(Runtime));
}
} // namespace

bool voice_audio_output_start_device(VoiceAudioOutput* output, const wchar_t*, VoiceAudioRender render,
                                     void* context) noexcept {
    if (output->runtime) return false;
    auto* r = commit_pages<Runtime>();
    if (!r) return false;
    r->render = render;
    r->context = context;
    r->stop = event_create(true, false);
    if (r->stop) r->thread = thread_start(audio_thread, r, 256 * 1024, nullptr);
    if (!r->thread) {
        free_runtime(r);
        return false;
    }
    output->runtime = r;
    return true;
}

#include "../voice_audio_output_calls.inc"
} // namespace maicord
