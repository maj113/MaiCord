// Go Live capture on Android: MediaProjection, through JNI and three forwards of the adapter (MainActivity.run starts the
// consent dialog on the main thread, onResult brings its answer, Projection.java reports the projection's stop and
// its content's new size). The consent dialog is the picker (the system's: the whole screen, or one app on Android 14+).
//
// The order Android 14 asks for: consent, then a foreground service of type mediaProjection (the call's service:
// capture_android_set_foreground), then the projection, a registered callback, and one virtual display. The display
// mirrors the screen straight into the encoder's input window (capture_target.hpp) at the encoded extent: it is made
// with whatever window the encoder has published then (or none) and pointed at each new one (VirtualDisplay.setSurface,
// resize). No picture passes through the client: a frame only reports the content's extent, at the start and when it
// changes (a rotation), so that the stream fits its encoded extent to it.
//
// Stream audio: AudioPlaybackCapture over the same projection (Android 10+): what other applications play as media,
// games or unknown usage, at 48 kHz stereo PCM16. MaiCord's own playback is excluded by its uid, and a call's audio
// (voice communication) is never capturable.
//
// One capture at a time. The callbacks run on the main thread (the consent's answer, the service, the projection's
// callback) under one lock that capture_stop also takes, so none runs after it returns.
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/audio/stream_audio.hpp"
#include "maicord/platform/capture/screen_capture.hpp"
#include "maicord/sys/android/bionic.hpp"
#include "maicord/sys/android/media.hpp"
#include "maicord/sys/linux/calls.hpp"

namespace maicord {

struct ScreenCapture {
    CaptureSink sink;
    CaptureTarget* target;
    jobject display;    // VirtualDisplay, under the target's lock
    jobject projection; // MediaProjection
    jobject callback;   // Projection (MediaProjection.Callback), null on Android 13
    u32 dpi;
    bool foreground, ended;
};

namespace {

constexpr int kResultOk = -1;              // Activity.RESULT_OK
constexpr int kAutoMirror = 16;            // DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR
constexpr int kUsages[]{1, 14, 0};         // AudioAttributes.USAGE_MEDIA, USAGE_GAME, USAGE_UNKNOWN
constexpr int kEncodingPcm16 = 2;          // AudioFormat.ENCODING_PCM_16BIT
constexpr int kChannelInStereo = 12;       // AudioFormat.CHANNEL_IN_STEREO
constexpr int kReadBlocking = 0;           // AudioRecord.READ_BLOCKING
constexpr u32 kAudioBlockFrames = 480;     // 10 ms
constexpr u32 kAudioStackBytes = 64u * 1024u;
constexpr const char kProjection[] = "android/media/projection/MediaProjection";
constexpr const char kDisplay[] = "android/hardware/display/VirtualDisplay";

SRWLOCK g_lock; // the running capture and stream audio, and the callbacks
CaptureForeground g_foreground;
ScreenCapture* g_capture;
int g_result;
jobject g_consent; // the consent's Intent, until the projection is taken
bool g_natives;

struct StreamAudio {
    StreamAudioSink sink;
    jobject record; // AudioRecord
    Thread* thread;
    volatile bool running;
    bool wanted;
    alignas(16) i16 block[kAudioBlockFrames * kStreamAudioChannels];
} g_audio;

// Under g_lock: the capture's last callback.
void end(ScreenCapture* c, CaptureEnd reason) noexcept {
    if (c->ended) return;
    c->ended = true;
    c->sink.ended(c->sink.context, reason);
}

// Under the target's lock (any thread): the display draws into `window` at width x height, or into nothing.
void retarget(void* producer, ANativeWindow* window, u32 width, u32 height) noexcept {
    auto* c = static_cast<ScreenCapture*>(producer);
    if (!c->display)
        return; // made later, with the window published then
    JniScope jni;
    if (window && width && height)
        jni.call<void>(c->display, kDisplay, "resize", "(III)V", static_cast<jint>(width), static_cast<jint>(height),
                       static_cast<jint>(c->dpi));
    jni.call<void>(c->display, kDisplay, "setSurface", "(Landroid/view/Surface;)V",
                   window && jni.ok() ? ANativeWindow_toSurface(jni.env, window) : nullptr);
}

// Under g_lock, once the projection exists: AudioPlaybackCapture into an AudioRecord, read on a thread of its own.
u32 audio_main(void*) noexcept {
    JniScope jni;
    const jclass type = jni.type("android/media/AudioRecord");
    const jmethodID read = type ? jni.env->GetMethodID(type, "read", "(Ljava/nio/ByteBuffer;II)I") : nullptr;
    const jobject buffer = read ? jni.env->NewDirectByteBuffer(g_audio.block, sizeof(g_audio.block)) : nullptr;
    while (buffer && __atomic_load_n(&g_audio.running, __ATOMIC_ACQUIRE)) {
        const jint bytes = jni.env->CallIntMethod(g_audio.record, read, buffer, static_cast<jint>(sizeof(g_audio.block)),
                                                  kReadBlocking);
        if (jni_exception_clear(jni.env) || bytes < 0) break;
        const u32 samples = static_cast<u32>(bytes) / sizeof(i16);
        const u64 duration = u64{samples / kStreamAudioChannels} * 1'000'000 / kStreamAudioRate;
        const u64 now = clock_now_microseconds();
        if (samples)
            g_audio.sink.block(g_audio.sink.context, {g_audio.block, samples}, now > duration ? now - duration : 0);
    }
    return 0;
}

void audio_open(jobject projection) noexcept {
    JniScope jni;
    constexpr const char kCaptureBuilder[] = "android/media/AudioPlaybackCaptureConfiguration$Builder";
    jobject config = jni.make(kCaptureBuilder, "(Landroid/media/projection/MediaProjection;)V", projection);
    for (const int usage : kUsages)
        jni.call<jobject>(config, kCaptureBuilder, "addMatchingUsage",
                          "(I)Landroid/media/AudioPlaybackCaptureConfiguration$Builder;", usage);
    // Process.myUid: an app process has the same real and effective uid.
    jni.call<jobject>(config, kCaptureBuilder, "excludeUid",
                      "(I)Landroid/media/AudioPlaybackCaptureConfiguration$Builder;", static_cast<jint>(sys_geteuid()));
    config = jni.call<jobject>(config, kCaptureBuilder, "build", "()Landroid/media/AudioPlaybackCaptureConfiguration;");
    constexpr const char kFormatBuilder[] = "android/media/AudioFormat$Builder";
    jobject format = jni.make(kFormatBuilder, "()V");
    jni.call<jobject>(format, kFormatBuilder, "setEncoding", "(I)Landroid/media/AudioFormat$Builder;", kEncodingPcm16);
    jni.call<jobject>(format, kFormatBuilder, "setSampleRate", "(I)Landroid/media/AudioFormat$Builder;",
                      static_cast<jint>(kStreamAudioRate));
    jni.call<jobject>(format, kFormatBuilder, "setChannelMask", "(I)Landroid/media/AudioFormat$Builder;",
                      kChannelInStereo);
    format = jni.call<jobject>(format, kFormatBuilder, "build", "()Landroid/media/AudioFormat;");
    constexpr const char kRecordBuilder[] = "android/media/AudioRecord$Builder";
    jobject builder = config && format ? jni.make(kRecordBuilder, "()V") : nullptr;
    jni.call<jobject>(builder, kRecordBuilder, "setAudioFormat",
                      "(Landroid/media/AudioFormat;)Landroid/media/AudioRecord$Builder;", format);
    jni.call<jobject>(builder, kRecordBuilder, "setAudioPlaybackCaptureConfig",
                      "(Landroid/media/AudioPlaybackCaptureConfiguration;)Landroid/media/AudioRecord$Builder;", config);
    jni.call<jobject>(builder, kRecordBuilder, "setBufferSizeInBytes", "(I)Landroid/media/AudioRecord$Builder;",
                      static_cast<jint>(sizeof(g_audio.block) * 4));
    // Without RECORD_AUDIO (asked for at the first voice use) build throws: no stream audio.
    g_audio.record = jni_global(jni, jni.call<jobject>(builder, kRecordBuilder, "build", "()Landroid/media/AudioRecord;"));
    jni.call<void>(g_audio.record, "android/media/AudioRecord", "startRecording", "()V");
    if (!g_audio.record || !jni.ok()) {
        log_write(LogLevel::warning, "go_live", "stream_audio_refused");
        return;
    }
    __atomic_store_n(&g_audio.running, true, __ATOMIC_RELEASE);
    g_audio.thread = thread_start(audio_main, nullptr, kAudioStackBytes, nullptr);
}

// Under g_lock: the reading thread ends (stop makes a blocked read return) and the recorder goes.
void audio_close() noexcept {
    if (!g_audio.record) return;
    __atomic_store_n(&g_audio.running, false, __ATOMIC_RELEASE);
    JniScope jni;
    jni.call<void>(g_audio.record, "android/media/AudioRecord", "stop", "()V");
    if (g_audio.thread) {
        thread_wait(g_audio.thread, INFINITE);
        thread_close(g_audio.thread);
    }
    g_audio.thread = nullptr;
    jni.call<void>(g_audio.record, "android/media/AudioRecord", "release", "()V");
    if (jni.env) jni_drop(jni.env, &g_audio.record);
}

// The service runs with the mediaProjection type (main thread): the projection, its callback, the display.
void on_foreground() noexcept {
    AcquireSRWLockExclusive(&g_lock);
    ScreenCapture* c = g_capture;
    JniScope jni;
    if (c && !c->projection && g_consent && jni.ok()) {
        const jobject activity = jni_activity();
        jobject manager = jni_system_service(jni, "media_projection");
        c->projection = jni_global(jni, jni.call<jobject>(manager, "android/media/projection/MediaProjectionManager",
                                                      "getMediaProjection",
                                                      "(ILandroid/content/Intent;)Landroid/media/projection/MediaProjection;",
                                                      static_cast<jint>(g_result), g_consent));
        jni_drop(jni.env, &g_consent); // A consent serves one projection.
        // The callback's class is the app's (Projection): the application's class loader finds it from any thread.
        // Android 13 needs no callback: the display starts without one there.
        const jclass type = android_get_device_api_level() < 34 ? nullptr
                                                                : jni_app_class(jni, "io.github.maj113.MaiCord.Projection");
        jni_exception_clear(jni.env);
        const jmethodID make = type ? jni.env->GetMethodID(type, "<init>", "()V") : nullptr;
        c->callback = jni_global(jni, make ? jni.env->NewObject(type, make) : nullptr);
        jni.call<void>(c->callback ? c->projection : nullptr, kProjection, "registerCallback",
                       "(Landroid/media/projection/MediaProjection$Callback;Landroid/os/Handler;)V", c->callback,
                       nullptr);
        // The content: the display's whole extent, in pixels, and its density.
        jobject manager_window = jni.call<jobject>(activity, "android/app/Activity", "getWindowManager",
                                                   "()Landroid/view/WindowManager;");
        jobject metrics = jni.call<jobject>(manager_window, "android/view/WindowManager", "getMaximumWindowMetrics",
                                            "()Landroid/view/WindowMetrics;");
        jobject bounds = jni.call<jobject>(metrics, "android/view/WindowMetrics", "getBounds", "()Landroid/graphics/Rect;");
        const u32 width = static_cast<u32>(jni.call<jint>(bounds, "android/graphics/Rect", "width", "()I"));
        const u32 height = static_cast<u32>(jni.call<jint>(bounds, "android/graphics/Rect", "height", "()I"));
        jobject resources = jni.call<jobject>(activity, "android/content/Context", "getResources",
                                              "()Landroid/content/res/Resources;");
        jobject display_metrics = jni.call<jobject>(resources, "android/content/res/Resources", "getDisplayMetrics",
                                                    "()Landroid/util/DisplayMetrics;");
        const jclass metrics_type = jni.type("android/util/DisplayMetrics");
        const jfieldID density = metrics_type ? jni.env->GetFieldID(metrics_type, "densityDpi", "I") : nullptr;
        c->dpi = density && display_metrics ? static_cast<u32>(jni.env->GetIntField(display_metrics, density)) : 160;
        if (c->projection && jni.ok() && width && height) {
            // Android 14 refuses a second display on one projection: this one follows the encoder's windows.
            CaptureTarget* t = c->target;
            AcquireSRWLockExclusive(&t->lock);
            const bool drawn = t->window && t->width && t->height;
            c->display = jni_global(
                jni, jni.call<jobject>(
                         c->projection, kProjection, "createVirtualDisplay",
                         "(Ljava/lang/String;IIIILandroid/view/Surface;Landroid/hardware/display/VirtualDisplay$Callback;"
                         "Landroid/os/Handler;)Landroid/hardware/display/VirtualDisplay;",
                         jni.text("MaiCord"), static_cast<jint>(drawn ? t->width : width),
                         static_cast<jint>(drawn ? t->height : height), static_cast<jint>(c->dpi), kAutoMirror,
                         drawn ? ANativeWindow_toSurface(jni.env, t->window) : nullptr, nullptr, nullptr));
            ReleaseSRWLockExclusive(&t->lock);
        }
        if (!c->display) {
            log_write(LogLevel::warning, "go_live", "projection_refused");
            end(c, CaptureEnd::failed);
        } else {
            log_write(LogLevel::info, "go_live", "projection_started");
            c->sink.frame(c->sink.context, {width, height, clock_now_microseconds(), true});
            if (g_audio.wanted && !g_audio.record) audio_open(c->projection);
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
}

// Projection.onStop (0 x 0: the user stopped sharing, or another projection took over) and onCapturedContentResize.
void on_projection(JNIEnv*, jclass, jint width, jint height) {
    AcquireSRWLockExclusive(&g_lock);
    if (ScreenCapture* c = g_capture; c && !c->ended) {
        if (width <= 0 || height <= 0) end(c, CaptureEnd::closed);
        else
            c->sink.frame(c->sink.context,
                          {static_cast<u32>(width), static_cast<u32>(height), clock_now_microseconds(), true});
    }
    ReleaseSRWLockExclusive(&g_lock);
}

// Natives are bound to the activity's class and outlive a destroyed activity: registered once.
bool register_natives(JniScope& jni) noexcept {
    if (g_natives) return true;
    const JNINativeMethod natives[]{{"onProjection", "(II)V", jni_native<on_projection>()}};
    g_natives = jni.ok() && jni.env->RegisterNatives(jni.env->GetObjectClass(jni_activity()), natives, 1) == kJniOk;
    return g_natives;
}

} // namespace

void capture_android_set_foreground(CaptureForeground share) noexcept { g_foreground = share; }

// MainActivity.onActivityResult of kCaptureConsentRequest (main thread, through src/app/android/entry.cpp): the
// consent's answer.
void capture_android_result(int result, jobject data) noexcept {
    JNIEnv* env = jni_env();
    AcquireSRWLockExclusive(&g_lock);
    ScreenCapture* c = g_capture;
    bool start = false;
    if (c && !c->projection && env) {
        if (result != kResultOk || !data) {
            end(c, CaptureEnd::denied);
        } else {
            jni_drop(env, &g_consent);
            g_consent = env->NewGlobalRef(data);
            g_result = result;
            start = c->foreground = true;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    // The service calls on_foreground on this thread later; without a call to hold it, nothing can capture.
    if (start && !g_foreground(true, on_foreground)) {
        AcquireSRWLockExclusive(&g_lock);
        if (g_capture == c) {
            c->foreground = false;
            end(c, CaptureEnd::unsupported);
        }
        ReleaseSRWLockExclusive(&g_lock);
    }
}

CaptureSupport capture_support() noexcept {
    return {g_foreground != nullptr, false, g_foreground != nullptr};
}

u32 capture_sources(Slice<CaptureSource>) noexcept { return 0; }

bool capture_thumbnail(GpuDevice*, const CaptureSource&, u32, u32, u8*, u32*, u32*) noexcept {
    return false;
}

ScreenCapture* capture_start(const CaptureOptions& options, const CaptureSink& sink) noexcept {
    if (!g_foreground || !options.target) return nullptr;
    JniScope jni;
    if (!register_natives(jni)) return nullptr;
    auto* c = commit_pages<ScreenCapture>();
    if (!c) return nullptr;
    c->sink = sink;
    c->target = options.target;
    AcquireSRWLockExclusive(&g_lock);
    const bool free = !g_capture;
    if (free) g_capture = c;
    ReleaseSRWLockExclusive(&g_lock);
    if (!free) {
        pages_release(c, sizeof(ScreenCapture));
        return nullptr;
    }
    capture_target_attach(c->target, c, retarget);
    // MainActivity.run, on the main thread: startActivityForResult of the consent dialog.
    jni.call<void>(jni_activity(), "android/app/Activity", "runOnUiThread", "(Ljava/lang/Runnable;)V", jni_activity());
    log_write(LogLevel::info, "go_live", "consent_asked");
    return c;
}

void capture_stop(ScreenCapture* c) noexcept {
    if (!c) return;
    AcquireSRWLockExclusive(&g_lock);
    g_capture = nullptr;
    audio_close();
    ReleaseSRWLockExclusive(&g_lock);
    capture_target_detach(c->target);
    JniScope jni;
    jni.call<void>(c->display, kDisplay, "release", "()V");
    jni.call<void>(c->callback ? c->projection : nullptr, kProjection, "unregisterCallback",
                   "(Landroid/media/projection/MediaProjection$Callback;)V", c->callback);
    jni.call<void>(c->projection, kProjection, "stop", "()V");
    if (jni.env) {
        jni_drop(jni.env, &c->display);
        jni_drop(jni.env, &c->callback);
        jni_drop(jni.env, &c->projection);
    }
    if (c->foreground) g_foreground(false, nullptr);
    pages_release(c, sizeof(ScreenCapture));
}

StreamAudioMethod stream_audio_method() noexcept {
    return g_foreground ? StreamAudioMethod::application_streams : StreamAudioMethod::unavailable_windows_version;
}

// Starts with the projection: at once when it runs, else when it starts.
bool stream_audio_start(StreamAudioCapture* capture, const StreamAudioOptions&, const StreamAudioSink& sink) noexcept {
    if (!g_foreground) return false;
    AcquireSRWLockExclusive(&g_lock);
    g_audio.sink = sink;
    g_audio.wanted = true;
    if (g_capture && g_capture->projection && !g_audio.record) audio_open(g_capture->projection);
    ReleaseSRWLockExclusive(&g_lock);
    capture->runtime = &g_audio;
    return true;
}

void stream_audio_stop(StreamAudioCapture* capture) noexcept {
    AcquireSRWLockExclusive(&g_lock);
    g_audio.wanted = false;
    audio_close();
    ReleaseSRWLockExclusive(&g_lock);
    capture->runtime = nullptr;
}

} // namespace maicord
