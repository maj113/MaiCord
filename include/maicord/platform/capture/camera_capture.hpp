#pragma once

// Camera capture for the call's camera video. A camera draws straight into the camera encoder's input window
// (capture_target.hpp, as a shared screen does) and into a second output, the self-view the call view shows: no picture
// passes through the client. Pictures keep the sensor's orientation; camera_orientation says how a viewer turns them
// upright (the RTP video orientation extension carries it).
//
// Android: Camera2 (libcamera2ndk), 1280x720 at the record template's 30 fps (640x480 on a camera without 720p), the
// CAMERA permission asked for at the first use. Other systems have no camera source yet: camera_count() is 0.

#include "maicord/media/video/gpu_video_frame.hpp"
#include "maicord/platform/capture/capture_target.hpp"
#include "maicord/platform/capture/screen_capture.hpp"

namespace maicord {

enum class CameraFacing : u8 { front, back };

// Callbacks run on the camera's threads (Android: the camera service's, or the main thread for the permission).
struct CameraSink {
    void* context;
    // The extent the camera draws at, at the start and after a switch: the stream fits its encoded extent to it.
    void (*extent)(void* context, u32 width, u32 height) noexcept;
    // The last call: denied (the permission was refused), closed (another app took the camera), unsupported (no
    // camera), failed (the camera stopped working). Never after camera_stop.
    void (*ended)(void* context, CaptureEnd reason) noexcept;
    // Scan QR Code: when set, the camera also draws into a CPU-read picture reader (1280x720 where the camera gives
    // that, else 640x480) and hands each picture's luma plane to it on the reader's own thread, one at a time: pictures
    // that come meanwhile are dropped. The session then uses the preview template (continuous autofocus for stills).
    void (*luma)(void* context, const u8* pixels, u32 width, u32 height, u32 stride) noexcept;
};

struct CameraOptions {
    CaptureTarget* target; // where the camera encoder publishes its input window
    GpuDevice* device;     // the renderer's, for the self-view
    CameraFacing facing;
};

struct CameraCapture;
// The cameras the device has (0: none, or none this system can use).
u32 camera_count() noexcept;
// Null when nothing could start; otherwise every outcome reaches `ended`.
CameraCapture* camera_start(const CameraOptions& options, const CameraSink& sink) noexcept;
// No callback runs after it returns.
void camera_stop(CameraCapture* camera) noexcept;
// To the other facing camera, at its own 1x zoom; false when the device has no other.
bool camera_switch(CameraCapture* camera) noexcept;
CameraFacing camera_facing(const CameraCapture* camera) noexcept;
// The zoom the open camera offers (Android 11 and later: Camera2's CONTROL_ZOOM_RATIO_RANGE), as factors of its own
// picture, and the one in use; {1, 1, 1} without zoom or before it opens.
struct CameraZoom {
    float min, max, ratio;
};
// Any thread.
CameraZoom camera_zoom(CameraCapture* camera) noexcept;
// Any thread: the zoom (CONTROL_ZOOM_RATIO), clamped to the range; kept until a switch. False without zoom.
bool camera_set_zoom(CameraCapture* camera, float ratio) noexcept;
// Any thread: the clockwise quarter turns that make the pictures upright now (the sensor's mounting and the device's
// rotation), as the RTP video orientation byte's rotation bits (urn:3gpp:video-orientation, as libwebrtc writes it).
u8 camera_orientation(CameraCapture* camera) noexcept;
// The renderer's thread: the newest self-view picture (rotated upright), its texture and both plane views each carrying
// one reference the caller releases; the picture is not written again until the next call. False before the first.
// *sequence changes with every new picture.
bool camera_preview(CameraCapture* camera, GpuVideoFrame* frame, u32* sequence) noexcept;

#if defined(__ANDROID__)
// The activity's onRequestPermissionsResult for the camera (request code 3, dispatched by src/app/android/adapter.cpp).
void camera_android_permission_answered() noexcept;
#endif

} // namespace maicord
