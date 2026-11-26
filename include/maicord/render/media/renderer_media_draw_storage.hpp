#pragma once

#include "maicord/core/stable_storage.hpp"
#include "maicord/ui/core/geometry.hpp"

namespace maicord {
struct MediaAtlasHandle;

inline constexpr u32 kRendererMediaQuadCapacity = 4'096;
inline constexpr u32 kRendererMediaBatchCapacity = 512;
inline constexpr u32 kRendererMediaInitialQuadCapacity = 128;
inline constexpr u32 kRendererMediaInitialBatchCapacity = 32;

struct MediaQuad {
    float left;
    float top;
    float right;
    float bottom;
    float u0;
    float v0;
    float u1;
    float v1;
    // Media is untinted: only opacity varies. One 16-byte input also carries
    // the image and enclosing rounded-clip radii and a spoiler blur deviation
    // in layout units (zero: sharp).
    float opacity, radius, clip_radius, blur;
    UiRect rounded_clip;
};

struct MediaDrawBatch {
    UiRect clip;
    u32 first_quad;
    u32 quad_count;
};

// Stable-address, page-committed per-frame media draw scratch. Address space
// covers kRendererMediaQuadCapacity quads; pages commit only as a frame needs them.
// `binding_data` is the page binding each quad samples (GpuPage::binding of its
// surface): draws split where it changes (never on Direct3D 11).
struct RendererMediaDrawStorage {
    StableStorage quads;
    StableStorage handles;
    StableStorage domains;
    StableStorage bindings;
    StableStorage batches;
    MediaQuad* quad_data;
    MediaAtlasHandle* handle_data;
    u8* domain_data;
    u8* binding_data;
    MediaDrawBatch* batch_data;
    u32 quad_capacity;
    u32 batch_capacity;
};

bool renderer_media_draw_storage_initialize(RendererMediaDrawStorage* storage) noexcept;
// Grows an initialized storage to hold `required_capacity` quads or batches, at most kRendererMediaQuadCapacity or
// kRendererMediaBatchCapacity (the renderer checks its counts against them first). False when memory fails.
bool renderer_media_draw_storage_reserve_quads(RendererMediaDrawStorage* storage,
                                               u32 required_capacity) noexcept;
bool renderer_media_draw_storage_reserve_batches(RendererMediaDrawStorage* storage,
                                                 u32 required_capacity) noexcept;
void renderer_media_draw_storage_release(RendererMediaDrawStorage* storage) noexcept;

static_assert(sizeof(MediaQuad) == 64);
static_assert(sizeof(MediaDrawBatch) == 24);
static_assert(sizeof(RendererMediaDrawStorage) < 512);

} // namespace maicord
