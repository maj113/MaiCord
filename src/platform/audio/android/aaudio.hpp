#pragma once

#include "maicord/core/base.hpp"
#include "maicord/os/linux/error.hpp"
#include "maicord/sys/android/aaudio.hpp"
#include "maicord/sys/linux/libc.hpp"

// The Android audio transport (AAudio, libaaudio.so), shared by the voice output and capture, the media player and the
// notification sounds. Each worker owns its streams and reads or writes them from its own thread: a write or read
// with a timeout paces the voice workers, and the media and notification workers fill what the buffer has room for and
// read the clock between, as on Linux. A stream whose device went away (headphones unplugged, Bluetooth gone) is
// disconnected; the worker closes it and opens another, which AAudio routes to the device now in use.
namespace maicord::aaudio {

// native_error values: AAudio's negative result as kErrorAAudio | -result.
inline constexpr u32 kErrorAAudio = kErrorNative | 0x2000u;
inline u32 native_error(aaudio_result_t result) noexcept {
    return kErrorAAudio | (static_cast<u32>(-result) & 0xFFFu);
}

struct StreamConfig {
    aaudio_direction_t direction;
    aaudio_format_t format;
    u32 rate, channels;
    aaudio_usage_t usage;            // output: what the audio is for (routing, volume stream, ducking)
    aaudio_content_type_t content;   // output
    aaudio_input_preset_t preset;    // input: the capture path (echo cancellation for voice communication)
    bool low_latency;
    // The stream's buffer, as Linux asks of its server (timing in src/platform/audio/pulse/timing.hpp).
    u32 buffer_ms;
    // Input: open the stream in an audio session of its own, which the system's voice effects attach to
    // (AAudioStream_getSessionId).
    bool session;
};

// Opens a stream, not started; null with *error set.
inline AAudioStream* open(const StreamConfig& config, u32* error) noexcept {
    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t result = AAudio_createStreamBuilder(&builder);
    if (result != kAAudioOk) {
        *error = native_error(result);
        return nullptr;
    }
    AAudioStreamBuilder_setDirection(builder, config.direction);
    AAudioStreamBuilder_setFormat(builder, config.format);
    AAudioStreamBuilder_setSampleRate(builder, static_cast<int>(config.rate));
    AAudioStreamBuilder_setChannelCount(builder, static_cast<int>(config.channels));
    AAudioStreamBuilder_setSharingMode(builder, kAAudioSharingShared);
    AAudioStreamBuilder_setPerformanceMode(builder,
                                           config.low_latency ? kAAudioPerformanceLowLatency : kAAudioPerformanceNone);
    if (config.direction == kAAudioDirectionOutput) {
        AAudioStreamBuilder_setUsage(builder, config.usage);
        AAudioStreamBuilder_setContentType(builder, config.content);
    } else {
        AAudioStreamBuilder_setInputPreset(builder, config.preset);
        if (config.session) AAudioStreamBuilder_setSessionId(builder, kAAudioSessionIdAllocate);
    }
    AAudioStream* stream = nullptr;
    result = AAudioStreamBuilder_openStream(builder, &stream);
    AAudioStreamBuilder_delete(builder);
    if (result != kAAudioOk) {
        *error = native_error(result);
        return nullptr;
    }
    // At least one burst: the buffer cannot be smaller than what the device reads at once.
    const int burst = AAudioStream_getFramesPerBurst(stream);
    const int wanted = static_cast<int>(config.rate * config.buffer_ms / 1000);
    AAudioStream_setBufferSizeInFrames(stream, wanted > burst ? wanted : burst);
    return stream;
}

inline void close(AAudioStream** stream) noexcept {
    if (*stream) AAudioStream_close(*stream);
    *stream = nullptr;
}

// Open and not disconnected.
inline bool alive(AAudioStream* stream) noexcept {
    return stream && AAudioStream_getState(stream) != kAAudioStateDisconnected;
}

// Frames the stream's buffer has room for now.
inline u32 writable(AAudioStream* stream) noexcept {
    const i64 queued = AAudioStream_getFramesWritten(stream) - AAudioStream_getFramesRead(stream);
    const i64 room = AAudioStream_getBufferSizeInFrames(stream) - queued;
    return room > 0 ? static_cast<u32>(room) : 0u;
}

// Writes all `frames`, waiting up to 100 ms for room; false when the stream failed or did not take them.
inline bool write(AAudioStream* stream, const void* data, u32 frames) noexcept {
    return AAudioStream_write(stream, data, static_cast<int>(frames), 100'000'000) == static_cast<int>(frames);
}

// The frames of the stream that have been heard: the device's last timestamp carried forward to now at `rate`, never
// past what the device has read. False until the started stream reports a timestamp.
inline bool presented(AAudioStream* stream, u32 rate, u64* frames) noexcept {
    __INT64_TYPE__ position = 0, nanoseconds = 0; // long, not MaiCord's i64 (long long)
    if (AAudioStream_getTimestamp(stream, kClockMonotonic, &position, &nanoseconds) != kAAudioOk || position < 0)
        return false;
    TimeSpec now{};
    clock_gettime(kClockMonotonic, &now);
    const i64 elapsed = static_cast<i64>(now.seconds) * 1'000'000'000 + now.nanoseconds - nanoseconds;
    const i64 read = AAudioStream_getFramesRead(stream);
    i64 heard = position + (elapsed > 0 ? elapsed / 1000 * static_cast<i64>(rate) / 1'000'000 : 0);
    if (heard > read) heard = read;
    *frames = static_cast<u64>(heard);
    return true;
}

} // namespace maicord::aaudio
