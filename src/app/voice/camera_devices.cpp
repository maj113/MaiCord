#include "maicord/app/voice/camera_devices.hpp"

#if defined(MAICORD_CAMERA_SEND)
#include "maicord/core/log_event.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/gpu/api.hpp"

namespace maicord {
namespace {

CameraDevices& of(void* context) noexcept { return *static_cast<CameraDevices*>(context); }

void wake(CameraDevices& d) noexcept {
    AcquireSRWLockShared(d.lock.native());
    void (*call)(void*) noexcept = d.wake;
    void* context = d.wake_context;
    ReleaseSRWLockShared(d.lock.native());
    if (call) call(context);
}

// Camera threads.
void on_extent(void* context, u32 width, u32 height) noexcept {
    auto& d = of(context);
    AcquireSRWLockExclusive(d.lock.native());
    d.width = width;
    d.height = height;
    ReleaseSRWLockExclusive(d.lock.native());
    LogEvent("camera_extent").field("width", width).field("height", height).write(LogLevel::info, "voice");
    wake(d);
}
void on_ended(void* context, CaptureEnd reason) noexcept {
    auto& d = of(context);
    AcquireSRWLockExclusive(d.lock.native());
    d.ended = true;
    d.width = d.height = 0;
    ReleaseSRWLockExclusive(d.lock.native());
    LogEvent("camera_ended").field("reason", static_cast<u32>(reason)).write(LogLevel::info, "voice");
    wake(d);
}
// Encoder thread.
void on_unit(void* context, const GpuStreamAccessUnit& unit) noexcept {
    camera_send_unit(of(context).send, unit);
}
void on_encoder_ended(void* context, GpuStreamEncoderEnd) noexcept {
    on_ended(context, CaptureEnd::failed);
}

// The worker, through kCameraDevicesProducer.
u32 camera_producer_encodable(void* context) noexcept {
    auto& d = of(context);
    AcquireSRWLockShared(d.lock.native());
    const u32 known = d.encodable;
    GpuDevice* device = d.device;
    ReleaseSRWLockShared(d.lock.native());
    if (known || !device) return known & 0x7FFFFFFFu;
    const u32 codecs = camera_count() ? gpu_stream_encoder_codecs(device) : 0;
    AcquireSRWLockExclusive(d.lock.native());
    if (d.device == device) d.encodable = codecs | 0x80000000u;
    ReleaseSRWLockExclusive(d.lock.native());
    return codecs;
}

bool camera_producer_extent(void* context, u32* width, u32* height) noexcept {
    auto& d = of(context);
    AcquireSRWLockShared(d.lock.native());
    *width = d.width;
    *height = d.height;
    const bool on = d.camera && !d.ended && d.width && d.height;
    ReleaseSRWLockShared(d.lock.native());
    return on;
}

bool camera_producer_encoder(void* context, CameraSend* send, GpuStreamCodec codec,
                             const GpuStreamEncoderSettings& settings) noexcept {
    auto& d = of(context);
    AcquireSRWLockExclusive(d.lock.native());
    d.send = send;
    GpuStreamEncoderOptions options{d.device, codec, settings, {&d, on_unit, on_encoder_ended}};
#if defined(__ANDROID__)
    options.target = &d.target; // the camera draws into the encoder's window
#endif
    d.encoder = d.device ? gpu_stream_encoder_create(options) : nullptr;
    const bool ok = d.encoder != nullptr;
    ReleaseSRWLockExclusive(d.lock.native());
    return ok;
}

void camera_producer_encoder_stop(void* context) noexcept {
    auto& d = of(context);
    AcquireSRWLockExclusive(d.lock.native());
    GpuStreamEncoder* encoder = d.encoder;
    d.encoder = nullptr;
    ReleaseSRWLockExclusive(d.lock.native());
    if (encoder) {
        const GpuStreamEncoderStats stats = gpu_stream_encoder_stats(encoder);
        LogEvent("camera_encoder_stopped").field("units", stats.encoded).field("keyframes", stats.keyframes)
            .write(LogLevel::info, "voice");
    }
    gpu_stream_encoder_destroy(encoder);
}

void camera_producer_bitrate(void* context, u32 bits_per_second) noexcept {
    auto& d = of(context);
    AcquireSRWLockShared(d.lock.native());
    if (d.encoder) gpu_stream_encoder_set_bitrate(d.encoder, bits_per_second);
    ReleaseSRWLockShared(d.lock.native());
}

void camera_producer_keyframe(void* context) noexcept {
    auto& d = of(context);
    AcquireSRWLockShared(d.lock.native());
    if (d.encoder) gpu_stream_encoder_request_keyframe(d.encoder);
    ReleaseSRWLockShared(d.lock.native());
}

u8 camera_producer_orientation(void* context) noexcept {
    auto& d = of(context);
    AcquireSRWLockShared(d.lock.native());
    const u8 quarters = d.camera ? camera_orientation(d.camera) : 0;
    ReleaseSRWLockShared(d.lock.native());
    return quarters;
}

void bind(void* context, void (*call)(void*) noexcept, void* wake_context) noexcept {
    auto& d = of(context);
    AcquireSRWLockExclusive(d.lock.native());
    d.wake = call;
    d.wake_context = wake_context;
    ReleaseSRWLockExclusive(d.lock.native());
}

}

const CameraProducer kCameraDevicesProducer{camera_producer_encodable, camera_producer_extent, camera_producer_encoder,
                                            camera_producer_encoder_stop, camera_producer_bitrate,
                                            camera_producer_keyframe, camera_producer_orientation, bind};

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
void camera_devices_set_device(CameraDevices* devices, GpuDevice* device) noexcept {
    if (device) gpu_retain(device);
    AcquireSRWLockExclusive(devices->lock.native());
    GpuDevice* previous = devices->device;
    devices->device = device;
    devices->encodable = 0;
    ReleaseSRWLockExclusive(devices->lock.native());
    if (previous) gpu_release(previous);
}

bool camera_devices_available(CameraDevices* devices) noexcept {
    return (camera_producer_encodable(devices) & gpu_stream_codec_bit(GpuStreamCodec::h264)) != 0;
}

bool camera_devices_on(CameraDevices* devices) noexcept {
    AcquireSRWLockShared(devices->lock.native());
    const bool on = devices->camera && !devices->ended;
    ReleaseSRWLockShared(devices->lock.native());
    return on;
}

bool camera_devices_start(CameraDevices* devices, CameraFacing facing) noexcept {
    auto& d = *devices;
    camera_devices_stop(devices);
    AcquireSRWLockShared(d.lock.native());
    GpuDevice* device = d.device;
    ReleaseSRWLockShared(d.lock.native());
    if (!device || !camera_devices_available(devices)) return false;
    // camera_start may report the extent before it returns: the record exists first.
    AcquireSRWLockExclusive(d.lock.native());
    d.ended = false;
    d.width = d.height = 0;
    ReleaseSRWLockExclusive(d.lock.native());
    CameraCapture* camera = camera_start({&d.target, device, facing}, {&d, on_extent, on_ended});
    AcquireSRWLockExclusive(d.lock.native());
    d.camera = camera;
    ReleaseSRWLockExclusive(d.lock.native());
    wake(d);
    return camera != nullptr;
}

void camera_devices_stop(CameraDevices* devices) noexcept {
    auto& d = *devices;
    AcquireSRWLockExclusive(d.lock.native());
    CameraCapture* camera = d.camera;
    d.camera = nullptr;
    d.width = d.height = 0;
    ReleaseSRWLockExclusive(d.lock.native());
    if (!camera) return;
    camera_stop(camera); // its callbacks take the lock: never under it
    wake(d);
}

bool camera_devices_switch(CameraDevices* devices) noexcept {
    AcquireSRWLockShared(devices->lock.native());
    CameraCapture* camera = devices->ended ? nullptr : devices->camera;
    ReleaseSRWLockShared(devices->lock.native());
    return camera && camera_switch(camera);
}

CameraZoom camera_devices_zoom(CameraDevices* devices, float ratio) noexcept {
    AcquireSRWLockShared(devices->lock.native());
    CameraCapture* camera = devices->ended ? nullptr : devices->camera;
    ReleaseSRWLockShared(devices->lock.native());
    if (!camera) return {1, 1, 1};
    if (ratio > 0) camera_set_zoom(camera, ratio);
    return camera_zoom(camera);
}

void camera_devices_release(CameraDevices* devices) noexcept {
    camera_devices_stop(devices);
    camera_producer_encoder_stop(devices);
    bind(devices, nullptr, nullptr);
    camera_devices_set_device(devices, nullptr);
}
#pragma clang attribute pop

bool camera_devices_preview(CameraDevices* devices, GpuVideoFrame* frame, u32* sequence) noexcept {
    AcquireSRWLockShared(devices->lock.native());
    const bool ok = devices->camera && !devices->ended && camera_preview(devices->camera, frame, sequence);
    ReleaseSRWLockShared(devices->lock.native());
    return ok;
}

}
#endif
