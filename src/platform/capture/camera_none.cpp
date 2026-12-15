// The camera on systems without a camera source yet (camera_capture.hpp): none, as an absent library reports itself on
// Linux. Only code compiled with MAICORD_CAMERA_SEND (the tests on these systems) asks.
#include "maicord/platform/capture/camera_capture.hpp"

namespace maicord {

u32 camera_count() noexcept { return 0; }

CameraCapture* camera_start(const CameraOptions&, const CameraSink&) noexcept { return nullptr; }

void camera_stop(CameraCapture*) noexcept {}

bool camera_switch(CameraCapture*) noexcept { return false; }

CameraFacing camera_facing(const CameraCapture*) noexcept { return CameraFacing::front; }

CameraZoom camera_zoom(CameraCapture*) noexcept { return {1, 1, 1}; }

bool camera_set_zoom(CameraCapture*, float) noexcept { return false; }

u8 camera_orientation(CameraCapture*) noexcept { return 0; }

bool camera_preview(CameraCapture*, GpuVideoFrame*, u32*) noexcept { return false; }

} // namespace maicord
