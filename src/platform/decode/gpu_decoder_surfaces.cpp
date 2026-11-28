#include "gpu_decoder_surfaces.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/media/video/h264_output_queue.hpp"
#include "maicord/media/video/video_display.hpp"
#include "maicord/platform/decode/mp4_decoder.hpp"
#include "maicord/sys/initguid.hpp"
#include "maicord/sys/dxva.hpp"
// Surface setup, once per stream: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

namespace maicord {

bool gpu_decoder_surfaces_supported(ID3D11Device* device) noexcept {
    constexpr UINT required = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_SHADER_LOAD |
                              D3D11_FORMAT_SUPPORT_DECODER_OUTPUT;
    UINT support = 0;
    return device && SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_NV12, &support)) &&
           (support & required) == required;
}

HRESULT gpu_decoder_select_config(ID3D11VideoDevice* video, const D3D11_VIDEO_DECODER_DESC& description,
                                  u8 bitstream_raw, D3D11_VIDEO_DECODER_CONFIG* selected) noexcept {
    UINT count = 0;
    HRESULT status = video->GetVideoDecoderConfigCount(&description, &count);
    for (UINT i = 0; SUCCEEDED(status) && i < count; ++i) {
        D3D11_VIDEO_DECODER_CONFIG candidate{};
        status = video->GetVideoDecoderConfig(&description, i, &candidate);
        if (SUCCEEDED(status) && candidate.ConfigBitstreamRaw == bitstream_raw &&
            candidate.guidConfigBitstreamEncryption == DXVA_NoEncrypt) {
            *selected = candidate;
            return S_OK;
        }
    }
    return FAILED(status) ? status : DXGI_ERROR_UNSUPPORTED;
}

HRESULT gpu_decoder_upload_buffer(ID3D11VideoContext* context, ID3D11VideoDecoder* decoder,
                                  D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void* data, u32 bytes,
                                  D3D11_VIDEO_DECODER_BUFFER_DESC* description) noexcept {
    UINT capacity = 0;
    void* destination = nullptr;
    HRESULT status = context->GetDecoderBuffer(decoder, type, &capacity, &destination);
    if (FAILED(status))
        return status;
    const bool fits = destination && bytes <= capacity;
    if (fits)
        copy_bytes(destination, data, bytes);
    status = context->ReleaseDecoderBuffer(decoder, type);
    if (!fits)
        return E_OUTOFMEMORY;
    description->BufferType = type;
    description->DataSize = bytes;
    return status;
}

Mp4DecodedFrame gpu_decoder_output_frame(H264OutputQueue* output, GpuVideoFrame* frame,
                                         const GpuDecoderSurfaces& surfaces,
                                         const VideoDisplayExtent& display) noexcept {
    H264Output picture;
    Mp4DecodedFrame decoded{};
    if (!h264_output_pop(output, &picture)) {
        decoded.error = Mp4DecodeError::sample;
        return decoded;
    }
    frame->subresource = picture.surface;
    frame->luma = surfaces.luma[picture.surface];
    frame->chroma = surfaces.chroma[picture.surface];
    decoded.gpu = frame;
    decoded.width = frame->width;
    decoded.height = frame->height;
    decoded.display_width = display.width;
    decoded.display_height = display.height;
    decoded.duration_us = decoded.source_duration_us = picture.duration_us;
    decoded.presentation_time_us = picture.presentation_time_us;
    return decoded;
}

HRESULT gpu_decoder_create(ID3D11Device* device, ID3D11VideoDevice* video, const D3D11_VIDEO_DECODER_DESC& description,
                           u8 bitstream_raw, u32 width, u32 height, u32 surfaces_wanted, ID3D11VideoDecoder** decoder,
                           GpuDecoderSurfaces* surfaces) noexcept {
    D3D11_VIDEO_DECODER_CONFIG selected{};
    HRESULT status = gpu_decoder_select_config(video, description, bitstream_raw, &selected);
    if (SUCCEEDED(status))
        status = video->CreateVideoDecoder(&description, &selected, decoder);
    if (FAILED(status))
        return status;
    const u32 count = maximum<u32>(selected.ConfigMinRenderTargetBuffCount, surfaces_wanted);
    if (count > kGpuDecoderSurfaceCapacity)
        return DXGI_ERROR_UNSUPPORTED;
    D3D11_TEXTURE2D_DESC texture{};
    texture.Width = width;
    texture.Height = height;
    texture.ArraySize = count;
    texture.MipLevels = 1;
    texture.Format = DXGI_FORMAT_NV12;
    texture.SampleDesc.Count = 1;
    texture.BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
    status = device->CreateTexture2D(&texture, nullptr, &surfaces->texture);
    D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC output{};
    output.DecodeProfile = description.Guid;
    output.ViewDimension = D3D11_VDOV_DIMENSION_TEXTURE2D;
    for (u32 i = 0; i < count && SUCCEEDED(status); ++i) {
        output.Texture2D.ArraySlice = i;
        status = video->CreateVideoDecoderOutputView(surfaces->texture, &output, &surfaces->views[i]);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC plane{};
    plane.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    plane.Texture2DArray.MipLevels = 1;
    plane.Texture2DArray.ArraySize = 1;
    for (u32 i = 0; i < count && SUCCEEDED(status); ++i) {
        plane.Texture2DArray.FirstArraySlice = i;
        plane.Format = DXGI_FORMAT_R8_UNORM;
        status = device->CreateShaderResourceView(surfaces->texture, &plane, &surfaces->luma[i]);
        plane.Format = DXGI_FORMAT_R8G8_UNORM;
        if (SUCCEEDED(status))
            status = device->CreateShaderResourceView(surfaces->texture, &plane, &surfaces->chroma[i]);
    }
    if (FAILED(status)) {
        gpu_decoder_surfaces_release(surfaces);
        // A driver that refuses shader-readable decoder output has no usable decoder.
        return status == E_OUTOFMEMORY ? status : DXGI_ERROR_UNSUPPORTED;
    }
    surfaces->count = static_cast<u8>(count);
    return S_OK;
}

void gpu_decoder_surfaces_release(GpuDecoderSurfaces* surfaces) noexcept {
    for (u32 i = 0; i < kGpuDecoderSurfaceCapacity; ++i) {
        com_release(surfaces->chroma[i]);
        com_release(surfaces->luma[i]);
        com_release(surfaces->views[i]);
    }
    com_release(surfaces->texture);
    surfaces->count = 0;
}

HRESULT gpu_movie_decoder_open(GpuMovieDecoder* movie, ID3D11Device* device,
                               const D3D11_VIDEO_DECODER_DESC& description, u8 bitstream_raw, u32 surface_width,
                               u32 surface_height, u32 surfaces) noexcept {
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    HRESULT status = device->QueryInterface(__uuidof(ID3D11VideoDevice), reinterpret_cast<void**>(&movie->device));
    if (SUCCEEDED(status))
        status = context->QueryInterface(__uuidof(ID3D11VideoContext), reinterpret_cast<void**>(&movie->context));
    if (SUCCEEDED(status))
        status = context->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(&movie->guard));
    context->Release();
    if (SUCCEEDED(status)) {
        BOOL supported = FALSE;
        status = movie->device->CheckVideoDecoderFormat(&description.Guid, DXGI_FORMAT_NV12, &supported);
        if (SUCCEEDED(status) && (!supported || !gpu_decoder_surfaces_supported(device)))
            status = kVideoDecoderMissing;
    }
    if (SUCCEEDED(status))
        status = gpu_decoder_create(device, movie->device, description, bitstream_raw, surface_width, surface_height,
                                    surfaces, &movie->decoder, &movie->surfaces);
    return status;
}

void gpu_movie_decoder_release(GpuMovieDecoder* movie) noexcept {
    gpu_decoder_surfaces_release(&movie->surfaces);
    com_release(movie->decoder);
    com_release(movie->fence);
    com_release(movie->fence_context);
    if (movie->wake)
        CloseHandle(movie->wake);
    com_release(movie->guard);
    com_release(movie->context);
    com_release(movie->device);
}

bool gpu_movie_decoder_wait(H264GpuDecoder* handle, GpuMovieDecoder* movie, u32 timeout_ms) noexcept {
    if (!movie || !timeout_ms || timeout_ms > 16)
        return false;
    // The video context is the device's immediate context; its fence interfaces are the Windows 10 1703 runtime's,
    // and device creation refused a driver without fences, so only the fence itself can fail.
    HRESULT status = S_OK;
    if (!movie->fence_context)
        movie->context->QueryInterface(__uuidof(ID3D11DeviceContext4),
                                       reinterpret_cast<void**>(&movie->fence_context));
    if (!movie->fence) {
        ID3D11Device* device = nullptr;
        ID3D11Device5* device5 = nullptr;
        movie->context->GetDevice(&device);
        device->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&device5));
        status = device5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence),
                                      reinterpret_cast<void**>(&movie->fence));
        device5->Release();
        device->Release();
    }
    if (SUCCEEDED(status) && !movie->wake) {
        movie->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!movie->wake)
            status = HRESULT_FROM_WIN32(thread_last_error());
    }
    if (SUCCEEDED(status)) {
        movie->guard->Enter();
        status = movie->fence_context->Signal(movie->fence, ++movie->signal);
        if (SUCCEEDED(status))
            status = movie->fence->SetEventOnCompletion(movie->signal, movie->wake);
        movie->fence_context->Flush();
        movie->guard->Leave();
        if (SUCCEEDED(status)) {
            const DWORD waited = WaitForSingleObject(movie->wake, timeout_ms);
            if (waited != WAIT_OBJECT_0)
                status = HRESULT_FROM_WIN32(waited == WAIT_TIMEOUT ? ERROR_TIMEOUT : thread_last_error());
        }
    }
    if (FAILED(status))
        handle->status = status;
    return SUCCEEDED(status);
}

} // namespace maicord
#pragma clang attribute pop
