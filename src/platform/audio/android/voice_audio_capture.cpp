// Voice capture on Android: an AAudio input stream of 48 kHz mono PCM16, read in 10 ms periods on its own thread: the
// counterpart of src/platform/audio/pulse/voice_audio_capture.cpp. Communications processing is the system's voice
// communication input (echo cancellation, noise suppression and gain control where the device has them), otherwise
// the voice recognition input, which leaves the signal unprocessed. Android chooses the microphone, so the endpoint
// ID is not used and the selectors list no devices ("Default" alone). Without the RECORD_AUDIO permission no stream
// opens: the status stays `waiting` with kErrorNoPermission, and the permission is checked again every second. The
// client asks for it (src/app/android/permissions.cpp); a stream that the system refuses fails in AudioFlinger and
// fills the system log, so none is tried without it.
//
// A call's capture also sets the system's voice effects one by one (voice_audio_capture_set_effects): the stream opens
// in an audio session of its own, and android.media.audiofx's NoiseSuppressor, AcousticEchoCanceler and
// AutomaticGainControl are created in it through JNI, on the capture thread. These are framework classes, so the
// app's own Java has no part in it.
#include "maicord/platform/audio/voice_audio_capture.hpp"
#include "maicord/core/android/permission.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "aaudio.hpp"

namespace maicord {
namespace {
constexpr u32 kRate = 48000, kPeriodFrames = 480;
// The status's native error while RECORD_AUDIO is missing (no AAudio result has this code).
constexpr u32 kErrorNoPermission = aaudio::kErrorAAudio | 0xFFFu;
// android.media.audiofx's effect classes and their create(int session) factories, in the order of VoiceEffect's bits.
constexpr u32 kEffects = 3;
constexpr const char* kEffectClass[kEffects]{"android/media/audiofx/NoiseSuppressor",
                                             "android/media/audiofx/AcousticEchoCanceler",
                                             "android/media/audiofx/AutomaticGainControl"};
constexpr const char* kEffectCreate[kEffects]{"(I)Landroid/media/audiofx/NoiseSuppressor;",
                                              "(I)Landroid/media/audiofx/AcousticEchoCanceler;",
                                              "(I)Landroid/media/audiofx/AutomaticGainControl;"};
constexpr const char* kAudioEffect = "android/media/audiofx/AudioEffect";
// VoiceEffect bits the device has, or -1 until asked.
volatile LONG g_effects_available = -1;

struct Runtime {
    VoiceAudioCaptureSink sink;
    VoiceAudioCaptureTick tick;
    void* context;
    Thread* thread;
    Waitable stop;
    volatile LONG stopping; // set with stop; the thread reads it at each period (a poll of stop is a system call)
    volatile LONG state, native_error;
    bool communications;
    // The effects asked for (VoiceEffect bits), or -1 while no call asked: the capture thread applies them.
    volatile LONG effects;
    // The capture thread's own: the effects in the open stream's session (global references) and the bits they have.
    jobject effect[kEffects];
    LONG applied;
};

void publish(Runtime& r, VoiceCaptureState state, u32 native = 0) noexcept {
    InterlockedExchange(&r.state, static_cast<LONG>(state));
    if (native) InterlockedExchange(&r.native_error, static_cast<LONG>(native));
}

AAudioStream* open_stream(Runtime& r, u32* error) noexcept {
    AAudioStream* stream = aaudio::open(
        {kAAudioDirectionInput, kAAudioFormatI16, kRate, 1, 0, 0,
         r.communications ? kAAudioInputVoiceCommunication : kAAudioInputVoiceRecognition, true, 40,
         r.communications},
        error);
    if (stream) {
        const aaudio_result_t started = AAudioStream_requestStart(stream);
        if (started != kAAudioOk) {
            *error = aaudio::native_error(started);
            aaudio::close(&stream);
        }
    }
    return stream;
}

// The capture thread's effects for the stream follow the last call: created in its session at the first, then each
// one turned on or off. Each effect has its own JNI scope, so that one that fails leaves the others working.
void sync_effects(Runtime& r, AAudioStream* stream) noexcept {
    const LONG wanted = ReadAcquire(&r.effects);
    if (!r.communications || wanted < 0 || wanted == r.applied) return;
    const aaudio_session_id_t session = r.applied < 0 ? AAudioStream_getSessionId(stream) : kAAudioSessionIdNone;
    const u8 controlled = voice_effects_controlled(voice_audio_capture_effects_available());
    for (u32 i = 0; i < kEffects; ++i) {
        JniScope jni;
        if (session != kAAudioSessionIdNone && (controlled & 1u << i))
            if (const jobject effect = jni.call_static(kEffectClass[i], "create", kEffectCreate[i], jint{session}))
                r.effect[i] = jni.env->NewGlobalRef(effect);
        jni.call<jint>(r.effect[i], kAudioEffect, "setEnabled", "(Z)I", static_cast<jboolean>(wanted >> i & 1));
    }
    r.applied = wanted;
}

// Releases the stream's effects (the next stream creates its own), then closes it.
void close_stream(Runtime& r, AAudioStream** stream) noexcept {
    for (jobject& effect : r.effect)
        if (effect) {
            JniScope jni;
            jni.call<void>(effect, kAudioEffect, "release", "()V");
            jni_drop(jni.env, &effect);
        }
    r.applied = -1;
    aaudio::close(stream);
}

// Each read waits for one 10 ms period, which paces the loop; the tick runs after it. Without a stream the loop waits
// for the next open or the tick's wake, whichever is first.
u32 capture_thread(void* parameter) noexcept {
    auto& r = *static_cast<Runtime*>(parameter);
    thread_boost_realtime();
    AAudioStream* stream = nullptr;
    u64 retry_us = 0, wake_us = 0;
    i16 pcm[kPeriodFrames];
    for (;;) {
        u64 now = clock_now_microseconds();
        if (stream && !aaudio::alive(stream)) {
            // The microphone went away: reopen soon on the one now in use.
            close_stream(r, &stream);
            publish(r, VoiceCaptureState::waiting, aaudio::kErrorAAudio);
            retry_us = now + 500'000;
        }
        if (!stream && now >= retry_us) {
            JniScope jni;
            u32 error = kErrorNoPermission;
            if (android_permission_granted(jni, "android.permission.RECORD_AUDIO")) {
                publish(r, VoiceCaptureState::opening);
                stream = open_stream(r, &error);
            }
            if (stream) publish(r, VoiceCaptureState::capturing);
            else {
                publish(r, VoiceCaptureState::waiting, error);
                retry_us = now + 1'000'000;
            }
        }
        if (stream) {
            if (read_acquire(&r.stopping)) break;
            sync_effects(r, stream);
            const aaudio_result_t read = AAudioStream_read(stream, pcm, kPeriodFrames, 100'000'000);
            if (read > 0) r.sink(r.context, {pcm, static_cast<u32>(read)}, clock_now_microseconds());
            else if (read < 0) {
                close_stream(r, &stream);
                publish(r, VoiceCaptureState::waiting, aaudio::native_error(read));
                retry_us = clock_now_microseconds() + 500'000;
            }
        } else {
            const u64 due = wake_us && wake_us < retry_us ? wake_us : retry_us;
            const u64 wait_ms = due > now ? (due - now + 999) / 1000 : 0;
            if (wait_any(&r.stop, 1, static_cast<u32>(wait_ms < 1000 ? wait_ms : 1000)) == WAIT_OBJECT_0)
                break;
        }
        now = clock_now_microseconds();
        if (!wake_us || now >= wake_us || stream) wake_us = r.tick(r.context, now);
    }
    close_stream(r, &stream);
    publish(r, VoiceCaptureState::stopped);
    return 0;
}

void free_runtime(Runtime* r) noexcept {
    if (r->thread) thread_close(r->thread);
    if (r->stop) waitable_close(r->stop);
    pages_release(r, sizeof(Runtime));
}
} // namespace

bool voice_audio_capture_start(VoiceAudioCapture* capture, const wchar_t*, bool communications,
                               VoiceAudioCaptureSink sink, VoiceAudioCaptureTick tick, void* context) noexcept {
    if (capture->runtime) return false;
    auto* r = commit_pages<Runtime>();
    if (!r) return false;
    r->sink = sink;
    r->tick = tick;
    r->context = context;
    r->communications = communications;
    r->effects = r->applied = -1;
    r->stop = event_create(true, false);
    r->state = static_cast<LONG>(VoiceCaptureState::opening);
    if (r->stop) r->thread = thread_start(capture_thread, r, 256 * 1024, nullptr);
    if (!r->thread) {
        free_runtime(r);
        return false;
    }
    capture->runtime = r;
    return true;
}

#include "../voice_audio_capture_calls.inc"

u8 voice_audio_capture_effects_available() noexcept {
    const LONG known = ReadAcquire(&g_effects_available);
    if (known >= 0) return static_cast<u8>(known);
    u8 available = 0;
    JniScope jni;
    for (u32 i = 0; i < kEffects; ++i) {
        jclass type = nullptr;
        const jmethodID method = jni.method(kEffectClass[i], "isAvailable", "()Z", &type, true);
        if (method && jni.env->CallStaticBooleanMethod(type, method) && jni.ok())
            available |= static_cast<u8>(1u << i);
    }
    // Without a VM (no JNI) the answer is none, asked again next time.
    if (jni.env) InterlockedExchange(&g_effects_available, available);
    return available;
}

void voice_audio_capture_set_effects(VoiceAudioCapture* capture, u8 effects) noexcept {
    if (auto* r = static_cast<Runtime*>(capture->runtime)) InterlockedExchange(&r->effects, effects);
}

// Android routes voice to the device the call uses (earpiece, speaker, headset): no list to choose from.
u32 voice_audio_devices(bool, Slice<VoiceAudioDevice>) noexcept { return 0; }
} // namespace maicord
