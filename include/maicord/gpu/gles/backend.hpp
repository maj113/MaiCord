#pragma once

// The OpenGL ES GPU backend's vocabulary. Handles are opaque types the backend defines (slab entries holding a GL
// name and the metadata the D3D11 object carried); shared code only passes pointers to them.

#include "maicord/core/base.hpp"

namespace maicord {

// Zero or positive: success. Negative: failure, with the D3D11 error values where one maps.
using GpuStatus = i32;

struct GpuDevice;
struct GpuContext;
// ClearView and fence signalling live on GpuContext here.
using GpuContext1 = GpuContext;
using GpuContext4 = GpuContext;

struct GpuBuffer;
struct GpuTexture;
struct GpuSrv;
struct GpuUav;
struct GpuRtv;

struct GpuVertexShader;
struct GpuPixelShader;
struct GpuComputeShader;
struct GpuInputLayout;
struct GpuSampler;
struct GpuBlend;
struct GpuRaster;
// One texture per page, made at the page's full height when the page is first backed (src/gpu/gles/resources.cpp).
struct GpuPagedTexture;
inline constexpr u32 kGpuPagedTextureMaximumPages = 8;
// A page is backed whole: there is no smaller unit.
constexpr u16 gpu_paged_commit_rows(u32) noexcept { return 0; }
// Each page is its own texture: quads of different page bindings need separate draws.
inline constexpr bool kGpuPagedBindings = true;

struct GpuQuery;
struct GpuFence;
// The caller owns the storage (a zeroed struct), the backend the state behind it.
struct GpuSurface {
    struct GlesSurface* impl;
};

// Call before gpu_device_create: the window system connection surfaces will be created on (wl_display* on Wayland).
// EGL makes the display from it, so a context made without it cannot present to a window.
void gpu_device_set_native_display(void* native_display);
// The window service forwards the compositor's frame callback here (window_set_frame_listener), on the thread of its loop:
// one frame permit, which signals the frame clock's waitable until it is taken (gpu_frame_clock_waitable).
void gpu_surface_frame_callback(GpuSurface* surface);

// What a window surface asks of the window service before each swap: a frame callback on the surface, which the window
// answers through gpu_surface_frame_callback (the frame clock). EGL commits the buffer, so the request has to be made
// first. False refuses the present: the window takes no buffer now (a hidden Wayland window), and the surface drops the
// frame. One hook per process; null removes it, and a surface without one is paced by the caller's watchdog alone.
using GpuFrameRequest = bool (*)() noexcept;
void gpu_surface_set_frame_request(GpuFrameRequest request) noexcept;
#if defined(__ANDROID__)
// The activity's window (an ANativeWindow) the surface presents on, or null when the activity has none (stopped): a
// present without a window drops the frame. Main thread.
GpuStatus gpu_surface_set_window(GpuSurface* surface, void* window);
// Before a frame draws into gpu_surface_target: picks the window buffer it draws into, one the compositor is done
// with. True when the frame must draw everything; else *missed is what the buffer misses besides the last frame's
// damage (frames it was not drawn into), empty when nothing.
bool gpu_surface_begin_frame(GpuSurface* surface, struct GpuRect* missed);
// The bytes of the window buffers the surface made itself (0 when the EGL window surface presents: the window's own
// buffers belong to the compositor).
u64 gpu_surface_window_bytes(const GpuSurface* surface);
// Idle upkeep, on every loop turn: after a spell without frames the window buffers beyond two are released, and the
// driver returns the memory of the textures released since the last spell.
void gpu_surface_trim(GpuSurface* surface, u64 now_ms);
// When gpu_surface_trim next has something to do if no frame comes first (0: nothing to do).
u64 gpu_surface_trim_deadline(const GpuSurface* surface);
// Lets the driver return the memory of the textures released since it last did (one context cycle, 0.1-0.3 ms):
// gpu_surface_trim does it once in each spell without frames, a caller that releases a large set later does it itself.
void gpu_return_released_memory();
// Copies `box` of `source` to (x, y) of `destination` through their framebuffers, converting between their formats
// (R8 takes RGBA8's red; RGBA8 takes R8 as red, 0, 0, 1). Both textures must be renderable.
void gpu_blit_region(GpuContext* context, GpuTexture* destination, u32 x, u32 y, GpuTexture* source,
                     const struct GpuBox& box);
#endif

// Writes `width` x `height` texels from memory (rows `data.pitch` bytes apart, in the texture's format) to (x, y) of
// `destination` (glTexSubImage2D). Write into a small texture and copy from it into a large one that draws sample: a
// driver may copy the whole large texture when a write lands in one the GPU still reads (Adreno 619 did).
GpuStatus gpu_texture_write(GpuContext* context, GpuTexture* destination, u32 x, u32 y, u32 width, u32 height,
                            const struct GpuInitialData& data);

// Frame timing, held by value, zeroed: a pair of GL timestamp queries (GL_EXT_disjoint_timer_query), so the create
// fails where caps.timer_query is false.
struct GpuTimer {
    GpuQuery* query;
};

// Releases the handle and clears it; null is fine. Defined by the backend (src/gpu/gles/resources.cpp, sync.cpp) for
// the resource handles; the device and context go with gpu_device_destroy, so releasing a context (the signalling
// interface, GpuContext4) only clears the handle.
void gpu_release(GpuBuffer*& handle) noexcept;
void gpu_release(GpuTexture*& handle) noexcept;
void gpu_release(GpuSrv*& handle) noexcept;
void gpu_release(GpuUav*& handle) noexcept;
void gpu_release(GpuRtv*& handle) noexcept;
void gpu_release(GpuVertexShader*& handle) noexcept;
void gpu_release(GpuPixelShader*& handle) noexcept;
void gpu_release(GpuComputeShader*& handle) noexcept;
void gpu_release(GpuInputLayout*& handle) noexcept;
void gpu_release(GpuSampler*& handle) noexcept;
void gpu_release(GpuBlend*& handle) noexcept;
void gpu_release(GpuRaster*& handle) noexcept;
void gpu_release(GpuContext*& handle) noexcept;
void gpu_release(GpuQuery*& handle) noexcept;
void gpu_release(GpuFence*& handle) noexcept;

// Takes another reference to a handle several owners share (a decoded frame's texture and views, the device a
// decoder keeps); each owner releases its own with gpu_release. The last release of a texture or view destroys it.
// The device goes with gpu_device_destroy alone, so its references count nothing.
void gpu_retain(GpuTexture* handle) noexcept;
void gpu_retain(GpuSrv* handle) noexcept;
inline void gpu_retain(GpuDevice*) noexcept {}
inline void gpu_release(GpuDevice*& handle) noexcept { handle = nullptr; }

} // namespace maicord
