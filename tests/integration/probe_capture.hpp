#pragma once
#include "maicord/render/d3d11/renderer.hpp"

#include "maicord/sys/d3d11.hpp"
#include "maicord/sys/gdi.hpp"

namespace maicord {
// The renderer's render target as a texture the caller releases, or null.
inline ID3D11Texture2D* probe_target_texture(D3D11Renderer& renderer) noexcept {
    ID3D11Resource* resource{};
    ID3D11Texture2D* texture{};
    renderer.graphics.surface.target->GetResource(&resource);
    if (resource && FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture))))
        texture = nullptr;
    com_release(resource);
    return texture;
}

// Owns a staging texture and its CPU mapping for pixel checks and captures.
struct ProbeTargetReadback {
    ID3D11DeviceContext* context = nullptr;
    ID3D11Texture2D* staging = nullptr;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    u32 width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    ProbeTargetReadback() = default;
    ProbeTargetReadback(const ProbeTargetReadback&) = delete;
    ProbeTargetReadback& operator=(const ProbeTargetReadback&) = delete;
    // Copies the `columns` x `rows` region at (x, y) of RGBA8 `source` and maps it.
    bool read_region(D3D11Renderer& renderer, ID3D11Texture2D* source, u32 x, u32 y, u32 columns, u32 rows) noexcept {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = columns;
        description.Height = rows;
        description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (!initialize(renderer, description)) return false;
        const D3D11_BOX box{x, y, 0, x + columns, y + rows, 1};
        context->CopySubresourceRegion(staging, 0, 0, 0, 0, source, 0, &box);
        return SUCCEEDED(map());
    }
    bool initialize(D3D11Renderer& renderer, D3D11_TEXTURE2D_DESC description) noexcept {
        description.Usage = D3D11_USAGE_STAGING;
        description.BindFlags = description.MiscFlags = 0;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        context = renderer.graphics.context;
        width = description.Width;
        height = description.Height;
        format = description.Format;
        return SUCCEEDED(renderer.graphics.device->CreateTexture2D(&description, nullptr, &staging));
    }
    // Keep capture's failure stages: 1 source, 3 staging texture, 4 mapping.
    u32 read(D3D11Renderer& renderer, ID3D11Texture2D* source) noexcept {
        D3D11_TEXTURE2D_DESC description{};
        source->GetDesc(&description);
        if (!initialize(renderer, description)) return 3;
        context->CopyResource(staging, source);
        return SUCCEEDED(map()) ? 0 : 4;
    }
    // The whole render target, as large as its texture.
    u32 read_target(D3D11Renderer& renderer) noexcept {
        ID3D11Texture2D* source = probe_target_texture(renderer);
        if (!source) return 1;
        const u32 result = read(renderer, source);
        com_release(source);
        return result;
    }
    HRESULT map() noexcept {
        const HRESULT result = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(result)) mapped = {};
        return result;
    }
    bool bgra() const noexcept { return format == DXGI_FORMAT_B8G8R8A8_UNORM; }
    // 8-bit RGBA in either channel order.
    bool rgba8() const noexcept { return bgra() || format == DXGI_FORMAT_R8G8B8A8_UNORM; }
    const u8* pixel(u32 x, u32 y) const noexcept {
        return static_cast<const u8*>(mapped.pData) + static_cast<usize>(y) * mapped.RowPitch + x * 4;
    }
    // Red, green and blue of a pixel in either channel order.
    void rgb(u32 x, u32 y, u8* out) const noexcept {
        const u8* p = pixel(x, y);
        out[0] = p[bgra() ? 2 : 0];
        out[1] = p[1];
        out[2] = p[bgra() ? 0 : 2];
    }
    ~ProbeTargetReadback() noexcept {
        if (mapped.pData) context->Unmap(staging, 0);
        com_release(staging);
    }
};

// Reads the drawn back buffer before flip-model Present advances it. Returns 0,
// or 1 (no texture target), 2 (viewport larger than the target or a BMP),
// 3 (staging texture) or 4 (map).
inline u32 probe_target_readback(D3D11Renderer& r, ProbeTargetReadback* out) noexcept {
    ID3D11Texture2D* source = probe_target_texture(r);
    if (!source) return 1;
    D3D11_TEXTURE2D_DESC description{};
    source->GetDesc(&description);
    // Resize may retain a larger backing texture; only the active viewport and
    // the caption rows above it are read, each row following the mapped pitch.
    const u32 rows = r.height + r.caption_height;
    const u32 result = !r.width || !r.height || r.width > description.Width || rows > description.Height ||
                               static_cast<u64>(r.width) * rows * 4 >
                                   MAXDWORD - sizeof(BITMAPFILEHEADER) - sizeof(BITMAPINFOHEADER)
                           ? 2
                           : out->read(r, source);
    com_release(source);
    if (result) return result;
    out->width = r.width;
    out->height = rows;
    return 0;
}

// Writes `height` rows of `width` 32-bit pixels, `pitch` bytes apart, as a top-down BMP when
// MAICORD_UI_PROBE_CAPTURE_DIR names a directory; otherwise writes nothing and succeeds.
inline bool probe_write_bmp(const wchar_t* filename, const u8* rows, usize pitch, u32 width, u32 height) noexcept {
    wchar_t path[1024]{};
    u32 end = GetEnvironmentVariableW(L"MAICORD_UI_PROBE_CAPTURE_DIR", path, 900);
    if (end >= 900) return false;
    if (!end) return true;
    path[end++] = L'/';
    for (u32 i = 0; filename[i]; ++i) {
        if (end + 1 >= 1024) return false;
        path[end++] = filename[i];
    }
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto write = [&](const void* data, u32 bytes) noexcept {
        DWORD written{};
        return WriteFile(file, data, bytes, &written, nullptr) && written == bytes;
    };
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(BITMAPINFOHEADER);
    header.bfSize = header.bfOffBits + width * height * 4;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = -static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    bool valid = write(&header, sizeof(header)) && write(&info, sizeof(info));
    for (u32 y = 0; valid && y < height; ++y) valid = write(rows + y * pitch, width * 4);
    return CloseHandle(file) && valid;
}

inline bool probe_write_capture(const ProbeTargetReadback& readback, const wchar_t* filename) noexcept {
    return probe_write_bmp(filename, readback.pixel(0, 0), readback.mapped.RowPitch, readback.width, readback.height);
}
} // namespace maicord
