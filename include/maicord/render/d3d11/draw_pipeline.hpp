#pragma once

#include "maicord/core/base.hpp"
#include "maicord/ui/theme/theme.hpp"
#include "maicord/gpu/gpu.hpp"

namespace maicord {

inline constexpr u32 kD3D11UiFrameConstantBytes = 48;
// The instance ring: one dynamic vertex buffer holds the paint, glyph and media instances. A frame writes what it
// changed past the ring's end with one no-overwrite map, and each stream draws from where it was last written; a frame
// that does not fit discards the ring and writes every stream again from its start. A written range starts on a
// multiple of kD3D11InstanceRingAlign bytes: a whole number of instances of either stride (64 and 48 bytes).
inline constexpr u32 kD3D11InstanceRingAlign = 192;
inline constexpr u32 kD3D11InstanceRingInitialBytes = 256 * 1024;
// UiBackground (ui.hlsl b1): the stop colours (colors[1].w flags a light
// theme), the gradient direction XY, the stop count (at most five) and the segment count (stops - 1).
struct D3D11BackgroundConstants {
    float colors[5][4];
    float controls[4];
};
static_assert(sizeof(D3D11BackgroundConstants) == 96);

enum class D3D11DrawPipelineError : u8 {
    none,
    invalid_input,
    ui_vertex_shader,
    ui_pixel_shader,
    ui_input_layout,
    instance_ring,
    ui_frame_buffer,
    rasterizer_state,
    blend_state,
    glyph_vertex_shader,
    glyph_pixel_shader,
    media_pixel_shader,
    glyph_input_layout,
    sampler_state,
};

struct D3D11DrawPipelineResult {
    GpuStatus native_error;
    D3D11DrawPipelineError error;

    constexpr bool ok() const noexcept { return error == D3D11DrawPipelineError::none; }
};

struct D3D11DrawPipelineConfig {
    u32 ui_instance_stride;
    u32 glyph_instance_stride;
    u32 media_instance_stride;
    u32 instance_ring_bytes;
};

// Owns immutable draw state and the instance ring of the three streams. The
// renderer retains only logical commands, atlases and upload-generation state.
struct D3D11DrawPipelineOwner {
    GpuVertexShader* ui_vertex_shader;
    GpuPixelShader* ui_pixel_shader;
    GpuInputLayout* ui_input_layout;
    GpuBuffer* instance_ring;
    GpuBuffer* ui_frame_buffer;
    GpuRaster* ui_rasterizer_state;
    GpuBlend* ui_blend_state;
    GpuVertexShader* glyph_vertex_shader;
    GpuPixelShader* glyph_pixel_shader;
    // The glyph pixel shader without the effect paths, for frames that hold no text effect (faster on phone GPUs).
    GpuPixelShader* glyph_plain_pixel_shader;
    GpuPixelShader* media_pixel_shader;
    GpuVertexShader* media_vertex_shader;
    GpuInputLayout* media_input_layout;
    GpuInputLayout* glyph_input_layout;
    GpuSampler* glyph_sampler;
    // Bytes of the ring, and the end of what this ring epoch wrote: zero, the next map discards.
    u32 instance_ring_bytes;
    u32 instance_ring_end;
    GpuBuffer* background_buffer;
    D3D11BackgroundConstants background_constants;
    BackgroundTheme background_source;
    u32 background_updates;
    bool background_valid;
    bool background_active;
    bool background_light;
    bool background_source_valid;
    // Pixels of window caption above the content: the backdrop gradient spans
    // both, so it continues under the caption.
    u32 backdrop_caption;
};

static_assert(sizeof(D3D11DrawPipelineResult) == 8);
static_assert(sizeof(D3D11DrawPipelineConfig) == 16);
static_assert(sizeof(D3D11DrawPipelineOwner) == 272);

// Creates the shaders, states and buffers without touching a context, so any
// thread may build them (startup does so beside swap-chain creation).
D3D11DrawPipelineResult d3d11_draw_pipeline_create(D3D11DrawPipelineOwner* staged, GpuDevice* device,
                                                   const D3D11DrawPipelineConfig& config) noexcept;
// Drivers finish a graphics pipeline (shaders with input layout, blend,
// rasterizer and target format) on its first draw. Drawing each of the three
// once into a tiny offscreen target, then flushing, moves that work off the
// first presented frame. Runs on the immediate-context thread, which may be a
// startup worker; leaves the viewport on the scratch target, so the caller
// sets the frame transform afterwards.
void d3d11_draw_pipeline_warm(D3D11DrawPipelineOwner* pipeline, GpuDevice* device, GpuContext* context,
                              const D3D11DrawPipelineConfig& config) noexcept;
// Moves created objects into the owner, releasing what it held.
void d3d11_draw_pipeline_publish(D3D11DrawPipelineOwner* owner, D3D11DrawPipelineOwner* staged) noexcept;
// Replaces the instance ring with one of `bytes` when it is smaller; the next map discards. Failure keeps the ring.
D3D11DrawPipelineResult d3d11_draw_pipeline_reserve_instance_ring(D3D11DrawPipelineOwner* owner, GpuDevice* device,
                                                                  u32 bytes) noexcept;
// The viewport starts origin_y pixels down the target (below a window caption).
bool d3d11_draw_pipeline_update_transform(const D3D11DrawPipelineOwner& owner, GpuContext* context,
                                          u32 width, u32 height, u32 dpi, u32 origin_y = 0) noexcept;
// Opacity plus a uniform scale about a DIP origin and a DIP shift, written into the existing
// shared frame buffer without uploading instances or changing the viewport.
// The opacity is in [0, 1] and the scale in (0, 1.1] (the layer setters keep them there). The caller restores the
// identity layer (opacity and scale 1, no shift) before drawing other groups. update_transform also restores it.
bool d3d11_draw_pipeline_update_layer(const D3D11DrawPipelineOwner& owner, GpuContext* context,
                                      u32 width, u32 height, u32 dpi, float opacity, float scale, float origin_x,
                                      float origin_y, float shift_x = 0, float shift_y = 0) noexcept;
// The caption band's frame: `height` pixels at the target's top over a
// `content_height` content. Caption DIPs map to the band; `content_space`
// maps content DIPs -caption..0 there instead (the background effect pass).
bool d3d11_draw_pipeline_update_caption(const D3D11DrawPipelineOwner& owner, GpuContext* context,
                                        u32 width, u32 height, u32 content_height, u32 dpi,
                                        bool content_space) noexcept;
void d3d11_draw_pipeline_release(D3D11DrawPipelineOwner* owner) noexcept;
// Lazy GPU storage; inactive configurations do not allocate. Copied validated
// constants update only when the configuration changes.
bool d3d11_draw_pipeline_update_background(D3D11DrawPipelineOwner*, GpuDevice*, GpuContext*,
                                           const Theme&) noexcept;

} // namespace maicord
