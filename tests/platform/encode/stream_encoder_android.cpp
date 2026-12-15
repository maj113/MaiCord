// The Android encoder (src/platform/encode/android) end to end on the device's codecs: the test is the producer, drawing
// known pictures with the CPU into the input window the encoder publishes on its capture target, as a virtual display
// or a camera session would; every unit goes back through the Android stream decoder (src/platform/decode/android) and
// the video_frame conversion, and each decoded picture must be one of the drawn pictures, in order, at 30 dB or better.
//
//   round trip   18 pictures at 25 fps of a gradient with a moving block: the units decode to them in order, the
//                first is a keyframe and each keyframe leads with its parameter sets
//   keyframe     a request mid-stream makes the next unit a keyframe
//   bitrate      a lower bit rate reaches the running codec (the encoder logs encoder_bitrate)
//   hold         a held encoder encodes nothing; its release resumes with a keyframe
//
// The driver converts RGB to YUV on the way in and YUV to RGB on the way out with colour spaces the test cannot see
// (mc37's ANGLE applies BT.709 full range to every picture, AndroidMedia.md): a picture is compared under each of the
// BT.601/BT.709 encodings and the four decodings, and the closest counts. Status 77: no GLES device or no H.264 encoder.
#include "../../support/psnr.hpp"
#include "../../support/stream_decoder_wait.hpp"
#include "../../support/test_check.hpp"
#include "../../support/yuv_reference.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"
#include "maicord/platform/encode/gpu_stream_encoder.hpp"
#include "maicord/render/media/video_frame_gpu.hpp"
#include "maicord/sys/android/media.hpp"
#include "../../support/test_readback.hpp"

namespace maicord {
namespace {

constexpr u32 kWidth = 320, kHeight = 240, kPictures = 18, kHeldFrom = 12, kHeldTo = 15;
constexpr u32 kUnitsMaximum = 64, kUnitBytesMaximum = 64 * 1024;
constexpr double kFloorDb = 30;

struct Unit {
    u32 bytes, rtp_timestamp;
    bool keyframe, parameters;
    u8 data[kUnitBytesMaximum];
};

// Filled on the encoder thread, read after the encoder is destroyed.
struct Run {
    SRWLOCK lock;
    ANativeWindow* window; // the encoder's input window (retarget, under the target's lock)
    u32 units, too_large;
    bool ended;
    Unit unit[kUnitsMaximum];
};

u8 g_pictures[kPictures][kWidth * kHeight * 4];
u8 g_decoded[kWidth * kHeight * 4];

// Picture n: horizontal and vertical gradients with a bright block moving 14 pixels a picture.
void draw_picture(u8* rgba, u32 n) noexcept {
    const u32 block_x = 8 + n * 14, block_y = 60 + (n % 4) * 20;
    for (u32 y = 0; y < kHeight; ++y)
        for (u32 x = 0; x < kWidth; ++x) {
            u8* p = rgba + (usize{y} * kWidth + x) * 4;
            const bool block = x >= block_x && x < block_x + 48 && y >= block_y && y < block_y + 48;
            p[0] = block ? 235 : static_cast<u8>(32 + x * 160 / kWidth);
            p[1] = block ? 225 : static_cast<u8>(40 + y * 150 / kHeight);
            p[2] = block ? 60 : static_cast<u8>(200 - (x + y) * 120 / (kWidth + kHeight));
            p[3] = 255;
        }
}

void retarget(void* producer, ANativeWindow* window, u32, u32) noexcept {
    static_cast<Run*>(producer)->window = window;
}

void on_unit(void* context, const GpuStreamAccessUnit& encoded) noexcept {
    auto* run = static_cast<Run*>(context);
    AcquireSRWLockExclusive(&run->lock);
    if (run->units < kUnitsMaximum && encoded.data.count <= kUnitBytesMaximum) {
        Unit& u = run->unit[run->units++];
        u.bytes = encoded.data.count;
        u.rtp_timestamp = encoded.rtp_timestamp;
        u.keyframe = encoded.keyframe;
        // An SPS NAL (type 7) right after the first start code.
        u.parameters = encoded.data.count > 5 && (encoded.data.data[4] & 0x1F) == 7;
        copy_bytes(u.data, encoded.data.data, encoded.data.count);
    } else {
        ++run->too_large;
    }
    ReleaseSRWLockExclusive(&run->lock);
}

void on_ended(void* context, GpuStreamEncoderEnd) noexcept { static_cast<Run*>(context)->ended = true; }

u32 unit_count(Run* run) noexcept {
    AcquireSRWLockShared(&run->lock);
    const u32 count = run->units;
    ReleaseSRWLockShared(&run->lock);
    return count;
}

// The CPU's drawing into the encoder's window, as a producer's picture.
bool post(ANativeWindow* window, u32 n) noexcept {
    ANativeWindow_Buffer buffer{};
    if (ANativeWindow_lock(window, &buffer, nullptr) != 0) return false;
    for (u32 y = 0; y < kHeight && y < static_cast<u32>(buffer.height); ++y)
        copy_bytes(static_cast<u8*>(buffer.bits) + usize{y} * static_cast<u32>(buffer.stride) * 4,
                   g_pictures[n] + usize{y} * kWidth * 4, kWidth * 4);
    return ANativeWindow_unlockAndPost(window) == 0;
}

// RGB through limited-range YUV of one matrix and back to RGB with one of the four decodings, as a driver pair would.
void round_trip_pixel(const u8* rgb, bool encode_bt709, const YuvRgbCoefficients& decode, u8* output) noexcept {
    const double kr = encode_bt709 ? 0.2126 : 0.299, kb = encode_bt709 ? 0.0722 : 0.114, kg = 1 - kr - kb;
    const double luma = kr * rgb[0] + kg * rgb[1] + kb * rgb[2];
    const auto round = [](double v) noexcept { return static_cast<i32>(v + (v < 0 ? -0.5 : 0.5)); };
    const i32 y = round(16 + luma * 219 / 255);
    const i32 cb = round((rgb[2] - luma) / (2 * (1 - kb)) * 224 / 255);
    const i32 cr = round((rgb[0] - luma) / (2 * (1 - kr)) * 224 / 255);
    yuv_rgb_pixel(output, y, cb, cr, decode);
}

// The PSNR of the decoded picture against drawn picture n under conversion pair `pair` (bit 0: BT.709 in; bits 1-2:
// the decoding), over every `step`-th pixel of each axis.
double compare(u32 n, u32 pair, u32 step) noexcept {
    const YuvRgbCoefficients decode = yuv_rgb_coefficients((pair >> 1) & 1, (pair >> 2) & 1);
    u64 squared = 0, samples = 0;
    for (u32 y = 0; y < kHeight; y += step)
        for (u32 x = 0; x < kWidth; x += step) {
            const usize at = (usize{y} * kWidth + x) * 4;
            u8 expected[4];
            round_trip_pixel(g_pictures[n] + at, pair & 1, decode, expected);
            for (u32 c = 0; c < 3; ++c) {
                const i32 d = static_cast<i32>(g_decoded[at + c]) - expected[c];
                squared += static_cast<u64>(d * d);
            }
            samples += 3;
        }
    return psnr_db(static_cast<double>(squared), static_cast<double>(samples));
}

struct Decode {
    GpuDevice* device;
    GpuContext* context;
    VideoFrameGpu converter;
    GpuTexture* target;
    GpuUav* uav;
    u32 pictures, failures, below_floor, out_of_order, held_shown, last_match, pair;
    bool paired;
    double worst_db;
    TestStreamPicture latest;
};

void on_frame(void* context, u32, const GpuStreamFrame& frame) noexcept {
    auto* d = static_cast<Decode*>(context);
    ++d->pictures;
    test_stream_picture_take(&d->latest, frame);
}

// The newest decoded picture: converted on this thread (which owns the GL context), read back, and matched with the
// drawn picture it is closest to.
void judge(Decode* d) noexcept {
    const GpuVideoFrame& frame = d->latest.frame;
    if (frame.width != kWidth || frame.height != kHeight ||
        !gpu_ok(video_frame_gpu_present(&d->converter, d->device, d->context, frame, d->uav, 0, 0)) ||
        !gpu_ok(test_readback(d->device, d->context, d->target, {0, 0, kWidth, kHeight}, g_decoded, kWidth * 4))) {
        ++d->failures;
        return;
    }
    // The drivers' conversion pair, from the first picture (the first drawn).
    if (!d->paired) {
        double best = -1;
        for (u32 pair = 0; pair < 8; ++pair)
            if (const double db = compare(0, pair, 2); db > best) {
                best = db;
                d->pair = pair;
            }
        d->paired = true;
    }
    u32 match = 0;
    double best = -1;
    for (u32 n = 0; n < kPictures; ++n)
        if (const double db = compare(n, d->pair, 4); db > best) {
            best = db;
            match = n;
        }
    const double db = compare(match, d->pair, 1);
    if (db < d->worst_db) d->worst_db = db;
    d->below_floor += db < kFloorDb;
    d->out_of_order += d->pictures > 1 && match < d->last_match;
    d->held_shown += match >= kHeldFrom && match < kHeldTo;
    d->last_match = match;
}

void on_keyframe(void*, u32) noexcept {}

void round_trip(GpuDevice* device, GpuContext* context) noexcept {
    auto* run = commit_pages<Run>();
    CaptureTarget target{};
    if (!run) {
        check(false, "encoder: memory for the units");
        return;
    }
    capture_target_attach(&target, run, retarget);
    const GpuStreamEncoderSettings settings{kWidth, kHeight, 30, 2'000'000};
    GpuStreamEncoderOptions options{device, GpuStreamCodec::h264, settings, {run, on_unit, on_ended}};
    options.target = &target;
    GpuStreamEncoder* encoder = gpu_stream_encoder_create(options);
    check(encoder && run->window, "encoder: an H.264 encoder publishes its input window");
    if (!encoder || !run->window) {
        gpu_stream_encoder_destroy(encoder);
        capture_target_detach(&target);
        pages_release(run, sizeof(Run));
        return;
    }
    check(ANativeWindow_setBuffersGeometry(run->window, kWidth, kHeight, kWindowFormatRgba8888) == 0,
          "encoder: the window takes RGBA pictures from the CPU");
    u32 posted = 0, keyframe_asked_at = 0, held_units = 0, release_at = 0;
    for (u32 n = 0; n < kPictures; ++n) {
        if (n == 6) {
            thread_sleep(200); // the pictures before are out
            keyframe_asked_at = unit_count(run);
            gpu_stream_encoder_request_keyframe(encoder);
        }
        if (n == 9) gpu_stream_encoder_set_bitrate(encoder, 1'000'000);
        if (n == kHeldFrom) {
            thread_sleep(300);
            gpu_stream_encoder_hold(encoder, true);
            thread_sleep(100); // the encoder thread turns within 20 ms
            held_units = unit_count(run);
        }
        if (n == kHeldTo) {
            thread_sleep(300);
            held_units = unit_count(run) - held_units;
            release_at = unit_count(run);
            gpu_stream_encoder_hold(encoder, false);
            thread_sleep(100);
        }
        posted += post(run->window, n);
        thread_sleep(40);
    }
    thread_sleep(500);
    const GpuStreamEncoderStats stats = gpu_stream_encoder_stats(encoder);
    gpu_stream_encoder_destroy(encoder);
    capture_target_detach(&target);
    check(!target.window, "encoder: the destroyed encoder withdraws its window");
    check(posted == kPictures, "encoder: every picture is posted");
    check(!run->ended && !run->too_large && run->units >= kPictures - (kHeldTo - kHeldFrom),
          "encoder: a unit for every picture not held");
    check(run->units && run->unit[0].keyframe && run->unit[0].parameters, "encoder: the first unit is a keyframe with SPS");
    bool parameters = true, asked = false;
    for (u32 i = 0; i < run->units; ++i)
        parameters = parameters && (!run->unit[i].keyframe || run->unit[i].parameters);
    for (u32 i = keyframe_asked_at; i < run->units && i < keyframe_asked_at + 2; ++i)
        asked = asked || run->unit[i].keyframe;
    check(parameters, "encoder: every keyframe leads with its parameter sets");
    check(asked, "encoder: a keyframe request makes the next unit a keyframe");
    check(!held_units, "encoder: a held encoder encodes nothing");
    check(release_at < run->units && run->unit[release_at].keyframe, "encoder: the release resumes with a keyframe");
    test_write_metric("encoder: units ", run->units);
    test_write_metric("encoder: keyframes ", stats.keyframes);

    Decode d{};
    d.device = device;
    d.context = context;
    d.worst_db = kPsnrExactDb;
    const bool made = gpu_ok(gpu_texture_create(device,
                                                {kWidth, kHeight, GpuFormat::rgba8, GpuUsage::default_,
                                                 static_cast<u8>(gpu_bind_srv | gpu_bind_uav)},
                                                nullptr, &d.target)) &&
                      gpu_ok(gpu_uav_create(device, d.target, &d.uav));
    GpuStreamDecoder* decoder =
        made ? gpu_stream_decoder_create({device, 0x7001, {&d, on_frame, on_keyframe}, GpuStreamCodec::h264})
             : nullptr;
    check(decoder != nullptr, "decoder: the stream decoder takes the encoder's units");
    if (decoder) {
        for (u32 i = 0; i < run->units; ++i)
            if (test_stream_push_picture(decoder, &d.latest, {run->unit[i].data, run->unit[i].bytes},
                                         run->unit[i].rtp_timestamp))
                judge(&d);
        gpu_stream_decoder_destroy(decoder);
        test_stream_picture_release(&d.latest);
    }
    test_write_metric("decoder: pictures ", d.pictures);
    test_write_metric("decoder: conversion pair ", d.pair);
    test_write_metric("decoder: worst PSNR (centi-dB) ", static_cast<u64>(d.worst_db * 100));
    // A decoder that once waited out its 100 ms (a cold codec, as after a boot) keeps one more picture in flight: the
    // last unit's may stay inside.
    check(d.pictures + 1 >= run->units && d.pictures <= run->units && !d.failures,
          "decoder: every unit decodes to a picture of the drawn extent");
    check(!d.below_floor, "decoder: every picture is a drawn picture at 30 dB or better");
    check(!d.out_of_order, "decoder: the pictures come in the order they were drawn");
    check(!d.held_shown, "decoder: no picture drawn while held is encoded");
    video_frame_gpu_release(&d.converter);
    gpu_release(d.uav);
    gpu_release(d.target);
    pages_release(run, sizeof(Run));
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_stream_encoder_android_entry) {
    using namespace maicord;
    for (u32 n = 0; n < kPictures; ++n) draw_picture(g_pictures[n], n);
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context)) ||
        !(gpu_stream_encoder_codecs(device) & gpu_stream_codec_bit(GpuStreamCodec::h264))) {
        test_write_line("skipped: no GLES device or no H.264 encoder");
        test_process_exit(77);
    }
    round_trip(device, context);
    gpu_device_destroy(&device, &context);
    test_exit(g_failures, "maicord_stream_encoder_android");
}
