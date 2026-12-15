// upload_video.hpp: Discord mobile's transcode of an uploaded video with the NDK's extractor, codecs and muxer.
#include "upload_video.hpp"

#include "maicord/core/heap.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/sys/android/bionic.hpp"
#include "maicord/sys/android/media.hpp"
#include "maicord/sys/linux/calls.hpp"

namespace maicord {
namespace {

constexpr int kColorFormatFlexible = 0x7F420888; // MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible
constexpr int kColorFormatPlanar = 19;           // COLOR_FormatYUV420Planar
constexpr int kColorFormatSemiPlanar = 21;       // COLOR_FormatYUV420SemiPlanar
constexpr i64 kWaitUs = 10'000;
// The turns of the loop without any codec output after which the transcode gives up (about 10 s).
constexpr u32 kIdleTurns = 1000;
constexpr u32 kMaximumTracks = 8;
constexpr __SIZE_TYPE__ kAudioBytes = 512 * 1024;

// MediaImage2 (frameworks/native/headers/media_plugin/media/hardware/VideoAPI.h): a codec's picture layout, the
// "image-data" of its format.
struct MediaImage2 {
    u32 type, planes, width, height, bit_depth, bit_depth_allocated;
    struct Plane {
        u32 offset;
        i32 column_step, row_step;
        u32 horizontal, vertical;
    } plane[4];
};
static_assert(sizeof(MediaImage2) == 104);

// A picture's three 8-bit planes (Y, U, V) in a codec's buffer.
struct Layout {
    u32 offset[3];
    i32 column_step[3], row_step[3];
};

// The layout of `format`'s pictures: its image-data, else `color` (the format's own when 0) with its stride and slice
// height.
bool layout_of(AMediaFormat* format, int width, int height, int color, Layout* layout) noexcept {
    void* data = nullptr;
    __SIZE_TYPE__ size = 0;
    if (AMediaFormat_getBuffer(format, "image-data", &data, &size) && size >= sizeof(MediaImage2)) {
        MediaImage2 image;
        copy_bytes(&image, data, sizeof(image));
        if (image.type != 1 || image.planes != 3 || image.bit_depth_allocated != 8) return false;
        for (u32 i = 0; i < 3; ++i) {
            const u32 subsampling = i ? 2 : 1;
            if (image.plane[i].horizontal != subsampling || image.plane[i].vertical != subsampling)
                return false;
            layout->offset[i] = image.plane[i].offset;
            layout->column_step[i] = image.plane[i].column_step;
            layout->row_step[i] = image.plane[i].row_step;
        }
        return true;
    }
    int stride = 0, slice = 0;
    if (!color) AMediaFormat_getInt32(format, "color-format", &color);
    if (!AMediaFormat_getInt32(format, "stride", &stride) || stride <= 0) stride = width;
    if (!AMediaFormat_getInt32(format, "slice-height", &slice) || slice <= 0) slice = height;
    const u32 luma = static_cast<u32>(stride) * static_cast<u32>(slice);
    if (color == kColorFormatPlanar) {
        *layout = {{0, luma, luma + static_cast<u32>(stride / 2) * static_cast<u32>(slice / 2)},
                   {1, 1, 1},
                   {stride, stride / 2, stride / 2}};
        return true;
    }
    if (color == kColorFormatSemiPlanar) {
        *layout = {{0, luma, luma + 1}, {1, 2, 2}, {stride, stride, stride}};
        return true;
    }
    return false;
}

struct Transcode {
    int source;
    u64 bytes;
    const volatile LONG* abandoned;
    volatile LONG* progress;
    AMediaExtractor* video_reader;
    AMediaExtractor* audio_reader;
    AMediaFormat* video_format;
    AMediaFormat* audio_format;
    AMediaCodec* decoder;
    AMediaCodec* encoder;
    AMediaMuxer* muxer;
    int output;
    u8* audio_buffer;
    i64 duration_us;
    // The decoder's pictures: their layout and visible area, known from its output format.
    Layout decoded;
    bool decoded_known;
    int crop_left, crop_top, crop_width, crop_height;
    // The encoder's input pictures.
    Layout encoded;
    UploadVideoSize size;
    long video_track, audio_track;
    bool muxing, read_all, decoded_all, encoded_all, audio_all, failed;
};

void release(Transcode& t) noexcept {
    if (t.muxer) AMediaMuxer_delete(t.muxer);
    if (t.encoder) AMediaCodec_delete(t.encoder);
    if (t.decoder) AMediaCodec_delete(t.decoder);
    if (t.video_format) AMediaFormat_delete(t.video_format);
    if (t.audio_format) AMediaFormat_delete(t.audio_format);
    if (t.video_reader) AMediaExtractor_delete(t.video_reader);
    if (t.audio_reader) AMediaExtractor_delete(t.audio_reader);
    if (t.audio_buffer) heap_free(t.audio_buffer);
}

AMediaExtractor* open_reader(const Transcode& t) noexcept {
    AMediaExtractor* reader = AMediaExtractor_new();
    if (reader && AMediaExtractor_setDataSourceFd(reader, t.source, 0, static_cast<__INT64_TYPE__>(t.bytes)) != kMediaOk) {
        AMediaExtractor_delete(reader);
        return nullptr;
    }
    return reader;
}

bool read_decoded_format(Transcode& t) noexcept {
    AMediaFormat* format = AMediaCodec_getOutputFormat(t.decoder);
    if (!format) return false;
    int width = 0, height = 0, left = 0, top = 0, right = -1, bottom = -1;
    AMediaFormat_getInt32(format, "width", &width);
    AMediaFormat_getInt32(format, "height", &height);
    if (!AMediaFormat_getRect(format, "crop", &left, &top, &right, &bottom)) {
        left = top = 0;
        right = width - 1;
        bottom = height - 1;
    }
    t.crop_left = left;
    t.crop_top = top;
    t.crop_width = right - left + 1;
    t.crop_height = bottom - top + 1;
    t.decoded_known = width > 0 && height > 0 && t.crop_width > 1 && t.crop_height > 1 &&
                      layout_of(format, width, height, 0, &t.decoded);
    AMediaFormat_delete(format);
    return t.decoded_known;
}

// The source's audio up to `until_us` (all of it when negative), copied into the new file as it is.
bool write_audio(Transcode& t, i64 until_us) noexcept {
    while (t.audio_reader && !t.audio_all) {
        const i64 time = AMediaExtractor_getSampleTime(t.audio_reader);
        if (time < 0) {
            t.audio_all = true;
            break;
        }
        if (until_us >= 0 && time > until_us) break;
        const long read = AMediaExtractor_readSampleData(t.audio_reader, t.audio_buffer, kAudioBytes);
        if (read < 0) {
            t.audio_all = true;
            break;
        }
        // The extractor's sync flag is the codec's key frame flag (both 1).
        const AMediaCodecBufferInfo info{0, static_cast<int>(read), time,
                                         AMediaExtractor_getSampleFlags(t.audio_reader) & kMediaCodecKeyFrame};
        if (AMediaMuxer_writeSampleData(t.muxer, static_cast<__SIZE_TYPE__>(t.audio_track), t.audio_buffer, &info) !=
            kMediaOk)
            return false;
        AMediaExtractor_advance(t.audio_reader);
    }
    return true;
}

// Takes the encoder's output into the new file, waiting up to wait_us; false when it failed. *produced: it gave
// something.
bool drain(Transcode& t, i64 wait_us, bool* produced) noexcept {
    AMediaCodecBufferInfo info{};
    const long index = AMediaCodec_dequeueOutputBuffer(t.encoder, &info, wait_us);
    if (index == kMediaCodecTryAgainLater || index == kMediaCodecBuffersChanged) return true;
    *produced = true;
    if (index == kMediaCodecFormatChanged) {
        if (t.muxing) return false;
        AMediaFormat* format = AMediaCodec_getOutputFormat(t.encoder);
        t.video_track = format ? AMediaMuxer_addTrack(t.muxer, format) : -1;
        if (format) AMediaFormat_delete(format);
        if (t.audio_format) t.audio_track = AMediaMuxer_addTrack(t.muxer, t.audio_format);
        t.muxing = t.video_track >= 0 && (!t.audio_format || t.audio_track >= 0) && AMediaMuxer_start(t.muxer) == kMediaOk;
        return t.muxing;
    }
    if (index < 0) return false;
    __SIZE_TYPE__ capacity = 0;
    const u8* data = AMediaCodec_getOutputBuffer(t.encoder, static_cast<__SIZE_TYPE__>(index), &capacity);
    bool ok = data != nullptr;
    if (ok && info.size > 0 && !(info.flags & kMediaCodecConfig)) {
        ok = t.muxing && write_audio(t, info.presentationTimeUs) &&
             AMediaMuxer_writeSampleData(t.muxer, static_cast<__SIZE_TYPE__>(t.video_track), data, &info) == kMediaOk;
    }
    if (info.flags & kMediaCodecEndOfStream) t.encoded_all = true;
    AMediaCodec_releaseOutputBuffer(t.encoder, static_cast<__SIZE_TYPE__>(index), false);
    return ok;
}

// An input buffer of the encoder, taking its output while none is free; -1 when it failed or was abandoned.
long encoder_input(Transcode& t) noexcept {
    for (u32 turn = 0; turn < kIdleTurns && !read_acquire(t.abandoned); ++turn) {
        const long index = AMediaCodec_dequeueInputBuffer(t.encoder, kWaitUs);
        if (index >= 0) return index;
        bool produced = false;
        if (!drain(t, 0, &produced)) return -1;
    }
    return -1;
}

// The decoded picture in `data`, sampled into an input buffer of the encoder with its time.
bool encode(Transcode& t, const u8* data, i64 time_us) noexcept {
    const long index = encoder_input(t);
    if (index < 0) return false;
    __SIZE_TYPE__ capacity = 0;
    u8* buffer = AMediaCodec_getInputBuffer(t.encoder, static_cast<__SIZE_TYPE__>(index), &capacity);
    if (!buffer) return false;
    for (u32 plane = 0; plane < 3; ++plane) {
        const int shift = plane ? 1 : 0;
        const Layout& in = t.decoded;
        const Layout& out = t.encoded;
        const UploadVideoPlane source{
            const_cast<u8*>(data) + in.offset[plane] + static_cast<i64>(t.crop_top >> shift) * in.row_step[plane] +
                static_cast<i64>(t.crop_left >> shift) * in.column_step[plane],
            in.column_step[plane], in.row_step[plane], static_cast<u32>((t.crop_width + shift) >> shift),
            static_cast<u32>((t.crop_height + shift) >> shift)};
        const UploadVideoPlane destination{buffer + out.offset[plane], out.column_step[plane], out.row_step[plane],
                                           t.size.width >> shift, t.size.height >> shift};
        upload_video_scale(source, destination);
    }
    return AMediaCodec_queueInputBuffer(t.encoder, static_cast<__SIZE_TYPE__>(index), 0, capacity,
                                        static_cast<__UINT64_TYPE__>(time_us), 0) == kMediaOk;
}

// The end of the pictures, to the encoder.
bool end_encoder(Transcode& t, i64 time_us) noexcept {
    const long index = encoder_input(t);
    return index >= 0 && AMediaCodec_queueInputBuffer(t.encoder, static_cast<__SIZE_TYPE__>(index), 0, 0,
                                                      static_cast<__UINT64_TYPE__>(time_us),
                                                      kMediaCodecEndOfStream) == kMediaOk;
}

// One turn: a unit to the decoder, a picture from it to the encoder, the encoder's output to the file. *busy: some
// codec moved.
bool turn(Transcode& t, bool* busy) noexcept {
    if (!t.read_all) {
        const long index = AMediaCodec_dequeueInputBuffer(t.decoder, 0);
        if (index >= 0) {
            *busy = true;
            __SIZE_TYPE__ capacity = 0;
            u8* buffer = AMediaCodec_getInputBuffer(t.decoder, static_cast<__SIZE_TYPE__>(index), &capacity);
            const long read = buffer ? AMediaExtractor_readSampleData(t.video_reader, buffer, capacity) : -1;
            const i64 time = AMediaExtractor_getSampleTime(t.video_reader);
            t.read_all = read < 0;
            if (AMediaCodec_queueInputBuffer(t.decoder, static_cast<__SIZE_TYPE__>(index), 0,
                                             t.read_all ? 0 : static_cast<__SIZE_TYPE__>(read),
                                             static_cast<__UINT64_TYPE__>(t.read_all ? 0 : time),
                                             t.read_all ? kMediaCodecEndOfStream : 0u) != kMediaOk)
                return false;
            if (!t.read_all) AMediaExtractor_advance(t.video_reader);
        }
    }
    if (!t.decoded_all) {
        AMediaCodecBufferInfo info{};
        const long index = AMediaCodec_dequeueOutputBuffer(t.decoder, &info, kWaitUs);
        if (index == kMediaCodecFormatChanged) {
            *busy = true;
            if (!read_decoded_format(t)) return false;
        } else if (index >= 0) {
            *busy = true;
            __SIZE_TYPE__ capacity = 0;
            const u8* data = AMediaCodec_getOutputBuffer(t.decoder, static_cast<__SIZE_TYPE__>(index), &capacity);
            bool ok = true;
            if (info.size > 0) {
                ok = data && (t.decoded_known || read_decoded_format(t)) && encode(t, data + info.offset,
                                                                                   info.presentationTimeUs);
                if (t.duration_us > 0) {
                    const i64 done = info.presentationTimeUs * 1000 / t.duration_us;
                    InterlockedExchange(t.progress, static_cast<LONG>(done < 0 ? 0 : done > 999 ? 999 : done));
                }
            }
            AMediaCodec_releaseOutputBuffer(t.decoder, static_cast<__SIZE_TYPE__>(index), false);
            if (ok && (info.flags & kMediaCodecEndOfStream)) {
                t.decoded_all = true;
                ok = end_encoder(t, info.presentationTimeUs);
            }
            if (!ok) return false;
        } else if (index != kMediaCodecTryAgainLater && index != kMediaCodecBuffersChanged) {
            return false;
        }
    }
    return drain(t, t.decoded_all ? kWaitUs : 0, busy);
}

// The new file in t.output; false when a step failed or the transcode was abandoned.
bool transcode(Transcode& t, UploadVideoQuality quality, u64 limit) noexcept {
    t.video_reader = open_reader(t);
    if (!t.video_reader) return false;
    // The tracks: the first video one, the first audio one, and every one's bit rate and duration for the estimate.
    UploadVideoTrack tracks[kMaximumTracks]{};
    const u32 count = static_cast<u32>(minimum<__SIZE_TYPE__>(AMediaExtractor_getTrackCount(t.video_reader), kMaximumTracks));
    u32 video = count, audio = count;
    const char* video_mime = nullptr;
    for (u32 i = 0; i < count; ++i) {
        AMediaFormat* format = AMediaExtractor_getTrackFormat(t.video_reader, i);
        const char* mime = nullptr;
        if (!format || !AMediaFormat_getString(format, "mime", &mime)) {
            if (format) AMediaFormat_delete(format);
            continue;
        }
        UploadVideoTrack& track = tracks[i];
        int bit_rate = 0, width = 0, height = 0;
        __INT64_TYPE__ duration = 0;
        AMediaFormat_getInt32(format, "bitrate", &bit_rate);
        AMediaFormat_getInt64(format, "durationUs", &duration);
        AMediaFormat_getInt32(format, "width", &width);
        AMediaFormat_getInt32(format, "height", &height);
        track = {bit_rate, duration, static_cast<u32>(width), static_cast<u32>(height), c_string_starts(mime, "video/")};
        if (track.video && video == count) {
            video = i;
            video_mime = mime;
            t.video_format = format;
        } else if (c_string_starts(mime, "audio/") && audio == count) {
            audio = i;
            t.audio_format = format;
        } else {
            AMediaFormat_delete(format);
        }
    }
    if (video == count) return false;
    // Discord's probe reads a missing size as 640 by 480 and a missing frame rate as 30.
    const u32 width = tracks[video].width ? tracks[video].width : 640;
    const u32 height = tracks[video].height ? tracks[video].height : 480;
    const i64 bit_rate = upload_video_estimate_bit_rate(t.bytes, {tracks, count}, video);
    const UploadVideoTarget target = upload_video_target(quality);
    if (upload_video_skip(t.bytes, limit, width, height, bit_rate, target, {video_mime, c_string_length(video_mime)}))
        return false;
    t.duration_us = tracks[video].duration_us;
    t.size = upload_video_size(width, height, target.short_side);
    int frame_rate = 0, rotation = 0;
    float frame_rate_float = 0;
    if (!AMediaFormat_getInt32(t.video_format, "frame-rate", &frame_rate) &&
        AMediaFormat_getFloat(t.video_format, "frame-rate", &frame_rate_float))
        frame_rate = static_cast<int>(frame_rate_float);
    frame_rate = frame_rate > 0 ? frame_rate : 30;
    // Discord asks for at most 30 frames a second from Android 15; every picture is encoded either way.
    if (android_get_device_api_level() >= 35 && frame_rate > 30) frame_rate = 30;
    AMediaFormat_getInt32(t.video_format, "rotation-degrees", &rotation);

    // The decoder, into byte buffers of the flexible YUV layout.
    t.decoder = AMediaCodec_createDecoderByType(video_mime);
    AMediaFormat_setInt32(t.video_format, "color-format", kColorFormatFlexible);
    if (!t.decoder || AMediaCodec_configure(t.decoder, t.video_format, nullptr, nullptr, 0) != kMediaOk ||
        AMediaCodec_start(t.decoder) != kMediaOk || AMediaExtractor_selectTrack(t.video_reader, video) != kMediaOk)
        return false;
    // H.264 of the target's size and bit rate, a key frame every 2 s.
    AMediaFormat* format = AMediaFormat_new();
    if (!format) return false;
    AMediaFormat_setString(format, "mime", "video/avc");
    AMediaFormat_setInt32(format, "width", static_cast<int>(t.size.width));
    AMediaFormat_setInt32(format, "height", static_cast<int>(t.size.height));
    AMediaFormat_setInt32(format, "bitrate", static_cast<int>(upload_video_bit_rate(bit_rate, target)));
    AMediaFormat_setInt32(format, "frame-rate", frame_rate);
    AMediaFormat_setInt32(format, "i-frame-interval", 2);
    AMediaFormat_setInt32(format, "priority", 1);
    // The encoder's input in a layout of its own colour format: NV12 where it takes it (every hardware encoder), else
    // I420. A flexible layout would only show in each buffer's image, which the NDK does not give.
    t.encoder = AMediaCodec_createEncoderByType("video/avc");
    int color = 0;
    constexpr int kInputColors[]{kColorFormatSemiPlanar, kColorFormatPlanar};
    for (const int candidate : kInputColors) {
        AMediaFormat_setInt32(format, "color-format", candidate);
        if (t.encoder &&
            AMediaCodec_configure(t.encoder, format, nullptr, nullptr, kMediaCodecConfigureEncode) == kMediaOk) {
            color = candidate;
            break;
        }
    }
    AMediaFormat_delete(format);
    AMediaFormat* input = color ? AMediaCodec_getInputFormat(t.encoder) : nullptr;
    const bool laid_out =
        input && layout_of(input, static_cast<int>(t.size.width), static_cast<int>(t.size.height), color, &t.encoded);
    if (input) AMediaFormat_delete(input);
    if (!laid_out || AMediaCodec_start(t.encoder) != kMediaOk) return false;

    // The new file, the rotation kept as the source's; its audio read by a reader of its own.
    t.muxer = AMediaMuxer_new(t.output, kMuxerOutputMpeg4);
    if (!t.muxer || (rotation && AMediaMuxer_setOrientationHint(t.muxer, rotation) != kMediaOk))
        return false;
    if (t.audio_format) {
        t.audio_reader = open_reader(t);
        t.audio_buffer = static_cast<u8*>(heap_allocate(kAudioBytes));
        if (!t.audio_reader || !t.audio_buffer || AMediaExtractor_selectTrack(t.audio_reader, audio) != kMediaOk)
            return false;
    }

    for (u32 idle = 0; !t.encoded_all;) {
        if (read_acquire(t.abandoned)) return false;
        bool busy = false;
        if (!turn(t, &busy)) return false;
        idle = busy ? 0 : idle + 1;
        if (idle > kIdleTurns) return false;
    }
    if (!t.muxing || !write_audio(t, -1) || AMediaMuxer_stop(t.muxer) != kMediaOk) return false;
    InterlockedExchange(t.progress, 1000);
    return true;
}

} // namespace

void android_upload_video_convert(AndroidContent* item, UploadVideoQuality quality, u64 limit,
                                  const volatile LONG* abandoned, volatile LONG* progress) noexcept {
    wchar_t name[kAndroidContentNameUnits];
    const u32 name_units =
        upload_video_named({item->name, item->name_units}) ? upload_video_name({item->name, item->name_units}, name) : 0;
    if (!name_units || item->fd < 0) return;
    const long memory = sys_memfd_create("maicord-upload", kMemfdCloseOnExec);
    if (syscall_failed(memory)) return;
    Transcode t{};
    t.source = item->fd;
    t.bytes = item->bytes;
    t.abandoned = abandoned;
    t.progress = progress;
    t.output = static_cast<int>(memory);
    t.video_track = t.audio_track = -1;
    const bool transcoded = transcode(t, quality, limit);
    release(t);
    const long end = transcoded ? sys_seek(t.output, 0, kSeekEnd) : -1;
    if (end <= 0) {
        sys_close(t.output);
        return;
    }
    sys_close(item->fd);
    item->fd = t.output;
    item->bytes = static_cast<u64>(end);
    for (u32 i = 0; i < name_units; ++i) item->name[i] = name[i];
    item->name_units = name_units;
}

} // namespace maicord
