#pragma once

// Discord mobile's transcode of a video it uploads (Android 358200: UploadUtils' getVideoQuality and convertVideo,
// VideoUploadUtils' calculateTargetDimensions, calculateOptimalBitrate and canSkipVideoTranscode), as far as it is
// pure; upload_video.cpp transcodes. The Video Uploads choice and the account's perk pick a target: a short side and a
// bit rate. A video already within the target, in H.264 or HEVC and within the upload limit, goes as it is; any other
// becomes H.264 of the target's size and bit rate, its audio copied. upload_video_scale samples a picture's planes to
// the new size. The host tests run this (tests/app/android_intents.cpp).

#include "maicord/core/slice.hpp"

#include "content_name.hpp"

namespace maicord {

// Discord's VideoQualityTarget.
enum class UploadVideoQuality : u8 { low, medium, high, very_high };
// Video Uploads (ClientPreferences::video_uploads): Discord's default Standard is 0.
enum class UploadVideoChoice : u8 { standard, best, data_saver };

struct UploadVideoTarget {
    u32 short_side;
    u32 bit_rate;
};
struct UploadVideoSize {
    u32 width, height;
};

// The bit rate below which Discord never sets one (DEFAULT_VIDEO_ENCODING_CONFIG's bitrateFloor).
inline constexpr u32 kUploadVideoBitRateFloor = 300'000;

// Whether the name is of a video the transcode reads, by its extension in any case.
inline bool upload_video_named(ConstSlice<wchar_t> name) noexcept {
    u32 dot = name.count;
    while (dot && name.data[dot - 1] != L'.') --dot;
    if (!dot) return false;
    static constexpr const char* kExtensions[] = {"mp4", "m4v", "mov", "3gp", "3g2", "webm", "mkv"};
    for (const char* extension : kExtensions) {
        u32 i = 0;
        for (; extension[i] && dot + i < name.count; ++i) {
            wchar_t c = name.data[dot + i];
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
            if (c != static_cast<wchar_t>(extension[i])) break;
        }
        if (!extension[i] && dot + i == name.count) return true;
    }
    return false;
}

// `low`: Data Saving Mode on a cellular network. `perk`: the account may upload videos in high quality.
inline UploadVideoQuality upload_video_quality(UploadVideoChoice choice, bool low, bool perk) noexcept {
    if (low || choice == UploadVideoChoice::data_saver) return UploadVideoQuality::low;
    if (choice == UploadVideoChoice::best)
        return perk ? UploadVideoQuality::very_high : UploadVideoQuality::high;
    return perk ? UploadVideoQuality::high : UploadVideoQuality::medium;
}

inline UploadVideoTarget upload_video_target(UploadVideoQuality quality) noexcept {
    switch (quality) {
    case UploadVideoQuality::low: return {360, 1'200'000};
    case UploadVideoQuality::medium: return {480, 1'800'000};
    case UploadVideoQuality::high: return {720, 2'250'000};
    default: return {1080, 7'000'000};
    }
}

// JavaScript's Math.round of a non-negative value.
inline u32 upload_video_round(double value) noexcept { return static_cast<u32>(value + 0.5); }

// The stored picture's new size: the short side at most the target's (never larger), the other in proportion, each
// rounded up to even.
inline UploadVideoSize upload_video_size(u32 width, u32 height, u32 short_side) noexcept {
    UploadVideoSize size{};
    if (!width || !height) return size;
    const double aspect = static_cast<double>(width) / height;
    if (width > height) {
        size.height = short_side < height ? short_side : height;
        size.width = upload_video_round(size.height * aspect);
    } else {
        size.width = short_side < width ? short_side : width;
        size.height = upload_video_round(size.width / aspect);
    }
    size.width += size.width & 1;
    size.height += size.height & 1;
    return size;
}

// The source's bit rate (-1 when unknown), at least the floor, at most the target's.
inline u32 upload_video_bit_rate(i64 source, UploadVideoTarget target) noexcept {
    const i64 floored = source > kUploadVideoBitRateFloor ? source : kUploadVideoBitRateFloor;
    return floored < target.bit_rate ? static_cast<u32>(floored) : target.bit_rate;
}

// A track as the bit rate estimate reads it: 0 for a bit rate or duration its format does not give.
struct UploadVideoTrack {
    i64 bit_rate, duration_us;
    u32 width, height;
    bool video;
};

// The bit rate of the video track `index`, as Discord's probe (LiTr's estimateVideoTrackBitrate) estimates it: the
// track's own, else the file's bytes, less those of the tracks that give a bit rate and a duration, over the track's
// duration, shared among the video tracks without a bit rate by their pixels and duration. -1 without a duration.
inline i64 upload_video_estimate_bit_rate(u64 file_bytes, ConstSlice<UploadVideoTrack> tracks, u32 index) noexcept {
    const UploadVideoTrack& track = tracks.data[index];
    if (track.bit_rate > 0) return track.bit_rate;
    const double seconds = static_cast<double>(track.duration_us) / 1'000'000.0;
    if (seconds <= 0) return -1;
    double bytes = static_cast<double>(file_bytes), weight = 0, total = 0;
    for (u32 i = 0; i < tracks.count; ++i) {
        const UploadVideoTrack& other = tracks.data[i];
        if (other.bit_rate > 0 && other.duration_us > 0)
            bytes -= static_cast<double>(other.duration_us) / 1'000'000.0 * static_cast<double>(other.bit_rate) / 8;
        else if (other.video) {
            const double share = static_cast<double>(other.width) * other.height * static_cast<double>(other.duration_us);
            total += share;
            weight = i == index ? share : weight;
        }
    }
    if (total > 0) bytes = bytes * weight / total;
    return static_cast<i64>(bytes * 8 / seconds);
}

// Whether the video goes as it is: within the upload limit, its stored size within the target's, its bit rate
// (-1 when unknown) within the target's, and H.264 or HEVC (the MIME type of its track).
inline bool upload_video_skip(u64 bytes, u64 limit, u32 width, u32 height, i64 bit_rate, UploadVideoTarget target,
                              Utf8View mime) noexcept {
    const UploadVideoSize size = upload_video_size(width, height, target.short_side);
    auto is = [&](const char* text) noexcept {
        u32 i = 0;
        for (; text[i]; ++i)
            if (i >= mime.bytes || mime.data[i] != text[i]) return false;
        return i == mime.bytes;
    };
    return (!limit || bytes <= limit) && width <= size.width && height <= size.height &&
           bit_rate <= static_cast<i64>(target.bit_rate) && (is("video/avc") || is("video/hevc"));
}

// The transcoded file's name: the name up to its last dot, then ".mp4". Its length, 0 if it does not fit.
inline u32 upload_video_name(ConstSlice<wchar_t> name, wchar_t (&output)[kAndroidContentNameUnits]) noexcept {
    return android_content_renamed(name, L".mp4", output);
}

// One 8-bit plane of a codec's picture: its first sample and the steps to the next sample and row (a semi-planar
// chroma plane steps by 2).
struct UploadVideoPlane {
    u8* data;
    i32 column_step, row_step;
    u32 width, height;
};

// Samples `source` into `destination`, each destination sample the average of the source samples its area covers.
inline void upload_video_scale(const UploadVideoPlane& source, const UploadVideoPlane& destination) noexcept {
    for (u32 y = 0; y < destination.height; ++y) {
        const u32 top = static_cast<u32>(static_cast<u64>(y) * source.height / destination.height);
        u32 bottom = static_cast<u32>(static_cast<u64>(y + 1) * source.height / destination.height);
        bottom = bottom > top ? bottom : top + 1;
        u8* out = destination.data + static_cast<i64>(y) * destination.row_step;
        for (u32 x = 0; x < destination.width; ++x) {
            const u32 left = static_cast<u32>(static_cast<u64>(x) * source.width / destination.width);
            u32 right = static_cast<u32>(static_cast<u64>(x + 1) * source.width / destination.width);
            right = right > left ? right : left + 1;
            u32 sum = 0;
            for (u32 row = top; row < bottom; ++row) {
                const u8* in = source.data + static_cast<i64>(row) * source.row_step +
                               static_cast<i64>(left) * source.column_step;
                for (u32 column = left; column < right; ++column, in += source.column_step) sum += *in;
            }
            const u32 count = (bottom - top) * (right - left);
            *out = static_cast<u8>((sum + count / 2) / count);
            out += destination.column_step;
        }
    }
}

} // namespace maicord
