#pragma once

// The decisions of the Android encoder (gpu_stream_encoder.cpp beside it) that need no system: the AMediaCodec format of
// each configuration attempt, the parameter changes a running codec is sent, and the client-clock time of a unit.
// Tested directly on every system (tests/platform/encode/stream_encoder_units.cpp).

#include "maicord/platform/encode/gpu_stream_encoder.hpp"

namespace maicord {

// MediaCodecInfo.CodecProfileLevel and MediaFormat values (Android's documented constants).
inline constexpr i32 kAvcProfileBaseline = 1, kAvcProfileConstrainedBaseline = 0x10000;
inline constexpr i32 kBitrateModeConstant = 2;
inline constexpr i32 kColorStandardBt709 = 1, kColorStandardBt601Ntsc = 4;

// A stream encoder's configuration. H.264 asks for Constrained Baseline first (what Discord's video negotiation names,
// profile-level-id 42e01f), then Baseline, then the encoder's own default; each with constant bit rate first and then
// with the encoder's default rate control (some encoders refuse CBR). H.265 and AV1 take their default (Main) profile.
// The colour standard is the one MaiCord's decoders assume for a stream that signals none: BT.709 from 720 lines,
// BT.601 below; the encoder converts the RGB input with it and writes it into the stream.
struct EncoderFormat {
    const char* mime;
    i32 width, height, bitrate, frame_rate;
    i32 profile;      // 0: the encoder's default
    i32 bitrate_mode; // 0: the encoder's default
    i32 color_standard;
    float max_fps; // pictures closer together are dropped at the input; 0: none
};
inline constexpr u32 kEncoderAttempts = 6;

constexpr const char* encoder_mime(GpuStreamCodec codec) noexcept {
    return codec == GpuStreamCodec::h264 ? "video/avc" : codec == GpuStreamCodec::h265 ? "video/hevc" : "video/av01";
}

// False when the codec has no such attempt.
constexpr bool encoder_format(GpuStreamCodec codec, const GpuStreamEncoderSettings& s, u32 attempt,
                              EncoderFormat* format) noexcept {
    constexpr i32 kAvcProfiles[]{kAvcProfileConstrainedBaseline, kAvcProfileBaseline, 0};
    const u32 profiles = codec == GpuStreamCodec::h264 ? 3 : 1;
    if (attempt >= profiles * 2) return false;
    *format = {encoder_mime(codec),
               static_cast<i32>(s.width),
               static_cast<i32>(s.height),
               static_cast<i32>(s.bitrate),
               static_cast<i32>(s.max_fps ? s.max_fps : 60),
               codec == GpuStreamCodec::h264 ? kAvcProfiles[attempt / 2] : 0,
               attempt % 2 ? 0 : kBitrateModeConstant,
               s.height >= 720 ? kColorStandardBt709 : kColorStandardBt601Ntsc,
               static_cast<float>(s.max_fps)};
    return true;
}

// What the encoder thread tells a running codec, from what the stream asks (under the encoder's lock) and what the codec
// was told before: a held encoder suspends its input (the producer's pictures are dropped before the codec), a release
// resumes it with a keyframe; a keyframe request while held waits for that release; a new bit rate goes at once.
struct EncoderAsk {
    bool holding, keyframe;
    u32 bitrate;
};
struct EncoderTold {
    bool suspended;
    u32 bitrate;
};
struct EncoderChanges {
    bool suspend, resume, sync; // drop-input-frames 1, 0; request-sync
    u32 bitrate;                // video-bitrate, 0 for no change
};
constexpr EncoderChanges encoder_changes(const EncoderAsk& ask, const EncoderTold& told) noexcept {
    EncoderChanges changes{};
    changes.suspend = ask.holding && !told.suspended;
    changes.resume = !ask.holding && told.suspended;
    changes.sync = changes.resume || (ask.keyframe && !ask.holding);
    changes.bitrate = ask.bitrate != told.bitrate ? ask.bitrate : 0;
    return changes;
}

// The client-clock time (CLOCK_MONOTONIC microseconds) of a unit whose presentation time is `pts_us`. A virtual display
// stamps its pictures on CLOCK_MONOTONIC; a camera may stamp on CLOCK_BOOTTIME (ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE
// REALTIME), which runs ahead by the time the device slept: a time ahead of `now_us` is such a stamp, moved back by
// `boot_ahead_us` (CLOCK_BOOTTIME - CLOCK_MONOTONIC now).
constexpr u64 encoder_unit_time(u64 pts_us, u64 now_us, u64 boot_ahead_us) noexcept {
    return pts_us > now_us && pts_us >= boot_ahead_us ? pts_us - boot_ahead_us : pts_us;
}

} // namespace maicord
