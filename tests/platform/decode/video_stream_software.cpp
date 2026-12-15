// The live stream decoder (gpu_stream_decoder.hpp) over the Linux software tier, and on Android over AMediaCodec
// (src/platform/decode/android), end to end on the GPU API: access units in through the decode thread, which retains
// and releases the frame handles; the planes it publishes realized and converted by the video_frame compute shader on
// the test thread (the renderer's), read back, and compared with the reference decoder's pictures converted on the CPU
// with the same integer formula (on Android, where the driver converts the hardware buffer, to a PSNR floor). Each
// unit of these fixtures gives its own picture, so the test pushes one unit and waits for its picture.
//
//   conformance   the H.264 and AV1 fixtures of tests/fixtures/video (on Android only the 96x96 H.264 one: Qualcomm's
//                 H.264 decoders decode nothing smaller): every picture converted by the GPU matches the
//                 reference, the display format (crop, matrix) is the stream's
//   hold          a held slot is not overwritten while newer pictures decode, and still converts to its picture
//   loss          a damaged unit freezes the picture and asks for a keyframe once; the next keyframe recovers
//   idle          a stream without input for kGpuStreamIdleReleaseMs frees its planes; the next keyframe brings them
//                 back
//   unsupported   a stream the software tier refuses (B pictures) shows nothing and asks for nothing (Linux)
//   capability    the codecs advertised with software decoders only (Linux), H.264 and AV1 (Android)
// Status 77: no EGL device, or no libopenh264/libdav1d.
#include "../../fixtures/video/video_fixtures.hpp"
#include "../../support/test_output.hpp"
#include "../../support/psnr.hpp"
#include "../../support/test_wait.hpp"
#include "../../support/yuv_reference.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"
#include "maicord/platform/decode/video_capability.hpp"
#include "maicord/render/media/video_frame_gpu.hpp"
#include "../../support/test_readback.hpp"
#if !defined(__ANDROID__)
#include "../../../src/platform/decode/software/software_decoder.hpp"
#endif

namespace maicord {
namespace {

u32 g_failures;

void check(bool valid, const char* label) noexcept { test_check(&g_failures, valid, label); }

void metric(const char* label, u64 value) noexcept { test_write_metric(label, value); }

constexpr u32 kMaximumWidth = 256, kMaximumHeight = 96;
u8 g_rgba[kMaximumWidth * kMaximumHeight * 4];

struct Capture {
    GpuDevice* device;
    GpuContext* context;
    VideoFrameGpu converter;
    GpuTexture* target;
    GpuUav* uav;
    const VideoFixture* fixture;
    u32 frames, requests, mismatches, wrong_format, largest_error;
    double worst_db;                 // the worst PSNR of a converted picture
    u32 next_picture;                // reference index of the next frame
    u32 subresources;                // bit set of the slots frames came from
    bool matrix_bt709;
    GpuVideoFrame latest;            // retained
    bool has_latest;
    u32 latest_subresource;
    volatile LONG sequence;
};

void release_latest(Capture* capture) noexcept {
    if (!capture->has_latest) return;
    gpu_release(capture->latest.chroma);
    gpu_release(capture->latest.luma);
    gpu_release(capture->latest.texture);
    capture->has_latest = false;
}

// Converts `frame` on the calling thread and compares it with reference picture `index`.
void convert_and_compare(Capture* capture, const GpuVideoFrame& frame, u32 index) noexcept {
    const VideoFixture& f = *capture->fixture;
    const GpuStatus status =
        video_frame_gpu_present(&capture->converter, capture->device, capture->context, frame, capture->uav, 0, 0);
    if (!gpu_ok(status)) {
        ++capture->mismatches;
        return;
    }
    const u32 width = frame.width, height = frame.height;
    if (!gpu_ok(test_readback(capture->device, capture->context, capture->target, {0, 0, width, height}, g_rgba,
                              width * 4))) {
        ++capture->mismatches;
        return;
    }
    // The renderer's frame end: on Android the decoder gets the fence of these reads before it reuses the buffer, and
    // waits 1 s for a read no frame end has published.
    gpu_flush(capture->context);
    const u8* y = f.pictures + usize{index} * f.width * f.height * 3 / 2;
    const u8* cb = y + usize{f.width} * f.height;
    const u8* cr = cb + usize{f.width / 2} * (f.height / 2);
    // Android: the GPU driver converts the hardware buffer with its own colour space, which the test cannot see: the
    // picture is compared under each standard conversion (BT.601 and BT.709, limited and full range) and the closest
    // counts. A picture decoded right reaches 40 dB under one of them (mc37 under ANGLE on gfxstream: 69.6 to 74 dB
    // under BT.709 full range, which that driver applies whatever the decoder's colour space; the emulator's own GLES
    // translator: 48.8 dB under BT.601 limited range, the decoders' colour space for these fixtures); another picture of
    // these fixtures stays below 27 dB.
#if defined(__ANDROID__)
    constexpr u32 kConversions = 4;
#else
    constexpr u32 kConversions = 1;
#endif
    u32 largest = 0;
    u64 squared = ~u64{0};
    for (u32 conversion = 0; conversion < kConversions; ++conversion) {
        const YuvRgbCoefficients coefficients = kConversions == 1 ? yuv_rgb_coefficients(frame.bt709, frame.full_range)
                                                                  : yuv_rgb_coefficients(conversion & 1, conversion >> 1);
        u32 largest_here = 0;
        u64 squared_here = 0;
        for (u32 row = 0; row < height; ++row)
            for (u32 column = 0; column < width; ++column) {
                const usize chroma = usize{row / 2} * (f.width / 2) + column / 2;
                u8 expected[4];
                yuv_rgb_pixel(expected, y[usize{row} * f.width + column], cb[chroma] - 128, cr[chroma] - 128,
                              coefficients);
                const u8* got = g_rgba + (usize{row} * width + column) * 4;
                for (u32 c = 0; c < 3; ++c) {
                    const u32 difference = got[c] > expected[c] ? got[c] - expected[c] : expected[c] - got[c];
                    if (difference > largest_here) largest_here = difference;
                    squared_here += u64{difference} * difference;
                }
            }
        if (squared_here < squared) {
            squared = squared_here;
            largest = largest_here;
        }
    }
    if (largest > capture->largest_error) capture->largest_error = largest;
    const double db = psnr_db(static_cast<double>(squared), 3.0 * width * height);
    if (db < capture->worst_db) capture->worst_db = db;
#if defined(__ANDROID__)
    if (db < 40) ++capture->mismatches;
#else
    if (largest > 1) ++capture->mismatches;
#endif
}

void on_frame(void* context, u32, const GpuStreamFrame& frame) noexcept {
    auto* capture = static_cast<Capture*>(context);
    const VideoFixture& f = *capture->fixture;
    ++capture->next_picture;
    ++capture->frames;
    capture->subresources |= 1u << frame.gpu->subresource;
    capture->matrix_bt709 = frame.gpu->bt709;
    if (frame.gpu->width != f.width || frame.gpu->height != f.height || frame.display_width != f.width ||
        frame.display_height != f.height)
        ++capture->wrong_format;
    // The app keeps the newest picture with its own references, as video_stream_decoders does.
    release_latest(capture);
    capture->latest = *frame.gpu;
    gpu_retain(capture->latest.texture);
    gpu_retain(capture->latest.luma);
    gpu_retain(capture->latest.chroma);
    capture->has_latest = true;
    capture->latest_subresource = frame.gpu->subresource;
    InterlockedIncrement(&capture->sequence);
}

void on_keyframe(void* context, u32) noexcept { ++static_cast<Capture*>(context)->requests; }

bool setup(Capture* capture, GpuDevice* device, GpuContext* context, const VideoFixture& f) noexcept {
    *capture = {};
    capture->worst_db = kPsnrExactDb;
    capture->device = device;
    capture->context = context;
    capture->fixture = &f;
    if (!gpu_ok(gpu_texture_create(device, {f.width, f.height, GpuFormat::rgba8, GpuUsage::default_,
                                            static_cast<u8>(gpu_bind_srv | gpu_bind_uav)},
                                   nullptr, &capture->target)))
        return false;
    return gpu_ok(gpu_uav_create(device, capture->target, &capture->uav));
}

void teardown(Capture* capture) noexcept {
    release_latest(capture);
    video_frame_gpu_release(&capture->converter);
    gpu_release(capture->uav);
    gpu_release(capture->target);
}

GpuStreamCodec codec_of(const VideoFixture& f) noexcept {
    return f.codec == 0 ? GpuStreamCodec::h264 : f.codec == 1 ? GpuStreamCodec::h265 : GpuStreamCodec::av1;
}

GpuStreamDecoder* make_decoder(Capture* capture, const VideoFixture& f) noexcept {
    return gpu_stream_decoder_create({capture->device, 0x7001, {capture, on_frame, on_keyframe}, codec_of(f)});
}

void push_range(GpuStreamDecoder* decoder, const VideoFixture& f, u32 first, u32 last, u32 base) noexcept {
    for (u32 i = first; i < last; ++i)
        gpu_stream_decoder_push(decoder, {f.packet[i], f.packet_bytes[i]}, base + i * 3000);
}

LONG frames_out(Capture* capture) noexcept { return InterlockedCompareExchange(&capture->sequence, 0, 0); }

// Pushes `unit`, waits for its picture and converts it on this thread (the decode thread waits for the next unit),
// holding its slot; false when no picture came.
bool play_unit(GpuStreamDecoder* decoder, Capture* capture, u32 unit, u32 base) noexcept {
    const VideoFixture& f = *capture->fixture;
    const LONG seen = frames_out(capture);
    gpu_stream_decoder_push(decoder, {f.packet[unit], f.packet_bytes[unit]}, base + unit * 3000);
    if (!test_wait_until([&]() noexcept { return frames_out(capture) != seen; }, 2000)) return false;
    gpu_stream_decoder_hold(decoder, capture->latest_subresource);
    convert_and_compare(capture, capture->latest, unit);
    return true;
}

u32 play(GpuStreamDecoder* decoder, Capture* capture, u32 base) noexcept {
    u32 played = 0;
    for (u32 i = 0; i < capture->fixture->packet_count; ++i) played += play_unit(decoder, capture, i, base);
    return played;
}

void conformance(GpuDevice* device, GpuContext* context, const VideoFixture& f) noexcept {
    Capture capture;
    if (!setup(&capture, device, context, f)) {
        check(false, "video stream: a render target of the fixture's size");
        return;
    }
    GpuStreamDecoder* decoder = make_decoder(&capture, f);
    check(decoder != nullptr, "video stream: a decoder for the codec");
    if (decoder) {
        const u32 played = play(decoder, &capture, 0);
        GpuStreamDecoderStats stats{};
        test_wait_until(
            [&]() noexcept {
                stats = gpu_stream_decoder_stats(decoder);
                return stats.presented == f.picture_count;
            },
            2000);
        test_write_text(f.name);
        metric(": pictures ", capture.frames);
        metric("  largest converted error ", capture.largest_error);
        metric("  worst PSNR (centi-dB) ", static_cast<u64>(capture.worst_db * 100));
        check(played == f.picture_count && capture.frames == f.picture_count, "video stream: every picture is presented");
        check(!capture.mismatches && !capture.wrong_format, "video stream: every picture converts to the reference");
        check(stats.decoded == f.picture_count && stats.presented == f.picture_count && !stats.unsupported &&
                  stats.surfaces == 3 && !capture.requests,
              "video stream: statistics of a clean stream");
#if !defined(__ANDROID__) // Android's frame leaves the matrix to the decoder's colour space for the buffer.
        check(f.codec != 0 || capture.matrix_bt709, "video stream: the SPS matrix reaches the frame");
#endif
        gpu_stream_decoder_destroy(decoder);
    }
    teardown(&capture);
}

void hold_rules(GpuDevice* device, GpuContext* context, const VideoFixture& f) noexcept {
    Capture capture;
    if (!setup(&capture, device, context, f)) return;
    GpuStreamDecoder* decoder = make_decoder(&capture, f);
    // Keep the second picture: hold its slot and its own references, then decode everything else.
    u32 pushed = 0;
    if (decoder) {
        while (pushed < f.packet_count && frames_out(&capture) < 2) {
            const LONG seen = frames_out(&capture);
            push_range(decoder, f, pushed, pushed + 1, 0);
            ++pushed;
            test_wait_until([&]() noexcept { return frames_out(&capture) != seen; }, 2000);
        }
        check(capture.frames >= 2 && capture.has_latest, "video stream: a picture to hold");
    }
    if (decoder && capture.has_latest) {
        GpuVideoFrame kept = capture.latest;
        const u32 kept_index = capture.next_picture - 1;
        gpu_retain(kept.texture);
        gpu_retain(kept.luma);
        gpu_retain(kept.chroma);
        const u32 held_slot = capture.latest_subresource;
        gpu_stream_decoder_hold(decoder, held_slot);
        capture.subresources = 0;
        push_range(decoder, f, pushed, f.packet_count, 0);
        check(test_wait_until([&]() noexcept { return frames_out(&capture) == static_cast<LONG>(f.picture_count); },
                              2000),
              "video stream: the pictures after the held one");
        check(!(capture.subresources & (1u << held_slot)), "video stream: a held slot is not decoded into");
        convert_and_compare(&capture, kept, kept_index);
        check(!capture.mismatches, "video stream: a held picture still converts to its own pixels");
        gpu_release(kept.chroma);
        gpu_release(kept.luma);
        gpu_release(kept.texture);
    }
    if (decoder) gpu_stream_decoder_destroy(decoder);
    teardown(&capture);
}

void loss_and_idle(GpuDevice* device, GpuContext* context, const VideoFixture& f, bool idle) noexcept {
    Capture capture;
    if (!setup(&capture, device, context, f)) return;
    GpuStreamDecoder* decoder = make_decoder(&capture, f);
    if (!decoder) {
        teardown(&capture);
        return;
    }
    const bool before_loss = play_unit(decoder, &capture, 0, 0) && play_unit(decoder, &capture, 1, 0);
    check(before_loss && capture.frames == 2 && !capture.requests, "video stream: pictures before the loss");
    // A unit the RTP assembler lost packets of: nothing is shown, a keyframe is asked for.
    gpu_stream_decoder_push(decoder, {f.packet[2], f.packet_bytes[2]}, 6000, false);
    check(test_wait_until([&]() noexcept { return capture.requests != 0; }, 2000) && capture.frames == 2 &&
              capture.requests == 1,
          "video stream: a damaged unit freezes the picture and asks once");
    // Inter units are dropped until a keyframe, with no second request inside the throttle interval; the keyframe
    // again then decodes the whole stream (units are decoded in order: a picture of the dropped units would come
    // first).
    push_range(decoder, f, 3, 5, 0);
    const u32 recovered = play(decoder, &capture, 100000);
    check(recovered == f.picture_count && capture.frames == 2 + f.picture_count && !capture.mismatches &&
              capture.requests == 1,
          "video stream: units without a keyframe are dropped, and the next keyframe recovers every picture");
    GpuStreamDecoderStats stats = gpu_stream_decoder_stats(decoder);
    check(stats.damaged >= 1 && !stats.unsupported, "video stream: the loss is counted");
    if (idle) {
        // A stream without input releases its decoder and planes; the next keyframe brings them back.
        check(test_wait_until(
                  [&]() noexcept {
                      stats = gpu_stream_decoder_stats(decoder);
                      return stats.idle_releases != 0;
                  },
                  kGpuStreamIdleReleaseMs + 3000) &&
                  !stats.surfaces && stats.idle_releases == 1,
              "video stream: an input-idle stream frees its planes");
        const u32 before = capture.frames;
        check(play(decoder, &capture, 200000) == f.picture_count && capture.frames == before + f.picture_count &&
                  !capture.mismatches,
              "video stream: a released stream decodes again from its keyframe");
    }
    gpu_stream_decoder_destroy(decoder);
    teardown(&capture);
}

#if !defined(__ANDROID__) // AMediaCodec decodes B pictures; their delay only defers the pictures.
void refused(GpuDevice* device, GpuContext* context, const VideoFixture& f) noexcept {
    Capture capture;
    if (!setup(&capture, device, context, f)) return;
    GpuStreamDecoder* decoder = make_decoder(&capture, f);
    if (decoder) {
        push_range(decoder, f, 0, f.packet_count, 0);
        GpuStreamDecoderStats stats{};
        test_wait_until(
            [&]() noexcept {
                stats = gpu_stream_decoder_stats(decoder);
                return stats.unsupported;
            },
            2000);
        check(stats.unsupported && stats.presented <= 3 && stats.received == f.packet_count,
              "video stream: a stream with B pictures is unsupported");
        const u32 requests = capture.requests;
        push_range(decoder, f, 0, f.packet_count, 100000);
        check(!test_wait_until([&]() noexcept { return capture.requests != requests; }, 300),
              "video stream: an unsupported stream asks for nothing");
        gpu_stream_decoder_destroy(decoder);
    }
    teardown(&capture);
}
#endif

void capability(GpuDevice* device) noexcept {
    const u32 word = gpu_stream_decoder_codecs(device);
    const u32 codecs = word & kVideoDecodeCodecMask, software = gpu_stream_codecs_software_only(word);
    check((codecs & gpu_stream_codec_bit(GpuStreamCodec::h264)) && (codecs & gpu_stream_codec_bit(GpuStreamCodec::av1)),
          "capability: H.264 and AV1 are advertised");
#if defined(__ANDROID__)
    test_write_metric("capability: codecs ", codecs);
    test_write_metric("capability: software only ", software);
    check(!(software & gpu_stream_codec_bit(GpuStreamCodec::h265)), "capability: HEVC needs hardware");
#else
    check(!(codecs & gpu_stream_codec_bit(GpuStreamCodec::h265)), "capability: HEVC needs hardware");
    check(software == codecs, "capability: with the VA-API off every advertised codec is software only");
#endif
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_video_stream_software_entry) {
    using namespace maicord;
#if !defined(__ANDROID__)
    if (!software_codec_available(GpuStreamCodec::h264) || !software_codec_available(GpuStreamCodec::av1)) {
        test_write_line("skipped: libopenh264 or libdav1d is not installed");
        test_process_exit(77);
    }
#endif
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context))) {
        test_write_line("skipped: no EGL device");
        test_process_exit(77);
    }
    VideoFixture baseline, baseline96, weighted, high, bframes, av1_basic, av1_tiles;
    check(video_fixture_parse("h264_baseline", kVideoH264Baseline, sizeof(kVideoH264Baseline), &baseline) &&
              video_fixture_parse("h264_baseline_96", kVideoH264Baseline96, sizeof(kVideoH264Baseline96), &baseline96) &&
              video_fixture_parse("h264_main_weighted", kVideoH264MainWeighted, sizeof(kVideoH264MainWeighted), &weighted) &&
              video_fixture_parse("h264_high_crop_slices", kVideoH264HighCropSlices, sizeof(kVideoH264HighCropSlices),
                                  &high) &&
              video_fixture_parse("h264_main_bframes", kVideoH264MainBFrames, sizeof(kVideoH264MainBFrames), &bframes) &&
              video_fixture_parse("av1_basic", kVideoAv1Basic, sizeof(kVideoAv1Basic), &av1_basic) &&
              video_fixture_parse("av1_tiles", kVideoAv1Tiles, sizeof(kVideoAv1Tiles), &av1_tiles),
          "video fixtures parse");
#if defined(__ANDROID__)
    // The 48x32, 64x48 and 50x34 H.264 streams are below the 96x96 minimum of Qualcomm's H.264 decoders (64x64 on
    // MediaTek's).
    const VideoFixture* const all[]{&baseline96, &av1_basic, &av1_tiles};
#else
    const VideoFixture* const all[]{&baseline, &baseline96, &weighted, &high, &av1_basic, &av1_tiles};
#endif
    for (const VideoFixture* f : all) conformance(device, context, *f);
    hold_rules(device, context, baseline96);
    hold_rules(device, context, av1_basic);
    loss_and_idle(device, context, baseline96, true);
    loss_and_idle(device, context, av1_basic, false);
#if !defined(__ANDROID__)
    refused(device, context, bframes);
#endif
    capability(device);
    gpu_device_destroy(&device, &context);
    test_exit(g_failures, "maicord_video_stream_software");
}
