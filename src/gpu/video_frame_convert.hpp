#pragma once

#include "maicord/render/media/video_frame_gpu.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/media/video/yuv_convert_common.hpp"

// The part of video_frame_gpu_present that Direct3D 11 and OpenGL ES share: the constants of video_frame.hlsl and
// its compute pass. Each backend validates the frame first.

namespace maicord {

struct VideoConstants {
    u32 crop_x, crop_y, width, height, x, y;
    float y_scale, bias, red_cr, green_cb, green_cr, blue_cb; // for samples and output in 0..1
    u32 step, visible_width, visible_height, rotation;
    u32 lanes, unused[3];
};
static_assert(sizeof(VideoConstants) == 80);

// Not inline, as each backend's own copy was: the Linux build inlines only functions with the inline hint.
static GpuStatus video_frame_resources(VideoFrameGpu* gpu, GpuDevice* device) noexcept {
    GpuStatus status = kGpuOk;
    if (!gpu->shader) status = gpu_compute_shader_create(device, ShaderId::video_frame, &gpu->shader);
    if (gpu_ok(status) && !gpu->constants)
        status = gpu_buffer_create(device, {sizeof(VideoConstants), GpuUsage::dynamic, gpu_bind_constant, false}, nullptr,
                                   &gpu->constants);
    return status;
}

// The caller holds the context; video_frame_resources made the shader and the constants.
__forceinline GpuStatus video_frame_convert(VideoFrameGpu* gpu, GpuContext1* context, const GpuVideoFrame& frame,
                                            GpuUav* destination, u32 x, u32 y, u32 step) noexcept {
    GpuStatus status = kGpuOk;
    void* mapped = gpu_map(context, gpu->constants, GpuMap::discard, &status);
    if (!mapped) return gpu_ok(status) ? kGpuFail : status;
    const u32 lanes = video_frame_gpu_lanes(step);
    const YuvRgbCoefficients c = yuv_rgb_coefficients(frame.bt709, frame.full_range);
    const VideoConstants constants{frame.crop_x, frame.crop_y, gpu_video_frame_reduced(frame.width, step),
                                   gpu_video_frame_reduced(frame.height, step), x, y,
                                   c.y_scale / 256.0f, -c.y_offset * c.y_scale / 65280.0f, c.red_cr / 256.0f,
                                   -c.green_cb / 256.0f, -c.green_cr / 256.0f, c.blue_cb / 256.0f,
                                   step, frame.width, frame.height, frame.rotation, lanes, {}};
    copy_bytes(mapped, &constants, sizeof(constants));
    gpu_unmap(context, gpu->constants);
    GpuSrv* inputs[]{frame.luma, frame.chroma};
    // The atlas can still be bound by the preceding draw. Unbind it before
    // using the UAV; leave all compute bindings clean for the next render pass.
    GpuSrv* empty[3]{};
    gpu_set_srvs(context, GpuStage::pixel, 0, 3, empty);
    gpu_set_render_target(context, nullptr);
    gpu_set_shader(context, gpu->shader);
    gpu_set_constants(context, GpuStage::compute, 0, 1, &gpu->constants);
    gpu_set_srvs(context, GpuStage::compute, 0, 2, inputs);
    gpu_set_uavs(context, 0, 1, &destination);
    // The written extent is the rotated one.
    const u32 output_width = gpu_video_frame_output_width(frame, step);
    const u32 output_height = gpu_video_frame_output_height(frame, step);
    if (lanes > 1)
        gpu_dispatch(context, (output_width + 64u / lanes - 1u) / (64u / lanes), output_height, 1);
    else gpu_dispatch(context, (output_width + 7u) / 8u, (output_height + 7u) / 8u, 1);
    gpu_set_srvs(context, GpuStage::compute, 0, 2, empty);
    GpuUav* no_uav = nullptr;
    gpu_set_uavs(context, 0, 1, &no_uav);
    GpuBuffer* no_buffer = nullptr;
    gpu_set_constants(context, GpuStage::compute, 0, 1, &no_buffer);
    gpu_set_shader(context, static_cast<GpuComputeShader*>(nullptr));
    ++gpu->frames;
    return kGpuOk;
}

} // namespace maicord
