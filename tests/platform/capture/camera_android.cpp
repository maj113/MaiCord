// The call's camera on Android (src/platform/capture/android/camera.cpp) end to end on the device's cameras: the camera
// draws into the encoder's published window and into the self-view; every unit is decoded back by the Android stream
// decoder, and each decoded picture must match one of the self-view pictures of the same capture (the camera's own
// pictures, read through the same video_frame conversion) at 30 dB or better.
//
//   round trip   two seconds of the camera through the H.264 encoder: units, a keyframe first, every picture decoded
//   self-view    new self-view pictures keep coming (the sequence changes) at the camera's extent
//   orientation  the clockwise quarter turns are the sensor's mounting at the natural display rotation
//   zoom         a factor past the camera's range is held to its top (none offered: a zoom is refused)
//   switch       to the other camera, when the device has one: the session draws on at 1x and units keep coming
//
// Status 77: no GLES device, no camera, no H.264 encoder, or a camera service that refuses this process.
#include "../../support/psnr.hpp"
#include "../../support/stream_decoder_wait.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/capture/camera_capture.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"
#include "maicord/platform/encode/gpu_stream_encoder.hpp"
#include "maicord/render/media/video_frame_gpu.hpp"
#include "../../support/test_readback.hpp"

namespace maicord {
namespace {

constexpr u32 kMaximumWidth = 1280, kMaximumHeight = 720, kReferences = 14, kUnitsMaximum = 120;
// The call's own cap (kCameraSendUnitBytes, app/voice/camera_send.hpp): a unit above it is one a call drops. MediaTek's
// encoder makes inter units of up to 250 KB at 2 Mbit/s while the front camera settles after a switch.
constexpr u32 kUnitBytesMaximum = 256 * 1024;
constexpr double kFloorDb = 30;

struct Unit {
    u32 bytes, rtp_timestamp;
    bool keyframe;
    u8 data[kUnitBytesMaximum];
};

struct Run {
    SRWLOCK lock;
    u32 units, produced, too_large, width, height, extents; // units: those kept in `unit`; produced: all of them
    bool camera_ended, encoder_ended;
    Unit unit[kUnitsMaximum];
    u8 references[kReferences][kMaximumWidth * kMaximumHeight * 4];
    u32 reference_count;
    u32 first_judged; // the units drawn before the first reference (and one in flight)
    u8 decoded[kMaximumWidth * kMaximumHeight * 4];
};

struct Gpu {
    GpuDevice* device;
    GpuContext* context;
    VideoFrameGpu converter;
    GpuTexture* target;
    GpuUav* uav;
};

void on_extent(void* context, u32 width, u32 height) noexcept {
    auto* run = static_cast<Run*>(context);
    run->width = width;
    run->height = height;
    ++run->extents;
}
void on_camera_ended(void* context, CaptureEnd) noexcept {
    static_cast<Run*>(context)->camera_ended = true;
}
void on_unit(void* context, const GpuStreamAccessUnit& encoded) noexcept {
    auto* run = static_cast<Run*>(context);
    AcquireSRWLockExclusive(&run->lock);
    ++run->produced;
    if (encoded.data.count > kUnitBytesMaximum) {
        ++run->too_large;
    } else if (run->units < kUnitsMaximum) {
        Unit& u = run->unit[run->units++];
        u.bytes = encoded.data.count;
        u.rtp_timestamp = encoded.rtp_timestamp;
        u.keyframe = encoded.keyframe;
        copy_bytes(u.data, encoded.data.data, encoded.data.count);
    }
    ReleaseSRWLockExclusive(&run->lock);
}
void on_encoder_ended(void* context, GpuStreamEncoderEnd) noexcept {
    static_cast<Run*>(context)->encoder_ended = true;
}

u32 unit_count(Run* run) noexcept {
    AcquireSRWLockShared(&run->lock);
    const u32 count = run->produced;
    ReleaseSRWLockShared(&run->lock);
    return count;
}

// A frame converted on the test thread (the renderer's) and read back into `rgba`, unrotated. The flush is the
// renderer's frame end: the camera and the decoder get the fence of the reads before they reuse the buffer, and wait
// 1 s for a read no frame end has published.
bool read(Gpu* gpu, GpuVideoFrame frame, u8* rgba) noexcept {
    frame.rotation = 0;
    const bool done =
        frame.width <= kMaximumWidth && frame.height <= kMaximumHeight &&
        gpu_ok(video_frame_gpu_present(&gpu->converter, gpu->device, gpu->context, frame, gpu->uav, 0, 0)) &&
        gpu_ok(test_readback(gpu->device, gpu->context, gpu->target, {0, 0, frame.width, frame.height}, rgba,
                             frame.width * 4));
    gpu_flush(gpu->context);
    return done;
}

struct Decode {
    Gpu* gpu;
    Run* run;
    u32 pictures, failures, below_floor;
    double worst_db;
    TestStreamPicture latest;
};

// The PSNR of the decoded picture against reference n over every `step`-th pixel of each axis.
double compare(const Run* run, u32 n, u32 step) noexcept {
    u64 squared = 0, samples = 0;
    for (u32 y = 0; y < run->height; y += step)
        for (u32 x = 0; x < run->width; x += step) {
            const usize at = (usize{y} * run->width + x) * 4;
            for (u32 c = 0; c < 3; ++c) {
                const i32 e = static_cast<i32>(run->decoded[at + c]) - run->references[n][at + c];
                squared += static_cast<u64>(e * e);
            }
            samples += 3;
        }
    return psnr_db(static_cast<double>(squared), static_cast<double>(samples));
}

void on_frame(void* context, u32, const GpuStreamFrame& frame) noexcept {
    auto* d = static_cast<Decode*>(context);
    ++d->pictures;
    test_stream_picture_take(&d->latest, frame);
}

// Converts the newest picture on this thread, which owns the GL context, and matches it with the self-view.
void judge(Decode* d) noexcept {
    Run* run = d->run;
    const GpuVideoFrame& frame = d->latest.frame;
    // Pictures drawn before the first kept self-view picture (the camera's first exposures) have no reference.
    if (d->pictures <= run->first_judged) return;
    if (frame.width != run->width || frame.height != run->height || !read(d->gpu, frame, run->decoded)) {
        ++d->failures;
        return;
    }
    u32 match = 0;
    double best = -1;
    for (u32 n = 0; n < run->reference_count; ++n)
        if (const double db = compare(run, n, 8); db > best) {
            best = db;
            match = n;
        }
    best = run->reference_count ? compare(run, match, 1) : 0;
    d->worst_db = best < d->worst_db ? best : d->worst_db;
    d->below_floor += best < kFloorDb;
}
void on_keyframe(void*, u32) noexcept {}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_camera_android_entry) {
    using namespace maicord;
    Gpu gpu{};
    auto* run = commit_pages<Run>();
    const u32 cameras = camera_count();
    if (!run || !gpu_ok(gpu_device_create(&gpu.device, &gpu.context)) || !cameras ||
        !(gpu_stream_encoder_codecs(gpu.device) & gpu_stream_codec_bit(GpuStreamCodec::h264))) {
        test_write_line("skipped: no GLES device, no camera or no H.264 encoder");
        test_process_exit(77);
    }
    test_write_metric("cameras ", cameras);
    CaptureTarget target{};
    CameraCapture* camera = camera_start({&target, gpu.device, CameraFacing::back}, {run, on_extent, on_camera_ended});
    if (!camera || run->camera_ended || !run->width) {
        test_write_line("skipped: the camera service refused this process");
        test_process_exit(77);
    }
    test_write_metric("camera width ", run->width);
    test_write_metric("camera height ", run->height);
    const GpuStreamEncoderSettings settings{run->width, run->height, 30, 2'000'000};
    GpuStreamEncoderOptions options{gpu.device, GpuStreamCodec::h264, settings, {run, on_unit, on_encoder_ended}};
    options.target = &target;
    GpuStreamEncoder* encoder = gpu_stream_encoder_create(options);
    check(encoder != nullptr, "camera: the encoder starts on the camera's extent");
    check(gpu_ok(gpu_texture_create(gpu.device,
                                    {kMaximumWidth, kMaximumHeight, GpuFormat::rgba8, GpuUsage::default_,
                                     static_cast<u8>(gpu_bind_srv | gpu_bind_uav)},
                                    nullptr, &gpu.target)) &&
              gpu_ok(gpu_uav_create(gpu.device, gpu.target, &gpu.uav)),
          "camera: a render target");
    // The self-view while the camera draws: after 600 ms (the first exposures settle), a picture every 100 ms is kept
    // as a reference.
    u32 sequence = 0, sequences = 0, previews = 0;
    for (u32 tick = 0; tick < 20; ++tick) {
        thread_sleep(100);
        GpuVideoFrame frame{};
        u32 now = 0;
        if (camera_preview(camera, &frame, &now)) {
            ++previews;
            sequences += now != sequence;
            sequence = now;
            if (tick >= 6 && run->reference_count < kReferences && frame.width == run->width &&
                frame.height == run->height && read(&gpu, frame, run->references[run->reference_count])) {
                if (!run->reference_count++) run->first_judged = unit_count(run) + 1;
            }
            gpu_release(frame.chroma);
            gpu_release(frame.luma);
            gpu_release(frame.texture);
        }
    }
    const u8 quarters = camera_orientation(camera);
    test_write_metric("orientation quarters ", quarters);
    check(quarters < 4, "orientation: a quarter-turn count");
    check(previews >= 15 && sequences >= 10 && run->reference_count >= 6,
          "self-view: new pictures at the camera's extent keep coming");
    const u32 before_switch = unit_count(run);
    check(before_switch >= 20 && run->unit[0].keyframe, "camera: units keep coming, the first a keyframe");
    // Zoom: where the camera offers it, a factor past the range is held to its top and the camera draws on; else a
    // zoom is refused and the factor stays 1.
    const CameraZoom zoom = camera_zoom(camera);
    test_write_metric("zoom: top tenths ", static_cast<u32>(zoom.max * 10));
    if (zoom.max > zoom.min) {
        const u32 before_zoom = unit_count(run);
        const bool zoomed = camera_set_zoom(camera, zoom.max * 2) && camera_zoom(camera).ratio == zoom.max;
        thread_sleep(500);
        check(zoom.min > 0 && zoom.min <= 1 && zoom.ratio == 1 && zoomed && unit_count(run) >= before_zoom + 5 &&
                  camera_set_zoom(camera, 1),
              "zoom: a factor past the range is held to its top, and the camera draws on");
    } else check(zoom.ratio == 1 && !camera_set_zoom(camera, 2), "zoom: a camera without zoom refuses one");
    if (cameras > 1) {
        const bool switched = camera_switch(camera);
        thread_sleep(1500);
        check(switched && camera_facing(camera) == CameraFacing::front && !run->camera_ended &&
                  unit_count(run) >= before_switch + 15 && camera_zoom(camera).ratio == 1,
              "switch: the front camera draws on into the same encoder, at 1x");
        test_write_metric("switch: units after ", unit_count(run) - before_switch);
    }
    gpu_stream_encoder_destroy(encoder);
    camera_stop(camera);
    check(!run->camera_ended && !run->encoder_ended && !run->too_large, "camera: no end and no oversized unit");
    test_write_metric("units ", run->produced);

    const u32 back = before_switch < run->units ? before_switch : run->units;
    Decode d{&gpu, run, 0, 0, 0, kPsnrExactDb, {}};
    GpuStreamDecoder* decoder =
        gpu_stream_decoder_create({gpu.device, 0x7001, {&d, on_frame, on_keyframe}, GpuStreamCodec::h264});
    check(decoder != nullptr, "decoder: the stream decoder takes the camera's units");
    for (u32 i = 0; decoder && i < back; ++i)
        if (test_stream_push_picture(decoder, &d.latest, {run->unit[i].data, run->unit[i].bytes},
                                     run->unit[i].rtp_timestamp))
            judge(&d);
    gpu_stream_decoder_destroy(decoder);
    test_stream_picture_release(&d.latest);
    test_write_metric("decoder: pictures ", d.pictures);
    test_write_metric("decoder: worst PSNR against the self-view (centi-dB) ", static_cast<u64>(d.worst_db * 100));
    // A decoder that once waited out its 100 ms keeps one more picture in flight: the last unit's may stay inside.
    check(d.pictures + 1 >= back && !d.failures, "decoder: every unit decodes at the camera's extent");
    check(!d.below_floor && d.pictures > run->first_judged + 10,
          "decoder: every picture after the first self-view one is the camera's at 30 dB or better");
    video_frame_gpu_release(&gpu.converter);
    gpu_release(gpu.uav);
    gpu_release(gpu.target);
    gpu_device_destroy(&gpu.device, &gpu.context);
    pages_release(run, sizeof(Run));
    test_exit(g_failures, "maicord_camera_android");
}
