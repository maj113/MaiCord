#include "../video_frame_convert.hpp"

#include "maicord/gpu/video_planes.hpp"
#include "gpu/gles/internal.hpp"
#include "gpu/gles/video_planes_internal.hpp"

// The OpenGL ES conversion of a decoder's picture: the luma and chroma planes a decoder published (planes of
// maicord/gpu/video_planes.hpp, from a dma-buf or from CPU memory) are made GL textures here, on the renderer's
// thread, and the same compute shader as Direct3D 11's turns them into RGB. On Android the picture is one plane, a
// hardware buffer sampled as an external texture (the pack's video_frame is the shader's EXTERNAL_IMAGE form there).

namespace maicord {

GpuStatus video_frame_gpu_present(VideoFrameGpu* gpu, GpuDevice* device, GpuContext1* context,
                                  const GpuVideoFrame& frame, GpuUav* destination, u32 x, u32 y, u32 step) noexcept {
    // The planes are the decoder's: a luma plane (the frame's texture) and a chroma plane of half its extent.
    if (!frame.luma || !frame.chroma || frame.rotation > 3) return kGpuInvalidArgument;
    const GpuTexture* luma = frame.luma->texture;
#if defined(__ANDROID__)
    // Both views are the one plane of the picture's hardware buffer; the driver converts its YUV when it is sampled.
    if (frame.luma->kind != GpuViewKind::texture || !luma || luma != frame.texture ||
        !gles::video_plane_external(luma) || !gpu_video_frame_geometry_valid(frame, luma->width, luma->height))
        return kGpuInvalidArgument;
#else
    const GpuTexture* chroma = frame.chroma->texture;
    // 8-bit planes (NV12) or 16-bit ones (P010: the sample is the 10-bit value in the top bits, which the shader's
    // 8-bit reading of a normalised sample turns into the nearest 8-bit level).
    if (frame.luma->kind != GpuViewKind::texture || frame.chroma->kind != GpuViewKind::texture || !luma || !chroma ||
        luma != frame.texture || !gpu_video_plane_owns(frame.texture) || !gpu_video_plane_owns(chroma) ||
        !((luma->format == GpuFormat::r8 && chroma->format == GpuFormat::rg8) ||
          (luma->format == GpuFormat::r16 && chroma->format == GpuFormat::rg16)) ||
        chroma->width != luma->width / 2 || chroma->height != luma->height / 2 ||
        !gpu_video_frame_geometry_valid(frame, luma->width, luma->height))
        return kGpuInvalidArgument;
#endif
    const GpuStatus status = video_frame_resources(gpu, device);
    if (!gpu_ok(status)) return status;
    gpu_video_planes_reap(device);
#if defined(__ANDROID__)
    if (!gles::video_plane_realize(frame.luma)) return kGpuFail;
    // The external target of unit 0, where the shader's sampler reads; the manifest's 2D binding of the unit is
    // given no view, so the state tracker binds 0 to the unit's 2D target beside it.
    constexpr gl::Enum kTextureExternal = 0x8D65; // GL_TEXTURE_EXTERNAL_OES
    device->gl.glActiveTexture(gl::kTexture0);
    device->gl.glBindTexture(kTextureExternal, luma->name);
    GpuVideoFrame external = frame;
    external.luma = external.chroma = nullptr;
    const GpuStatus converted = video_frame_convert(gpu, context, external, destination, x, y, step);
    // The decoder gives the buffer back to the codec behind this read's fence, not before.
    if (gpu_ok(converted)) gles::video_plane_mark_read(luma);
    return converted;
#else
    if (!gles::video_plane_realize(frame.luma) || !gles::video_plane_realize(frame.chroma)) return kGpuFail;
    const GpuStatus converted = video_frame_convert(gpu, context, frame, destination, x, y, step);
    // A dma-buf picture goes back to its decoder right after this call, and the decoder's next picture may go into the
    // same surface at once. The driver orders the decoder's work and GL's by the dma-buf's implicit fences, in the order
    // the work is submitted, so the read is submitted here: left in the context until the frame's swap, it would run
    // after that decode and convert the later picture.
    if (gpu_ok(converted) && gles::video_plane_dmabuf(luma)) device->gl.glFlush();
    return converted;
#endif
}

void video_frame_gpu_release(VideoFrameGpu* gpu) noexcept {
    gpu_release(gpu->shader);
    gpu_release(gpu->constants);
    reset_value<VideoFrameGpu>(gpu);
}

} // namespace maicord
