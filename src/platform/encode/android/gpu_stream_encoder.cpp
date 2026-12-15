// The Android encoder (gpu_stream_encoder.hpp): AMediaCodec in surface-input mode. The codec's own input window is
// published on the options' CaptureTarget, and the producer (a MediaProjection virtual display, a camera session) draws
// into it: the system scales and converts each picture into the codec's buffers, and the client never touches a
// picture. The encoder thread owns the codec: it makes it (again for a new extent or frame rate), sends it the stream's
// changes (encoder_rules.hpp) and delivers each unit it outputs.
//
// The platform's first encoder of the type is the device's hardware one where it has one (media_codecs.xml lists those
// first). The platform's software encoders (c2.android.*, OMX.google.*) serve only H.264, as a fallback for a device
// without a hardware one (the emulator); H.265 and AV1 are offered only in hardware, as for decoding.
//
// Still producers: a virtual display sends no picture while the screen is still, so the codec repeats the last one after
// 100 ms ("repeat-previous-frame-after"), which is what a keyframe request on a still screen is answered with. A held
// encoder suspends its input ("drop-input-frames"): nothing is encoded, and the release asks for a keyframe.
#include "maicord/platform/encode/gpu_stream_encoder.hpp"

#include "../access_unit.hpp"
#include "encoder_rules.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/sys/android/media.hpp"

namespace maicord {
namespace {

constexpr u32 kStackBytes = 128u * 1024u;
constexpr u32 kParameterBytes = 1024;
constexpr i64 kOutputWaitUs = 20'000; // the longest the thread waits for a unit before it looks at new settings
constexpr int kColorFormatSurface = 0x7F000789; // MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface
constexpr int kIdrSeconds = 60;                  // keyframes come on request; this bounds a request that was lost
constexpr i64 kRepeatUs = 100'000;
constexpr GpuStreamCodec kEncodedCodecs[]{GpuStreamCodec::av1, GpuStreamCodec::h265, GpuStreamCodec::h264};

volatile LONG g_codecs; // the probe's answer + 1, 0 before the first

} // namespace

struct GpuStreamEncoder {
    GpuStreamEncoderOptions options; // settings under the lock
    SRWLOCK lock;
    bool keyframe_requested, holding, restart, stop; // under the lock
    GpuStreamEncoderStats stats;                     // under the lock
    Thread* thread;
    // Encoder thread only (and create, before the thread starts).
    AMediaCodec* codec;
    ANativeWindow* window;
    GpuStreamEncoderSettings running; // what the codec was made with
    EncoderTold told;
    EncodedUnitBuffer unit;
    u8 parameters[kParameterBytes]; // the codec configuration: Annex B parameter sets, or the AV1 sequence header OBU
    u32 parameter_bytes;
};

namespace {

// Made and released once per encoder, extent or frame rate: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
bool settings_valid(const GpuStreamEncoderSettings& s) noexcept {
    return s.width >= 16 && s.height >= 16 && !((s.width | s.height) & 1) && s.width <= 4096 && s.height <= 4096 &&
           u64{s.width} * s.height <= kGpuVideoVisiblePixels && s.bitrate;
}

// The producer stops drawing into the window before the codec and its window go.
void close_codec(GpuStreamEncoder* e) noexcept {
    capture_target_withdraw(e->options.target, e->window);
    if (e->codec) AMediaCodec_delete(e->codec);
    if (e->window) ANativeWindow_release(e->window);
    e->codec = nullptr;
    e->window = nullptr;
}

// A configured, started codec for `settings` (encoder_format's attempts in order), published on the target.
bool open_codec(GpuStreamEncoder* e, const GpuStreamEncoderSettings& settings) noexcept {
    EncoderFormat f{};
    for (u32 attempt = 0; !e->codec && encoder_format(e->options.codec, settings, attempt, &f); ++attempt) {
        AMediaCodec* codec = AMediaCodec_createEncoderByType(f.mime);
        AMediaFormat* format = codec ? AMediaFormat_new() : nullptr;
        if (!format) {
            if (codec) AMediaCodec_delete(codec);
            return false;
        }
        AMediaFormat_setString(format, "mime", f.mime);
        AMediaFormat_setInt32(format, "width", f.width);
        AMediaFormat_setInt32(format, "height", f.height);
        AMediaFormat_setInt32(format, "color-format", kColorFormatSurface);
        AMediaFormat_setInt32(format, "bitrate", f.bitrate);
        if (f.bitrate_mode) AMediaFormat_setInt32(format, "bitrate-mode", f.bitrate_mode);
        if (f.profile) AMediaFormat_setInt32(format, "profile", f.profile);
        AMediaFormat_setInt32(format, "frame-rate", f.frame_rate);
        AMediaFormat_setInt32(format, "i-frame-interval", kIdrSeconds);
        AMediaFormat_setInt32(format, "max-bframes", 0); // units in capture order
        AMediaFormat_setInt32(format, "priority", 0);    // real time
        AMediaFormat_setInt32(format, "latency", 1);     // each unit out as soon as it is encoded
        AMediaFormat_setInt64(format, "repeat-previous-frame-after", kRepeatUs);
        if (f.max_fps > 0) AMediaFormat_setFloat(format, "max-fps-to-encoder", f.max_fps);
        AMediaFormat_setInt32(format, "color-standard", f.color_standard);
        AMediaFormat_setInt32(format, "color-range", 2);    // limited
        AMediaFormat_setInt32(format, "color-transfer", 3); // SDR video
        ANativeWindow* window = nullptr;
        const bool ok = AMediaCodec_configure(codec, format, nullptr, nullptr, kMediaCodecConfigureEncode) == kMediaOk &&
                        AMediaCodec_createInputSurface(codec, &window) == kMediaOk && window &&
                        AMediaCodec_start(codec) == kMediaOk;
        AMediaFormat_delete(format);
        if (ok) {
            e->codec = codec;
            e->window = window;
        } else {
            AMediaCodec_delete(codec);
            if (window) ANativeWindow_release(window);
        }
    }
    if (!e->codec) return false;
    e->running = settings;
    e->told = {false, settings.bitrate};
    e->parameter_bytes = 0;
    LogEvent("encoder_open").field("width", settings.width).field("height", settings.height)
        .field("profile", f.profile).field("bitrate_mode", f.bitrate_mode).write(LogLevel::info, "video");
    capture_target_set(e->options.target, e->window, settings.width, settings.height);
    return true;
}
#pragma clang attribute pop

bool set_parameter(AMediaCodec* codec, const char* key, i32 value) noexcept {
    AMediaFormat* parameters = AMediaFormat_new();
    if (!parameters) return false;
    AMediaFormat_setInt32(parameters, key, value);
    const bool ok = AMediaCodec_setParameters(codec, parameters) == kMediaOk;
    AMediaFormat_delete(parameters);
    return ok;
}

// Sends the codec what the stream asked for since the last turn. The keyframe request goes first, on its own: the codec
// has it before the pictures a release lets in (in one call, the input could resume first and its repeat of the last
// picture go out as a delta frame).
void tell(GpuStreamEncoder* e, const EncoderAsk& ask) noexcept {
    const EncoderChanges changes = encoder_changes(ask, e->told);
    if (changes.sync) set_parameter(e->codec, "request-sync", 0);
    if (changes.bitrate && set_parameter(e->codec, "video-bitrate", static_cast<i32>(changes.bitrate))) {
        LogEvent("encoder_bitrate").field("from", e->told.bitrate).field("to", changes.bitrate)
            .write(LogLevel::info, "video");
        e->told.bitrate = changes.bitrate;
    }
    if ((changes.suspend || changes.resume) && set_parameter(e->codec, "drop-input-frames", changes.suspend ? 1 : 0))
        e->told.suspended = ask.holding;
}

// Keeps the codec configuration (its first output): H.264 and H.265 parameter sets as written (Annex B), the AV1
// sequence header OBU (after the 4 bytes of an AV1CodecConfigurationRecord, when the codec writes one).
void keep_configuration(GpuStreamEncoder* e, ConstSlice<u8> data) noexcept {
    if (e->options.codec == GpuStreamCodec::av1 && data.count > 4 && data.data[0] == 0x81)
        data = {data.data + 4, data.count - 4};
    if (data.count <= kParameterBytes) {
        copy_bytes(e->parameters, data.data, data.count);
        e->parameter_bytes = data.count;
    }
}

// One unit, as the stream sender takes it.
void deliver(GpuStreamEncoder* e, ConstSlice<u8> data, i64 pts_us, bool keyframe) noexcept {
    bool written = false;
    e->unit.count = 0;
    if (e->options.codec == GpuStreamCodec::av1) {
        ConstSlice<u8> found{};
        written = encoded_av1_unit(data, {e->parameters, e->parameter_bytes}, keyframe, &e->unit, &found);
        if (written && found.count && found.count <= kParameterBytes) keep_configuration(e, found);
    } else {
        written = encoded_annexb_unit(e->options.codec, data, {e->parameters, e->parameter_bytes}, keyframe, &e->unit);
    }
    if (!written) return;
    const u64 now = clock_now_microseconds();
    const u64 boot = clock_monotonic_milliseconds() * 1000;
    const u64 time = encoder_unit_time(pts_us > 0 ? static_cast<u64>(pts_us) : 0, now, boot > now ? boot - now : 0);
    const GpuStreamAccessUnit unit{{e->unit.data, e->unit.count},
                                   time,
                                   static_cast<u32>(time * 9 / 100),
                                   static_cast<u16>(e->running.width),
                                   static_cast<u16>(e->running.height),
                                   e->options.codec,
                                   keyframe};
    AcquireSRWLockExclusive(&e->lock);
    saturating_increment(e->stats.encoded);
    saturating_increment_if(keyframe, e->stats.keyframes);
    e->stats.bytes += e->unit.count;
    ReleaseSRWLockExclusive(&e->lock);
    e->options.sink.unit(e->options.sink.context, unit);
}

// Waits up to kOutputWaitUs for the codec's next output and handles it. False when the codec failed.
bool drain(GpuStreamEncoder* e) noexcept {
    AMediaCodecBufferInfo info{};
    const long index = AMediaCodec_dequeueOutputBuffer(e->codec, &info, kOutputWaitUs);
    if (index == kMediaCodecTryAgainLater || index == kMediaCodecFormatChanged || index == kMediaCodecBuffersChanged)
        return true;
    if (index < 0) return false;
    __SIZE_TYPE__ size = 0;
    const u8* buffer = AMediaCodec_getOutputBuffer(e->codec, static_cast<__SIZE_TYPE__>(index), &size);
    if (buffer && info.size > 0 && info.offset >= 0 && static_cast<u64>(info.offset) + info.size <= size) {
        const ConstSlice<u8> data{buffer + info.offset, static_cast<u32>(info.size)};
        if (info.flags & kMediaCodecConfig) keep_configuration(e, data);
        else deliver(e, data, info.presentationTimeUs, (info.flags & kMediaCodecKeyFrame) != 0);
    }
    return AMediaCodec_releaseOutputBuffer(e->codec, static_cast<__SIZE_TYPE__>(index), false) == kMediaOk;
}

u32 encoder_main(void* parameter) noexcept {
    auto* e = static_cast<GpuStreamEncoder*>(parameter);
    bool ok = true;
    for (;;) {
        AcquireSRWLockExclusive(&e->lock);
        const bool stop = e->stop, restart = e->restart;
        const GpuStreamEncoderSettings settings = e->options.settings;
        const EncoderAsk ask{e->holding, e->keyframe_requested, settings.bitrate};
        e->restart = false;
        e->keyframe_requested = e->keyframe_requested && e->holding; // a held request waits for the release
        ReleaseSRWLockExclusive(&e->lock);
        if (stop) break;
        if (restart) {
            close_codec(e);
            ok = open_codec(e, settings);
            // A new codec starts with a keyframe; a held encoder suspends the new one at once.
            if (ok) tell(e, {ask.holding, false, ask.bitrate});
        } else {
            tell(e, ask);
        }
        ok = ok && drain(e);
        if (!ok) break;
    }
    close_codec(e);
    if (!ok) {
        AcquireSRWLockExclusive(&e->lock);
        e->stats.failure = 1;
        ReleaseSRWLockExclusive(&e->lock);
        e->options.sink.ended(e->options.sink.context, GpuStreamEncoderEnd::failed);
    }
    return 0;
}

} // namespace

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
u32 gpu_stream_encoder_codecs(GpuDevice*) noexcept {
    if (const LONG known = read_acquire(&g_codecs)) return static_cast<u32>(known - 1);
    u32 codecs = 0;
    for (const GpuStreamCodec codec : kEncodedCodecs) {
        AMediaCodec* encoder = AMediaCodec_createEncoderByType(encoder_mime(codec));
        char* name = nullptr;
        if (!encoder || AMediaCodec_getName(encoder, &name) != kMediaOk || !name) {
            if (encoder) AMediaCodec_delete(encoder);
            continue;
        }
        const bool software = c_string_starts(name, "c2.android.") || c_string_starts(name, "OMX.google.");
        if (!software || codec == GpuStreamCodec::h264) codecs |= gpu_stream_codec_bit(codec);
        log_write(LogLevel::info, "video", name);
        AMediaCodec_releaseName(encoder, name);
        AMediaCodec_delete(encoder);
    }
    InterlockedExchange(&g_codecs, static_cast<LONG>(codecs + 1));
    return codecs;
}

GpuStreamEncoder* gpu_stream_encoder_create(const GpuStreamEncoderOptions& options) noexcept {
    if (!options.target || !settings_valid(options.settings) ||
        !(gpu_stream_encoder_codecs(options.device) & gpu_stream_codec_bit(options.codec)))
        return nullptr;
    auto* e = commit_pages<GpuStreamEncoder>();
    if (!e) return nullptr;
    e->options = options;
    if (open_codec(e, options.settings)) e->thread = thread_start(encoder_main, e, kStackBytes, nullptr);
    if (!e->thread) {
        close_codec(e);
        pages_release(e, sizeof(GpuStreamEncoder));
        return nullptr;
    }
    return e;
}

void gpu_stream_encoder_destroy(GpuStreamEncoder* e) noexcept {
    if (!e) return;
    AcquireSRWLockExclusive(&e->lock);
    e->stop = true;
    ReleaseSRWLockExclusive(&e->lock);
    thread_wait(e->thread, INFINITE);
    thread_close(e->thread);
    encoded_unit_release(&e->unit);
    pages_release(e, sizeof(GpuStreamEncoder));
}
#pragma clang attribute pop

// No picture passes through the client on Android: a frame only announces the producer's extent.
bool gpu_stream_encoder_submit(GpuStreamEncoder* e, const CaptureFrame&) noexcept {
    AcquireSRWLockExclusive(&e->lock);
    saturating_increment(e->stats.submitted);
    ReleaseSRWLockExclusive(&e->lock);
    return false;
}

void gpu_stream_encoder_configure(GpuStreamEncoder* e, const GpuStreamEncoderSettings& settings) noexcept {
    if (!settings_valid(settings)) return;
    AcquireSRWLockExclusive(&e->lock);
    const GpuStreamEncoderSettings& was = e->options.settings;
    e->restart = e->restart || settings.width != was.width || settings.height != was.height ||
                 settings.max_fps != was.max_fps;
    e->options.settings = settings;
    ReleaseSRWLockExclusive(&e->lock);
}

void gpu_stream_encoder_set_bitrate(GpuStreamEncoder* e, u32 bitrate) noexcept {
    if (!bitrate) return;
    AcquireSRWLockExclusive(&e->lock);
    e->options.settings.bitrate = bitrate;
    ReleaseSRWLockExclusive(&e->lock);
}

void gpu_stream_encoder_request_keyframe(GpuStreamEncoder* e) noexcept {
    AcquireSRWLockExclusive(&e->lock);
    e->keyframe_requested = true;
    ReleaseSRWLockExclusive(&e->lock);
}

void gpu_stream_encoder_hold(GpuStreamEncoder* e, bool hold) noexcept {
    AcquireSRWLockExclusive(&e->lock);
    e->holding = hold;
    ReleaseSRWLockExclusive(&e->lock);
}

bool gpu_stream_encoder_preview(GpuStreamEncoder*, GpuVideoFrame*, u32*) noexcept { return false; }

GpuStreamEncoderStats gpu_stream_encoder_stats(const GpuStreamEncoder* e) noexcept {
    auto* lock = const_cast<SRWLOCK*>(&e->lock);
    AcquireSRWLockShared(lock);
    const GpuStreamEncoderStats stats = e->stats;
    ReleaseSRWLockShared(lock);
    return stats;
}

} // namespace maicord
