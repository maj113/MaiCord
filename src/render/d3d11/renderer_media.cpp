#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/media/image/png.hpp"
#include "maicord/media/image/vp8.hpp"

#include "maicord/core/deadline.hpp"
#include "maicord/core/log.hpp"
#include "maicord/render/effects/colr_program.hpp"
#include "maicord/render/effects/lottie_program.hpp"
#include "maicord/ui/text/regional_flag.hpp"
#include "maicord/media/image/regional_flag_art.hpp"
#include "maicord/media/image/jpeg.hpp"
#include "maicord/media/image/dominant_color.hpp"
#include "maicord/core/scratch_pages.hpp"

#include "maicord/media/core/asset.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/gpu/api.hpp"

namespace maicord {
namespace {

void log_media_upload_failure(const MediaAtlasGpuResult& result, const char* event) noexcept {
    // Capacity pressure is recoverable and rate-limited by the media owner;
    // logging it here would repeat on every render wake.
    if (result.error == MediaAtlasGpuError::atlas_failure &&
        result.allocation.error == MediaAtlasError::no_capacity) return;
    log_write(LogLevel::error, "render", event);
}

void note_media_mutation(D3D11Renderer* renderer, MediaAtlasHandle handle, u8 domain = 0) noexcept {
    if (!presentation_damage_note_media(&renderer->presentation_damage, handle, domain)) {
        presentation_damage_invalidate_full(&renderer->presentation_damage);
        log_write(LogLevel::warning, "render", "media_damage_handle_out_of_range");
    }
}

void note_media_mutation(D3D11Renderer* renderer, const MediaAtlasGpuResult& result, u8 domain = 0) noexcept {
    if (result.ok()) note_media_mutation(renderer, result.allocation.handle, domain);
}

constexpr MediaAtlasGpuResult kRejectedMediaRequest{{}, E_INVALIDARG, MediaAtlasGpuError::invalid_input};

bool media_request_ready(const D3D11Renderer* renderer, const MediaAssetKey& key) noexcept {
    return renderer->graphics.device && renderer->graphics.context1 && renderer->media_atlas &&
           media_asset_key_valid(key);
}

// Large previews below the original tier use the preview atlas once it is bound.
bool uses_preview_atlas(const D3D11Renderer* renderer, const MediaAssetKey& key) noexcept {
    return media_asset_large_preview(key) && media_asset_resolution_tier(key) != MediaResolutionTier::original &&
           renderer->preview_media_atlas;
}

MediaAtlas* upload_atlas(D3D11Renderer* renderer, bool preview) noexcept {
    return preview ? renderer->preview_media_atlas : renderer->media_atlas;
}

MediaAtlasGpuResult ensure_primary_media_gpu(D3D11Renderer* renderer) noexcept {
    if (renderer->media_gpu.surface) return MediaAtlasGpuResult{{}, S_OK, MediaAtlasGpuError::none};
    const MediaAtlasGpuResult initialized =
        media_atlas_gpu_initialize(&renderer->media_gpu, renderer->graphics.device, *renderer->media_atlas);
    if (!initialized.ok()) log_write(LogLevel::error, "render", "media_atlas_gpu_initialization_failed");
    return initialized;
}

MediaAtlasGpuResult ensure_preview_media_gpu(D3D11Renderer* renderer, const MediaAtlas& atlas) noexcept {
    if (renderer->media_gpu.preview_surface) return MediaAtlasGpuResult{{}, S_OK, MediaAtlasGpuError::none};
    // A preview can finish before any primary media, so the primary surface
    // is created first.
    const MediaAtlasGpuResult primary = ensure_primary_media_gpu(renderer);
    if (!primary.ok()) return primary;
    const MediaAtlasGpuResult initialized =
        media_atlas_gpu_initialize_preview(&renderer->media_gpu, renderer->graphics.device, atlas);
    if (!initialized.ok())
        log_write(LogLevel::error, "render", "preview_media_atlas_gpu_initialization_failed");
    return initialized;
}

// Codec shaders/buffers are shared, but each atlas owns its canvas and
// disposal backup. Borrow the chosen surface for one synchronous render-thread
// operation. This swaps metadata only: no texture copies, allocation or AddRef.
class AnimationAtlasTarget {
    D3D11Renderer* renderer_;
    template<class T> static void exchange(T& a, T& b) noexcept {
        const T temporary = a;
        a = b;
        b = temporary;
    }
    void exchange_surface() noexcept {
        auto& gpu = renderer_->media_gpu;
        exchange(gpu.surface, gpu.preview_surface);
        exchange(gpu.texture_view, gpu.preview_texture_view);
        exchange(gpu.width, gpu.preview_width);
        exchange(gpu.height, gpu.preview_height);
        exchange(gpu.backup, gpu.preview_backup);
    }
public:
    bool preview;
    MediaAtlas* atlas;
    MediaAtlasGpuResult initialized;
    AnimationAtlasTarget(D3D11Renderer* renderer, const MediaAssetKey& key) noexcept : renderer_(renderer) {
        preview = media_asset_large_preview(key) && renderer->preview_media_atlas;
        atlas = preview ? renderer->preview_media_atlas : renderer->media_atlas;
        initialized = preview ? ensure_preview_media_gpu(renderer, *atlas) : ensure_primary_media_gpu(renderer);
        if (preview && initialized.ok()) exchange_surface();
    }
    ~AnimationAtlasTarget() noexcept {
        if (preview && initialized.ok()) exchange_surface();
    }
    AnimationAtlasTarget(const AnimationAtlasTarget&) = delete;
    AnimationAtlasTarget& operator=(const AnimationAtlasTarget&) = delete;
};

// An upload run on the chosen atlas: a context and the function that runs it, so
// one non-template path serves every codec.
struct AtlasUpload {
    void* context;
    MediaAtlasGpuResult (*run)(void*, MediaAtlas*) noexcept;
};

template <class F>
AtlasUpload atlas_upload(F* function) noexcept {
    return {function, [](void* context, MediaAtlas* atlas) noexcept {
                return (*static_cast<F*>(context))(atlas);
            }};
}

MediaAtlasGpuResult run_atlas_upload(D3D11Renderer* renderer, bool preview, MediaAtlas* atlas,
                                     const char* failure_event, const AtlasUpload& upload) noexcept {
    const MediaAtlasGpuResult initialized =
        preview ? ensure_preview_media_gpu(renderer, *atlas) : ensure_primary_media_gpu(renderer);
    if (!initialized.ok()) return initialized;
    const MediaAtlasGpuResult uploaded = upload.run(upload.context, atlas);
    if (!uploaded.ok()) log_media_upload_failure(uploaded, failure_event);
    note_media_mutation(renderer, uploaded, preview ? 1 : 0);
    return uploaded;
}

// Animation entry points: the surface owning `key` is borrowed for `upload`. A request that is not ready is rejected.
MediaAtlasGpuResult run_animation_upload(D3D11Renderer* renderer, const MediaAssetKey& key, const char* failure_event,
                                         const AtlasUpload& upload) noexcept {
    if (!media_request_ready(renderer, key)) return kRejectedMediaRequest;
    AnimationAtlasTarget target(renderer, key);
    if (!target.initialized.ok()) return target.initialized;
    const MediaAtlasGpuResult uploaded = upload.run(upload.context, target.atlas);
    if (!uploaded.ok()) log_media_upload_failure(uploaded, failure_event);
    note_media_mutation(renderer, uploaded, target.preview ? 1 : 0);
    return uploaded;
}

template <class Upload>
__forceinline MediaAtlasGpuResult upload_to_atlas(D3D11Renderer* renderer, bool preview, MediaAtlas* atlas,
                                                  const char* failure_event, Upload&& upload) noexcept {
    auto run = [&](MediaAtlas*) noexcept { return upload(); };
    return run_atlas_upload(renderer, preview, atlas, failure_event, atlas_upload(&run));
}

template <class Upload>
__forceinline MediaAtlasGpuResult upload_animation(D3D11Renderer* renderer, const MediaAssetKey& key,
                                                   const char* failure_event, Upload&& upload) noexcept {
    return run_animation_upload(renderer, key, failure_event, atlas_upload(&upload));
}

} // namespace

MediaAtlasGpuResult renderer_present_video_frame(D3D11Renderer* renderer,
    MediaAssetKey key, const GpuVideoFrame& frame, u32 maximum_extent) noexcept {
    if (!renderer->graphics.device || !renderer->graphics.context1 ||
        !renderer->media_atlas || !media_asset_key_valid(key)) return kRejectedMediaRequest;
    // Call video lives in the large preview atlas, reduced to its tile.
    const bool call = key.kind == MediaAssetKind::call_video;
    if (call && !renderer->preview_media_atlas) return kRejectedMediaRequest;
    const bool preview = call || uses_preview_atlas(renderer, key);
    MediaAtlas* atlas = preview ? renderer->preview_media_atlas : renderer->media_atlas;
    const MediaAtlasGpuResult ready =
        preview ? ensure_preview_media_gpu(renderer, *atlas) : ensure_primary_media_gpu(renderer);
    if (!ready.ok()) return ready;
    // Local draft video keys are composer posters: a thumbnail, not playback.
    // A GIF picker tile (a VIDEO favourite) plays at the same small extent.
    const u32 extent = key.kind == MediaAssetKind::local_draft_preview ||
                               key.kind == MediaAssetKind::catalog_preview
                           ? kGpuVideoPosterExtent
                       : call || maximum_extent ? maximum_extent
                       : key.kind == MediaAssetKind::embed || key.kind == MediaAssetKind::attachment
                           ? media_resolution_tier_extent(media_asset_resolution_tier(key)) : 0;
    if (gpu_video_frame_visible_valid(frame.width, frame.height)) {
        const u32 step = media_atlas_video_step(*atlas, frame, extent);
        // A tile resize or new stream resolution changes the extent under the
        // same key; retire the old allocation, which cannot hold the new size.
        const MediaAtlasResult resident = media_atlas_peek(atlas, key);
        if (resident.ok() && (resident.width != gpu_video_frame_output_width(frame, step) ||
                              resident.height != gpu_video_frame_output_height(frame, step)))
            media_atlas_forget(atlas, key);
    }
    const MediaAtlasGpuResult result = media_atlas_gpu_present_video(&renderer->media_gpu, atlas,
        renderer->graphics.device, renderer->graphics.context1, key, frame, preview, extent);
    note_media_mutation(renderer, result, preview ? 1 : 0);
    return result;
}

// Media atlases are virtual surfaces up to 16384 rows; their pages are backed as they fill.
static bool media_atlas_bindable(const MediaAtlas* atlas) noexcept {
    return atlas && atlas->entries && atlas->allocations.entries && atlas->allocations.width >= 16 &&
           atlas->allocations.height >= 16 && atlas->allocations.width <= 4'096 &&
           atlas->allocations.height <= 16'384;
}

bool renderer_bind_media_atlas(D3D11Renderer* renderer, MediaAtlas* atlas) noexcept {
    if (renderer->media_atlas || !media_atlas_bindable(atlas)) return false;
    renderer->media_atlas = atlas;
    presentation_damage_reset(&renderer->presentation_damage);
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_bind_preview_media_atlas(D3D11Renderer* renderer, MediaAtlas* atlas) noexcept {
    if (!renderer->media_atlas || renderer->preview_media_atlas ||
        !media_atlas_bindable(atlas))
        return false;
    renderer->preview_media_atlas = atlas;
    presentation_damage_reset(&renderer->presentation_damage);
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

void renderer_unbind_media_atlas(D3D11Renderer* renderer) noexcept {
    renderer_release_media_surfaces(renderer);
    renderer->media_atlas = nullptr;
    renderer->preview_media_atlas = nullptr;
    renderer->media_quad_count = 0;
    renderer->media_batch_count = 0;
    renderer->popup_media_first_batch = 0;
    renderer->media_draws_last_frame = 0;
    presentation_damage_reset(&renderer->presentation_damage);
}

bool renderer_capture_animation_frame(D3D11Renderer* renderer,
                                      const AnimationFrameCacheDescriptor& descriptor) noexcept {
    if (media_asset_large_preview(descriptor.key.asset)) {
        auto& cache = renderer->preview_animation_gpu;
        // Lazy preview cache. Identity slots are a separate namespace;
        // identical encoded animations share frame tiles.
        if (!cache.storage.entries.arena.base && !animation_frame_cache_gpu_initialize(&cache, true)) {
            animation_frame_cache_gpu_release(&cache);
            return false;
        }
        animation_frame_cache_gpu_begin_visibility(&cache);
        return animation_frame_cache_gpu_capture(&cache, renderer->graphics.device,
            renderer->graphics.context1, renderer->preview_media_atlas,
            renderer->media_gpu.preview_surface, descriptor);
    }
    MediaAtlasHandle presented_media;
    const bool captured = animation_frame_cache_gpu_capture(
        &renderer->animation_gpu, renderer->graphics.device, renderer->graphics.context1, renderer->media_atlas,
        renderer->media_gpu.surface, descriptor, &presented_media);
    if (captured) note_media_mutation(renderer, presented_media);
    return captured;
}

bool renderer_restore_animation_frame(D3D11Renderer* renderer, const AnimationFrameCacheKey& key,
                                      AnimationFrameCacheResult* result) noexcept {
    if (media_asset_large_preview(key.asset)) {
        auto& cache = renderer->preview_animation_gpu;
        animation_frame_cache_gpu_begin_visibility(&cache);
        MediaAtlasHandle presented;
        if (!animation_frame_cache_gpu_restore(&cache, renderer->preview_media_atlas,
                key, result, &presented) ||
            !animation_frame_cache_gpu_materialize(&cache, renderer->graphics.context1,
                renderer->preview_media_atlas, renderer->media_gpu.preview_surface, key.asset)) return false;
        // Preview drawing keeps its live-atlas UVs. This is a GPU-only copy and
        // cannot alias identity slots.
        note_media_mutation(renderer, presented, 1);
        return true;
    }
    MediaAtlasHandle presented_media;
    const bool restored = animation_frame_cache_gpu_restore(&renderer->animation_gpu, renderer->media_atlas, key,
                                                            result, &presented_media);
    if (restored) note_media_mutation(renderer, presented_media);
    return restored;
}

bool renderer_materialize_animation_frame(D3D11Renderer* renderer, MediaAssetKey key) noexcept {
    if (media_asset_large_preview(key)) return true;
    return animation_frame_cache_gpu_materialize(&renderer->animation_gpu, renderer->graphics.context1,
                                                 renderer->media_atlas, renderer->media_gpu.surface, key);
}

bool renderer_media_drawn(D3D11Renderer* renderer, const MediaAssetKey& key) noexcept {
    const u32 domain = media_asset_large_preview(key) ? 1 : 0;
    const MediaAtlasResult resident =
        media_atlas_peek(domain ? renderer->preview_media_atlas : renderer->media_atlas, key);
    if (!resident.ok()) return false;
    const u32 slot = resident.handle.slot, bit = domain * kPresentationDamageMediaCapacity + slot;
    return slot >= kPresentationDamageMediaCapacity || (renderer->drawn_media[bit / 64] >> (bit & 63) & 1);
}

// A (possibly pitched) RGBA image that lies within the bytes given and fits an atlas page.
static bool rgba_image_valid(const MediaAtlas& atlas, u32 width, u32 height, u32 row_pitch,
                             ConstSlice<u8> rows) noexcept {
    const u64 minimum_pitch = static_cast<u64>(width) * 4;
    const u64 required = height == 0 ? 0 : static_cast<u64>(height - 1) * row_pitch + minimum_pitch;
    return width != 0 && height != 0 && row_pitch >= minimum_pitch && required <= rows.count &&
           (rows.data || rows.count == 0) && width + atlas.allocations.padding * 2u <= atlas.allocations.width &&
           height + atlas.allocations.padding * 2u <= atlas.allocations.page_rows;
}

// Rasterizes a compiled program into its own extent-square atlas tile; a failed raster drops the atlas.
static MediaAtlasGpuResult bake_program(D3D11Renderer* renderer, MediaAtlas* atlas, const MediaAssetKey& key,
                                        u16 extent, bool preview, const ColrPaintProgram& program,
                                        float pixels_per_unit) noexcept {
    const auto allocation = media_atlas_allocate(atlas, key, extent, extent);
    if (!allocation.ok()) return {allocation, E_FAIL, MediaAtlasGpuError::atlas_failure};
    // The surface borrowed for this atlas (AnimationAtlasTarget) sits in the primary slot.
    MediaAtlasResult local = allocation;
    if (!media_atlas_gpu_select(&renderer->media_gpu, renderer->graphics.context1, *atlas, false, &local)) {
        media_atlas_forget(atlas, key);
        return {allocation, E_OUTOFMEMORY, MediaAtlasGpuError::device_failure};
    }
    GlyphAtlasAllocation target{};
    target.x = local.x;
    target.y = local.y;
    target.width = target.height = extent;
    target.error = GlyphAtlasError::none;
    // The page's rows start `allocation.y - local.y` rows into the virtual surface.
    const u16 target_height = static_cast<u16>(atlas->allocations.height - (allocation.y - local.y));
    if (!d3d11_glyph_text_rasterize_program(&renderer->glyph_text, renderer->graphics.context, program, target,
                                            pixels_per_unit, atlas->allocations.width, target_height,
                                            atlas->allocations.padding, renderer->media_gpu.texture_uav)) {
        media_atlas_reset(atlas);
        presentation_damage_invalidate_full(&renderer->presentation_damage);
        return {allocation, E_FAIL, MediaAtlasGpuError::device_failure};
    }
    const MediaAtlasGpuResult uploaded{allocation, S_OK, MediaAtlasGpuError::none};
    note_media_mutation(renderer, uploaded, preview ? 1 : 0);
    return uploaded;
}

MediaAtlasGpuResult renderer_upload_regional_flag(D3D11Renderer* renderer, MediaAssetKey key,
    const ColrPaintProgram& program) noexcept {
    if (!renderer->media_atlas || !media_asset_key_valid(key) ||
        key.kind != MediaAssetKind::regional_flag || !program.storage.base || !program.storage.offset)
        return kRejectedMediaRequest;
    char metadata_target[kRegionalFlagSvgTargetBytes];
    if (!regional_flag_svg_target(static_cast<u16>(key.id),{metadata_target,sizeof(metadata_target)}))
        return kRejectedMediaRequest;
    AnimationAtlasTarget surface(renderer, key);
    if (!surface.initialized.ok()) return surface.initialized;
    return bake_program(renderer, surface.atlas, key, 64, false, program, kRegionalFlagPixelsPerUnit);
}

// The program and key of a published Lottie frame: a compiled program, a Lottie key (lottie_asset).
MediaAtlasGpuResult renderer_upload_lottie_program(D3D11Renderer* renderer, MediaAssetKey key,
                                          const ColrPaintProgram& program) noexcept {
    if (!renderer->media_atlas) return kRejectedMediaRequest;
    const u16 extent = static_cast<u16>(lottie_raster_pixels(key));
    AnimationAtlasTarget surface(renderer, key);
    if (!surface.initialized.ok()) return surface.initialized;
    return bake_program(renderer, surface.atlas, key, extent, surface.preview, program, static_cast<float>(extent));
}
MediaAtlasGpuResult renderer_upload_media_straight_rgba8(D3D11Renderer* renderer, MediaAssetKey key,
                                                         u16 width, u16 height, u32 row_pitch,
                                                         ConstSlice<u8> straight_rgba8) noexcept {
    const bool preview = uses_preview_atlas(renderer, key);
    MediaAtlas* atlas = upload_atlas(renderer, preview);
    if (!renderer->graphics.device || !renderer->graphics.context1 || !atlas ||
        !media_asset_key_valid(key) || !rgba_image_valid(*atlas, width, height, row_pitch, straight_rgba8))
        return kRejectedMediaRequest;
    return upload_to_atlas(renderer, preview, atlas, "straight_rgba8_atlas_upload_failed",
        [&]() noexcept {
            return media_atlas_gpu_upload_straight_rgba8(
                &renderer->media_gpu, atlas, renderer->graphics.device, renderer->graphics.context1, key, width,
                height, row_pitch, straight_rgba8, preview);
        });
}

MediaAtlasGpuResult renderer_upload_png_scanlines(D3D11Renderer* renderer, MediaAssetKey key,
                                                  const PngImage& image,
                                                  ConstSlice<u8> reconstructed_scanlines) noexcept {
    const bool preview = uses_preview_atlas(renderer, key);
    MediaAtlas* atlas = upload_atlas(renderer, preview);
    if (!renderer->graphics.device || !renderer->graphics.context1 || !atlas ||
        !media_asset_key_valid(key))
        return kRejectedMediaRequest;
    return upload_to_atlas(renderer, preview, atlas, "png_atlas_upload_failed",
        [&]() noexcept {
            return media_atlas_gpu_upload_png(&renderer->media_gpu, atlas, renderer->graphics.device,
                                              renderer->graphics.context1, key, image, reconstructed_scanlines,
                                              preview);
        });
}

MediaAtlasGpuResult renderer_upload_jpeg(D3D11Renderer* renderer, MediaAssetKey key, const JpegImage& image,
                                         const JpegCoefficientWorkspace& coefficients) noexcept {
    const bool preview = uses_preview_atlas(renderer, key);
    MediaAtlas* atlas = upload_atlas(renderer, preview);
    if (!renderer->graphics.device || !renderer->graphics.context1 || !atlas ||
        !media_asset_key_valid(key))
        return kRejectedMediaRequest;
    return upload_to_atlas(renderer, preview, atlas, "jpeg_atlas_upload_failed", [&]() noexcept {
            return media_atlas_gpu_upload_jpeg(&renderer->media_gpu, atlas, renderer->graphics.device,
                                               renderer->graphics.context1, key, image, coefficients, preview);
        });
}

MediaAtlasGpuResult renderer_begin_apng(D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width,
                                        u16 canvas_height, const ApngFrame& frame,
                                        const PngImage& frame_image,
                                        ConstSlice<u8> reconstructed_scanlines) noexcept {
    return upload_animation(renderer, key, "apng_atlas_begin_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_begin_apng(&renderer->media_gpu, atlas, renderer->graphics.device,
                                              renderer->graphics.context1, key, canvas_width, canvas_height,
                                              frame, frame_image, reconstructed_scanlines);
        });
}

MediaAtlasGpuResult renderer_advance_apng(D3D11Renderer* renderer, MediaAssetKey key,
                                          const ApngFrame& previous_frame, const ApngFrame& frame,
                                          const PngImage& frame_image,
                                          ConstSlice<u8> reconstructed_scanlines) noexcept {
    if (!renderer->media_gpu.surface) return kRejectedMediaRequest;
    return upload_animation(renderer, key, "apng_atlas_advance_failed", [&](MediaAtlas* atlas) noexcept {
        return media_atlas_gpu_advance_apng(&renderer->media_gpu, atlas, renderer->graphics.device,
                                            renderer->graphics.context1, key, previous_frame, frame,
                                            frame_image, reconstructed_scanlines);
    });
}

MediaAtlasGpuResult renderer_begin_gif(D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width,
                                       u16 canvas_height, const GifFrame& frame, const GifPalette& palette,
                                       ConstSlice<u8> indices) noexcept {
    return upload_animation(renderer, key, "gif_atlas_begin_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_begin_gif(&renderer->media_gpu, atlas, renderer->graphics.device,
                                             renderer->graphics.context1, key, canvas_width, canvas_height,
                                             frame, palette, indices);
        });
}

MediaAtlasGpuResult renderer_advance_gif(D3D11Renderer* renderer, MediaAssetKey key,
                                         const GifFrame& previous_frame, const GifFrame& frame,
                                         const GifPalette& palette, ConstSlice<u8> indices) noexcept {
    return upload_animation(renderer, key, "gif_atlas_advance_failed", [&](MediaAtlas* atlas) noexcept {
        return media_atlas_gpu_advance_gif(&renderer->media_gpu, atlas, renderer->graphics.device,
                                           renderer->graphics.context1, key, previous_frame, frame, palette,
                                           indices);
    });
}

MediaAtlasGpuResult renderer_begin_animated_webp(D3D11Renderer* renderer, MediaAssetKey key,
                                                 u16 canvas_width, u16 canvas_height, u32 background_rgba,
                                                 const AnimatedWebpFrame& frame,
                                                 ConstSlice<u8> straight_rgba8) noexcept {
    return upload_animation(renderer, key, "animated_webp_atlas_begin_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_begin_animated_webp(&renderer->media_gpu, atlas, renderer->graphics.device,
                                                       renderer->graphics.context1, key, canvas_width,
                                                       canvas_height, background_rgba, frame, straight_rgba8);
        });
}

MediaAtlasGpuResult renderer_advance_animated_webp(D3D11Renderer* renderer, MediaAssetKey key,
                                                   u32 background_rgba,
                                                   const AnimatedWebpFrame& previous_frame,
                                                   const AnimatedWebpFrame& frame,
                                                   ConstSlice<u8> straight_rgba8) noexcept {
    return upload_animation(renderer, key, "animated_webp_atlas_advance_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_advance_animated_webp(&renderer->media_gpu, atlas,
                                                         renderer->graphics.device,
                                                         renderer->graphics.context1, key, background_rgba,
                                                         previous_frame, frame, straight_rgba8);
        });
}

#if !defined(_WIN32)
bool renderer_vp8_gpu(const D3D11Renderer& renderer) noexcept {
    return renderer.graphics.device && media_atlas_gpu_vp8_supported(gpu_caps(renderer.graphics.device));
}
#endif

MediaAtlasGpuResult renderer_reconstruct_vp8_keyframe(
    D3D11Renderer* renderer, const Vp8Keyframe& frame, const Vp8ModeWorkspace& modes,
    const Vp8CoefficientWorkspace& coefficients) noexcept {
    // A GPU without the VP8 path never makes the shaders: the pipeline decodes lossy WebP on the CPU instead.
    if (!renderer->graphics.device || !renderer->graphics.context1 || !renderer->media_atlas ||
        !renderer_vp8_gpu(*renderer))
        return kRejectedMediaRequest;
    const MediaAtlasGpuResult initialized = ensure_primary_media_gpu(renderer);
    if (!initialized.ok()) return initialized;
    const MediaAtlasGpuResult reconstructed =
        media_atlas_gpu_reconstruct_vp8_keyframe(&renderer->media_gpu, renderer->graphics.device,
                                                 renderer->graphics.context1, frame, modes, coefficients);
    if (!reconstructed.ok()) log_write(LogLevel::error, "render", "vp8_gpu_reconstruction_failed");
    return reconstructed;
}

MediaAtlasGpuResult renderer_filter_vp8_keyframe(D3D11Renderer* renderer, const Vp8Keyframe& frame,
                                                 const Vp8ControlHeader& header,
                                                 const Vp8ModeWorkspace& modes,
                                                 const Vp8CoefficientWorkspace& coefficients) noexcept {
    if (!renderer->graphics.device || !renderer->graphics.context1 || !renderer->media_atlas ||
        !renderer->media_gpu.surface)
        return kRejectedMediaRequest;
    const MediaAtlasGpuResult filtered = media_atlas_gpu_filter_vp8_keyframe(
        &renderer->media_gpu, renderer->graphics.device, renderer->graphics.context1, frame, header, modes,
        coefficients);
    if (!filtered.ok()) log_write(LogLevel::error, "render", "vp8_gpu_filter_failed");
    return filtered;
}

static MediaAtlasGpuResult reconstruct_and_filter_vp8(D3D11Renderer* renderer, const Vp8Keyframe& frame,
                                                      const Vp8ControlHeader& header, const Vp8ModeWorkspace& modes,
                                                      const Vp8CoefficientWorkspace& coefficients) noexcept {
    const MediaAtlasGpuResult reconstructed = renderer_reconstruct_vp8_keyframe(renderer, frame, modes, coefficients);
    return reconstructed.ok() ? renderer_filter_vp8_keyframe(renderer, frame, header, modes, coefficients)
                              : reconstructed;
}

MediaAtlasGpuResult renderer_upload_vp8_keyframe(D3D11Renderer* renderer, MediaAssetKey key,
                                                 const Vp8Keyframe& frame, const Vp8ControlHeader& header,
                                                 const Vp8ModeWorkspace& modes,
                                                 const Vp8CoefficientWorkspace& coefficients,
                                                 ConstSlice<u8> alpha) noexcept {
    const bool preview = uses_preview_atlas(renderer, key);
    MediaAtlas* atlas = upload_atlas(renderer, preview);
    if (!renderer->graphics.device || !renderer->graphics.context1 || !atlas ||
        !media_asset_key_valid(key))
        return kRejectedMediaRequest;
    const MediaAtlasGpuResult decoded = reconstruct_and_filter_vp8(renderer, frame, header, modes, coefficients);
    if (!decoded.ok()) return decoded;
    return upload_to_atlas(renderer, preview, atlas, "vp8_atlas_upload_failed",
        [&]() noexcept {
            return media_atlas_gpu_upload_vp8_keyframe(&renderer->media_gpu, atlas, renderer->graphics.device,
                                                       renderer->graphics.context1, key, frame, alpha, preview);
        });
}

MediaAtlasGpuResult renderer_begin_animated_webp_vp8(
    D3D11Renderer* renderer, MediaAssetKey key, u16 canvas_width, u16 canvas_height, u32 background_rgba,
    const AnimatedWebpFrame& animation_frame, const Vp8Keyframe& vp8_frame, const Vp8ControlHeader& header,
    const Vp8ModeWorkspace& modes, const Vp8CoefficientWorkspace& coefficients,
    ConstSlice<u8> alpha) noexcept {
    if (!media_asset_key_valid(key)) return kRejectedMediaRequest;
    const MediaAtlasGpuResult decoded =
        reconstruct_and_filter_vp8(renderer, vp8_frame, header, modes, coefficients);
    if (!decoded.ok()) return decoded;
    return upload_animation(renderer, key, "animated_webp_vp8_atlas_begin_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_begin_animated_webp_vp8(
                &renderer->media_gpu, atlas, renderer->graphics.device, renderer->graphics.context1, key,
                canvas_width, canvas_height, background_rgba, animation_frame, vp8_frame, alpha);
        });
}

MediaAtlasGpuResult renderer_advance_animated_webp_vp8(
    D3D11Renderer* renderer, MediaAssetKey key, u32 background_rgba,
    const AnimatedWebpFrame& previous_frame, const AnimatedWebpFrame& animation_frame,
    const Vp8Keyframe& vp8_frame, const Vp8ControlHeader& header, const Vp8ModeWorkspace& modes,
    const Vp8CoefficientWorkspace& coefficients, ConstSlice<u8> alpha) noexcept {
    if (!media_asset_key_valid(key)) return kRejectedMediaRequest;
    const MediaAtlasGpuResult decoded =
        reconstruct_and_filter_vp8(renderer, vp8_frame, header, modes, coefficients);
    if (!decoded.ok()) return decoded;
    return upload_animation(renderer, key, "animated_webp_vp8_atlas_advance_failed",
        [&](MediaAtlas* atlas) noexcept {
            return media_atlas_gpu_advance_animated_webp_vp8(
                &renderer->media_gpu, atlas, renderer->graphics.device, renderer->graphics.context1, key,
                background_rgba, previous_frame, animation_frame, vp8_frame, alpha);
        });
}

namespace {
// One resident allocation of the primary or the preview atlas as straight RGBA8 rows.
bool read_rgba(D3D11Renderer* renderer, MediaAssetKey key, bool preview, Slice<u8> rgba, u32* width,
               u32* height) noexcept {
    if (!width || !height || !rgba.data || !renderer->graphics.device ||
        !renderer->graphics.context || !media_asset_key_valid(key))
        return false;
    MediaAtlas* atlas = preview ? renderer->preview_media_atlas : renderer->media_atlas;
    GpuPagedTexture* surface = preview ? renderer->media_gpu.preview_surface : renderer->media_gpu.surface;
    if (!atlas || !surface) return false;
    const MediaAtlasResult allocation = media_atlas_peek(atlas, key);
    if (!allocation.ok() || !allocation.width || !allocation.height ||
        u64{allocation.width} * allocation.height * 4 > rgba.count)
        return false;
    const GpuPage page = gpu_paged_texture_page(surface, allocation.y);
    const u32 top = allocation.y - page.first_row;
    const GpuBox box{allocation.x, top, static_cast<u32>(allocation.x + allocation.width), top + allocation.height};
    GpuReadback mapped{};
    const bool ok = page.texture && gpu_ok(gpu_readback_map(renderer->graphics.device, renderer->graphics.context,
                                                            page.texture, GpuFormat::rgba8, box, &mapped));
    if (ok) {
        // Atlas texels are premultiplied; clipboard consumers expect straight alpha.
        for (u32 y = 0; y < allocation.height; ++y) {
            const u8* row = static_cast<const u8*>(mapped.data) + u64{y} * mapped.pitch;
            u8* out = rgba.data + u64{y} * allocation.width * 4;
            for (u32 x = 0; x < allocation.width; ++x) {
                const u32 a = row[x * 4 + 3];
                // An opaque texel is its own straight colour: (c * 255 + 127) / 255 == c.
                if (a == 255) {
                    copy_bytes(out + x * 4, row + x * 4, 4);
                    continue;
                }
                for (u32 c = 0; c < 3; ++c)
                    out[x * 4 + c] = a ? static_cast<u8>(minimum<u32>(255, (row[x * 4 + c] * 255u + a / 2) / a)) : 0;
                out[x * 4 + 3] = static_cast<u8>(a);
            }
        }
        gpu_readback_unmap(renderer->graphics.context, &mapped);
        *width = allocation.width;
        *height = allocation.height;
    }
    return ok;
}
// image_palette of a resident allocation, or of its crop drawn crop->size pixels square (each pixel the crop's
// nearest texel, the source scaled to the allocation).
u32 palette(D3D11Renderer* renderer, MediaAssetKey key, bool preview, const RendererPaletteCrop* crop,
            u32* colors) noexcept {
    MediaAtlas* atlas = !colors || !media_asset_key_valid(key) ? nullptr
                        : preview ? renderer->preview_media_atlas
                                  : renderer->media_atlas;
    const MediaAtlasResult resident = atlas ? media_atlas_peek(atlas, key) : MediaAtlasResult{};
    if (!atlas || !resident.ok() || !resident.width || !resident.height ||
        (crop && (!crop->size || crop->size > 1024 || !crop->width || !crop->height || !crop->source_width)))
        return 0;
    const u32 pixel_bytes = u32{resident.width} * resident.height * 4u;
    const u32 crop_bytes = crop ? crop->size * crop->size * 4u : 0;
    const usize bytes = usize{pixel_bytes} + crop_bytes + kImageDominantColorHistogramEntries * 4u;
    auto* memory = static_cast<u8*>(commit_pages(bytes));
    if (!memory) return 0;
    u32 width = 0, height = 0, count = 0;
    u32* const histogram = reinterpret_cast<u32*>(memory + pixel_bytes + crop_bytes);
    if (read_rgba(renderer, key, preview, {memory, pixel_bytes}, &width, &height)) {
        const u8* pixels = memory;
        if (crop) {
            u8* drawn = memory + pixel_bytes;
            const float scale = static_cast<float>(width) / static_cast<float>(crop->source_width);
            for (u32 j = 0; j < crop->size; ++j)
                for (u32 i = 0; i < crop->size; ++i) {
                    // The visual (rotated) position, turned back into the unrotated crop.
                    const float u = (static_cast<float>(i) + .5f) / static_cast<float>(crop->size);
                    const float v = (static_cast<float>(j) + .5f) / static_cast<float>(crop->size);
                    const float su = crop->rotation == 90 ? v : crop->rotation == 180 ? 1 - u : crop->rotation == 270 ? 1 - v : u;
                    const float sv = crop->rotation == 90 ? 1 - u : crop->rotation == 180 ? 1 - v : crop->rotation == 270 ? u : v;
                    const u32 x = minimum<u32>(width - 1, static_cast<u32>((static_cast<float>(crop->x) +
                                                                             su * static_cast<float>(crop->width)) * scale));
                    const u32 y = minimum<u32>(height - 1, static_cast<u32>((static_cast<float>(crop->y) +
                                                                              sv * static_cast<float>(crop->height)) * scale));
                    copy_bytes(drawn + (j * crop->size + i) * 4u, memory + (u64{y} * width + x) * 4u, 4);
                }
            pixels = drawn;
            width = height = crop->size;
        }
        count = image_palette({pixels, width * height * 4u}, width, height,
                              {histogram, kImageDominantColorHistogramEntries}, colors);
    }
    pages_release(memory, bytes);
    return count;
}
} // namespace

bool renderer_read_media_rgba(D3D11Renderer* renderer, MediaAssetKey key, Slice<u8> rgba, u32* width,
                              u32* height) noexcept {
    // Same domain selection as presentation: large previews live in the preview atlas.
    return read_rgba(renderer, key, media_asset_large_preview(key) && renderer->preview_media_atlas, rgba, width,
                     height);
}

u32 renderer_media_palette(D3D11Renderer* renderer, MediaAssetKey key, u32* colors) noexcept {
    return palette(renderer, key, media_asset_large_preview(key) && renderer->preview_media_atlas, nullptr,
                   colors);
}

u32 renderer_media_crop_palette(D3D11Renderer* renderer, MediaAssetKey key, const RendererPaletteCrop& crop,
                                u32* colors) noexcept {
    return palette(renderer, key, media_asset_large_preview(key) && renderer->preview_media_atlas, &crop, colors);
}

bool renderer_media_dominant_color(D3D11Renderer* renderer, MediaAssetKey key, u32* rgb) noexcept {
    u32 colors[kImagePaletteColors];
    if (!renderer_media_palette(renderer, key, colors)) return false;
    *rgb = colors[0];
    return true;
}

namespace {

u64 backup_release_deadline(const D3D11Renderer& renderer, const MediaAtlas* atlas, bool preview) noexcept {
    const GpuPagedTexture* backup = preview ? renderer.media_gpu.preview_backup : renderer.media_gpu.backup;
    return atlas && backup ? atlas->disposal_backup_used_ms + kMediaAtlasIdleTrimMs : 0;
}

// Idle trim drops what nothing shows and returns its rows' memory; nothing
// visible moves.
bool trim_media_atlas(D3D11Renderer* renderer, MediaAtlas* atlas, bool preview, u64 now_ms) noexcept {
    if (!atlas) return false;
    media_atlas_observe_time(atlas, now_ms);
    bool changed = false;
    // The previous-disposal backup lives only while some animation needs it.
    const u64 backup_deadline = backup_release_deadline(*renderer, atlas, preview);
    if (backup_deadline && now_ms >= backup_deadline) {
        media_atlas_gpu_release_backup(&renderer->media_gpu, preview);
        changed = true;
    }
    const u64 deadline = media_atlas_trim_deadline(*atlas);
    if (!deadline || now_ms < deadline) return changed;
    const u32 evicted = media_atlas_trim(atlas);
    if ((preview ? renderer->media_gpu.preview_surface : renderer->media_gpu.surface) &&
        !media_atlas_gpu_sync(&renderer->media_gpu, renderer->graphics.context1, *atlas, preview))
        log_write(LogLevel::warning, "render", "media_atlas_decommit_failed");
    return changed || evicted != 0;
}
} // namespace

// Drops all media surfaces and residency (as on unbind): lazy initialization
// recreates them. Visible media is requested again by its owners.
void renderer_release_media_surfaces(D3D11Renderer* renderer) noexcept {
    media_atlas_gpu_release(&renderer->media_gpu);
    animation_frame_cache_gpu_reset(&renderer->animation_gpu);
    animation_frame_cache_gpu_reset(&renderer->preview_animation_gpu);
    if (renderer->media_atlas) media_atlas_reset(renderer->media_atlas);
    if (renderer->preview_media_atlas) media_atlas_reset(renderer->preview_media_atlas);
    presentation_damage_invalidate_full(&renderer->presentation_damage);
}

namespace {
// How long the window is hidden before the preview pages and the animation caches go.
constexpr u64 kHiddenMediaReleaseMs = 10'000;
#if defined(_WIN32)
// The media lanes let their decoders go after that (account_module_media_release_videos). This long after the window
// was hidden, the runtime destroys what was released and the driver returns its internal buffers (gpu_device_trim):
// without a frame nothing flushes the context.
constexpr u64 kHiddenMemoryReturnMs = 11'000;
#endif

// Nothing shows the animations while the window is hidden: the frame caches start empty, and the owners request the
// frames again when the window shows them. On Android the preview pages go too (the preview atlas forgets its entries,
// so its rows are decommitted) and the driver returns their memory: the activity draws its first frame after the
// return into a new window surface, which the previews' requests outrun. A desktop window shows its next frame as soon
// as it is restored, so it keeps the previews its last frame showed (the idle trim already took the others). The
// identity media (avatars, emoji) stay.
void release_hidden_media(D3D11Renderer* renderer) noexcept {
    renderer->hidden_media_released = true;
#if defined(__ANDROID__)
    if (MediaAtlas* atlas = renderer->preview_media_atlas) {
        media_atlas_reset(atlas);
        if (renderer->media_gpu.preview_surface &&
            !media_atlas_gpu_sync(&renderer->media_gpu, renderer->graphics.context1, *atlas, true))
            log_write(LogLevel::warning, "render", "media_atlas_decommit_failed");
    }
#endif
    media_atlas_gpu_release_backup(&renderer->media_gpu, true);
    animation_frame_cache_gpu_reset(&renderer->animation_gpu);
    animation_frame_cache_gpu_reset(&renderer->preview_animation_gpu);
    presentation_damage_invalidate_full(&renderer->presentation_damage);
#if defined(__ANDROID__)
    gpu_return_released_memory();
#endif
}
} // namespace

bool renderer_media_maintain(D3D11Renderer* renderer, u64 now_ms) noexcept {
    if (!renderer->graphics.device || !renderer->graphics.context1) return false;
    bool changed = false;
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard's grid is open (renderer_set_grid_scroll): the emoji it shows and the art of its custom
    // emoji are in use, also while it places nothing new (a scroll over rows it placed before, or at rest). Their idle
    // trims wait until 10 s after it closes: else a scroll back found the rows it had left trimmed, their cells blank
    // until they decoded and uploaded again. The atlases' own budgets still bound what the grid holds.
    if (ui_rect_has_area(renderer->stretch.window)) {
        if (renderer->media_atlas) renderer->media_atlas->allocations.last_activity_ms = now_ms;
        renderer->glyph_text.allocator.last_activity_ms = now_ms;
    }
#endif
    animation_frame_cache_gpu_observe_time(&renderer->animation_gpu, now_ms);
    animation_frame_cache_gpu_observe_time(&renderer->preview_animation_gpu, now_ms);
    const u64 identity_deadline = animation_frame_cache_gpu_trim_deadline(renderer->animation_gpu);
    if (identity_deadline && now_ms >= identity_deadline && renderer->media_atlas && renderer->media_gpu.surface) {
        // A paused, visible animation may show a cached frame whose live atlas
        // slot holds an older picture: copy those frames back before release.
        // Stops after the last occupied entry: unused capacity stays untouched.
        const MediaAtlas& atlas = *renderer->media_atlas;
        for (u32 slot = 0, live = atlas.entry_count; slot < atlas.entry_capacity && live; ++slot) {
            if (!atlas.entries[slot].occupied) continue;
            --live;
            animation_frame_cache_gpu_materialize(&renderer->animation_gpu, renderer->graphics.context1,
                                                  renderer->media_atlas, renderer->media_gpu.surface,
                                                  atlas.entries[slot].key);
        }
    }
    changed = animation_frame_cache_gpu_trim(&renderer->animation_gpu, renderer->graphics.context1, now_ms) || changed;
    changed = animation_frame_cache_gpu_trim(&renderer->preview_animation_gpu, renderer->graphics.context1, now_ms) ||
              changed;
    changed = trim_media_atlas(renderer, renderer->media_atlas, false, now_ms) || changed;
    changed = trim_media_atlas(renderer, renderer->preview_media_atlas, true, now_ms) || changed;
    changed = d3d11_glyph_text_trim(&renderer->glyph_text, renderer->graphics.context, now_ms) || changed;
    if (renderer->hidden_since_ms && !renderer->hidden_media_released &&
        now_ms - renderer->hidden_since_ms >= kHiddenMediaReleaseMs) {
        release_hidden_media(renderer);
        changed = true;
    }
#if defined(_WIN32)
    if (renderer->hidden_media_released && !renderer->hidden_memory_returned &&
        now_ms - renderer->hidden_since_ms >= kHiddenMemoryReturnMs) {
        renderer->hidden_memory_returned = true;
        gpu_device_trim(renderer->graphics.context);
    }
#endif
#if defined(__ANDROID__)
    gpu_surface_trim(&renderer->graphics.surface, now_ms);
#endif
    return changed;
}

u64 renderer_media_next_trim_ms(const D3D11Renderer& renderer) noexcept {
    u64 deadline = 0;
    const auto take = [&deadline](u64 value) noexcept { deadline = earliest_deadline(deadline, value); };
    // The open keyboard grid holds the trims of its atlases (renderer_media_maintain).
#if defined(MAICORD_TOUCH_SHELL)
    const bool held = ui_rect_has_area(renderer.stretch.window);
#else
    constexpr bool held = false;
#endif
    if (renderer.media_atlas && !held) take(media_atlas_trim_deadline(*renderer.media_atlas));
    if (renderer.preview_media_atlas) take(media_atlas_trim_deadline(*renderer.preview_media_atlas));
    take(backup_release_deadline(renderer, renderer.media_atlas, false));
    take(backup_release_deadline(renderer, renderer.preview_media_atlas, true));
    take(animation_frame_cache_gpu_trim_deadline(renderer.animation_gpu));
    take(animation_frame_cache_gpu_trim_deadline(renderer.preview_animation_gpu));
    if (!held) take(d3d11_glyph_text_trim_deadline(renderer.glyph_text));
#if defined(__ANDROID__)
    take(gpu_surface_trim_deadline(&renderer.graphics.surface));
#endif
    // Only what renderer_media_maintain can act on: it does nothing without a device.
    if (renderer.hidden_since_ms && renderer.graphics.device && renderer.graphics.context1) {
        if (!renderer.hidden_media_released) take(renderer.hidden_since_ms + kHiddenMediaReleaseMs);
#if defined(_WIN32)
        else if (!renderer.hidden_memory_returned) take(renderer.hidden_since_ms + kHiddenMemoryReturnMs);
#endif
    }
    return deadline;
}

void renderer_set_shown(D3D11Renderer* renderer, bool shown, u64 now_ms) noexcept {
    if (shown) {
        renderer->hidden_since_ms = 0;
        renderer->hidden_media_released = false;
        renderer->hidden_memory_returned = false;
    } else if (!renderer->hidden_since_ms) {
        renderer->hidden_since_ms = now_ms ? now_ms : 1;
    }
}

bool renderer_glyph_atlas_take_stale(D3D11Renderer* renderer) noexcept {
    return d3d11_glyph_text_take_stale(&renderer->glyph_text);
}

#if defined(MAICORD_TOUCH_SHELL)
bool renderer_color_glyphs_due(const D3D11Renderer& renderer) noexcept {
    return d3d11_glyph_text_color_due(renderer.glyph_text);
}

#if defined(__ANDROID__)
void renderer_set_color_upload_budget(D3D11Renderer* renderer, u64 budget_ns) noexcept {
    d3d11_glyph_text_set_color_upload_budget(&renderer->glyph_text, budget_ns);
}

void renderer_end_color_prefetch(D3D11Renderer* renderer) noexcept {
    d3d11_glyph_text_end_color_prefetch(&renderer->glyph_text);
}

bool renderer_prewarm_glyph_pages(D3D11Renderer* renderer, u32 pages) noexcept {
    return d3d11_glyph_text_prewarm_pages(&renderer->glyph_text, renderer->graphics.context, pages);
}

void renderer_prefetch_color_emoji(D3D11Renderer* renderer, ConstSlice<Utf8View> glyphs, u32 style_flags,
                                   float width, float height) noexcept {
    // One emoji sequence shapes to a few glyphs in one or two runs.
    TextGlyph shaped_glyphs[32];
    TextRun runs[8];
    u16 clusters[64];
    ShapedText text{};
    if (!shaped_text_initialize(&text, {shaped_glyphs, 32}, {runs, 8}, {clusters, 64})) return;
    bool first = true;
    for (u32 i = 0; i < glyphs.count; ++i) {
        const Utf8View glyph = glyphs[i];
        if (!glyph.bytes || glyph.bytes > 64) continue;
        const TextStyleSpan span{0, glyph.bytes, style_flags};
        shaped_text_reset(&text);
        if (!text_shape_utf8(&renderer->glyph_text.system,
                             {glyph, {&span, 1}, maximum(width, 1.f), maximum(height, 1.f), TextWrapping::no_wrap,
                              TextOverflow::clip},
                             &text)
                 .ok())
            continue;
        if (!d3d11_glyph_text_prefetch_color(&renderer->glyph_text, text, renderer->dpi, first)) return;
        first = false;
    }
}
#endif
#endif

} // namespace maicord

