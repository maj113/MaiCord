#pragma once

#include "maicord/core/memory.hpp"
#include "maicord/gpu/surface.hpp"

namespace maicord {

// Waits for the GPU and copies the rows of `box` of `source`, as its format, to `destination`, `pitch` bytes (whole
// texels) apart.
inline GpuStatus test_readback(GpuDevice* device, GpuContext* context, GpuTexture* source, const GpuBox& box,
                               void* destination, u32 pitch) noexcept {
#if defined(_WIN32)
    D3D11_TEXTURE2D_DESC description;
    source->GetDesc(&description);
    const GpuFormat format = gpu_d3d11::gpu_format(description.Format);
#else
    const GpuFormat format = GpuFormat::rgba8; // OpenGL ES reads back as the source's own format whatever this says
#endif
    GpuReadback readback;
    const GpuStatus status = gpu_readback_map(device, context, source, format, box, &readback);
    if (!gpu_ok(status)) return status;
    const u32 row_bytes = (box.right - box.left) * gpu_texel_bytes(readback.format);
    for (u32 row = 0; row < box.bottom - box.top; ++row)
        copy_bytes(static_cast<u8*>(destination) + usize{row} * pitch,
                   static_cast<const u8*>(readback.data) + usize{row} * readback.pitch, row_bytes);
    gpu_readback_unmap(context, &readback);
    return status;
}

} // namespace maicord
