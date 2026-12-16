#include "renderer_draw.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/android/system_trace.hpp"
#include "maicord/core/time.hpp"
#include "renderer_interaction_state.hpp"
#include "renderer_layout.hpp"
#include "renderer_caption.hpp"
#include "maicord/render/d3d11/renderer_presentation.hpp"

#include "maicord/core/log_event.hpp"
#include "maicord/render/d3d11/draw_submission.hpp"
#include "maicord/render/d3d11/raster_clip.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "maicord/gpu/api.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/chat/messages/touch.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#endif

namespace maicord {
namespace {

#if defined(MAICORD_TOUCH_SHELL)
// Whether the stretch, a swiped row or the expression keyboard's grid (clipped to its window even at rest) poses
// scrolling content (stretch_pose.hpp).
inline bool stretch_posed(const D3D11Renderer& renderer) noexcept {
    return renderer_pose_moves(renderer.stretch) || ui_rect_has_area(renderer.stretch.window);
}
// The poses of a batch (renderer_pose_batch); none at rest. A posed batch draws under its posed clip and may touch all
// of it (it widens by none of its quads' bounds): its quads moved on the GPU only.
u32 batch_poses(const D3D11Renderer& renderer, RendererPoseStream stream, u32 batch, u32 first_quad,
                const UiRect& clip) noexcept {
    return stretch_posed(renderer) ? renderer_pose_batch(renderer.stretch, stream, batch, first_quad, clip) : 0;
}
#endif

#if defined(MAICORD_TOUCH_SHELL)
// The sign-in text draws within its card's content: the form scrolls under that edge, and a row it cuts is cut.
inline UiRect login_text_clip(const LoginScene& scene) noexcept {
    return login_scene_content_rectangle(scene, LoginElement::card);
}
#else
inline UiRect login_text_clip(const LoginScene& scene) noexcept {
    return login_scene_rectangle(scene, LoginElement::root);
}
#endif

struct LayerBatchRange {
    u32 first, end;
    float opacity;
    // Optional uniform scale about a DIP origin, then a DIP shift; nested opacities multiply.
    float scale = 1, origin_x = 0, origin_y = 0, shift_x = 0, shift_y = 0;
};
// A surface's opacity and its entrance/exit pose, for any of its batch ranges (span gives it one).
LayerBatchRange surface_pose(const D3D11Renderer& renderer, RendererLayerSurface surface, float opacity,
                             bool current) noexcept {
    if (!current) return {0, 0, opacity};
    const RendererLayerTransform& t = renderer.layer_transform[static_cast<u32>(surface)];
    return {0, 0, opacity, t.scale, t.origin_x, t.origin_y, t.shift_x, t.shift_y};
}
LayerBatchRange span(LayerBatchRange pose, u32 first, u32 end) noexcept {
    pose.first = first;
    pose.end = end;
    return pose;
}

// Where a pipeline's instances live in the instance ring: glyph instances [0, prefix) start at prefix_base and the
// rest at suffix_base; paint and media keep their whole stream from prefix_base (prefix ~0u), except paint
// [moved_first, moved_end) (stepped typing dots) at moved_base.
struct RingPlacement {
    u32 prefix, prefix_base, suffix_base;
    u32 moved_first, moved_end, moved_base;
};
// A run's pipeline and, on OpenGL ES (kGpuPagedBindings), the atlas page it samples: pages[0] of the glyph coverage
// and colour surfaces, or one page of each media atlas (identity, frame cache, preview; kRunNoPage for none).
inline constexpr u8 kRunNoPage = 0xFF;
struct RunTarget {
    DrawPipeline pipeline;
    u8 pages[3];
};

// A stream's binding state, the opacity of the bound layer, and its first `queued` runs not drawn yet (append_run)
// with the pixels each can touch. A stream starts without clearing the runs: none is read before it is written.
// `rings` holds each pipeline's placement (by DrawPipeline less one): upload_instances wrote the ring before the
// stream began, so the placement a draw writes is the one every queued run of its pipeline was made with.
struct DrawStream : DrawSubmissionState {
    D3D11Renderer* renderer;
    RingPlacement rings[3];
    struct {
        DrawRun run;
        RECT bounds;
        RunTarget target;
    } runs[32];
    u32 queued = 0;
    float opacity = 1;
};
static_assert(sizeof(DrawStream::runs[0]) == 44);

void flush_runs(DrawStream* stream) noexcept;

// Binds one layer transform unless it is already bound; the stream's runs draw under the layer they were built in.
bool bind_layer(D3D11Renderer* renderer, DrawStream* stream, const LayerBatchRange& layer) noexcept {
    if (layer.opacity == stream->opacity && layer.scale == renderer->draw_layer_scale &&
        layer.origin_x == renderer->draw_layer_origin_x && layer.origin_y == renderer->draw_layer_origin_y &&
        layer.shift_x == renderer->draw_layer_shift_x && layer.shift_y == renderer->draw_layer_shift_y)
        return true;
    flush_runs(stream);
    if (!d3d11_draw_pipeline_update_layer(renderer->pipeline, renderer->graphics.context, renderer->width,
                                          renderer->height, renderer->dpi, layer.opacity, layer.scale,
                                          layer.origin_x, layer.origin_y, layer.shift_x, layer.shift_y))
        return false;
    stream->opacity = layer.opacity;
    renderer->background_fx.layer_opacity = layer.opacity;
    renderer->effect.layer_opacity = layer.opacity;
    renderer->draw_layer_scale = layer.scale;
    renderer->draw_layer_origin_x = layer.origin_x;
    renderer->draw_layer_origin_y = layer.origin_y;
    renderer->draw_layer_shift_x = layer.shift_x;
    renderer->draw_layer_shift_y = layer.shift_y;
    return true;
}
// A batch-range draw callback: a context pointer and the function that draws
// [first, end) with it, so one non-template splitter serves paint, text and
// media.
struct BatchDraw {
    void* context;
    bool (*call)(void*, u32, u32) noexcept;
};

template <class F>
BatchDraw batch_draw(F* function) noexcept {
    return {function, [](void* context, u32 first, u32 end) noexcept {
                return (*static_cast<F*>(context))(first, end);
            }};
}

// Keeps, in order, the layers that change how their batches draw: a non-empty
// range with a factor or a pose. The others leave every draw as it is.
u32 moving_layers(LayerBatchRange* layers, u32 count) noexcept {
    u32 kept = 0;
    for (u32 index = 0; index < count; ++index) {
        const LayerBatchRange& layer = layers[index];
        if (layer.first < layer.end &&
            (layer.opacity != 1 || layer.scale != 1 || layer.shift_x != 0 || layer.shift_y != 0))
            layers[kept++] = layer;
    }
    return kept;
}

// Split only at a moving surface's existing batch boundaries. Geometry and
// instance buffers remain retained; one existing frame constant serves paint,
// glyphs and media. `layers` holds only moving layers (moving_layers).
bool draw_opacity_batches(D3D11Renderer* renderer, u32 first, u32 end, const LayerBatchRange* layers,
                          u32 layer_count, DrawStream* stream, BatchDraw draw) noexcept {
    while (first < end) {
        u32 next = end;
        LayerBatchRange bound{first, end, 1};
        for (u32 index = 0; index < layer_count; ++index) {
            // The setters keep opacity in [0, 1] and scale in (0, 1]; the modal's scale is at most 1.1.
            const LayerBatchRange& layer = layers[index];
            if (first >= layer.first && first < layer.end) {
                bound.opacity *= layer.opacity;
                if (layer.scale != 1)
                    bound.scale = layer.scale, bound.origin_x = layer.origin_x, bound.origin_y = layer.origin_y;
                if (layer.shift_x != 0 || layer.shift_y != 0)
                    bound.shift_x = layer.shift_x, bound.shift_y = layer.shift_y;
                next = minimum(next, layer.end);
            } else if (first < layer.first) {
                next = minimum(next, layer.first);
            }
        }
        if (!bind_layer(renderer, stream, bound) || !draw.call(draw.context, first, next)) return false;
        first = next;
    }
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
struct BatchHole {
    u32 first, end;
};
// Draws [first, end) with `draw`, less the batches of `holes` (ascending and apart): the parts around them.
template <class F>
bool draw_around(u32 first, u32 end, const BatchHole* holes, u32 count, F&& draw) noexcept {
    for (u32 i = 0; i < count; ++i) {
        const BatchHole& hole = holes[i];
        if (hole.first >= hole.end || hole.first >= end || hole.end <= first) continue;
        if (hole.first > first && !draw(first, hole.first)) return false;
        first = maximum(first, hole.end);
    }
    return first >= end || draw(first, end);
}
#endif

// Scissors of a scaled or shifted layer follow its geometry.
UiRect layer_clip(const D3D11Renderer& renderer, const UiRect& rect) noexcept {
    const float s = renderer.draw_layer_scale, dx = renderer.draw_layer_shift_x, dy = renderer.draw_layer_shift_y;
    if (s == 1 && dx == 0 && dy == 0) return rect;
    const float x = renderer.draw_layer_origin_x, y = renderer.draw_layer_origin_y;
    return {x + (rect.left - x) * s + dx, y + (rect.top - y) * s + dy, x + (rect.right - x) * s + dx,
            y + (rect.bottom - y) * s + dy};
}

bool intersect_scissor(RECT* rectangle, const RECT* damage) noexcept {
    if (damage) {
        rectangle->left = maximum(rectangle->left, damage->left);
        rectangle->top = maximum(rectangle->top, damage->top);
        rectangle->right = minimum(rectangle->right, damage->right);
        rectangle->bottom = minimum(rectangle->bottom, damage->bottom);
    }
    return rectangle->left < rectangle->right && rectangle->top < rectangle->bottom;
}

// State every pipeline shares: target, topology, rasterizer, blend, frame
// constants (VS b0) and sampler. Text and media rely on it as much as paint does.
void bind_shared_state(D3D11Renderer* renderer, DrawSubmissionState* submission) noexcept {
    auto* context = renderer->graphics.context;
    const auto& pipeline = renderer->pipeline;
    const float blend_factor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (!draw_submission_bind_shared(submission)) {
        if (draw_submission_rebind_blend(submission))
            gpu_set_blend(context, pipeline.ui_blend_state, blend_factor);
        return;
    }
    gpu_set_render_target(context, gpu_surface_target(&renderer->graphics.surface));
    gpu_set_strip_topology(context);
    gpu_set_raster(context, pipeline.ui_rasterizer_state);
    gpu_set_blend(context, pipeline.ui_blend_state, blend_factor);
    gpu_set_constants(context, GpuStage::vertex, 0, 1, &pipeline.ui_frame_buffer);
    gpu_set_samplers(context, GpuStage::pixel, 0, 1, &pipeline.glyph_sampler);
}

// Binds a pipeline right before its first draw in a pass, unless it is the
// bound one. Paint, media and glyphs all draw four-vertex strips.
void select_pipeline(D3D11Renderer* renderer, DrawSubmissionState* submission, DrawPipeline next) noexcept {
    bind_shared_state(renderer, submission);
    if (!draw_submission_select(submission, next)) return;
    auto* context = renderer->graphics.context;
    const auto& pipeline = renderer->pipeline;
    const u32 offset = 0;
    if (next == DrawPipeline::paint) {
        if (draw_submission_input(submission, next)) {
            const u32 stride = sizeof(PaintQuad);
            gpu_set_input_layout(context, pipeline.ui_input_layout);
            gpu_set_vertex_buffer(context, pipeline.instance_ring, stride, offset);
        }
        gpu_set_shader(context, pipeline.ui_vertex_shader);
        gpu_set_shader(context, pipeline.ui_pixel_shader);
        // Opaque gradient surfaces sample global DIP dimensions (b0) and the
        // background palette (b1) in ui_pixel; b1 is empty without a background.
        GpuBuffer* constants[2]{pipeline.ui_frame_buffer,
                                pipeline.background_active ? pipeline.background_buffer : nullptr};
        if (draw_submission_pixel_constants(submission, true, constants[1]))
            gpu_set_constants(context, GpuStage::pixel, 0, 2, constants);
        if (draw_submission_views(submission, next)) {
            GpuSrv* icon_view = renderer->icon_atlas.gpu.texture_view;
            gpu_set_srvs(context, GpuStage::pixel, 0, 1, &icon_view);
        }
    } else if (next == DrawPipeline::glyph) {
        if (draw_submission_input(submission, next)) {
            const u32 stride = sizeof(GlyphQuad);
            gpu_set_input_layout(context, pipeline.glyph_input_layout);
            gpu_set_vertex_buffer(context, pipeline.instance_ring, stride, offset);
        }
        gpu_set_shader(context, pipeline.glyph_vertex_shader);
        // A frame without text effect materials has no effect glyph: the shader without the effect paths draws it.
        gpu_set_shader(context, renderer->text_effect_count ? pipeline.glyph_pixel_shader
                                                            : pipeline.glyph_plain_pixel_shader);
        // UiBackground shares b1 with the optional glyph appearance constants.
        GpuBuffer* effects = renderer->text_effect_count ? renderer->text_effect_buffer : nullptr;
        if (draw_submission_pixel_constants(submission, false, effects))
            gpu_set_constants(context, GpuStage::pixel, 1, 1, &effects);
        if (draw_submission_views(submission, next)) {
            GpuSrv* glyph_views[]{renderer->glyph_text.gpu.texture_view,
                                  d3d11_glyph_text_color_view(renderer->glyph_text)};
            gpu_set_srvs(context, GpuStage::pixel, 0, 2, glyph_views);
        }
    } else {
        if (draw_submission_input(submission, next)) {
            const u32 stride = sizeof(MediaQuad);
            gpu_set_input_layout(context, pipeline.media_input_layout);
            gpu_set_vertex_buffer(context, pipeline.instance_ring, stride, offset);
        }
        gpu_set_shader(context, pipeline.media_vertex_shader);
        gpu_set_shader(context, pipeline.media_pixel_shader);
        if (draw_submission_views(submission, next)) {
            GpuSrv* media_views[3]{renderer->media_gpu.texture_view, renderer->animation_gpu.texture_view,
                                   renderer->media_gpu.preview_texture_view};
            gpu_set_srvs(context, GpuStage::pixel, 0, 3, media_views);
        }
    }
}

void set_scissor(D3D11Renderer* renderer, DrawSubmissionState* submission, const RasterClipRect& clip) noexcept {
    if (draw_submission_scissor(submission, clip)) {
        const LONG origin = static_cast<LONG>(renderer->target_origin_y);
        const GpuRect scissor{clip.left, clip.top + origin, clip.right, clip.bottom + origin};
        gpu_set_scissor(renderer->graphics.context, scissor);
    }
}

// A batch's clip in target pixels (`*pixels`), limited to the damage
// (`*scissor`); false when that is empty.
bool batch_scissor(const D3D11Renderer& renderer, const UiRect& clip, float pixel_scale, const RECT* damage,
                   RasterClipRect* scissor, RasterClipRect* pixels) noexcept {
    *pixels = raster_clip_rectangle(layer_clip(renderer, clip), pixel_scale, renderer.width, renderer.height);
    RECT rectangle{pixels->left, pixels->top, pixels->right, pixels->bottom};
    if (!intersect_scissor(&rectangle, damage)) return false;
    *scissor = {rectangle.left, rectangle.top, rectangle.right, rectangle.bottom};
    return true;
}

// A batch whose quads all lie inside its clip needs no clip scissor: the whole
// target (limited to the damage) lets neighbouring batches draw as one call.
// The paint and media vertex shaders draw exactly each quad's rectangle, under a moving layer moved by the layer's
// transform (layer_clip moves the clip the same way); a glyph text effect may move its quad, so the glyph caller
// rejects those.
// Returns the pixels the batch can touch: its scissor, or its quads in the damage.
RECT widen_scissor(const D3D11Renderer& renderer, const RECT* damage, const void* quads, u32 stride, u32 count,
                   const RasterClipRect& pixels, float pixel_scale, u32 sign_offset,
                   RasterClipRect* scissor) noexcept {
    RECT ink{scissor->left, scissor->top, scissor->right, scissor->bottom};
    RasterClipRect within{};
    const float s = renderer.draw_layer_scale;
    if (!draw_quads_within(quads, stride, count, pixels, pixel_scale * s,
                           (renderer.draw_layer_origin_x * (1 - s) + renderer.draw_layer_shift_x) * pixel_scale,
                           (renderer.draw_layer_origin_y * (1 - s) + renderer.draw_layer_shift_y) * pixel_scale,
                           renderer.width, renderer.height, sign_offset, &within))
        return ink;
    ink = {within.left, within.top, within.right, within.bottom};
    intersect_scissor(&ink, damage);
    RECT whole{0, 0, static_cast<LONG>(renderer.width), static_cast<LONG>(renderer.height)};
    if (intersect_scissor(&whole, damage)) *scissor = {whole.left, whole.top, whole.right, whole.bottom};
    return ink;
}
static_assert(__builtin_offsetof(PaintQuad, bottom) == 12 && __builtin_offsetof(GlyphQuad, bottom) == 12 &&
              __builtin_offsetof(MediaQuad, bottom) == 12);

void draw_instances(D3D11Renderer* renderer, const RingPlacement& ring, u32 first, u32 end) noexcept {
    auto* context = renderer->graphics.context;
    if (first < end && first < ring.prefix) {
        gpu_draw_instanced(context, 4, minimum(end, ring.prefix) - first, 0, ring.prefix_base + first);
        ++renderer->draw_calls_last_frame;
    }
    if (first < end && end > ring.prefix) {
        const u32 from = maximum(first, ring.prefix);
        gpu_draw_instanced(context, 4, end - from, 0, ring.suffix_base + (from - ring.prefix));
        ++renderer->draw_calls_last_frame;
    }
}

// One merged run: binds what its pipeline, atlas pages (OpenGL ES: RunTarget::pages) and scissor still need, then
// draws it (a run straddling the glyph ring's retained prefix or moved paint takes more calls).
void draw_run(DrawStream* stream, const RunTarget& target, const DrawRun& run) noexcept {
    D3D11Renderer* renderer = stream->renderer;
    select_pipeline(renderer, stream, target.pipeline);
    if constexpr (kGpuPagedBindings) {
        if (target.pipeline == DrawPipeline::glyph) {
            const GpuPagedTexture* color = d3d11_glyph_text_color_surface(renderer->glyph_text);
            GpuSrv* views[2]{gpu_paged_texture_binding_view(renderer->glyph_text.gpu.surface, target.pages[0]),
                             color ? gpu_paged_texture_binding_view(color, target.pages[0]) : nullptr};
            gpu_set_srvs(renderer->graphics.context, GpuStage::pixel, 0, 2, views);
        } else if (target.pipeline == DrawPipeline::media) {
            const GpuPagedTexture* const surfaces[3]{renderer->media_gpu.surface, renderer->animation_gpu.surface,
                                                     renderer->media_gpu.preview_surface};
            GpuSrv* views[3]{};
            for (u32 slot = 0; slot < 3; ++slot)
                views[slot] = target.pages[slot] != kRunNoPage && surfaces[slot]
                                  ? gpu_paged_texture_binding_view(surfaces[slot], target.pages[slot])
                                  : nullptr;
            gpu_set_srvs(renderer->graphics.context, GpuStage::pixel, 0, 3, views);
        }
    }
    set_scissor(renderer, stream, run.scissor);
    const RingPlacement& ring = stream->rings[static_cast<u32>(target.pipeline) - 1];
    if (run.first >= ring.moved_end || run.end <= ring.moved_first) {
        draw_instances(renderer, ring, run.first, run.end);
        return;
    }
    const u32 first = maximum(run.first, ring.moved_first), end = minimum(run.end, ring.moved_end);
    draw_instances(renderer, ring, run.first, first);
    gpu_draw_instanced(renderer->graphics.context, 4, end - first, 0,
                       ring.moved_base + (first - ring.moved_first));
    ++renderer->draw_calls_last_frame;
    draw_instances(renderer, ring, end, run.end);
}

// Draws the stream's runs in order: before anything else draws and before a layer
// binds.
void flush_runs(DrawStream* stream) noexcept {
    for (u32 index = 0; index < stream->queued; ++index)
        draw_run(stream, stream->runs[index].target, stream->runs[index].run);
    stream->queued = 0;
}

// Adds [first, end) under `scissor`, touching `bounds` (no pixel: its quads lie outside the damage), to the stream's
// runs. Draws on different pixels give the same picture in either order, so the range joins the last run of its
// pipeline past runs of other pipelines it does not touch (WebRender's batch look-back): fewer pipeline switches.
// On OpenGL ES it joins that run only when both sample the same atlas pages.
void append_run(DrawStream* stream, const RunTarget& target, const RasterClipRect& scissor, RECT bounds, u32 first,
                u32 end) noexcept {
    DrawStream& s = *stream;
    RECT shared = bounds;
    if (first >= end || !intersect_scissor(&shared, nullptr)) return;
    if (s.queued == 32) flush_runs(&s);
    u32 at = s.queued;
    while (at && s.runs[at - 1].target.pipeline != target.pipeline &&
           !intersect_scissor(&(shared = bounds), &s.runs[at - 1].bounds))
        --at;
    if (!at || s.runs[at - 1].target.pipeline != target.pipeline) {
        at = s.queued;
    } else if ((!kGpuPagedBindings || bytes_equal(s.runs[at - 1].target.pages, target.pages, sizeof target.pages)) &&
               draw_run_extend(&s.runs[at - 1].run, scissor, first, end - first)) {
        RECT& joined = s.runs[at - 1].bounds;
        joined = {minimum(joined.left, bounds.left), minimum(joined.top, bounds.top),
                  maximum(joined.right, bounds.right), maximum(joined.bottom, bounds.bottom)};
        return;
    }
    for (u32 index = s.queued++; index > at; --index) s.runs[index] = s.runs[index - 1];
    s.runs[at] = {{scissor, first, end}, bounds, target};
}

bool draw_gpu_media(D3D11Renderer* renderer, DrawStream* submission, u32 first_batch, u32 end_batch,
                    const RECT* damage) noexcept {
    if (renderer->media_quad_count == 0) return true;
    if (!renderer->media_atlas || !renderer->media_gpu.texture_view ||
        !renderer->pipeline.media_pixel_shader || first_batch > end_batch || end_batch > renderer->media_batch_count)
        return false;
    const float pixel_scale = static_cast<float>(renderer->dpi) / 96.0f;
    submission->rings[static_cast<u32>(DrawPipeline::media) - 1] = {~0u, renderer->media_ring_base, 0, 0, 0, 0};
    const RunTarget target{DrawPipeline::media};
    if constexpr (kGpuPagedBindings) {
        // Each page is its own texture: a run samples one page of each atlas (identity, frame cache, preview),
        // and ends where a quad samples another page of an atlas the run already samples.
        RunTarget run = target;
        run.pages[0] = run.pages[1] = run.pages[2] = kRunNoPage;
        for (u32 index = first_batch; index < end_batch; ++index) {
            const MediaDrawBatch& batch = renderer->media_draw.batch_data[index];
            RasterClipRect scissor{}, pixels{};
#if defined(MAICORD_TOUCH_SHELL)
            const u32 posed = batch_poses(*renderer, RendererPoseStream::media, index, batch.first_quad, batch.clip);
            const UiRect clip = renderer_pose_clip(renderer->stretch, posed, batch.clip);
#else
            const UiRect& clip = batch.clip;
            constexpr u32 posed = 0;
#endif
            if (!batch_scissor(*renderer, clip, pixel_scale, damage, &scissor, &pixels)) continue;
            const RECT bounds = widen_scissor(*renderer, damage, renderer->media_draw.quad_data + batch.first_quad,
                                              sizeof(MediaQuad), posed ? 0 : batch.quad_count, pixels, pixel_scale,
                                              kDrawQuadNoSign, &scissor);
            const u32 end = batch.first_quad + batch.quad_count;
            u32 first = batch.first_quad;
            for (u32 quad = first; quad < end; ++quad) {
                const MediaQuad& source = renderer->media_draw.quad_data[quad];
                const u32 slot = source.u0 < 0 ? 1u : source.v0 < 0 ? 2u : 0u;
                const u8 page = renderer->media_draw.binding_data[quad];
                if (run.pages[slot] != kRunNoPage && run.pages[slot] != page) {
                    append_run(submission, run, scissor, bounds, first, quad);
                    run.pages[0] = run.pages[1] = run.pages[2] = kRunNoPage;
                    first = quad;
                }
                run.pages[slot] = page;
            }
            append_run(submission, run, scissor, bounds, first, end);
            renderer->media_draws_last_frame += batch.quad_count;
        }
        return true;
    }
    for (u32 index = first_batch; index < end_batch; ++index) {
        const MediaDrawBatch& batch = renderer->media_draw.batch_data[index];
        RasterClipRect scissor{}, pixels{};
#if defined(MAICORD_TOUCH_SHELL)
        const u32 posed = batch_poses(*renderer, RendererPoseStream::media, index, batch.first_quad, batch.clip);
        const UiRect clip = renderer_pose_clip(renderer->stretch, posed, batch.clip);
#else
        const UiRect& clip = batch.clip;
        constexpr u32 posed = 0;
#endif
        if (batch_scissor(*renderer, clip, pixel_scale, damage, &scissor, &pixels)) {
            const RECT bounds = widen_scissor(*renderer, damage, renderer->media_draw.quad_data + batch.first_quad,
                                              sizeof(MediaQuad), posed ? 0 : batch.quad_count, pixels, pixel_scale,
                                              kDrawQuadNoSign, &scissor);
            append_run(submission, target, scissor, bounds, batch.first_quad, batch.first_quad + batch.quad_count);
            renderer->media_draws_last_frame += batch.quad_count;
        }
    }
    return true;
}

bool draw_gpu_text(D3D11Renderer* renderer, DrawStream* submission, u32 first_batch, u32 end_batch,
                   const RECT* damage) noexcept {
    const bool content = renderer->content_text != nullptr;
    const u32 quad_count =
        content ? renderer->content_text->quad_count : renderer->glyph_text.title_quad_count;
    const u32 batch_count = content ? renderer->content_text->batch_count : 1;
    if (first_batch > end_batch || end_batch > batch_count) return false;
    if (first_batch == end_batch) return true;
    if (!renderer->glyph_text.ready || quad_count == 0) return true;
    if (content && (!renderer->content_text->quads || !renderer->content_text->batches)) return false;
    const UiLayoutNode* title = content || renderer->login_visible || !renderer->ui_scene
                                    ? nullptr
                                    : ui_scene_node(*renderer->ui_scene, UiSemantic::title_bar);
    if (!content && !renderer->login_visible && !title) return false;
    // upload_instances wrote the stream: instances [0, prefix) live at prefix_base, the rest at suffix_base.
    const u32 prefix = minimum(renderer->uploaded_text_prefix, quad_count);
    const u32 prefix_base = renderer->uploaded_text_prefix_base;
    const u32 suffix_base = renderer->uploaded_text_suffix_base;
    const u64 written = renderer->pipeline.instance_ring_end / sizeof(GlyphQuad);
    if (static_cast<u64>(prefix_base) + prefix > written ||
        static_cast<u64>(suffix_base) + (quad_count - prefix) > written)
        return false;
    const float pixel_scale = static_cast<float>(renderer->dpi) / 96.0f;
    submission->rings[static_cast<u32>(DrawPipeline::glyph) - 1] = {prefix, prefix_base, suffix_base, 0, 0, 0};
    RunTarget target{DrawPipeline::glyph};
    // OpenGL ES: a run samples one page of the coverage and colour surfaces and ends where a glyph lies in another.
    const GlyphQuad* const quads = content ? renderer->content_text->quads : renderer->glyph_text.title_quads;
    [[maybe_unused]] u32 page = kGlyphQuadNoPage;
    for (u32 index = first_batch; index < end_batch; ++index) {
        const GlyphDrawBatch batch =
            content ? renderer->content_text->batches[index]
                    : GlyphDrawBatch{renderer->login_visible
                                         ? login_text_clip(*renderer->login_scene)
                                         : title->rectangle,
                                     0, quad_count};
        if (batch.quad_count == 0 || batch.first_quad > quad_count ||
            batch.quad_count > quad_count - batch.first_quad)
            return false;
        RasterClipRect scissor{}, pixels{};
#if defined(MAICORD_TOUCH_SHELL)
        const u32 posed =
            content ? batch_poses(*renderer, RendererPoseStream::text, index, batch.first_quad, batch.clip) : 0;
        const UiRect clip = renderer_pose_clip(renderer->stretch, posed, batch.clip);
#else
        const UiRect& clip = batch.clip;
        constexpr u32 posed = 0;
#endif
        if (batch_scissor(*renderer, clip, pixel_scale, damage, &scissor, &pixels)) {
            // Plain glyphs wholly inside their clip need no scissor; a negative
            // red selects a text effect whose vertex shader moves the glyph.
            const RECT bounds = widen_scissor(*renderer, damage, quads + batch.first_quad, sizeof(GlyphQuad),
                                              !posed && content ? batch.quad_count : 0, pixels, pixel_scale,
                                              __builtin_offsetof(GlyphQuad, color.red), &scissor);
            const u32 end = batch.first_quad + batch.quad_count;
            if constexpr (kGpuPagedBindings) {
                u32 first = batch.first_quad;
                for (u32 quad = first; quad < end; ++quad) {
                    const u32 quad_page = glyph_quad_page(quads[quad], renderer->glyph_text.allocator.page_count);
                    if (quad_page == kGlyphQuadNoPage) continue;
                    if (page != kGlyphQuadNoPage && page != quad_page) {
                        target.pages[0] = static_cast<u8>(page);
                        append_run(submission, target, scissor, bounds, first, quad);
                        first = quad;
                    }
                    page = quad_page;
                }
                target.pages[0] = static_cast<u8>(page == kGlyphQuadNoPage ? 0u : page);
                append_run(submission, target, scissor, bounds, first, end);
            } else {
                append_run(submission, target, scissor, bounds, batch.first_quad, end);
            }
        }
    }
    return true;
}

bool draw_paint_batches(D3D11Renderer* renderer, DrawStream* submission, u32 first_batch,
                        u32 end_batch, float pixel_scale, const RECT* damage) noexcept {
    if (first_batch > end_batch || end_batch > renderer->paint_stream.batch_count) return false;
    if (first_batch == end_batch) return true;
    auto* context = renderer->graphics.context;
    const auto& dots = renderer->typing_dots;
    const bool moved = dots.paint.quads && dots.moved;
    const u32 moved_first = moved ? dots.paint.first_quad : 0;
    submission->rings[static_cast<u32>(DrawPipeline::paint) - 1] = {
        ~0u, renderer->paint_ring_base, 0, moved_first, moved ? moved_first + dots.paint.quads : 0, dots.gpu_first};
    const RunTarget target{DrawPipeline::paint};
    // The background effect draws over each canvas right after its base fill,
    // before the quads (and later text and media) that follow it.
    const bool package = renderer->effect.active;
    const bool effects = renderer->background_fx.mask || package;
    // A canvas quad with a radius is a live tile (a store preview): only a package effect fills it.
    const auto effect_canvas = [&](u32 quad) noexcept {
        const PaintQuad& canvas = renderer->paint_stream.quads[quad];
        return ui_background_canvas_quad(canvas) && (!(canvas.radius > 0) || package);
    };
    for (u32 index = first_batch; index < end_batch; ++index) {
        const PaintBatch& batch = renderer->paint_stream.batches[index];
        if (batch.quad_count == 0) continue;
        const PaintClip& clip = renderer->paint_stream.clips[batch.clip_index];
        // A scrim over the whole content opens its batch (it follows the
        // overlay's clip); the window caption dims with it.
        const PaintQuad& lead = renderer->paint_stream.quads[batch.first_quad];
        if (lead.left <= 0 && lead.top <= 0 && lead.right * pixel_scale >= static_cast<float>(renderer->width) &&
            lead.bottom * pixel_scale >= static_cast<float>(renderer->height) && lead.radius == 0 &&
            lead.border_width == 0 && lead.reserved_x != kUiBackgroundCanvasMarker)
            d3d11_renderer_caption_note_scrim(renderer, lead.fill, renderer->background_fx.layer_opacity);
        RasterClipRect scissor{}, pixels{};
#if defined(MAICORD_TOUCH_SHELL)
        const UiRect rest{clip.left, clip.top, clip.right, clip.bottom};
        const u32 posed = batch_poses(*renderer, RendererPoseStream::paint, index, batch.first_quad, rest);
        if (!batch_scissor(*renderer, renderer_pose_clip(renderer->stretch, posed, rest), pixel_scale, damage, &scissor,
                           &pixels)) {
#else
        constexpr u32 posed = 0;
        if (!batch_scissor(*renderer, UiRect{clip.left, clip.top, clip.right, clip.bottom}, pixel_scale, damage,
                           &scissor, &pixels)) {
#endif
            continue;
        }
        u32 first = batch.first_quad;
        const u32 end = batch.first_quad + batch.quad_count;
        u32 quad = effects ? first : end;
        while (quad < end && !effect_canvas(quad)) ++quad;
        const RECT bounds = widen_scissor(*renderer, damage, renderer->paint_stream.quads + batch.first_quad,
                                          sizeof(PaintQuad), quad == end && !posed ? batch.quad_count : 0, pixels,
                                          pixel_scale, kDrawQuadNoSign, &scissor);
        for (; quad < end; ++quad) {
            if (!effect_canvas(quad)) continue;
            const PaintQuad& canvas = renderer->paint_stream.quads[quad];
            append_run(submission, target, scissor, bounds, first, quad + 1);
            flush_runs(submission);
            set_scissor(renderer, submission, scissor);
            first = quad + 1;
#if defined(MAICORD_TOUCH_SHELL)
            // A live tile (a store preview) in posed content draws where its plate does.
            PaintQuad tile = canvas;
            renderer_pose_quad(renderer->stretch, posed, &tile, &renderer->paint_stream.scrollbar_tracks);
            UiRect rectangle{tile.left, tile.top, tile.right, tile.bottom};
            // Under a moving layer (a sliding page, a dragged sheet) the stars stay where the screen has them, as the
            // backdrop does (draw_pipeline.cpp's write_frame): their canvas where the layer shows it, drawn unmoved.
            const bool screen = !package && (renderer->draw_layer_scale != 1 || renderer->draw_layer_shift_x != 0 ||
                                             renderer->draw_layer_shift_y != 0);
            const auto layer = [&, renderer](bool moved) noexcept {
                return d3d11_draw_pipeline_update_layer(
                    renderer->pipeline, context, renderer->width, renderer->height, renderer->dpi,
                    submission->opacity, moved ? renderer->draw_layer_scale : 1,
                    moved ? renderer->draw_layer_origin_x : 0, moved ? renderer->draw_layer_origin_y : 0,
                    moved ? renderer->draw_layer_shift_x : 0, moved ? renderer->draw_layer_shift_y : 0);
            };
            if (screen) {
                rectangle = layer_clip(*renderer, rectangle);
                if (!layer(false)) return false;
            }
#else
            const UiRect rectangle{canvas.left, canvas.top, canvas.right, canvas.bottom};
#endif
            if (package ? d3d11_effect_draw(&renderer->effect, context, rectangle, quad, canvas.radius)
                        : d3d11_background_fx_draw(&renderer->background_fx, context, rectangle, quad)) {
                ++renderer->draw_calls_last_frame;
                // The effect bound its own shaders, constants and blend state; a package effect also bound
                // the pixel views.
                draw_submission_reset_pipeline(submission, package);
            }
#if defined(MAICORD_TOUCH_SHELL)
            if (screen && !layer(true)) return false;
#endif
        }
        append_run(submission, target, scissor, bounds, first, end);
    }
    return true;
}

bool settings_modal_visible(const D3D11Renderer& renderer) noexcept {
    return renderer_settings_page_visible(renderer) &&
           renderer.settings_scene->presentation != UiSettingsPresentation::layer
#if defined(MAICORD_TOUCH_SHELL)
           && !(renderer.settings_scene->stack_width > 0)
#endif
        ;
}
// Full-window layers enter over the frozen shell, which recedes and fades.
bool settings_layer_entrance(const D3D11Renderer& renderer) noexcept {
    return renderer_settings_page_visible(renderer) &&
           renderer.settings_scene->presentation == UiSettingsPresentation::layer &&
           renderer.settings_modal_progress < 1;
}
// The touch shell's settings and search pages slide over the frozen shell (touch_stack_pose's backdrop).
bool settings_backdrop_wanted(const D3D11Renderer& renderer) noexcept {
    return !renderer.login_visible && (settings_modal_visible(renderer) || settings_layer_entrance(renderer)
#if defined(MAICORD_TOUCH_SHELL)
                                       || (renderer.stack_backdrop && (renderer_settings_page_visible(renderer) ||
                                                                       d3d11_renderer_active(renderer.search_scene)))
#endif
                                      );
}
// The shell as it draws with no modal open: the modal, its choice popup and
// forms, and the transient overlays that opening a modal dismisses are
// unbound for the scope, and on the touch shell the search page, which slides
// over the frozen shell and never lies under the settings pages (the details
// page's results are part of the page and stay). hide_text also hides the
// modal's text bank, which the shell stamp must not observe.
struct ShellBackdropView {
    D3D11Renderer* renderer;
    const UiSettingsScene* settings;
    const UiThemeEditorScene* editor;
    const PopupScene* popup;
    TextFormSurface* text_form;
    ForumPostSurface* forum_form;
    const UiTooltipScene* tooltip;
    const UiToastScene* toast;
    const UiWidgetManager* focus;
    const UiImageViewer* image;
    ProfileScene* profile;
    const MessageActionBar* bar;
    const ReactionViewer* reactions;
    RendererTextStorage* text;
#if defined(MAICORD_TOUCH_SHELL)
    const UiSearchScene* search;
    float stack[4], lift;
    bool overlap;
#endif
    ShellBackdropView(D3D11Renderer* owner, bool hide_text) noexcept
        : renderer(owner), settings(owner->settings_scene), editor(owner->theme_editor_scene),
          popup(owner->popup_scene), text_form(owner->text_form), forum_form(owner->forum_form),
          tooltip(owner->tooltip_scene), toast(owner->toast_scene), focus(owner->focus_owner),
          image(owner->image_viewer),
          profile(owner->profile_scene), bar(owner->message_action_bar), reactions(owner->reaction_viewer),
          text(owner->content_text) {
#if defined(MAICORD_TOUCH_SHELL)
        // The frozen shell is a page at rest: no shift, split, scrim or lift, and no modal's or slide's layers (else
        // a refresh while the modal moves draws the shell again `rise` lower under the risen part).
        stack[0] = owner->stack_under_shift, stack[1] = owner->stack_over_shift, stack[2] = owner->stack_split,
        stack[3] = owner->stack_scrim, overlap = owner->stack_overlap, lift = owner->lift;
        owner->stack_under_shift = owner->stack_over_shift = owner->stack_split = owner->stack_scrim = 0;
        owner->stack_overlap = false;
        owner->lift = 0;
        search = owner->search_scene;
        if (search && search->content && !search->content->touch_details) owner->search_scene = nullptr;
#endif
        owner->settings_scene = nullptr;
        owner->theme_editor_scene = nullptr;
        owner->popup_scene = nullptr;
        owner->text_form = nullptr;
        owner->forum_form = nullptr;
        owner->tooltip_scene = nullptr;
        owner->toast_scene = nullptr;
        owner->focus_owner = nullptr;
        owner->image_viewer = nullptr;
        owner->profile_scene = nullptr;
        owner->message_action_bar = nullptr;
        owner->reaction_viewer = nullptr;
        if (hide_text) owner->content_text = nullptr;
    }
    ~ShellBackdropView() noexcept {
        D3D11Renderer* const owner = renderer;
        owner->settings_scene = settings;
        owner->theme_editor_scene = editor;
        owner->popup_scene = popup;
        owner->text_form = text_form;
        owner->forum_form = forum_form;
        owner->tooltip_scene = tooltip;
        owner->toast_scene = toast;
        owner->focus_owner = focus;
        owner->image_viewer = image;
        owner->profile_scene = profile;
        owner->message_action_bar = bar;
        owner->reaction_viewer = reactions;
        owner->content_text = text;
#if defined(MAICORD_TOUCH_SHELL)
        owner->stack_under_shift = stack[0], owner->stack_over_shift = stack[1], owner->stack_split = stack[2],
        owner->stack_scrim = stack[3], owner->stack_overlap = overlap, owner->lift = lift;
        owner->search_scene = search;
#endif
    }
    ShellBackdropView(const ShellBackdropView&) = delete;
    ShellBackdropView& operator=(const ShellBackdropView&) = delete;
};
// Every input the shell frame depends on, as its own present would observe
// it (spinner phases included), plus the message text projection: the modal
// owns the text bank, so the shell's text revision is not observable here.
RendererPresentationStamp shell_backdrop_stamp(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const ShellBackdropView view(renderer, true);
    auto stamp = renderer_capture_presentation_stamp(*renderer, theme);
    const u64 projection = renderer->message_text ? renderer->message_text->projection_signature : 0;
    stamp.primary = hash64_mix(stamp.primary, projection);
    return stamp;
}
// A new frame of media the backdrop drew, pending since its last present.
bool shell_backdrop_media_changed(const D3D11Renderer& renderer) noexcept {
    if (!renderer.presentation_damage.dirty_media_count) return false;
    for (u32 i = 0; i < renderer.settings_backdrop_media_count; ++i)
        if (presentation_damage_media_pending(renderer.presentation_damage, renderer.settings_backdrop_media[i],
                                              renderer.settings_backdrop_media_domain[i]))
            return true;
    return false;
}
void release_backdrop_target(D3D11Renderer* renderer) noexcept {
    gpu_release(renderer->settings_backdrop_target);
    gpu_release(renderer->settings_backdrop_view);
    gpu_release(renderer->settings_backdrop);
    renderer->settings_backdrop_valid = false;
}
// Clears the swap chain target to the theme's base. That also wipes the caption; it redraws after the stream.
void clear_target(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const float color[4]{theme.base_lowest.red, theme.base_lowest.green, theme.base_lowest.blue, 1};
    gpu_clear_rtv(renderer->graphics.context, gpu_surface_target(&renderer->graphics.surface), color);
    d3d11_renderer_caption_invalidate(renderer);
}
// One render target the size of the content, in the back buffer's format, with its view, and the one-quad vertex
// buffer that draws it (made once).
bool create_content_target(D3D11Renderer* renderer, GpuTexture** texture, GpuSrv** view, GpuRtv** target,
                           GpuBuffer** quad) noexcept {
    GpuDevice* device = renderer->graphics.device;
    const GpuFormat format = gpu_surface_format(&renderer->graphics.surface);
    return gpu_ok(gpu_texture_create(
               device, {renderer->width, renderer->height, format, GpuUsage::default_, gpu_bind_srv | gpu_bind_rtv},
               nullptr, texture)) &&
           gpu_ok(gpu_srv_create(device, *texture, {GpuViewKind::texture, format}, view)) &&
           gpu_ok(gpu_rtv_create(device, *texture, target)) &&
           (*quad || gpu_ok(gpu_buffer_create(device, {sizeof(MediaQuad), GpuUsage::dynamic, gpu_bind_vertex, false},
                                              nullptr, quad)));
}
bool create_backdrop_target(D3D11Renderer* renderer) noexcept {
    if (renderer->settings_backdrop && renderer->settings_backdrop_width == renderer->width &&
        renderer->settings_backdrop_height == renderer->height)
        return true;
    release_backdrop_target(renderer);
    const GpuSurface& surface = renderer->graphics.surface;
    if (gpu_surface_width(&surface) != renderer->width ||
        gpu_surface_height(&surface) != renderer->height + renderer->target_origin_y ||
        !create_content_target(renderer, &renderer->settings_backdrop, &renderer->settings_backdrop_view,
                               &renderer->settings_backdrop_target, &renderer->settings_backdrop_quad)) {
        release_backdrop_target(renderer);
        return false;
    }
    renderer->settings_backdrop_width = renderer->width;
    renderer->settings_backdrop_height = renderer->height;
    return true;
}
bool draw_settings_backdrop(D3D11Renderer* renderer, DrawSubmissionState* submission, const Theme& theme,
                            const RECT* damage) noexcept {
    const bool layer = settings_layer_entrance(*renderer);
    if (!settings_modal_visible(*renderer) && !layer) return true;
    // A shell that has not drawn yet leaves the theme's base. A backdrop from
    // before a resize stretches until the shell draws at the new size.
    if (renderer->settings_backdrop_valid ? layer : !damage) clear_target(renderer, theme);
    if (!renderer->settings_backdrop_valid) return true;
    void* mapped = gpu_map(renderer->graphics.context, renderer->settings_backdrop_quad, GpuMap::discard, nullptr);
    if (!mapped) return false;
    const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const float width = static_cast<float>(renderer->width) * dips;
    const float height = static_cast<float>(renderer->height) * dips;
    // Layer entrance: the shell shrinks to 93% about the centre and stays
    // opaque; the layer fading in over it is the cross-fade (fading both
    // would dip through the cleared base).
    const float progress = layer ? renderer->settings_modal_progress : 0;
    const float inset = .035f * progress;
    const UiRect shell{width * inset, height * inset, width * (1 - inset), height * (1 - inset)};
    *static_cast<MediaQuad*>(mapped) = {shell.left, shell.top, shell.right, shell.bottom, 0, 0, 1, 1,
                                        1, 0, 0, 0, shell};
    gpu_unmap(renderer->graphics.context, renderer->settings_backdrop_quad);
    auto* context = renderer->graphics.context;
    bind_shared_state(renderer, submission);
    draw_submission_bind_other(submission);
    gpu_set_input_layout(context, renderer->pipeline.media_input_layout);
    gpu_set_vertex_buffer(context, renderer->settings_backdrop_quad, sizeof(MediaQuad), 0);
    gpu_set_shader(context, renderer->pipeline.media_vertex_shader);
    gpu_set_shader(context, renderer->pipeline.media_pixel_shader);
    GpuSrv* views[3]{renderer->settings_backdrop_view, nullptr, nullptr};
    gpu_set_srvs(context, GpuStage::pixel, 0, 3, views);
    RECT scissor{0, 0, static_cast<LONG>(renderer->width), static_cast<LONG>(renderer->height)};
    if (intersect_scissor(&scissor, damage)) {
        set_scissor(renderer, submission, {scissor.left, scissor.top, scissor.right, scissor.bottom});
        gpu_draw_instanced(context, 4, 1, 0, 0);
        ++renderer->draw_calls_last_frame;
    }
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
// One quad through the media shaders: `quad` written to `buffer`, `view` sampled, `part` (target pixels) the scissor.
bool draw_view_quad(D3D11Renderer* renderer, DrawStream* stream, GpuBuffer* buffer, GpuSrv* view, const MediaQuad& quad,
                    const RECT& part) noexcept {
    flush_runs(stream);
    if (!bind_layer(renderer, stream, LayerBatchRange{0, 0, 1})) return false;
    auto* context = renderer->graphics.context;
    void* mapped = gpu_map(context, buffer, GpuMap::discard, nullptr);
    if (!mapped) return false;
    *static_cast<MediaQuad*>(mapped) = quad;
    gpu_unmap(context, buffer);
    bind_shared_state(renderer, stream);
    draw_submission_bind_other(stream);
    gpu_set_input_layout(context, renderer->pipeline.media_input_layout);
    gpu_set_vertex_buffer(context, buffer, sizeof(MediaQuad), 0);
    gpu_set_shader(context, renderer->pipeline.media_vertex_shader);
    gpu_set_shader(context, renderer->pipeline.media_pixel_shader);
    GpuSrv* views[3]{view, nullptr, nullptr};
    gpu_set_srvs(context, GpuStage::pixel, 0, 3, views);
    set_scissor(renderer, stream, {part.left, part.top, part.right, part.bottom});
    gpu_draw_instanced(context, 4, 1, 0, 0);
    ++renderer->draw_calls_last_frame;
    return true;
}

// The frozen shell as the lower page of a transition into or out of the settings pages: the backdrop's picture
// shifted by `shift` DIPs into `part` (target pixels). Without a frozen shell yet the frame keeps the theme's base.
bool draw_stack_backdrop(D3D11Renderer* renderer, DrawStream* stream, const Theme& theme, const RECT& part,
                         float shift) noexcept {
    if (!renderer->settings_backdrop_valid) {
        clear_target(renderer, theme);
        return true;
    }
    const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const UiRect shell{shift, 0, static_cast<float>(renderer->width) * dips + shift,
                       static_cast<float>(renderer->height) * dips};
    return draw_view_quad(renderer, stream, renderer->settings_backdrop_quad, renderer->settings_backdrop_view,
                          {shell.left, shell.top, shell.right, shell.bottom, 0, 0, 1, 1, 1, 0, 0, 0, shell}, part);
}

// The copy of the screen at rest that a slide draws as its outgoing page (renderer_set_stack_layers): one target the
// size of the content, kept while the slide runs (renderer_trim_settings_backdrop releases it at rest).
void release_ghost_target(D3D11Renderer* renderer) noexcept {
    gpu_release(renderer->stack_ghost_target);
    gpu_release(renderer->stack_ghost_view);
    gpu_release(renderer->stack_ghost_texture);
    renderer->stack_ghost_drawn = 0;
}
bool create_ghost_target(D3D11Renderer* renderer) noexcept {
    if (renderer->stack_ghost_texture && renderer->stack_ghost_width == renderer->width &&
        renderer->stack_ghost_height == renderer->height)
        return true;
    release_ghost_target(renderer);
    if (!create_content_target(renderer, &renderer->stack_ghost_texture, &renderer->stack_ghost_view,
                               &renderer->stack_ghost_target, &renderer->stack_ghost_quad)) {
        release_ghost_target(renderer);
        return false;
    }
    renderer->stack_ghost_width = renderer->width;
    renderer->stack_ghost_height = renderer->height;
    return true;
}
// The copy shifted by `shift` DIPs at `opacity` into `part` (target pixels), as the stack backdrop draws.
bool draw_stack_ghost(D3D11Renderer* renderer, DrawStream* stream, const RECT& part, float shift,
                      float opacity) noexcept {
    if (renderer->stack_ghost_drawn != renderer->stack_ghost_serial || !renderer->stack_ghost_view)
        return true;
    const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const UiRect page{shift, 0, static_cast<float>(renderer->width) * dips + shift,
                      static_cast<float>(renderer->height) * dips};
    return draw_view_quad(renderer, stream, renderer->stack_ghost_quad, renderer->stack_ghost_view,
                          {page.left, page.top, page.right, page.bottom, 0, 0, 1, 1, opacity, 0, 0, 0, page}, part);
}

// The closed sheet's copy (renderer_capture_sheet_ghost), taken from the target at the end of the frame that still
// shows the sheet: its rectangle snapped to the target's pixels. Without the texture the sheet closes as it is.
void capture_sheet_ghost(D3D11Renderer* renderer) noexcept {
    if (!renderer->sheet_ghost_capture) return;
    renderer->sheet_ghost_capture = false;
    const float scale = static_cast<float>(maximum<u32>(renderer->dpi, 1)) / 96.f;
    const UiRect r = renderer->sheet_ghost_rect;
    const auto pixel = [](float value, u32 limit) noexcept {
        return static_cast<u32>(minimum(static_cast<float>(limit), maximum(0.f, value + .5f)));
    };
    const u32 left = pixel(r.left * scale, renderer->width), right = pixel(r.right * scale, renderer->width),
              top = pixel(r.top * scale, renderer->height), bottom = pixel(r.bottom * scale, renderer->height);
    GpuDevice* device = renderer->graphics.device;
    const GpuFormat format = gpu_surface_format(&renderer->graphics.surface);
    GpuTexture* target = gpu_surface_target_texture(&renderer->graphics.surface);
    if (right <= left || bottom <= top || !target ||
        !gpu_ok(gpu_texture_create(device, {right - left, bottom - top, format, GpuUsage::default_, gpu_bind_srv},
                                   nullptr, &renderer->sheet_ghost)) ||
        !gpu_ok(gpu_srv_create(device, renderer->sheet_ghost, {GpuViewKind::texture, format},
                               &renderer->sheet_ghost_view)) ||
        (!renderer->sheet_ghost_quad &&
         !gpu_ok(gpu_buffer_create(device, {sizeof(MediaQuad), GpuUsage::dynamic, gpu_bind_vertex, false}, nullptr,
                                   &renderer->sheet_ghost_quad)))) {
        renderer_release_sheet_ghost(renderer);
        return;
    }
    const u32 origin = static_cast<u32>(renderer->target_origin_y);
    gpu_copy_region(renderer->graphics.context, renderer->sheet_ghost, 0, 0, target,
                    {left, top + origin, right, bottom + origin});
    renderer->sheet_ghost_rect = {static_cast<float>(left) / scale, static_cast<float>(top) / scale,
                                  static_cast<float>(right) / scale, static_cast<float>(bottom) / scale};
    renderer->sheet_ghost_valid = true;
}

// The copy `sheet_ghost_shift` DIPs lower, through the media shaders (as the stack backdrop), its top corners cut as
// the sheet's (kUiTouchSheetRadius) by a rounded clip that runs past its bottom.
bool draw_sheet_ghost(D3D11Renderer* renderer, DrawStream* stream, const RECT& part) noexcept {
    const UiRect r = renderer->sheet_ghost_rect;
    const float shift = renderer->sheet_ghost_shift;
    return draw_view_quad(renderer, stream, renderer->sheet_ghost_quad, renderer->sheet_ghost_view,
                          {r.left, r.top + shift, r.right, r.bottom + shift, 0, 0, 1, 1, 1, 0, kUiTouchSheetRadius, 0,
                           {r.left, r.top + shift, r.right, r.bottom + shift + kUiTouchSheetRadius}},
                          part);
}
#endif

} // namespace

void renderer_release_settings_backdrop(D3D11Renderer* renderer) noexcept {
    release_backdrop_target(renderer);
    reset_value(&renderer->settings_backdrop_stamp);
    renderer->settings_backdrop_media_count = 0;
    renderer->settings_backdrop_frozen = false;
}

#if defined(MAICORD_TOUCH_SHELL)
void renderer_trim_settings_backdrop(D3D11Renderer* renderer) noexcept {
    if (renderer->settings_backdrop && !renderer->settings_backdrop_frozen && !settings_backdrop_wanted(*renderer))
        renderer_release_settings_backdrop(renderer);
    if (renderer->stack_ghost_texture && !renderer->stack_ghost) release_ghost_target(renderer);
}
#endif

// Frames that draw only the modal begin a visibility epoch that pins just the
// modal's media. Pinning the media the backdrop drew keeps it from being
// evicted when a full atlas resets on the next upload (a GIF frame), which
// would make the backdrop flicker while anything animates.
void renderer_pin_settings_backdrop_media(D3D11Renderer* renderer) noexcept {
    if (!renderer->settings_backdrop_valid || !settings_backdrop_wanted(*renderer)) return;
    const u32 count = minimum(renderer->settings_backdrop_media_count, kRendererMediaQuadCapacity);
    for (u32 i = 0; i < count; ++i) {
        const u8 domain = renderer->settings_backdrop_media_domain[i];
        MediaAtlas* atlas = domain == 0 ? renderer->media_atlas : domain == 1 ? renderer->preview_media_atlas : nullptr;
        MediaAtlasResult visible{};
        if (!atlas || !media_atlas_resolve_visible(atlas, renderer->settings_backdrop_media[i], &visible))
            continue;
        GlyphAtlasAllocation frame{};
        if (domain == 0)
            static_cast<void>(animation_frame_cache_gpu_resolve(&renderer->animation_gpu, visible, &frame));
    }
}

namespace {
bool draw_stream_to_backdrop(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const float color[4]{theme.base_lowest.red, theme.base_lowest.green, theme.base_lowest.blue, 1};
    GpuRtv* presented = gpu_surface_target(&renderer->graphics.surface);
    const u32 origin = renderer->target_origin_y;
    gpu_surface_set_target(&renderer->graphics.surface, renderer->settings_backdrop_target);
    renderer_bind_target_origin(renderer, 0);
    gpu_clear_rtv(renderer->graphics.context, gpu_surface_target(&renderer->graphics.surface), color);
    const bool drawn = d3d11_renderer_draw_stream(renderer, theme, true, true, nullptr);
    gpu_surface_set_target(&renderer->graphics.surface, presented);
    renderer_bind_target_origin(renderer, origin);
    return drawn;
}
#if defined(MAICORD_TOUCH_SHELL)
// A slide's first frame: the screen as it stood at rest (its front page, every stack pose zeroed) drawn into the
// ghost target, which the slide then draws as its outgoing page. The frame that follows draws the slide itself.
void capture_stack_ghost(D3D11Renderer* renderer, const Theme& theme, u64 effect_ms) noexcept {
    if (!create_ghost_target(renderer)) return;
    const float shifts[4]{renderer->stack_under_shift, renderer->stack_over_shift, renderer->stack_split,
                          renderer->stack_scrim};
    const bool backdrop = renderer->stack_backdrop;
    renderer->stack_under_shift = renderer->stack_over_shift = renderer->stack_split = renderer->stack_scrim = 0;
    renderer->stack_backdrop = renderer->stack_overlap = false;
    const float color[4]{theme.base_lowest.red, theme.base_lowest.green, theme.base_lowest.blue, 1};
    GpuRtv* presented = gpu_surface_target(&renderer->graphics.surface);
    const u32 origin = renderer->target_origin_y;
    gpu_surface_set_target(&renderer->graphics.surface, renderer->stack_ghost_target);
    renderer_bind_target_origin(renderer, 0);
    gpu_clear_rtv(renderer->graphics.context, gpu_surface_target(&renderer->graphics.surface), color);
    const bool drawn = d3d11_renderer_draw_stream(renderer, theme, true, true, nullptr, effect_ms);
    gpu_surface_set_target(&renderer->graphics.surface, presented);
    renderer_bind_target_origin(renderer, origin);
    gpu_set_render_target(renderer->graphics.context, presented);
    renderer->stack_under_shift = shifts[0], renderer->stack_over_shift = shifts[1], renderer->stack_split = shifts[2],
    renderer->stack_scrim = shifts[3];
    renderer->stack_backdrop = backdrop;
    renderer->stack_overlap = true;
    renderer->stack_ghost_drawn = drawn ? renderer->stack_ghost_serial : 0;
}
#endif
} // namespace

bool renderer_freeze_login_backdrop(D3D11Renderer* renderer, const Theme& theme) noexcept {
    if (!gpu_surface_target(&renderer->graphics.surface) || !renderer->login_visible ||
        !d3d11_renderer_build_paint(renderer, theme) || !create_backdrop_target(renderer))
        return false;
    const bool drawn = draw_stream_to_backdrop(renderer, theme);
    gpu_set_render_target(renderer->graphics.context, gpu_surface_target(&renderer->graphics.surface));
    renderer->settings_backdrop_media_count = 0;
    renderer->settings_backdrop_valid = renderer->settings_backdrop_frozen = drawn;
    renderer->retained_presentation.valid = false;
    return drawn;
}

bool renderer_settings_backdrop_stale(D3D11Renderer* renderer, const Theme& theme) noexcept {
    if (!gpu_surface_target(&renderer->graphics.surface) || !renderer->glyph_text.ready ||
        renderer->settings_backdrop_frozen || !settings_backdrop_wanted(*renderer))
        return false;
    return !renderer->settings_backdrop_stamp.valid || shell_backdrop_media_changed(*renderer) ||
           !renderer_presentation_stamp_equal(shell_backdrop_stamp(renderer, theme), renderer->settings_backdrop_stamp);
}

bool renderer_refresh_settings_backdrop(D3D11Renderer* renderer, const Theme& theme) noexcept {
    if (!gpu_surface_target(&renderer->graphics.surface)) return false;
    bool drawn = false;
    {
        // The shell's own text, paint and media, drawn in full into the
        // backdrop target exactly as a frame with no modal would draw them.
        // Message text projected for another width still draws; a projection
        // the shell cannot place yet falls back to the chrome's own text.
        ShellBackdropView view(renderer, false);
        if (renderer->content_text &&
            (d3d11_renderer_rebuild_text_mode(renderer, theme, true) ||
             d3d11_renderer_rebuild_text_mode(renderer, theme, false)) &&
            d3d11_renderer_build_paint(renderer, theme) && create_backdrop_target(renderer)) {
            drawn = draw_stream_to_backdrop(renderer, theme);
            const u32 media = drawn ? minimum(renderer->media_quad_count, kRendererMediaQuadCapacity) : 0;
            for (u32 i = 0; i < media; ++i) {
                renderer->settings_backdrop_media[i] = renderer->media_draw.handle_data[i];
                renderer->settings_backdrop_media_domain[i] = renderer->media_draw.domain_data[i];
            }
            if (drawn) renderer->settings_backdrop_media_count = media;
            gpu_set_render_target(renderer->graphics.context, gpu_surface_target(&renderer->graphics.surface));
        }
    }
    if (drawn) {
        renderer->settings_backdrop_valid = true;
        ++renderer->settings_backdrop_renders;
    }
    // The modal's text and paint rebuild over the shell's and present whole.
    renderer->retained_presentation.valid = false;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    const bool text = !renderer->content_text || d3d11_renderer_rebuild_text_mode(renderer, theme, true);
    renderer->settings_backdrop_stamp = shell_backdrop_stamp(renderer, theme);
    return text;
}

namespace {
// Views stay bound across passes and are released once per stream: the icon,
// glyph and media atlases become compute targets between frames.
void release_stream_views(D3D11Renderer* renderer, const DrawSubmissionState& submission) noexcept {
    if (!submission.pipeline_bound) return;
    GpuSrv* null_views[3]{};
    gpu_set_srvs(renderer->graphics.context, GpuStage::pixel, 0, 3, null_views);
}
bool prepare_text_effects(D3D11Renderer* renderer, u64 effect_ms) noexcept {
    if (!renderer->text_effect_buffer) {
        if (FAILED(gpu_buffer_create(renderer->graphics.device,
                                     {sizeof(TextEffectConstants), GpuUsage::dynamic, gpu_bind_constant, false}, nullptr,
                                     &renderer->text_effect_buffer)))
            return false;
        renderer->text_effect_uploaded_count = 0;
    }
    const float seconds = static_cast<float>(effect_ms % 60000) / 1000.f;
    const float scale = static_cast<float>(renderer->dpi) / 96.f;
    if (text_effect_upload_required(renderer->text_effects, renderer->text_effect_uploaded_count,
                                    renderer->text_effect_count, renderer->text_effect_animated, seconds, scale)) {
        void* mapped = gpu_map(renderer->graphics.context, renderer->text_effect_buffer, GpuMap::discard, nullptr);
        if (!mapped) return false;
        renderer->text_effects.seconds = seconds;
        renderer->text_effects.scale = scale;
        CopyMemory(mapped, &renderer->text_effects,
                   offsetof(TextEffectConstants, materials) +
                       renderer->text_effect_count * sizeof(TextEffectMaterial));
        gpu_unmap(renderer->graphics.context, renderer->text_effect_buffer);
        renderer->text_effect_uploaded_count = static_cast<u8>(renderer->text_effect_count);
    }
    // The glyph pipeline binds PS b1 when it is selected.
    gpu_set_constants(renderer->graphics.context, GpuStage::vertex, 1, 1, &renderer->text_effect_buffer);
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's own draws: a black scrim over a transition's lower page or under a sheet, the reply icon beside a
// swiped row (an icon quad the atlas resolved), and a text field's selection handles and edit toolbar. Up to
// kUiTouchSelectionQuads paint quads clipped to `part` (target pixels), drawn by the paint pipeline from their own
// buffer.
bool draw_touch_quads(D3D11Renderer* renderer, DrawStream* stream, const RECT& part, const PaintQuad* quads,
                      u32 count) noexcept {
    auto* context = renderer->graphics.context;
    if (!renderer->stack_scrim_quad &&
        !gpu_ok(gpu_buffer_create(renderer->graphics.device,
                                  {sizeof(PaintQuad) * kUiTouchSelectionQuads, GpuUsage::dynamic, gpu_bind_vertex,
                                   false},
                                  nullptr, &renderer->stack_scrim_quad)))
        return false;
    flush_runs(stream);
    if (!bind_layer(renderer, stream, LayerBatchRange{0, 0, 1})) return false;
    void* mapped = gpu_map(context, renderer->stack_scrim_quad, GpuMap::discard, nullptr);
    if (!mapped) return false;
    copy_bytes(mapped, quads, count * sizeof(PaintQuad));
    gpu_unmap(context, renderer->stack_scrim_quad);
    select_pipeline(renderer, stream, DrawPipeline::paint);
    gpu_set_vertex_buffer(context, renderer->stack_scrim_quad, sizeof(PaintQuad), 0);
    // The next paint draw binds the stream's instances again.
    draw_submission_bind_other(stream);
    set_scissor(renderer, stream, {part.left, part.top, part.right, part.bottom});
    gpu_draw_instanced(context, 4, count, 0, 0);
    ++renderer->draw_calls_last_frame;
    return true;
}

bool draw_touch_quad(D3D11Renderer* renderer, DrawStream* stream, const RECT& part, const PaintQuad& quad) noexcept {
    return draw_touch_quads(renderer, stream, part, &quad, 1);
}
#endif

// A whole number of ring alignments that holds `count` instances of `stride` bytes.
u32 ring_span(u32 count, u32 stride) noexcept {
    return (count * stride + kD3D11InstanceRingAlign - 1) / kD3D11InstanceRingAlign * kD3D11InstanceRingAlign;
}

// Writes the frame's instances into the ring (draw_pipeline.hpp) with one map: the paint stream when it changed (or
// only the typing dots after a step), the media quads when they changed and the text the ring does not hold, each
// past the ring's end. A stream the ring no longer holds is written again. A frame that does not fit past the end,
// or that finds the ring empty, discards it and writes every stream from its start, into a larger ring if the frame
// needs one.
bool upload_instances(D3D11Renderer* renderer, const Theme& theme, bool upload_paint, bool upload_media,
                      float icon_weight) noexcept {
    D3D11DrawPipelineOwner& pipeline = renderer->pipeline;
    auto& dots = renderer->typing_dots;
    const u32 epoch = renderer->instance_ring_epoch;
    const u32 paint_count = renderer->paint_stream.count, media_count = renderer->media_quad_count;
    // The text as draw_gpu_text draws it: the content stream, else the title (or the sign-in screen's text).
    const RendererTextStorage* const text = renderer->content_text;
    const bool content = text != nullptr;
    const u32 text_count = content ? text->quad_count : renderer->glyph_text.title_quad_count;
    const UiLayoutNode* title = content || renderer->login_visible || !renderer->ui_scene
                                    ? nullptr
                                    : ui_scene_node(*renderer->ui_scene, UiSemantic::title_bar);
    const bool text_drawn = renderer->glyph_text.ready && text_count &&
                            (content ? text->quads && text->batches : renderer->login_visible || title);
    const bool text_held = content && renderer->uploaded_text_storage == text &&
                           renderer->uploaded_text_rebuild == text->rebuilds &&
                           renderer->uploaded_text_quad_count == text_count && renderer->uploaded_text_epoch == epoch;
    // Leading glyphs unchanged since the ring last received them (the shell while only messages moved) stay where
    // the ring holds them; only the rest of the stream is written.
    u32 kept = content && renderer->uploaded_text_storage == text && renderer->text_stable_quads <= text_count &&
                       renderer->text_stable_quads <= renderer->uploaded_text_prefix &&
                       renderer->uploaded_text_prefix_epoch == epoch &&
                       renderer->uploaded_text_prefix_serial >= renderer->text_stable_serial
                   ? renderer->text_stable_quads
                   : 0u;
    bool paint = paint_count && (upload_paint || renderer->paint_ring_epoch != epoch);
    bool step = !paint && paint_count && dots.upload_pending;
    bool media = media_count && (upload_media || renderer->media_ring_epoch != epoch);
    bool glyphs = text_drawn && !text_held;
    const auto needed = [&]() noexcept {
        return (paint  ? ring_span(paint_count, sizeof(PaintQuad))
                : step ? ring_span(dots.paint.quads, sizeof(PaintQuad))
                       : 0u) +
               (media ? ring_span(media_count, sizeof(MediaQuad)) : 0u) +
               (glyphs ? ring_span(text_count - kept, sizeof(GlyphQuad)) : 0u);
    };
    u32 bytes = needed();
    if (!bytes) return true;
    const bool discard =
        !pipeline.instance_ring_end || bytes > pipeline.instance_ring_bytes - pipeline.instance_ring_end;
    if (discard) {
        paint = paint_count != 0;
        step = false;
        media = media_count != 0;
        glyphs = text_drawn;
        kept = 0;
        bytes = needed();
        u32 ring = maximum(pipeline.instance_ring_bytes, kD3D11InstanceRingInitialBytes);
        while (ring < bytes) ring *= 2;
        const auto reserved = d3d11_draw_pipeline_reserve_instance_ring(&pipeline, renderer->graphics.device, ring);
        if (!reserved.ok()) {
            LogEvent("instance_ring_growth_failed")
                .error("hr", static_cast<u32>(reserved.native_error))
                .write(LogLevel::error, "render");
            return false;
        }
    }
    if (media) {
        if (media_count > kRendererMediaQuadCapacity) return false;
        for (u32 index = 0; index < renderer->media_batch_count; ++index) {
            const MediaDrawBatch& batch = renderer->media_draw.batch_data[index];
            if (batch.quad_count == 0 || batch.first_quad > media_count ||
                batch.quad_count > media_count - batch.first_quad)
                return false;
        }
    }
    GpuContext* const context = renderer->graphics.context;
    auto* const mapped = static_cast<u8*>(
        gpu_map(context, pipeline.instance_ring, discard ? GpuMap::discard : GpuMap::no_overwrite, nullptr));
    if (!mapped) {
        log_write(LogLevel::error, "render", "instance_ring_map_failed");
        return false;
    }
    if (discard) ++renderer->instance_ring_epoch;
    const u32 written = renderer->instance_ring_epoch;
    u32 offset = discard ? 0 : pipeline.instance_ring_end;
    if (step) {
        const u32 bytes_written = dots.paint.quads * static_cast<u32>(sizeof(PaintQuad));
        CopyMemory(mapped + offset, renderer->paint_stream.quads + dots.paint.first_quad, bytes_written);
        dots.gpu_first = offset / static_cast<u32>(sizeof(PaintQuad));
        dots.moved = true;
        dots.upload_pending = false;
        ++dots.uploads;
        renderer->paint_upload_bytes += bytes_written;
        offset += ring_span(dots.paint.quads, sizeof(PaintQuad));
    }
    if (paint) {
        auto* destination = reinterpret_cast<PaintQuad*>(mapped + offset);
#if defined(MAICORD_TOUCH_SHELL)
        // The posed content's icons (renderer_pose_batch) move with their rows before the resolve and are put back
        // after it (at most kStretchIcons; any further ones stay); its other quads are posed as they are written.
        constexpr u32 kStretchIcons = 256;
        PaintStream& stream = renderer->paint_stream;
        u32 icons[kStretchIcons];
        UiRect icon_edges[kStretchIcons];
        u32 moved = 0;
        const auto each_posed = [&](auto&& pose) noexcept {
            for (u32 index = 0; stretch_posed(*renderer) && index < stream.batch_count; ++index) {
                const PaintBatch& batch = stream.batches[index];
                const PaintClip& clip = stream.clips[batch.clip_index];
                const u32 posed = batch_poses(*renderer, RendererPoseStream::paint, index, batch.first_quad,
                                              {clip.left, clip.top, clip.right, clip.bottom});
                for (u32 quad = batch.first_quad; posed && quad < batch.first_quad + batch.quad_count; ++quad)
                    pose(posed, quad, stream.quads[quad]);
            }
        };
        each_posed([&](u32 posed, u32 index, PaintQuad& quad) noexcept {
            if (!ui_icon_quad(quad) || moved == kStretchIcons) return;
            icon_edges[moved] = {quad.left, quad.top, quad.right, quad.bottom};
            icons[moved++] = index;
            renderer_pose_quad(renderer->stretch, posed, &quad, &stream.scrollbar_tracks, true);
        });
#endif
        if (!icon_atlas_resolve(&renderer->icon_atlas, context, renderer->paint_stream.quads, destination, paint_count,
                                renderer->dpi, icon_weight))
            log_write(LogLevel::warning, "render", "icon_atlas_raster_failed");
#if defined(MAICORD_TOUCH_SHELL)
        each_posed([&](u32 posed, u32 index, PaintQuad quad) noexcept {
            if (ui_icon_quad(quad)) return;
            renderer_pose_quad(renderer->stretch, posed, &quad, &stream.scrollbar_tracks);
            destination[index] = quad;
        });
        while (moved--) {
            PaintQuad& icon = stream.quads[icons[moved]];
            icon.left = icon_edges[moved].left, icon.top = icon_edges[moved].top;
            icon.right = icon_edges[moved].right, icon.bottom = icon_edges[moved].bottom;
        }
#endif
        ++renderer->paint_instance_uploads;
        renderer->paint_upload_bytes += static_cast<u64>(paint_count) * sizeof(PaintQuad);
        renderer->paint_ring_base = offset / static_cast<u32>(sizeof(PaintQuad));
        renderer->paint_ring_epoch = written;
        dots.moved = false;
        dots.upload_pending = false;
        offset += ring_span(paint_count, sizeof(PaintQuad));
    }
    if (media) {
        auto* destination = reinterpret_cast<MediaQuad*>(mapped + offset);
        CopyMemory(destination, renderer->media_draw.quad_data, static_cast<usize>(media_count) * sizeof(MediaQuad));
#if defined(MAICORD_TOUCH_SHELL)
        // The posed content's quads (renderer_pose_batch) replace their copies.
        for (u32 index = 0; stretch_posed(*renderer) && index < renderer->media_batch_count; ++index) {
            const MediaDrawBatch& batch = renderer->media_draw.batch_data[index];
            const u32 posed = batch_poses(*renderer, RendererPoseStream::media, index, batch.first_quad, batch.clip);
            for (u32 quad = batch.first_quad; posed && quad < batch.first_quad + batch.quad_count; ++quad) {
                MediaQuad posed_quad = renderer->media_draw.quad_data[quad];
                renderer_pose_quad(renderer->stretch, posed, &posed_quad);
                destination[quad] = posed_quad;
            }
        }
#endif
        ++renderer->media_instance_uploads;
        renderer->media_ring_base = offset / static_cast<u32>(sizeof(MediaQuad));
        renderer->media_ring_epoch = written;
        offset += ring_span(media_count, sizeof(MediaQuad));
    }
    if (glyphs) {
        const u32 first = offset / static_cast<u32>(sizeof(GlyphQuad)), count = text_count - kept;
        GlyphQuad* destination = reinterpret_cast<GlyphQuad*>(mapped + offset);
        // OpenGL ES (kGpuPagedBindings): the quads keep v in the whole surface and are written in their page's
        // rows. Each quad is finished before it is stored: mapped memory may be write-combined, never read back.
        const u32 pages = renderer->glyph_text.allocator.page_count;
        if (content && !kGpuPagedBindings) {
            CopyMemory(destination, text->quads + kept, static_cast<usize>(count) * sizeof(GlyphQuad));
        } else if (content) {
            for (u32 index = 0; index < count; ++index) {
                GlyphQuad quad = text->quads[kept + index];
                if constexpr (kGpuPagedBindings)
                    glyph_quad_in_page(&quad, pages);
                destination[index] = quad;
            }
        } else {
            const UiRect title_content =
                renderer->login_visible
                    ? UiRect{}
                    : ui_scene_content_rectangle(*renderer->ui_scene, UiSemantic::title_bar);
            const float origin_x = renderer->login_visible ? 0.0f : title_content.left;
            const float origin_y = renderer->login_visible ? 0.0f : title_content.top;
            for (u32 index = 0; index < text_count; ++index) {
                GlyphQuad quad = renderer->glyph_text.title_quads[index];
                quad.left += origin_x;
                quad.right += origin_x;
                quad.top += origin_y;
                quad.bottom += origin_y;
                if (!renderer->login_visible) quad.color = theme.text_primary;
                if constexpr (kGpuPagedBindings)
                    glyph_quad_in_page(&quad, pages);
                destination[index] = quad;
            }
        }
#if defined(MAICORD_TOUCH_SHELL)
        // The posed content's glyphs (renderer_pose_batch, by their batch's clip) replace their copies.
        for (u32 index = 0; content && stretch_posed(*renderer) && index < text->batch_count; ++index) {
            const GlyphDrawBatch& batch = text->batches[index];
            const u32 posed = batch_poses(*renderer, RendererPoseStream::text, index, batch.first_quad, batch.clip);
            const u32 end = minimum(batch.first_quad + batch.quad_count, text_count);
            for (u32 quad = maximum(batch.first_quad, kept); posed && quad < end; ++quad) {
                GlyphQuad glyph = text->quads[quad];
                if constexpr (kGpuPagedBindings)
                    glyph_quad_in_page(&glyph, pages);
                renderer_pose_quad(renderer->stretch, posed, &glyph);
                destination[quad - kept] = glyph;
            }
        }
#endif
        ++renderer->text_instance_uploads;
        renderer->text_upload_bytes += static_cast<u64>(count) * sizeof(GlyphQuad);
        if (kept) {
            renderer->uploaded_text_prefix = kept;
            renderer->uploaded_text_suffix_base = first;
        } else {
            renderer->uploaded_text_prefix = text_count;
            renderer->uploaded_text_prefix_base = renderer->uploaded_text_suffix_base = first;
            renderer->uploaded_text_prefix_serial = content ? text->rebuilds : 0;
            renderer->uploaded_text_prefix_epoch = written;
        }
        renderer->uploaded_text_storage = text;
        renderer->uploaded_text_rebuild = content ? text->rebuilds : 0;
        renderer->uploaded_text_quad_count = text_count;
        renderer->uploaded_text_epoch = written;
        offset += ring_span(count, sizeof(GlyphQuad));
    }
    gpu_unmap(context, pipeline.instance_ring);
    pipeline.instance_ring_end = offset;
    return true;
}

} // namespace

bool d3d11_renderer_draw_stream(D3D11Renderer* renderer, const Theme& theme, bool upload_paint,
                                bool upload_media, const RECT* damage, u64 effect_time_ms) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The server sheet's stretch goes with the sheet, whenever the host closes it: the page under its place is not posed.
    if (renderer->stretch.sheet && !d3d11_renderer_active(renderer->guild_card_scene))
        renderer_set_stretch(renderer, {}, 0, 1);
    // A slide's first frame takes its copy of the screen at rest first (capture_stack_ghost); without the copy the
    // slide draws its incoming page alone.
    if (renderer->stack_overlap && renderer->stack_ghost && renderer->settings_scene &&
        renderer->stack_ghost_drawn != renderer->stack_ghost_serial)
        capture_stack_ghost(renderer, theme, effect_time_ms);
#endif
    const u32 background_updates = renderer->pipeline.background_updates;
    if (!d3d11_draw_pipeline_update_background(&renderer->pipeline, renderer->graphics.device,
                                               renderer->graphics.context, theme))
        return false;
    // The frame constants fold the palette direction into the backdrop gradient
    // axis; a stream starts and ends on the identity layer, so rewrite that.
    if (background_updates != renderer->pipeline.background_updates &&
        !d3d11_draw_pipeline_update_layer(renderer->pipeline, renderer->graphics.context, renderer->width,
                                          renderer->height, renderer->dpi, 1, 1, 0, 0))
        return false;
    if (!renderer->content_text && !renderer->login_visible && renderer->glyph_text.ready &&
        !renderer->glyph_text.title_quad_count &&
        !d3d11_glyph_text_rebuild_title(&renderer->glyph_text, renderer->graphics.context, renderer->dpi,
                                        false))
        return false;
    const u32 glyph_count =
        renderer->content_text ? renderer->content_text->quad_count : renderer->glyph_text.title_quad_count;
    if (renderer->paint_stream.count == 0 && glyph_count == 0 && renderer->media_quad_count == 0)
        return true;

    // Icon cells depend on DPI, icon weight and the active pack; re-resolve
    // the retained paint copy when any of them changed.
    const float icon_weight = ui_icon_theme_weight(theme);
    upload_paint = upload_paint || icon_atlas_stale(renderer->icon_atlas, renderer->dpi, icon_weight);
#if defined(MAICORD_TOUCH_SHELL)
    // The timeline's content ends where the batches over it begin (renderer_pose_batch); the typing dots open the
    // composer's overlay, which follows its chips.
    RendererStretchPose& pose = renderer->stretch;
    const PaintStream& stream = renderer->paint_stream;
    const u32 overlay = renderer->overlay_paint_first_batch;
    pose.paint_overlay = renderer->edit_overlay_paint_first_batch;
    pose.chips_end = renderer->typing_dots.paint.quads ? renderer->typing_dots.paint.first_quad
                     : overlay < stream.batch_count ? stream.batches[overlay].first_quad
                                                    : stream.count;
    pose.media_end = renderer->chip_media_end_batch;
    // The expression keyboard's cells' media: the gallery's, but its category bar's, clipped to the bar.
    pose.grid_media_first = renderer->media_picker_media_first_batch;
    pose.grid_media_end = renderer->media_picker_media_end_batch;
    pose.bar = renderer->media_picker_scene ? renderer->media_picker_scene->rail : UiRect{};
    // The grid's paint clips to its band as the stream pushed it: within the stream's root clip (the window), so a
    // band past the screen's edges still matches.
    const PaintClip& root = stream.clips[0];
    pose.paint_band = ui_rect_intersection(pose.band, {root.left, root.top, root.right, root.bottom});
    // A stretch or a row shift that changed since the GPU copies were written uploads them again (posed, or at rest).
    if (renderer->stretch_drawn != renderer->stretch_serial) {
        renderer->stretch_drawn = renderer->stretch_serial;
        upload_paint = upload_media = true;
        renderer->uploaded_text_storage = nullptr;
    }
#endif
    if (!upload_instances(renderer, theme, upload_paint, upload_media, icon_weight)) return false;

    // Uploads and compute work before this point bound over the context.
    DrawStream submission;
    submission.renderer = renderer;
    const u64 frame_ms = clock_monotonic_milliseconds();
    // Effects are decoration: without their resources the frame draws plain.
    SystemTraceSection effect("mc:effect");
    static_cast<void>(d3d11_effect_begin_frame(&renderer->effect, renderer->graphics.device,
                                               renderer->graphics.context, theme,
                                               renderer->background_phase_seconds,
                                               renderer->background_motion_running, renderer->width,
                                               renderer->height, renderer->caption_height, renderer->dpi,
                                               renderer->live_resize, frame_ms));
    effect.end();
    // The package pass bound its own target and viewport; the frame's comes back.
    if (renderer->effect.rendered)
        d3d11_draw_pipeline_update_transform(renderer->pipeline, renderer->graphics.context, renderer->width,
                                             renderer->height, renderer->dpi, renderer->target_origin_y);
    static_cast<void>(d3d11_background_fx_begin_frame(&renderer->background_fx, renderer->graphics.device,
                                                      renderer->graphics.context, theme,
                                                      renderer->background_phase_seconds, renderer->width,
                                                      renderer->height, renderer->dpi,
                                                      renderer->effect.selected));
    // A whole frame draws the name effects at this time, so their next tick (renderer_note_text_effect_damage) is 42 ms
    // on. A partial frame (a GIF's next frame) need not cover them: their tick stays, or each such frame put it off and
    // the effects showed only where other damage happened to repaint them.
    if (!damage || !renderer->text_effect_animated) renderer->text_effect_next_ms = frame_ms + 42;
    d3d11_renderer_caption_begin_scrim(renderer);
    renderer->draw_calls_last_frame = 0;
    renderer->media_draws_last_frame = 0;
    const float pixel_scale = static_cast<float>(renderer->dpi) / 96.0f;
    // A visible toast's batches close both streams; every layer below ends
    // before them and the toast draws last.
    const u32 shown = d3d11_renderer_frame_surfaces(*renderer);
    const bool settings_active = (shown & d3d11_surface_settings_page) != 0;
#if defined(MAICORD_TOUCH_SHELL)
    // The in-app notification draws in the toast's place, before it.
    constexpr u32 kNoticeSurface = d3d11_surface_in_app_notice;
#else
    constexpr u32 kNoticeSurface = 0;
#endif
    const bool toast = (shown & (d3d11_surface_toast | kNoticeSurface)) != 0;
    const u32 stream_paint_batches = renderer->paint_stream.batch_count;
    const u32 paint_batch_count =
        toast ? minimum(renderer->toast_paint_first_batch, stream_paint_batches) : stream_paint_batches;
    const u32 text_batch_count = renderer->content_text ? renderer->content_text->batch_count : 1u;
    const bool login_form = renderer->login_visible && renderer->login_form_text && renderer->text_form &&
                            renderer->text_form->scene && renderer->text_form->scene->active;
    const bool interaction_overlay =
        login_form ||
        (!renderer->login_visible &&
         ((shown & d3d11_surface_theme_editor) || settings_active ||
          d3d11_renderer_active(renderer->profile_scene) ||
          d3d11_renderer_active(renderer->friends_requests_scene) ||
          d3d11_renderer_active(renderer->image_viewer) ||
          (shown & (d3d11_surface_video | d3d11_surface_audio | d3d11_surface_poll | d3d11_surface_poll_voters |
                    d3d11_surface_tooltip | d3d11_surface_search | d3d11_surface_unread_banner |
                    d3d11_surface_toast | kNoticeSurface | d3d11_surface_pinned_messages |
                    d3d11_surface_quick_switcher |
                    d3d11_surface_inbox | d3d11_surface_message_forward | d3d11_surface_download |
                    d3d11_surface_go_live | d3d11_surface_shortcuts | d3d11_surface_media_picker |
                    d3d11_surface_call | d3d11_surface_stream_card | d3d11_surface_names_card |
                    d3d11_surface_guild_card | d3d11_surface_expression_card | d3d11_surface_media_page)) ||
          d3d11_renderer_zoom_lens_visible(*renderer) ||
          d3d11_renderer_active(renderer->message_action_bar) ||
          d3d11_renderer_active(renderer->popup_scene) ||
          d3d11_renderer_form_active(*renderer) ||
          d3d11_renderer_active(renderer->reaction_viewer)));
    const bool interaction_text_current = d3d11_renderer_interaction_text_state_current(*renderer);
    const u32 base_paint_end =
        interaction_overlay ? renderer->overlay_paint_first_batch : paint_batch_count;
    // Login/bootstrap text has one standalone batch, outside the account
    // content stream. Its visibility must not depend on popup batch markers.
    const u32 base_text_end = renderer->content_text
                                  ? minimum(renderer->overlay_text_first_batch, text_batch_count)
                                  : text_batch_count;
    const u32 stream_text_end =
        interaction_overlay && interaction_text_current ? text_batch_count : base_text_end;
    const u32 visible_text_end =
        toast ? maximum(base_text_end, minimum(renderer->toast_text_first_batch, stream_text_end))
              : stream_text_end;
    if (!interaction_text_current && text_batch_count > base_text_end)
        saturating_increment(renderer->stale_interaction_text_suppressions);
    const u32 profile_foreground =
        d3d11_renderer_active(renderer->profile_scene)
            ? minimum(renderer->profile_foreground_first_batch, paint_batch_count)
            : paint_batch_count;
    const u32 profile_controls =
        d3d11_renderer_active(renderer->profile_scene)
            ? maximum(profile_foreground,
                      minimum(renderer->profile_controls_first_batch, paint_batch_count))
            : paint_batch_count;
    const u32 media_overlay_begin =
        renderer->content_text && renderer->media_overlay_paint_first_batch <= base_paint_end
            ? renderer->media_overlay_paint_first_batch
            : base_paint_end;
    const bool inline_tail = renderer->inline_media_last_batch == renderer->media_batch_count &&
                             renderer->inline_media_first_batch <= renderer->inline_media_last_batch;
#if defined(MAICORD_TOUCH_SHELL)
    // The in-app notification's avatar draws with its card, after every layer.
    const u32 ordinary_media_end =
        minimum(inline_tail ? renderer->inline_media_first_batch : renderer->media_batch_count,
                (shown & d3d11_surface_in_app_notice) ? renderer->in_app_notice_media_first_batch : ~0u);
#else
    const u32 ordinary_media_end =
        inline_tail ? renderer->inline_media_first_batch : renderer->media_batch_count;
#endif
    const u32 popup_media_first = minimum(renderer->popup_media_first_batch, ordinary_media_end);
    const u32 gallery_media_first = minimum(renderer->media_picker_media_first_batch, popup_media_first);
    const u32 gallery_media_end =
        maximum(gallery_media_first, minimum(renderer->media_picker_media_end_batch, popup_media_first));
    const bool friends_requests_active =
        !renderer->login_visible && !settings_active &&
        ((d3d11_renderer_active(renderer->friends_requests_scene)) ||
         (shown & (d3d11_surface_search | d3d11_surface_pinned_messages | d3d11_surface_call |
                   d3d11_surface_media_page)));
    const u32 requests_foreground =
        friends_requests_active
            ? maximum(base_paint_end,
                      minimum(renderer->friends_requests_foreground_first_batch, paint_batch_count))
            : base_paint_end;
    const u32 requests_paint_end =
        friends_requests_active
            ? maximum(requests_foreground,
                      minimum(renderer->friends_requests_paint_end_batch, paint_batch_count))
            : base_paint_end;
    const u32 requests_media_first =
        friends_requests_active ? minimum(renderer->friends_requests_media_first_batch, gallery_media_first)
                                : gallery_media_first;
    const u32 requests_media_end =
        friends_requests_active
            ? maximum(requests_media_first,
                      minimum(renderer->friends_requests_media_end_batch, gallery_media_first))
            : gallery_media_first;
    // Link chip server icons, the timeline's last media range, follow the
    // message text so a hovered chip's accent pill never covers them.
    const u32 chip_media_first = minimum(renderer->chip_media_first_batch, requests_media_first);
    const u32 chip_media_end =
        maximum(chip_media_first, minimum(renderer->chip_media_end_batch, requests_media_first));
    // A content page's foreground pictures (the hub's server icon) follow its top paint layer (the banner's scrim),
    // which is in the media overlay paint. Without a page the range is empty and the base media draw as one range.
    const u32 page_media_first = minimum(renderer->content_page_foreground_media_first_batch, chip_media_first);
    const u32 page_media_end =
        maximum(page_media_first, minimum(renderer->content_page_foreground_media_end_batch, chip_media_first));
    // Timeline inline controls (video, audio, poll) are message content: their
    // glyphs follow the message text, before any timeline overlay paints.
    const u32 timeline_text_end =
        maximum(base_text_end, minimum(renderer->timeline_text_end_batch, visible_text_end));
    const u32 requests_text_end =
        friends_requests_active
            ? maximum(timeline_text_end, minimum(renderer->friends_requests_text_end_batch, visible_text_end))
            : timeline_text_end;
    // The unread banner's paint and labels close the timeline overlays before
    // the panels drawn over the timeline (pinned messages, search, requests).
    // Without such a panel the banner already draws last of this range.
    const u32 banner_paint_end =
        maximum(base_paint_end, minimum(renderer->unread_banner_paint_end_batch, requests_foreground));
    const u32 banner_text_end =
        maximum(timeline_text_end, minimum(renderer->unread_banner_text_end_batch, requests_text_end));
    const u32 edit_overlay =
        renderer->login_visible || !renderer->content_text
            ? base_paint_end
            : maximum(media_overlay_begin,
                      minimum(base_paint_end, renderer->edit_overlay_paint_first_batch));
    const bool form_active =
        (shown & (d3d11_surface_tooltip | d3d11_surface_form)) ||
        settings_active;
    // The magnifier's frame is the last paint and its picture the last media of
    // the form layer; it adds no text.
    const u32 form_paint = form_active || d3d11_renderer_zoom_lens_visible(*renderer)
                               ? minimum(renderer->form_paint_first_batch, paint_batch_count)
                               : paint_batch_count;
    const u32 form_text =
        form_active ? minimum(renderer->form_text_first_batch, visible_text_end) : visible_text_end;
    const u32 menu_paint = maximum(base_paint_end, minimum(renderer->menu_paint_first_batch, form_paint));
    const u32 menu_media =
        maximum(popup_media_first, minimum(renderer->menu_media_first_batch, ordinary_media_end));
    const u32 profile_effect_media =
        maximum(popup_media_first, minimum(renderer->profile_effect_media_first_batch, menu_media));
    const u32 menu_text = maximum(base_text_end, minimum(renderer->menu_text_first_batch, form_text));
    const u32 gallery_paint_first =
        maximum(requests_paint_end,
                minimum(renderer->media_picker_paint_first_batch, minimum(profile_foreground, menu_paint)));
    const u32 gallery_paint_end =
        maximum(gallery_paint_first,
                minimum(renderer->media_picker_paint_end_batch, minimum(profile_foreground, menu_paint)));
    const u32 gallery_text_first =
        maximum(requests_text_end, minimum(renderer->media_picker_text_first_batch, menu_text));
    const u32 gallery_text_end =
        maximum(gallery_text_first, minimum(renderer->media_picker_text_end_batch, menu_text));
    const bool gallery_current = (shown & d3d11_surface_media_picker) != 0;
    const u32 gallery_foreground = maximum(
        gallery_paint_first, minimum(renderer->media_picker_foreground_first_batch, gallery_paint_end));
    const bool popup_current = (shown & (d3d11_surface_quick_switcher | d3d11_surface_inbox |
                                         d3d11_surface_message_forward | d3d11_surface_download |
                                         d3d11_surface_go_live | d3d11_surface_shortcuts)) ||
                               (d3d11_renderer_active(renderer->popup_scene) &&
                                !renderer->login_visible && !settings_active);
    const bool choice_current = settings_active && d3d11_renderer_settings_popup(*renderer);
    const float popup_opacity = popup_current ? renderer->layer_opacity.popup : 1;
    const bool profile_current =
        d3d11_renderer_active(renderer->profile_scene) && !renderer->login_visible && !settings_active;
    const float profile_opacity = profile_current ? renderer->layer_opacity.profile : 1;
    const float choice_opacity = choice_current ? renderer->layer_opacity.settings_choice : 1;
    const float gallery_opacity = gallery_current ? renderer->layer_opacity.gallery : 1;
    // Dialog entrance: the scrim fades in while the dialog fades and grows
    // from 90% about its centre, trailing the scrim slightly.
    const bool layer_entrance = settings_layer_entrance(*renderer);
    const bool modal_active = settings_modal_visible(*renderer) || layer_entrance;
    // renderer_set_settings_modal_progress keeps the progress in [0, 1].
    const float modal_progress = modal_active ? renderer->settings_modal_progress : 1;
    // Layers fade in while settling from 110%; dialogs grow from 90%.
    const float modal_opacity = modal_progress >= 1 ? 1
                                : layer_entrance  ? modal_progress
                                                  : maximum(0.f, (modal_progress - .12f) / .88f);
    const float modal_scale = modal_progress >= 1 ? 1
                              : layer_entrance  ? 1.1f - .1f * modal_progress
                                                : .9f + .1f * modal_progress;
    const UiRect modal_rect = modal_active ? renderer->settings_scene->layout.modal : UiRect{};
    const float modal_x = (modal_rect.left + modal_rect.right) * .5f;
    const float modal_y = (modal_rect.top + modal_rect.bottom) * .5f;
    // Everything the modal owns moves and fades as one: its scene, the host pages' plates and pictures (the
    // store, the profile preview), its choice popup and its dialogs. Only text forms and the toast draw apart.
    const u32 modal_paint_first = modal_active ? renderer->settings_modal_paint_first_batch : 0;
    const u32 modal_paint_end = modal_active ? maximum(modal_paint_first, form_paint) : 0;
    const u32 modal_text_end = modal_active ? form_text : 0;
    const u32 modal_media_end =
        modal_active ? maximum(renderer->settings_page_media_first_batch, renderer->settings_dialog_media_end_batch)
                     : 0;
    const bool forum_current = !renderer->login_visible && renderer->forum_form &&
                               renderer->forum_form->scene && renderer->forum_form->scene->active;
    const float forum_opacity = forum_current ? renderer->layer_opacity.forum_form : 1;
    const float editor_opacity =
        (shown & d3d11_surface_theme_editor) ? renderer->layer_opacity.theme_editor : 1;
    const u32 editor_paint_first =
        maximum(menu_paint, minimum(renderer->theme_editor_paint_first_batch, form_paint));
    const u32 editor_paint_end =
        maximum(editor_paint_first, minimum(renderer->theme_editor_paint_end_batch, form_paint));
    const u32 editor_text_first =
        maximum(menu_text, minimum(renderer->theme_editor_text_first_batch, form_text));
    const u32 editor_text_end =
        maximum(editor_text_first, minimum(renderer->theme_editor_text_end_batch, form_text));
    // The popup menu (then the reaction viewer) draws after the popup layer's other surfaces, their media and text
    // included: a menu opened over the Go Live dialog covers its thumbnails, over a popout its pictures.
    const u32 menu_scene_paint =
        maximum(menu_paint, minimum(renderer->popup_menu_paint_first_batch, editor_paint_first));
    const u32 menu_scene_media =
        maximum(menu_media, minimum(renderer->popup_menu_media_first_batch, ordinary_media_end));
    const u32 menu_scene_text =
        maximum(menu_text, minimum(renderer->popup_menu_text_first_batch, editor_text_first));
    // A server tag popout with a banner picture splits the surfaces' range:
    // paint up to its foreground, the banner media, then the rest.
    const bool card_split = !settings_active && (shown & d3d11_surface_guild_card) &&
                            renderer->guild_card_foreground_first_batch >= menu_paint &&
                            renderer->guild_card_foreground_first_batch <= menu_scene_paint &&
                            renderer->guild_card_banner_media_end_batch >= menu_media &&
                            renderer->guild_card_banner_media_end_batch <= menu_scene_media;
    const u32 card_paint = card_split ? renderer->guild_card_foreground_first_batch : menu_scene_paint;
    const u32 card_media = card_split ? renderer->guild_card_banner_media_end_batch : menu_scene_media;
    // Its overlay (busy-game markers) draws over the surfaces' media, under the menu.
    const u32 overlay_paint =
        card_split
            ? maximum(menu_scene_paint, minimum(renderer->popup_overlay_paint_first_batch, editor_paint_first))
            : editor_paint_first;
    // Each surface's ranges carry its opacity and its entrance/exit pose (scale popouts grow from their anchor edge,
    // popouts slide toward it, the profile modal scales about its centre).
    const bool editor_current = (shown & d3d11_surface_theme_editor) != 0;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's page transition (renderer_set_stack_pose, renderer_set_stack_layers), or else the chat page
    // riding on the expression keyboard (renderer_set_lift_pose): both draw the shell's batches in parts.
    const bool paged = !renderer->login_visible && (renderer->stack_split > 0 || renderer->stack_under_shift != 0 ||
                                                    renderer->stack_over_shift != 0 || renderer->stack_overlap);
    const bool lifted = !paged && !renderer->login_visible && !settings_active && renderer->lift != 0;
    const bool stacked = paged || lifted;
    LayerBatchRange popup = surface_pose(*renderer, RendererLayerSurface::popup, popup_opacity, popup_current);
    // The popup scene's menu keeps the layer's own pose (its opacity comes from the layer once); the inbox is the
    // Notifications page's: it slides in and out with it, always the upper page.
    LayerBatchRange menu = popup;
    menu.opacity = 1;
    if (stacked && !settings_active && (shown & d3d11_surface_inbox))
        popup.shift_x = renderer->stack_over_shift;
    LayerBatchRange profile = surface_pose(*renderer, RendererLayerSurface::profile, profile_opacity, profile_current);
    LayerBatchRange gallery = surface_pose(*renderer, RendererLayerSurface::gallery, gallery_opacity, gallery_current);
    // A bottom sheet (the menu, the picker, or a popout moved into its container: renderer_set_sheet_card) slides and
    // follows a finger (renderer_set_sheet_pose).
    const bool card = ui_rect_has_area(renderer->sheet_container);
    LayerBatchRange& sheet = renderer->sheet_surface == RendererLayerSurface::gallery   ? gallery
                             : renderer->sheet_surface == RendererLayerSurface::profile ? profile
                             : card                                                     ? popup
                                                                                        : menu;
    sheet.shift_x += card ? renderer->sheet_dx : 0;
    sheet.shift_y += renderer->sheet_shift + (card ? renderer->sheet_dy : 0);
    // Predictive back scales the sheet about the bottom edge's middle (renderer_set_sheet_scale).
    if (renderer->sheet_scale > 0) {
        const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
        sheet.scale = renderer->sheet_scale;
        sheet.origin_x = static_cast<float>(renderer->width) * dips * .5f;
        sheet.origin_y = static_cast<float>(renderer->height) * dips;
    }
#else
    const LayerBatchRange popup =
        surface_pose(*renderer, RendererLayerSurface::popup, popup_opacity, popup_current);
    const LayerBatchRange profile =
        surface_pose(*renderer, RendererLayerSurface::profile, profile_opacity, profile_current);
    const LayerBatchRange gallery =
        surface_pose(*renderer, RendererLayerSurface::gallery, gallery_opacity, gallery_current);
#endif
    const LayerBatchRange choice =
        surface_pose(*renderer, RendererLayerSurface::settings_choice, choice_opacity, choice_current);
    const LayerBatchRange editor =
        surface_pose(*renderer, RendererLayerSurface::theme_editor, editor_opacity, editor_current);
    const LayerBatchRange forum =
        surface_pose(*renderer, RendererLayerSurface::forum_form, forum_opacity, forum_current);
    const LayerBatchRange modal{0, 0, modal_opacity, modal_scale, modal_x, modal_y};
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's stack groups: every batch below the media picker's is the shell's (over the settings scene,
    // every batch is its pages'), drawn as each page of a transition in turn (stack_pages); a stack layer leads each
    // list and takes the pass's shift.
    constexpr u32 kStack = 1, kMenu = 1;
    const LayerBatchRange stack{0, 0, 1};
    const u32 stack_paint_end = settings_active ? paint_batch_count : gallery_paint_first;
    const u32 stack_text_end = settings_active ? visible_text_end : gallery_text_first;
    const u32 stack_media_end = settings_active ? renderer->media_batch_count : gallery_media_first;
#else
    constexpr bool stacked = false;
    constexpr u32 kStack = 0, kMenu = 0;
#endif
    const auto inline_span = [renderer](const LayerBatchRange& pose, RendererInlineMediaLayer layer) noexcept {
        const u32 i = static_cast<u32>(layer);
        return span(pose, renderer->inline_media_layer_first[i], renderer->inline_media_layer_end[i]);
    };
    // The tooltip (the form layer's only content while it shows) pops in: opacity and scale about its centre.
    const float tooltip_remaining =
        (shown & d3d11_surface_tooltip) ? renderer->tooltip_entrance_remaining : 0;
    const bool tooltip_entering = tooltip_remaining > 0;
    const UiRect tooltip_rect = tooltip_entering ? renderer->tooltip_scene->rectangle : UiRect{};
    const LayerBatchRange tooltip_layer{0, 0, 1 - tooltip_remaining,
                                        1 - (1 - kUiMotionTooltipScale) * tooltip_remaining,
                                        (tooltip_rect.left + tooltip_rect.right) * .5f,
                                        (tooltip_rect.top + tooltip_rect.bottom) * .5f};
    // A tooltip range draws nothing until the tooltip enters.
    const auto tooltip = [&](LayerBatchRange range) noexcept {
        if (!tooltip_entering) range.first = range.end;
        return range;
    };
    LayerBatchRange paint_layers[10 + kStack + 2 * kMenu]{
#if defined(MAICORD_TOUCH_SHELL)
        span(stack, 0, stack_paint_end),
#endif
        {0, modal_paint_first, modal_progress},
        span(modal, modal_paint_first, modal_paint_end),
        span(profile, renderer->profile_paint_first_batch, renderer->profile_paint_end_batch),
        span(gallery, gallery_paint_first, gallery_paint_end),
        span(popup, renderer->popup_paint_first_batch, renderer->popup_paint_end_batch),
        span(choice, renderer->settings_choice_paint_first_batch, renderer->settings_choice_paint_end_batch),
        span(editor, renderer->theme_editor_paint_first_batch, renderer->theme_editor_paint_end_batch),
        span(popup, renderer->quick_switcher_status_first_batch, renderer->quick_switcher_status_end_batch),
        span(forum, forum_current ? form_paint : paint_batch_count,
             forum_current ? renderer->forum_paint_end_batch : paint_batch_count),
        tooltip(span(tooltip_layer, form_paint, paint_batch_count)),
#if defined(MAICORD_TOUCH_SHELL)
        // Last, so that its pose is the menu's over the popup layer's.
        span(menu, menu_scene_paint, overlay_paint),
        // The server tag card's overlay (its sheet's handle over the banner, the busy-game flames) moves with the card:
        // a sheet's offset and slide are the popup layer's (menu_scene_paint may hold it without a banner picture).
        span(popup, renderer->popup_overlay_paint_first_batch, editor_paint_first),
#endif
    };
    LayerBatchRange text_layers[8 + kStack + kMenu]{
#if defined(MAICORD_TOUCH_SHELL)
        span(stack, 0, stack_text_end),
#endif
        span(modal, 0, modal_text_end),
        span(profile, renderer->profile_text_first_batch, renderer->profile_text_end_batch),
        span(gallery, gallery_text_first, gallery_text_end),
        span(popup, renderer->popup_text_first_batch, renderer->popup_text_end_batch),
        span(choice, renderer->settings_choice_text_first_batch, renderer->settings_choice_text_end_batch),
        span(editor, renderer->theme_editor_text_first_batch, renderer->theme_editor_text_end_batch),
        span(forum, forum_current ? form_text : visible_text_end,
             forum_current ? renderer->forum_text_end_batch : visible_text_end),
        tooltip(span(tooltip_layer, form_text, visible_text_end)),
#if defined(MAICORD_TOUCH_SHELL)
        span(menu, menu_scene_text, editor_text_first),
#endif
    };
    LayerBatchRange media_layers[14 + 3 * kStack + 2 * kMenu]{
#if defined(MAICORD_TOUCH_SHELL)
        span(stack, 0, stack_media_end),
        inline_span(stack, settings_active ? RendererInlineMediaLayer::settings_page : RendererInlineMediaLayer::base),
        inline_span(stack, settings_active ? RendererInlineMediaLayer::settings_choice : RendererInlineMediaLayer::search),
#endif
        // Settings media move and fade with the modal: avatars, host page pictures, the choice popup's and the
        // dialogs' media, and the inline media of their text.
        span(modal, renderer->settings_page_media_first_batch, modal_media_end),
        inline_span(modal, RendererInlineMediaLayer::settings_page),
        inline_span(modal, RendererInlineMediaLayer::settings_choice),
        span(profile, renderer->profile_media_first_batch, renderer->profile_media_end_batch),
        inline_span(profile, RendererInlineMediaLayer::profile),
        span(gallery, gallery_media_first, gallery_media_end),
        span(popup, renderer->popup_scene_media_first_batch, renderer->popup_scene_media_end_batch),
        span(choice, renderer->settings_choice_media_first_batch, renderer->settings_choice_media_end_batch),
        inline_span(gallery, RendererInlineMediaLayer::gallery),
        inline_span(popup, RendererInlineMediaLayer::popup),
        inline_span(choice, RendererInlineMediaLayer::settings_choice),
        inline_span(editor, RendererInlineMediaLayer::theme_editor),
        inline_span(forum, RendererInlineMediaLayer::forum),
        // The form layer's media under a shown tooltip are its emoji: they pop in with the box.
        tooltip(inline_span(tooltip_layer, RendererInlineMediaLayer::form)),
#if defined(MAICORD_TOUCH_SHELL)
        span(menu, menu_scene_media, ordinary_media_end),
        inline_span(menu, RendererInlineMediaLayer::popup),
#endif
    };
    // Without a transition the stack layers change nothing and are left out.
    const u32 paint_skip = stacked ? 0 : kStack, media_skip = stacked ? 0 : 3 * kStack;
    const u32 paint_moving = (kStack - paint_skip) + moving_layers(paint_layers + kStack, 10 + 2 * kMenu),
              text_moving = (kStack - paint_skip) + moving_layers(text_layers + kStack, 8 + kMenu),
              media_moving = (3 * kStack - media_skip) + moving_layers(media_layers + 3 * kStack, 14 + 2 * kMenu);
    // Restores the identity layer and releases the stream's bindings; a failed
    // surface draw must not leave its factor bound for the next frame. The
    // caption pass draws the background effect after the stream: a fading
    // layer's factor left on the effects would leave its band translucent.
    const auto finish = [&, renderer](bool drawn) noexcept {
        flush_runs(&submission);
        const bool transformed = renderer->draw_layer_scale != 1 || renderer->draw_layer_shift_x != 0 ||
                                 renderer->draw_layer_shift_y != 0;
        if ((submission.opacity != 1 || transformed) &&
            !d3d11_draw_pipeline_update_layer(renderer->pipeline, renderer->graphics.context, renderer->width,
                                              renderer->height, renderer->dpi, 1, 1, 0, 0))
            drawn = false;
        renderer->draw_layer_scale = 1;
        renderer->draw_layer_shift_x = renderer->draw_layer_shift_y = 0;
        renderer->background_fx.layer_opacity = renderer->effect.layer_opacity = 1;
        release_stream_views(renderer, submission);
        if (drawn) saturating_accumulate(renderer->media_draws_total, renderer->media_draws_last_frame);
        d3d11_effect_end_frame(&renderer->effect, renderer->graphics.context);
        return drawn;
    };
#if defined(MAICORD_TOUCH_SHELL)
    // A floating call tile's batches (D3D11Renderer::call_paint_end_batch): the stack passes leave them out while
    // `holes` is set (stack_pages draws the tile once, where it floats).
    BatchHole paint_holes[2]{}, media_holes[1]{};
    bool holes = false;
#endif
    const auto paint = [&, renderer](u32 first, u32 end) noexcept {
        auto draw = [&, renderer](u32 begin, u32 limit) noexcept {
            return draw_paint_batches(renderer, &submission, begin, limit, pixel_scale, damage);
        };
#if defined(MAICORD_TOUCH_SHELL)
        const auto layers = [&](u32 begin, u32 limit) noexcept {
            return draw_opacity_batches(renderer, begin, limit, paint_layers + paint_skip, paint_moving, &submission,
                                        batch_draw(&draw));
        };
        return draw_around(first, end, paint_holes, holes ? 2u : 0u, layers);
#else
        return draw_opacity_batches(renderer, first, end, paint_layers + paint_skip, paint_moving, &submission,
                                    batch_draw(&draw));
#endif
    };
    const auto text = [&, renderer](u32 first, u32 end) noexcept {
        auto draw = [&, renderer](u32 begin, u32 limit) noexcept {
            return draw_gpu_text(renderer, &submission, begin, limit, damage);
        };
        return draw_opacity_batches(renderer, first, end, text_layers + paint_skip, text_moving, &submission,
                                    batch_draw(&draw));
    };
    const auto media = [&, renderer](u32 first, u32 end) noexcept {
        auto draw = [&, renderer](u32 begin, u32 limit) noexcept {
            return draw_gpu_media(renderer, &submission, begin, limit, damage);
        };
#if defined(MAICORD_TOUCH_SHELL)
        const auto layers = [&](u32 begin, u32 limit) noexcept {
            return draw_opacity_batches(renderer, begin, limit, media_layers + media_skip, media_moving, &submission,
                                        batch_draw(&draw));
        };
        return draw_around(first, end, media_holes, holes ? 1u : 0u, layers);
#else
        return draw_opacity_batches(renderer, first, end, media_layers + media_skip, media_moving, &submission,
                                    batch_draw(&draw));
#endif
    };
    const auto inline_media = [&, renderer](RendererInlineMediaLayer layer) noexcept {
        if (!inline_tail ||
            ((settings_active || layer != RendererInlineMediaLayer::base) && !interaction_text_current))
            return true;
        const u32 i = static_cast<u32>(layer);
        return media(renderer->inline_media_layer_first[i], renderer->inline_media_layer_end[i]);
    };
    const auto forms = [&, renderer](u32 first_paint, u32 first_text) noexcept {
        if (!forum_current)
            return paint(first_paint, paint_batch_count) && inline_media(RendererInlineMediaLayer::form) &&
                   text(first_text, visible_text_end);
        const u32 forum_paint_end =
            maximum(first_paint, minimum(renderer->forum_paint_end_batch, paint_batch_count));
        const u32 forum_text_end =
            maximum(first_text, minimum(renderer->forum_text_end_batch, visible_text_end));
        return paint(first_paint, forum_paint_end) && text(first_text, forum_text_end) &&
               inline_media(RendererInlineMediaLayer::forum) && paint(forum_paint_end, paint_batch_count) &&
               inline_media(RendererInlineMediaLayer::form) && text(forum_text_end, visible_text_end);
    };
    // The shell's own surfaces, up to the media picker's.
    const auto shell = [&]() noexcept {
        return paint(0, media_overlay_begin) && media(0, page_media_first) && media(page_media_end, chip_media_first) &&
               media(chip_media_end, requests_media_first) && paint(media_overlay_begin, edit_overlay) &&
               media(page_media_first, page_media_end) && inline_media(RendererInlineMediaLayer::base) &&
               text(0, base_text_end) && text(base_text_end, timeline_text_end) &&
               media(chip_media_first, chip_media_end) && paint(edit_overlay, base_paint_end) &&
               paint(base_paint_end, banner_paint_end) && text(timeline_text_end, banner_text_end) &&
               paint(banner_paint_end, requests_foreground) && media(requests_media_first, requests_media_end) &&
               paint(requests_foreground, requests_paint_end) && inline_media(RendererInlineMediaLayer::search) &&
               text(banner_text_end, requests_text_end) && paint(requests_paint_end, gallery_paint_first) &&
               media(requests_media_end, gallery_media_first) && text(requests_text_end, gallery_text_first);
    };
#if defined(MAICORD_TOUCH_SHELL)
    // The whole target in `color`: the scrim of a page transition or of a sheet.
    const auto cover = [renderer](Color color) noexcept {
        const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
        return PaintQuad{0, 0, static_cast<float>(renderer->width) * dips, static_cast<float>(renderer->height) * dips,
                         color};
    };
    // The touch shell's page transition: Home where it stands beside the pages (stack_fixed, the medium class), the
    // lower page left of the split, the scrim over it, then the upper page right of it, each under its shift
    // (renderer_set_stack_pose); `page` draws the pages' batches, and with a backdrop (settings or search over a shell
    // page) the lower page is the frozen shell. With overlap (Discord's modal and slide, renderer_set_stack_layers) the
    // lower page spans the screen, the upper one stands `rise` lower, both at their opacity over the sheet colour, and
    // the page that was at rest draws as its copy (the ghost). Each part narrows the damage the draws scissor to.
    const auto stack_pages = [&, renderer](auto&& page) noexcept {
        const RECT* const frame = damage;
        const LONG width = static_cast<LONG>(renderer->width), height = static_cast<LONG>(renderer->height);
        const LONG split =
            static_cast<LONG>(minimum(renderer->stack_split * pixel_scale + .5f, static_cast<float>(width)));
        const LONG fixed =
            static_cast<LONG>(minimum(renderer->stack_fixed * pixel_scale + .5f, static_cast<float>(split)));
        const bool overlap = renderer->stack_overlap;
        const float dips = 96.f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
        const float rise = overlap ? renderer->stack_rise * static_cast<float>(height) * dips : 0.f;
        const LONG top = static_cast<LONG>(minimum(rise * pixel_scale + .5f, static_cast<float>(height)));
        RECT home{0, 0, fixed, height}, lower{fixed, 0, overlap ? width : split, height},
            upper{split, top, width, height};
        const float under_alpha = overlap ? renderer->stack_under_alpha : 1.f;
        const float over_alpha = overlap ? renderer->stack_over_alpha : 1.f;
        // A part outside the damage draws nothing (and is left empty).
        const auto pass = [&](RECT* part, float shift, float shift_y, float alpha) noexcept {
            if (!intersect_scissor(part, frame)) return true;
            damage = part;
            paint_layers[0].shift_x = text_layers[0].shift_x = shift;
            media_layers[0].shift_x = media_layers[1].shift_x = media_layers[2].shift_x = shift;
            paint_layers[0].shift_y = text_layers[0].shift_y = shift_y;
            media_layers[0].shift_y = media_layers[1].shift_y = media_layers[2].shift_y = shift_y;
            paint_layers[0].opacity = text_layers[0].opacity = alpha;
            media_layers[0].opacity = media_layers[1].opacity = media_layers[2].opacity = alpha;
            // Both parts walk the same batches under disjoint scissors: each part draws the effect over its
            // canvases again, or a canvas that the lower part only took (outside its scissor) shows no
            // effect on the upper page. The canvases sample the effect where the shift shows them.
            renderer->effect.drawn_count = renderer->background_fx.drawn_count = 0;
            renderer->effect.page_shift = shift;
            return page();
        };
        const auto ghost = [&](RECT* part, float shift, float alpha) noexcept {
            return !intersect_scissor(part, frame) || draw_stack_ghost(renderer, &submission, *part, shift, alpha);
        };
        // A floating call tile floats over the pages (Discord's in-app PiP): the passes leave it out and it draws
        // once where it floats, unshifted and whole, over both pages; under a page that rises over the others (You,
        // Settings), which covers it.
        const auto& call = renderer->call_scene;
        const bool apart = !settings_active && (shown & d3d11_surface_call) && call &&
                           call->phone == UiCallPhone::floating;
        if (apart) {
            paint_holes[0] = {minimum(renderer->overlay_paint_first_batch, paint_batch_count),
                              minimum(renderer->call_paint_end_batch, paint_batch_count)};
            paint_holes[1] = {minimum(renderer->call_foreground_first_batch, paint_batch_count),
                              minimum(renderer->call_foreground_end_batch, paint_batch_count)};
            media_holes[0] = {minimum(renderer->call_media_first_batch, renderer->media_batch_count),
                              minimum(renderer->call_media_end_batch, renderer->media_batch_count)};
        }
        holes = apart;
        const auto tile = [&]() noexcept {
            if (!apart) return true;
            damage = frame;
            paint_layers[0].shift_x = paint_layers[0].shift_y = 0;
            media_layers[0].shift_x = media_layers[0].shift_y = 0;
            paint_layers[0].opacity = media_layers[0].opacity = 1;
            holes = false;
            const bool drawn = paint(paint_holes[0].first, paint_holes[0].end) &&
                               media(media_holes[0].first, media_holes[0].end) &&
                               paint(paint_holes[1].first, paint_holes[1].end);
            holes = true;
            return drawn;
        };
        // The chat page riding on the expression keyboard (no transition): outside its column the screen draws as laid
        // out; in it the riders draw `lift` higher, and the list above them too when it keeps its bottom.
        const auto riders = [&]() noexcept {
            const auto at = [&](float dips, LONG limit) noexcept {
                return static_cast<LONG>(minimum(maximum(dips * pixel_scale + .5f, 0.f), static_cast<float>(limit)));
            };
            const UiRect& c = renderer->lift_column;
            const LONG left = at(c.left, width), right = at(c.right, width);
            const LONG column = at(c.top, height), bottom = at(c.bottom, height);
            const LONG rider = minimum(maximum(at(renderer->lift_rider_top - renderer->lift, height), column), bottom);
            RECT above{0, 0, width, column}, beside{0, column, left, height}, after{right, column, width, height},
                under{left, bottom, right, height}, list{left, column, right, rider}, ride{left, rider, right, bottom};
            return pass(&above, 0, 0, 1) && pass(&beside, 0, 0, 1) && pass(&after, 0, 0, 1) &&
                   pass(&under, 0, 0, 1) && pass(&list, 0, renderer->lift_list ? -renderer->lift : 0, 1) &&
                   pass(&ride, 0, -renderer->lift, 1);
        };
        const bool backdrop = (settings_active || (shown & d3d11_surface_search)) && renderer->stack_backdrop;
        // Pages that fade draw over the touch ground, as the settings pages stand on it.
        RECT base = lower;
        const bool drawn =
            lifted ? riders() && tile()
                   : (fixed == 0 || pass(&home, 0, 0, 1)) &&
                         (!overlap || backdrop || !intersect_scissor(&base, frame) ||
                          draw_touch_quad(renderer, &submission, base,
                                          ui_touch_ground_quad(cover(ui_touch_table_colors(theme).sheet), theme))) &&
                         (backdrop ? !intersect_scissor(&lower, frame) ||
                                         draw_stack_backdrop(renderer, &submission, theme, lower,
                                                             renderer->stack_under_shift)
                          : overlap && renderer->stack_ghost == 1
                              ? ghost(&lower, renderer->stack_under_shift, under_alpha)
                              : pass(&lower, renderer->stack_under_shift, 0, under_alpha)) &&
                         (lower.left >= lower.right || lower.top >= lower.bottom || !(renderer->stack_scrim > 0) ||
                          draw_touch_quad(renderer, &submission, lower, cover({0, 0, 0, renderer->stack_scrim}))) &&
                         (!overlap || tile()) &&
                         (overlap && renderer->stack_ghost == 2
                              ? ghost(&upper, renderer->stack_over_shift, over_alpha)
                              : pass(&upper, renderer->stack_over_shift, rise, over_alpha)) &&
                         (overlap || tile());
        holes = false;
        paint_layers[0].shift_y = text_layers[0].shift_y = 0;
        media_layers[0].shift_y = media_layers[1].shift_y = media_layers[2].shift_y = 0;
        paint_layers[0].opacity = text_layers[0].opacity = 1;
        media_layers[0].opacity = media_layers[1].opacity = media_layers[2].opacity = 1;
        damage = frame;
        renderer->effect.page_shift = 0;
        return drawn;
    };
    // Under a sheet on `surface` (renderer_set_sheet_pose), everything drawn so far dims under its share of the theme's
    // scrim; a popout's sheet (`card`: renderer_set_sheet_card) then draws its panel, on the touch ground with its top
    // corners rounded, and its drag handle (touch_table.hpp).
    const auto sheet_scrim = [&, renderer](RendererLayerSurface surface, bool card) noexcept {
        RECT part{0, 0, static_cast<LONG>(renderer->width), static_cast<LONG>(renderer->height)};
        if (renderer->sheet_surface != surface || card != ui_rect_has_area(renderer->sheet_container) ||
            !intersect_scissor(&part, damage))
            return true;
        const UiTouchTableColors colors = ui_touch_table_colors(theme);
        Color scrim = colors.scrim;
        scrim.alpha *= renderer->sheet_scrim;
        if (renderer->sheet_scrim > 0 && !draw_touch_quad(renderer, &submission, part, cover(scrim)))
            return false;
        if (!card) return true;
        // The container takes the card's pose: predictive back's scale about the sheet layer's origin, then its shift.
        const float s = sheet.scale;
        const auto posed = [&](float left, float top, float right, float bottom, Color color, float radius) noexcept {
            return PaintQuad{sheet.origin_x + (left - sheet.origin_x) * s,
                             sheet.origin_y + (top - sheet.origin_y) * s + renderer->sheet_shift,
                             sheet.origin_x + (right - sheet.origin_x) * s,
                             sheet.origin_y + (bottom - sheet.origin_y) * s + renderer->sheet_shift,
                             color, {}, radius * s};
        };
        const UiRect c = renderer->sheet_container;
        const float middle = (c.left + c.right) * .5f;
        return draw_touch_quad(renderer, &submission, part,
                               ui_touch_ground_quad(posed(c.left, c.top, c.right, c.bottom + kUiTouchSheetRadius,
                                                          colors.sheet, kUiTouchSheetRadius),
                                                    theme)) &&
               draw_touch_quad(renderer, &submission, part,
                               posed(middle - kUiTouchHandleWidth * .5f, c.top + kUiTouchHandleTop,
                                     middle + kUiTouchHandleWidth * .5f, c.top + kUiTouchHandleTop + kUiTouchHandleHeight,
                                     colors.handle, kUiTouchHandleHeight * .5f));
    };
    // A row swiped to reply (renderer_set_row_shift): the reply icon in the gap at its right end, fading in over the
    // reply's threshold.
    const auto reply_icon = [&, renderer]() noexcept {
        const float shift = renderer->stretch.shift;
        const UiRect& row = renderer->stretch.row;
        RECT part{static_cast<LONG>(row.left * pixel_scale), static_cast<LONG>(row.top * pixel_scale),
                  static_cast<LONG>(row.right * pixel_scale + .5f), static_cast<LONG>(row.bottom * pixel_scale + .5f)};
        if (!(shift < 0) || renderer->stretch.overscroll != 0 || !intersect_scissor(&part, damage))
            return true;
        const float x = row.right - 32, y = (row.top + row.bottom) * .5f;
        Color ink = theme.text_secondary;
        ink.alpha *= touch_swipe_icon_opacity(shift);
        const PaintQuad icon{x - 12, y - 12, x + 12, y + 12, ink, {static_cast<float>(UiIcon::reply), 0, 0, 0},
                             0, kPaintIconMode, -1, -1};
        PaintQuad resolved;
        return icon_atlas_resolve(&renderer->icon_atlas, renderer->graphics.context, &icon, &resolved, 1, renderer->dpi,
                                  icon_weight) &&
               draw_touch_quad(renderer, &submission, part, resolved);
    };
    // A text field's selection handles and edit toolbar (renderer_set_touch_selection), their icons resolved.
    const auto touch_selection = [&, renderer]() noexcept {
        const u32 count = renderer->touch_selection_count;
        RECT part{0, 0, static_cast<LONG>(renderer->width), static_cast<LONG>(renderer->height)};
        if (!count || !intersect_scissor(&part, damage)) return true;
        PaintQuad resolved[kUiTouchSelectionQuads];
        return icon_atlas_resolve(&renderer->icon_atlas, renderer->graphics.context, renderer->touch_selection,
                                  resolved, count, renderer->dpi, icon_weight) &&
               draw_touch_quads(renderer, &submission, part, resolved, count);
    };
    // A closed sheet's copy sliding out (renderer_capture_sheet_ghost) over its scrim, above the pages and under the
    // overlays: a row's action opened at its tap shows over it.
    const auto sheet_ghost = [&, renderer]() noexcept {
        RECT part{0, 0, static_cast<LONG>(renderer->width), static_cast<LONG>(renderer->height)};
        if (!renderer->sheet_ghost_valid || !intersect_scissor(&part, damage)) return true;
        Color scrim = ui_touch_table_colors(theme).scrim;
        scrim.alpha *= renderer->sheet_ghost_scrim;
        return (!(renderer->sheet_ghost_scrim > 0) || draw_touch_quad(renderer, &submission, part, cover(scrim))) &&
               draw_sheet_ghost(renderer, &submission, part);
    };
#endif
    // Materials and buffer bindings stay unchanged across text layers.
    if (renderer->text_effect_count && renderer->glyph_text.ready && glyph_count && visible_text_end &&
        !prepare_text_effects(renderer, effect_time_ms == ~0ull ? frame_ms : effect_time_ms))
        goto draw_failed;
#if defined(MAICORD_TOUCH_SHELL)
    if (d3d11_renderer_active(renderer->qr_scanner)) {
        // Scan QR Code's page covers the window (build_qr_scanner): its ground, the camera's picture, its viewfinder.
        const u32 overlay = minimum(renderer->qr_scanner_overlay_batch, paint_batch_count);
        if (!paint(0, overlay) || !media(0, renderer->media_batch_count) ||
            !paint(overlay, paint_batch_count))
            goto draw_failed;
    } else
#endif
    if (settings_active) {
        // The profile editor's preview card follows the page's own media; its
        // dialog follows the page's choice popup. Each draws paint, media,
        // foreground, text, effect, then controls, like the profile popout.
        const auto clamp_paint = [&](u32 batch) noexcept { return minimum(batch, paint_batch_count); };
        const auto clamp_text = [&](u32 batch) noexcept { return minimum(batch, visible_text_end); };
        const u32 preview_paint = clamp_paint(renderer->settings_preview_paint_first_batch);
        const u32 preview_foreground =
            maximum(preview_paint, clamp_paint(renderer->settings_preview_foreground_first_batch));
        const u32 preview_end =
            maximum(preview_foreground, clamp_paint(renderer->settings_preview_paint_end_batch));
        const u32 preview_controls =
            maximum(preview_foreground,
                    minimum(clamp_paint(renderer->settings_preview_controls_first_batch), preview_end));
        const u32 preview_effect = maximum(renderer->settings_preview_media_first_batch,
                                           minimum(renderer->settings_preview_effect_media_first_batch,
                                                   renderer->settings_preview_media_end_batch));
        const u32 page_paint_end =
            minimum(preview_paint, clamp_paint(renderer->settings_choice_paint_first_batch));
        const u32 choice_paint_end =
            maximum(preview_end, clamp_paint(renderer->settings_choice_paint_end_batch));
        const u32 dialog_paint =
            maximum(choice_paint_end, clamp_paint(renderer->settings_dialog_paint_first_batch));
        const u32 dialog_foreground =
            maximum(dialog_paint, clamp_paint(renderer->settings_dialog_foreground_first_batch));
        const u32 dialog_end =
            maximum(dialog_foreground, clamp_paint(renderer->settings_dialog_paint_end_batch));
        const u32 preview_text = clamp_text(renderer->settings_preview_text_first_batch);
        const u32 preview_text_end =
            maximum(preview_text, clamp_text(renderer->settings_preview_text_end_batch));
        const u32 page_text_end =
            minimum(preview_text, clamp_text(renderer->settings_choice_text_first_batch));
        const u32 choice_text_end =
            maximum(preview_text_end, clamp_text(renderer->settings_choice_text_end_batch));
        const u32 dialog_text =
            maximum(choice_text_end, clamp_text(renderer->settings_dialog_text_first_batch));
        const u32 dialog_text_end =
            maximum(dialog_text, clamp_text(renderer->settings_dialog_text_end_batch));
#if defined(MAICORD_TOUCH_SHELL)
        // The page with its choice popup, dialogs and forms.
        const auto page = [&]() noexcept {
            return paint(0, page_paint_end) && inline_media(RendererInlineMediaLayer::base) &&
                   inline_media(RendererInlineMediaLayer::settings_page) && text(0, page_text_end) &&
                   media(renderer->settings_page_media_first_batch, renderer->settings_page_media_end_batch) &&
                   paint(preview_paint, preview_foreground) &&
                   media(renderer->settings_preview_media_first_batch, preview_effect) &&
                   paint(preview_foreground, preview_controls) && text(preview_text, preview_text_end) &&
                   media(preview_effect, renderer->settings_preview_media_end_batch) &&
                   paint(preview_controls, preview_end) && paint(preview_end, choice_paint_end) &&
                   inline_media(RendererInlineMediaLayer::settings_choice) &&
                   text(preview_text_end, choice_text_end) && paint(dialog_paint, dialog_foreground) &&
                   media(renderer->settings_dialog_media_first_batch, renderer->settings_dialog_media_end_batch) &&
                   paint(dialog_foreground, dialog_end) && text(dialog_text, dialog_text_end) &&
                   forms(dialog_end, dialog_text_end);
        };
        if (!draw_settings_backdrop(renderer, &submission, theme, damage) || !(stacked ? stack_pages(page) : page()))
            goto draw_failed;
#else
        if (!draw_settings_backdrop(renderer, &submission, theme, damage)) goto draw_failed;
        if (!paint(0, page_paint_end) || !inline_media(RendererInlineMediaLayer::base) ||
            !inline_media(RendererInlineMediaLayer::settings_page) || !text(0, page_text_end) ||
            !media(renderer->settings_page_media_first_batch, renderer->settings_page_media_end_batch) ||
            !paint(preview_paint, preview_foreground) ||
            !media(renderer->settings_preview_media_first_batch, preview_effect) ||
            !paint(preview_foreground, preview_controls) || !text(preview_text, preview_text_end) ||
            !media(preview_effect, renderer->settings_preview_media_end_batch) ||
            !paint(preview_controls, preview_end) || !paint(preview_end, choice_paint_end) ||
            !inline_media(RendererInlineMediaLayer::settings_choice) ||
            !text(preview_text_end, choice_text_end) || !paint(dialog_paint, dialog_foreground) ||
            !media(renderer->settings_dialog_media_first_batch, renderer->settings_dialog_media_end_batch) ||
            !paint(dialog_foreground, dialog_end) || !text(dialog_text, dialog_text_end) ||
            !forms(dialog_end, dialog_text_end))
            goto draw_failed;
#endif
#if defined(MAICORD_TOUCH_SHELL)
    } else if (!(stacked ? stack_pages(shell) : shell()) || !reply_icon() || !sheet_ghost() ||
               !sheet_scrim(RendererLayerSurface::gallery, false) ||
#else
    } else if (!shell() ||
#endif
               (gallery_current && !paint(gallery_paint_first, gallery_foreground)) ||
               (gallery_current && !media(gallery_media_first, gallery_media_end)) ||
               (gallery_current && !paint(gallery_foreground, gallery_paint_end)) ||
               (gallery_current && !inline_media(RendererInlineMediaLayer::gallery)) ||
               (gallery_current && !text(gallery_text_first, gallery_text_end)) ||
#if defined(MAICORD_TOUCH_SHELL)
               !sheet_scrim(RendererLayerSurface::profile, true) ||
#endif
               !paint(gallery_paint_end, minimum(profile_foreground, menu_paint)) ||
               !media(gallery_media_end, popup_media_first) || !media(popup_media_first, profile_effect_media) ||
               !paint(minimum(profile_foreground, menu_paint), minimum(profile_controls, menu_paint)) ||
               !inline_media(RendererInlineMediaLayer::profile) ||
               !text(gallery_text_end, menu_text) || !media(profile_effect_media, menu_media) ||
               !paint(minimum(profile_controls, menu_paint), menu_paint) ||
#if defined(MAICORD_TOUCH_SHELL)
               !sheet_scrim(RendererLayerSurface::popup, true) ||
#endif
               !paint(menu_paint, card_paint) || !media(menu_media, card_media) ||
               !paint(card_paint, menu_scene_paint) || !media(card_media, menu_scene_media) ||
               !paint(overlay_paint, editor_paint_first) || !text(menu_text, menu_scene_text) ||
#if defined(MAICORD_TOUCH_SHELL)
               !sheet_scrim(RendererLayerSurface::popup, false) ||
#endif
               !paint(menu_scene_paint, overlay_paint) || !media(menu_scene_media, ordinary_media_end) ||
               !inline_media(RendererInlineMediaLayer::popup) || !text(menu_scene_text, editor_text_first) ||
               !paint(editor_paint_first, editor_paint_end) ||
               !inline_media(RendererInlineMediaLayer::theme_editor) ||
               !text(editor_text_first, editor_text_end) || !paint(editor_paint_end, form_paint) ||
               !text(editor_text_end, form_text) || !forms(form_paint, form_text)) {
        goto draw_failed;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet's copy for its slide out, taken now that the frame shows it whole (renderer_capture_sheet_ghost).
    flush_runs(&submission);
    capture_sheet_ghost(renderer);
    // The focused field's handles and toolbar over every surface that can hold it (the pages, Settings and their
    // dialogs, the forms, the expression keyboard's search, the popups), as Android's own float over the window.
    if (!touch_selection()) goto draw_failed;
#endif
    if (toast) {
#if defined(MAICORD_TOUCH_SHELL)
        // The in-app notification first, in its pose: its opacity, its scale about the card's centre and its drag.
        u32 toast_paint = paint_batch_count, toast_text = visible_text_end;
        if (const auto* notice = (shown & d3d11_surface_in_app_notice) ? renderer->in_app_notice_scene : nullptr) {
            toast_paint = maximum(paint_batch_count, minimum(renderer->in_app_notice_paint_end_batch,
                                                             stream_paint_batches));
            toast_text = maximum(visible_text_end, minimum(renderer->in_app_notice_text_end_batch, stream_text_end));
            const UiRect& card = notice->card;
            const LayerBatchRange notice_layer{0,
                                               0,
                                               notice->opacity,
                                               notice->scale,
                                               (card.left + card.right) * .5f,
                                               (card.top + card.bottom) * .5f,
                                               0,
                                               notice->shift};
            if (!bind_layer(renderer, &submission, notice_layer) ||
                !draw_paint_batches(renderer, &submission, paint_batch_count, toast_paint, pixel_scale, damage) ||
                !draw_gpu_media(renderer, &submission, renderer->in_app_notice_media_first_batch,
                                renderer->in_app_notice_media_end_batch, damage) ||
                !draw_gpu_text(renderer, &submission, visible_text_end, toast_text, damage))
                goto draw_failed;
        }
        // Then the toast; renderer_set_toast_opacity keeps it within [0, 1].
        const LayerBatchRange toast_layer{0, 0, renderer->toast_opacity};
        if (!bind_layer(renderer, &submission, toast_layer) ||
            !draw_paint_batches(renderer, &submission, toast_paint, stream_paint_batches, pixel_scale, damage) ||
            !draw_gpu_text(renderer, &submission, toast_text, stream_text_end, damage))
            goto draw_failed;
#else
        // renderer_set_toast_opacity keeps it within [0, 1].
        const LayerBatchRange toast_layer{0, 0, renderer->toast_opacity};
        if (!bind_layer(renderer, &submission, toast_layer) ||
            !draw_paint_batches(renderer, &submission, paint_batch_count, stream_paint_batches, pixel_scale,
                                damage) ||
            !draw_gpu_text(renderer, &submission, visible_text_end, stream_text_end, damage))
            goto draw_failed;
#endif
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The screen reader's focus ring (renderer_set_access_focus), over everything.
    if (renderer->access_focus_shown) {
        RECT part{0, 0, static_cast<LONG>(renderer->width), static_cast<LONG>(renderer->height)};
        if (intersect_scissor(&part, damage) && !draw_touch_quad(renderer, &submission, part, renderer->access_focus))
            goto draw_failed;
    }
#endif
    return finish(true);

draw_failed:
    return finish(false);
}

} // namespace maicord
