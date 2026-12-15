#pragma once

// The backend-neutral GPU vocabulary: handle types, GpuStatus and gpu_release from the build's backend, plus the
// status test, the capability record every backend fills and the description a surface is made from.

#include "maicord/gpu/backend.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord {

constexpr bool gpu_ok(GpuStatus status) noexcept { return status >= 0; }

// What the device can do, read-only after device creation. Callers branch on this, never on the backend.
struct GpuCaps {
    u32 max_texture_size;
    u32 max_uniform_block_bytes;
    u32 max_compute_invocations; // per group
    u32 max_shared_bytes;        // per group
    bool float_render_targets;   // RGBA16F and RGBA32F render targets
    bool half_render_targets;    // RGBA16F render targets
    bool float_linear;           // linear filtering of RGBA32F
    bool timer_query;
    bool map_no_overwrite_on_srv;
    bool dmabuf_import;
    bool buffer_age;
#if !defined(_WIN32)
    // A second fragment output for the blend (OpenGL ES: GL_EXT_blend_func_extended, which most Mali and PowerVR
    // drivers lack). Direct3D 11 always has it.
    bool dual_source_blend;
#endif
};

struct GpuSurfaceDesc {
    NativeWindow window; // the window's native handle: an HWND, or the wl_surface* of the Wayland backend
    u32 width, height;   // the buffer size in pixels
    u32 dpi;
};

} // namespace maicord
