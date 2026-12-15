#pragma once

// The call's camera producers (camera_send.hpp's camera_producer_*): the camera (platform/capture/camera_capture.hpp)
// and its encoder (platform/encode/gpu_stream_encoder.hpp), meeting at one capture target, on the renderer's device.
// Owned by the account module, whose UI calls turn the camera on, off or round and read its self-view; the call's
// worker reaches it as CameraSend::producer. MAICORD_CAMERA_SEND only.

#if defined(MAICORD_CAMERA_SEND)
#include "maicord/app/voice/camera_send.hpp"
#include "maicord/platform/capture/camera_capture.hpp"

namespace maicord {

// Zero-initialize.
struct CameraDevices {
    SrwLock lock;            // everything below
    GpuDevice* device;       // referenced: the renderer's
    CameraCapture* camera;   // while the user has it on
    GpuStreamEncoder* encoder;
    CameraSend* send;        // the worker's, whose queue takes the encoder's units
    CaptureTarget target;
    u32 width, height;       // the camera's extent; 0 until it draws
    u32 encodable;           // the device's codecs, with bit 31 once asked
    bool ended;              // the camera ended on its own (refused, taken by another app): it reads as off
    void (*wake)(void* context) noexcept; // the worker's: the camera started or ended
    void* wake_context;
};

// The worker's producer table over a CameraDevices context (camera_send.hpp).
extern const CameraProducer kCameraDevicesProducer;

// Any thread: the renderer's device (null detaches it; a running camera keeps its own reference).
void camera_devices_set_device(CameraDevices* devices, GpuDevice* device) noexcept;
// The UI's thread. Available: the device has a camera and encodes H.264 at least.
bool camera_devices_available(CameraDevices* devices) noexcept;
bool camera_devices_on(CameraDevices* devices) noexcept;
bool camera_devices_start(CameraDevices* devices, CameraFacing facing) noexcept;
void camera_devices_stop(CameraDevices* devices) noexcept;
bool camera_devices_switch(CameraDevices* devices) noexcept;
// The UI's thread: the camera's zoom ({1, 1, 1} while it is off); a ratio above zero zooms to it first.
CameraZoom camera_devices_zoom(CameraDevices* devices, float ratio) noexcept;
// The renderer's thread: the self-view (camera_preview's contract).
bool camera_devices_preview(CameraDevices* devices, GpuVideoFrame* frame, u32* sequence) noexcept;
// After the worker stopped using it (the session ended).
void camera_devices_release(CameraDevices* devices) noexcept;

}
#endif
