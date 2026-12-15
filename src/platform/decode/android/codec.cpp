#include "codec.hpp"

#include "maicord/core/interlocked.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/gpu/video_planes.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/decode/video_capability.hpp"
#include "maicord/sys/android/media.hpp"

// The AMediaCodec sessions of codec.hpp. A session's decoder renders each picture it outputs into its image reader
// (AImageReader of AIMAGE_FORMAT_PRIVATE, the decoder's own layout, sampled by the GPU), and the image is taken at once:
// its hardware buffer becomes a plane by its EGLImage. The buffers circulate between decoder and reader, so a
// buffer's plane is made once and kept by the buffer's id; a new geometry brings new buffers and drops the planes of
// the old ones. A slot keeps its image (and so its buffer away from the decoder) until a later picture takes the slot.

namespace maicord {

// Planes a session keeps: more than the buffers a decoder and its reader circulate (the decoder's pictures in flight
// plus kCodecSlots); a decoder with more makes a plane again for a buffer whose plane went.
constexpr u32 kCodecPlanes = 24;

struct CodecSession {
    AMediaCodec* codec;
    AImageReader* reader;
    GpuDevice* device;
    AImage* image[kCodecSlots];
    u8 plane_of[kCodecSlots]; // the plane of each slot's image
    u8 next_slot;
    struct Plane {
        u64 id; // the hardware buffer's
        GpuTexture* texture;
        GpuSrv* view;
    } planes[kCodecPlanes];
    u32 plane_count, next_plane;
    u32 buffer_width, buffer_height, buffer_format; // of the buffers the planes were made of
    long input;                                     // the input buffer codec_session_input returned
    u16 sar_width, sar_height;
    bool ended; // the decoder output its last picture with the end of the stream
};

namespace {

// Decoders time units in unsigned microseconds; movie times start below zero (preroll).
constexpr i64 kTimestampBias = i64{1} << 40;

const char* mime(GpuStreamCodec codec) noexcept {
    return codec == GpuStreamCodec::h264 ? "video/avc" : codec == GpuStreamCodec::h265 ? "video/hevc" : "video/av01";
}

volatile LONG g_probe;    // the probe's answer + 1, 0 before the first
// Per codec, the name of the low-latency variant of the platform's first decoder, empty when it has none (set by the
// probe). MediaTek lists the variants as separate decoders (c2.mtk.avc.decoder.lowlatency) that the type does not
// select, and its plain decoders ignore the low-latency key: they hold each picture back until the next unit or more
// (c2.mtk.avc.decoder: 1 to 4 units), where the variant outputs each picture as its unit decodes.
char g_live_name[static_cast<u8>(GpuStreamCodec::av1) + 1][64];

void release_plane(CodecSession::Plane* plane) noexcept {
    gpu_release(plane->view);
    gpu_release(plane->texture);
    reset_value(plane);
}

// The slot's image back to the reader, and so its buffer to the decoder, behind the fence of the renderer's last
// read of it: the decoder never writes a buffer the GPU still reads.
void release_image(CodecSession* s, u32 slot) noexcept {
    if (!s->image[slot]) return;
    AImage_deleteAsync(s->image[slot], gpu_video_plane_take_read_fence(s->planes[s->plane_of[slot]].texture));
    s->image[slot] = nullptr;
}

// The plane of `buffer`, made when the session has none for it; 255 when it cannot be made.
u8 plane_for(CodecSession* s, AHardwareBuffer* buffer) noexcept {
    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(buffer, &desc);
    __UINT64_TYPE__ id = 0;
    AHardwareBuffer_getId(buffer, &id);
    u32 in_use = 0;
    for (u32 i = 0; i < kCodecSlots; ++i)
        if (s->image[i]) in_use |= 1u << s->plane_of[i];
    if (desc.width != s->buffer_width || desc.height != s->buffer_height || desc.format != s->buffer_format) {
        // New buffers: the planes of the old ones go but for those slots still show.
        for (u32 i = 0; i < s->plane_count; ++i)
            if (!(in_use & (1u << i))) release_plane(&s->planes[i]);
        s->buffer_width = desc.width;
        s->buffer_height = desc.height;
        s->buffer_format = desc.format;
    }
    u32 free = kCodecPlanes;
    for (u32 i = 0; i < s->plane_count; ++i) {
        if (s->planes[i].texture && s->planes[i].id == id) return static_cast<u8>(i);
        if (!s->planes[i].texture && free == kCodecPlanes) free = i;
    }
    if (free == kCodecPlanes && s->plane_count < kCodecPlanes) free = s->plane_count++;
    for (u32 n = 0; free == kCodecPlanes && n < kCodecPlanes; ++n) {
        const u32 candidate = (s->next_plane + n) % kCodecPlanes;
        if (!(in_use & (1u << candidate))) {
            release_plane(&s->planes[candidate]);
            free = candidate;
            s->next_plane = candidate + 1;
        }
    }
    CodecSession::Plane& plane = s->planes[free];
    if (free == kCodecPlanes ||
        !gpu_ok(gpu_video_plane_import_hardware_buffer(s->device, buffer, desc.width, desc.height, &plane.texture,
                                                       &plane.view)))
        return 255;
    plane.id = id;
    return static_cast<u8>(free);
}

} // namespace

u32 codec_probe() noexcept {
    if (const LONG known = read_acquire(&g_probe)) return static_cast<u32>(known - 1);
    VideoDecodeProbe probe{};
    for (u8 codec = 0; codec <= static_cast<u8>(GpuStreamCodec::av1); ++codec) {
        AMediaCodec* decoder = AMediaCodec_createDecoderByType(mime(static_cast<GpuStreamCodec>(codec)));
        char* name = nullptr;
        if (!decoder || AMediaCodec_getName(decoder, &name) != kMediaOk || !name) {
            if (decoder) AMediaCodec_delete(decoder);
            continue;
        }
        // The platform's own decoders run on the CPU (AOSP's Codec2 components, and the OMX ones before them).
        const bool software = c_string_starts(name, "c2.android.") || c_string_starts(name, "OMX.google.");
        (software ? probe.software : probe.hardware) |= 1u << codec;
        log_write(LogLevel::info, "video", name);
        char* live = g_live_name[codec];
        u32 length = 0;
        for (const char* c = name; *c && length < sizeof(g_live_name[0]) - sizeof(".lowlatency"); ++c)
            live[length++] = *c;
        copy_bytes(live + length, ".lowlatency", sizeof(".lowlatency"));
        AMediaCodec_releaseName(decoder, name);
        AMediaCodec_delete(decoder);
        if (AMediaCodec* variant = AMediaCodec_createCodecByName(live)) {
            log_write(LogLevel::info, "video", live);
            AMediaCodec_delete(variant);
        } else live[0] = 0;
    }
    const u32 codecs = video_decode_codecs_word(probe);
    InterlockedExchange(&g_probe, static_cast<LONG>(codecs + 1));
    return codecs;
}

CodecSession* codec_session_create(GpuDevice* device, GpuStreamCodec codec, u32 width, u32 height, bool live) noexcept {
    if (!device || !width || !height) return nullptr;
    auto* s = commit_pages<CodecSession>();
    if (!s) return nullptr;
    s->device = device;
    // codec_probe publishes the low-latency variants before a live session can start (stream_backend).
    s->codec = live && read_acquire(&g_probe) && g_live_name[static_cast<u8>(codec)][0]
                   ? AMediaCodec_createCodecByName(g_live_name[static_cast<u8>(codec)])
                   : AMediaCodec_createDecoderByType(mime(codec));
    ANativeWindow* window = nullptr;
    bool ok = s->codec &&
              AImageReader_newWithUsage(static_cast<int>(width), static_cast<int>(height), kImageFormatPrivate,
                                        kHardwareBufferGpuSampled, kCodecSlots, &s->reader) == kMediaOk &&
              AImageReader_getWindow(s->reader, &window) == kMediaOk;
    if (ok) {
        AMediaFormat* format = AMediaFormat_new();
        AMediaFormat_setString(format, "mime", mime(codec));
        AMediaFormat_setInt32(format, "width", static_cast<int>(width));
        AMediaFormat_setInt32(format, "height", static_cast<int>(height));
        if (live) {
            AMediaFormat_setInt32(format, "low-latency", 1); // each picture out as soon as it is decoded
            AMediaFormat_setInt32(format, "priority", 0);    // real time
        }
        ok = AMediaCodec_configure(s->codec, format, window, nullptr, 0) == kMediaOk &&
             AMediaCodec_start(s->codec) == kMediaOk;
        AMediaFormat_delete(format);
    }
    if (!ok) {
        codec_session_destroy(s);
        return nullptr;
    }
    return s;
}

void codec_session_destroy(CodecSession* s) noexcept {
    if (!s) return;
    if (s->codec) AMediaCodec_delete(s->codec);
    for (u32 slot = 0; slot < kCodecSlots; ++slot) release_image(s, slot);
    if (s->reader) AImageReader_delete(s->reader);
    for (u32 i = 0; i < s->plane_count; ++i) release_plane(&s->planes[i]);
    pages_release(s, sizeof(CodecSession));
}

u8* codec_session_input(CodecSession* s, u32* capacity, u32 wait_ms) noexcept {
    s->input = AMediaCodec_dequeueInputBuffer(s->codec, i64{wait_ms} * 1000);
    __SIZE_TYPE__ size = 0;
    u8* data = s->input >= 0 ? AMediaCodec_getInputBuffer(s->codec, static_cast<__SIZE_TYPE__>(s->input), &size) : nullptr;
    *capacity = data ? static_cast<u32>(minimum<__SIZE_TYPE__>(size, 0xFFFFFFFFu)) : 0;
    return data;
}

bool codec_session_queue(CodecSession* s, u32 bytes, i64 timestamp_us, bool end) noexcept {
    return s->input >= 0 &&
           AMediaCodec_queueInputBuffer(s->codec, static_cast<__SIZE_TYPE__>(s->input), 0, bytes,
                                        static_cast<u64>(timestamp_us + kTimestampBias),
                                        end ? kMediaCodecEndOfStream : 0u) == kMediaOk;
}

CodecOutput codec_session_picture(CodecSession* s, u32 held, u32 wait_ms, CodecPicture* picture) noexcept {
    if (s->ended) return CodecOutput::ended;
    for (;;) {
        AMediaCodecBufferInfo info{};
        const long index = AMediaCodec_dequeueOutputBuffer(s->codec, &info, i64{wait_ms} * 1000);
        if (index == kMediaCodecTryAgainLater) return CodecOutput::none;
        if (index == kMediaCodecBuffersChanged) continue;
        if (index == kMediaCodecFormatChanged) {
            if (AMediaFormat* format = AMediaCodec_getOutputFormat(s->codec)) {
                int sar_width = 0, sar_height = 0;
                AMediaFormat_getInt32(format, "sar-width", &sar_width);
                AMediaFormat_getInt32(format, "sar-height", &sar_height);
                s->sar_width = static_cast<u16>(sar_width > 0 && sar_width < 65536 ? sar_width : 0);
                s->sar_height = static_cast<u16>(sar_height > 0 && sar_height < 65536 ? sar_height : 0);
                AMediaFormat_delete(format);
            }
            continue;
        }
        if (index < 0) return CodecOutput::failed;
        const bool end = (info.flags & kMediaCodecEndOfStream) != 0;
        if (end && info.size <= 0) {
            AMediaCodec_releaseOutputBuffer(s->codec, static_cast<__SIZE_TYPE__>(index), false);
            return CodecOutput::ended;
        }
        u32 slot = kCodecSlots;
        for (u32 n = 0; n < kCodecSlots && slot == kCodecSlots; ++n)
            if (!(held & (1u << ((s->next_slot + n) % kCodecSlots))))
                slot = (s->next_slot + n) % kCodecSlots;
        if (slot == kCodecSlots) {
            AMediaCodec_releaseOutputBuffer(s->codec, static_cast<__SIZE_TYPE__>(index), false);
            return CodecOutput::failed;
        }
        // The slot's image goes back to the decoder before the reader takes the new one (it holds kCodecSlots).
        release_image(s, slot);
        if (AMediaCodec_releaseOutputBuffer(s->codec, static_cast<__SIZE_TYPE__>(index), true) != kMediaOk)
            return CodecOutput::failed;
        // The decoder queues the buffer to the reader within the call; the image is there at once (measured: < 0.2 ms),
        // a few retries cover a slower queue.
        AImage* image = nullptr;
        for (u32 attempt = 0; attempt < 20 && AImageReader_acquireNextImage(s->reader, &image) != kMediaOk; ++attempt) {
            image = nullptr;
            thread_sleep(1);
        }
        AHardwareBuffer* buffer = nullptr;
        AImageCropRect crop{};
        if (!image || AImage_getHardwareBuffer(image, &buffer) != kMediaOk || !buffer ||
            AImage_getCropRect(image, &crop) != kMediaOk) {
            AImage_delete(image);
            return CodecOutput::failed;
        }
        const u8 plane = plane_for(s, buffer);
        if (plane == 255 || crop.left < 0 || crop.top < 0 || crop.right <= crop.left || crop.bottom <= crop.top ||
            static_cast<u32>(crop.right) > s->buffer_width || static_cast<u32>(crop.bottom) > s->buffer_height) {
            AImage_delete(image);
            return CodecOutput::failed;
        }
        s->image[slot] = image;
        s->plane_of[slot] = plane;
        s->next_slot = static_cast<u8>((slot + 1) % kCodecSlots);
        s->ended = end;
        *picture = {static_cast<u8>(slot),
                    info.presentationTimeUs - kTimestampBias,
                    static_cast<u32>(crop.left),
                    static_cast<u32>(crop.top),
                    static_cast<u32>(crop.right - crop.left),
                    static_cast<u32>(crop.bottom - crop.top),
                    s->sar_width,
                    s->sar_height};
        return CodecOutput::picture;
    }
}

CodecPlanes codec_session_planes(const CodecSession& s, u8 slot) noexcept {
    if (slot >= kCodecSlots || !s.image[slot]) return {};
    const CodecSession::Plane& plane = s.planes[s.plane_of[slot]];
    return {plane.texture, plane.view};
}

bool codec_session_flush(CodecSession* s) noexcept {
    s->ended = false;
    return AMediaCodec_flush(s->codec) == kMediaOk;
}

} // namespace maicord
