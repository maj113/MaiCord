#pragma once

#include "maicord/core/base.hpp"
#include "maicord/sys/d3d11.hpp"

namespace maicord {

struct GpuVideoFrame;
struct H264GpuDecoder;
struct H264OutputQueue;
struct Mp4DecodedFrame;
struct VideoDisplayExtent;

inline constexpr u32 kGpuDecoderSurfaceCapacity = 32;

// Shader-readable NV12 decoder output array for the attachment and live
// stream decoders: every slice has R8/R8G8 single-slice plane views, so the
// renderer converts a decoded picture in place.
struct GpuDecoderSurfaces {
    ID3D11Texture2D* texture;
    ID3D11VideoDecoderOutputView* views[kGpuDecoderSurfaceCapacity];
    ID3D11ShaderResourceView* luma[kGpuDecoderSurfaceCapacity];
    ID3D11ShaderResourceView* chroma[kGpuDecoderSurfaceCapacity];
    u8 count;
};

// Status values of a decoder that is still busy with earlier work.
inline bool gpu_decoder_busy(HRESULT status) noexcept {
    return status == E_PENDING || status == static_cast<HRESULT>(0x8876021C) || // D3DERR_WASSTILLDRAWING
           status == DXGI_ERROR_WAS_STILL_DRAWING;
}

// The DXVA side of the H.264 and HEVC movie decoders: the video interfaces of the immediate context, the decoder, its
// surfaces and the fence the waits use (made on the first wait). gpu_movie_decoder_release frees every member.
struct GpuMovieDecoder {
    ID3D11VideoDevice* device;
    ID3D11VideoContext* context;
    ID3D11Multithread* guard;
    ID3D11VideoDecoder* decoder;
    GpuDecoderSurfaces surfaces;
    ID3D11DeviceContext4* fence_context;
    ID3D11Fence* fence;
    HANDLE wake;
    u64 signal;
    u32 feedback;
};

// Hardware decode requires shader-readable NV12 decoder output. Without it the
// decoders fail with DXGI_ERROR_UNSUPPORTED, as on a GPU without the codec.
bool gpu_decoder_surfaces_supported(ID3D11Device* device) noexcept;
// Opens the decoder of description (bitstream_raw as gpu_decoder_select_config) on the device's immediate context with
// surfaces of surface_width x surface_height: `surfaces` of them, or the driver's minimum when that is more.
// kVideoDecoderMissing when the GPU has no such decoder or no shader-readable NV12 output. The caller releases the
// movie decoder after a failure too.
HRESULT gpu_movie_decoder_open(GpuMovieDecoder* movie, ID3D11Device* device,
                               const D3D11_VIDEO_DECODER_DESC& description, u8 bitstream_raw, u32 surface_width,
                               u32 surface_height, u32 surfaces) noexcept;
void gpu_movie_decoder_release(GpuMovieDecoder* movie) noexcept;
// Signals the fence on the immediate context (entered through the guard) and waits up to timeout_ms (1 to 16) for the
// submitted decode work. False without a decoder or for another timeout; a failure is handle->status.
bool gpu_movie_decoder_wait(H264GpuDecoder* handle, GpuMovieDecoder* movie, u32 timeout_ms) noexcept;
// The decoder of description with the first configuration gpu_decoder_select_config finds and its output array of
// width x height: `surfaces_wanted` surfaces, or the driver's minimum when that is more. Every slice gets a decoder
// output view and single-slice plane views, so the renderer converts a decoded picture in place. A refused array is
// DXGI_ERROR_UNSUPPORTED. The caller releases the decoder and the surfaces after a failure too.
HRESULT gpu_decoder_create(ID3D11Device* device, ID3D11VideoDevice* video, const D3D11_VIDEO_DECODER_DESC& description,
                           u8 bitstream_raw, u32 width, u32 height, u32 surfaces_wanted, ID3D11VideoDecoder** decoder,
                           GpuDecoderSurfaces* surfaces) noexcept;
void gpu_decoder_surfaces_release(GpuDecoderSurfaces* surfaces) noexcept;
// First decoder configuration for description that uses bitstream_raw (H.264 short slices 2, HEVC and AV1 1)
// without encryption; DXGI_ERROR_UNSUPPORTED when the driver offers none.
HRESULT gpu_decoder_select_config(ID3D11VideoDevice* video, const D3D11_VIDEO_DECODER_DESC& description,
                                  u8 bitstream_raw, D3D11_VIDEO_DECODER_CONFIG* selected) noexcept;
// Copies bytes into the driver's mapped decoder buffer of the given type and describes it for
// SubmitDecoderBuffers (BufferType and DataSize: the caller zeroes the other fields); E_OUTOFMEMORY when
// the driver's buffer is smaller.
HRESULT gpu_decoder_upload_buffer(ID3D11VideoContext* context, ID3D11VideoDecoder* decoder,
                                  D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void* data, u32 bytes,
                                  D3D11_VIDEO_DECODER_BUFFER_DESC* description) noexcept;
// The next decoded picture in display order, leased until the caller's next read: points *frame
// (the decoder's GpuVideoFrame) at its surface and reports the sizes and times; Mp4DecodeError::sample
// when the queue is empty.
Mp4DecodedFrame gpu_decoder_output_frame(H264OutputQueue* output, GpuVideoFrame* frame,
                                         const GpuDecoderSurfaces& surfaces,
                                         const VideoDisplayExtent& display) noexcept;

} // namespace maicord
