#pragma once

namespace maicord::gles {

// The hooks of gpu_retain and gpu_release (resources.cpp, sync.cpp) for the handles of the decoded-picture planes
// (video_planes.cpp), which live in their own pool, count atomically and touch no GL state. Each returns true when
// `object` (a GpuTexture* or GpuSrv*) is one of them and has been handled.
bool video_plane_retain(const void* object) noexcept;
bool video_plane_release(const void* object) noexcept;

// Renderer thread: creates a plane's GL texture and uploads the pixels the decoder published since the last call.
// False when the plane cannot be made current (no dma-buf support, a GL error).
bool video_plane_realize(const void* object) noexcept;

#if !defined(__ANDROID__)
// True for a plane imported from a dma-buf (a texture or a view of it): the decoder's memory, which its next picture
// may overwrite once the caller hands the picture back.
bool video_plane_dmabuf(const void* object) noexcept;
#endif

#if defined(__ANDROID__)
// True for a plane of gpu_video_plane_import_hardware_buffer (a texture or a view of it): its GL texture is on
// GL_TEXTURE_EXTERNAL_OES.
bool video_plane_external(const void* object) noexcept;
// Renderer thread, after the commands that read an external plane: the read waits for the frame's fence, which
// replaces the plane's previous one once the frame submits it (video_planes_publish_reads) until the decoder takes it
// (gpu_video_plane_take_read_fence).
void video_plane_mark_read(const void* object) noexcept;
// Renderer thread, at the frame's submit: the frame's fence (a sync file descriptor the caller keeps; -1: this makes
// one, which flushes) goes to the planes the frame read. Nothing to do without reads, so a frame without video pays
// one compare.
void video_planes_publish_reads(i32 fence) noexcept;

// The window buffers of the surface's own presentation (surface.cpp), through the same EGL image and sync entry points:
// supported with EGL_ANDROID_get_native_client_buffer and EGL_ANDROID_native_fence_sync.
bool window_buffers_supported(GpuDevice& device) noexcept;
// The EGLImage of a hardware buffer (null on failure) and its release; image_texture_storage makes it the storage of
// the GL_TEXTURE_2D texture bound now.
void* hardware_buffer_image(GpuDevice& device, void* buffer) noexcept;
void hardware_buffer_image_release(GpuDevice& device, void* image) noexcept;
void image_texture_storage(void* image) noexcept;
// Flushes the commands so far and returns the sync file descriptor that signals when they are done (-1 on failure).
i32 submit_fence() noexcept;
#endif

// gpu_device_destroy: frees every plane (the EGLImages need the display) and forgets what was resolved.
void video_planes_shutdown() noexcept;

} // namespace maicord::gles
