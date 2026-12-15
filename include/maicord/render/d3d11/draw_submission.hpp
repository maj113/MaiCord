#pragma once

#include "maicord/render/d3d11/raster_clip.hpp"

namespace maicord {

// Bookkeeping for one draw stream on the immediate context. The paint, glyph
// and media pipelines share the render target, rasterizer and blend state, the
// frame constants (VS b0) and the sampler: those bind once per stream, and a
// pass that switches pipelines binds only its own topology, input layout,
// vertex stream, shaders, pixel constants and views, and only when it draws.
// The settings backdrop binds its own input, shaders and views over the shared
// state; the background effect replaces only the pipeline and the blend state.
enum class DrawPipeline : u8 { none, paint, glyph, media };

struct DrawSubmissionState {
    RasterClipRect scissor{};
    DrawPipeline pipeline{};
    // The pipeline whose input layout and instance buffer, and whose
    // pixel-stage views, are bound.
    DrawPipeline input_pipeline{}, views_pipeline{};
    bool shared_bound = false;
    bool scissor_valid = false;
    bool blend_stale = false;
    // Pixel constant slot 0 holds the frame constants; slot 1 holds
    // `ps_slot1` (the background palette or the text effects, else null).
    bool ps_frame_bound = false;
    bool ps_slot1_valid = false;
    bool pipeline_bound = false;
    const void* ps_slot1 = nullptr;
};

static_assert(sizeof(DrawSubmissionState) == 40);

// The settings backdrop bound its own input layout, vertex stream, shaders and
// views over the shared state: the next pass binds its pipeline, input and
// views again, and the stream's end releases the views.
inline void draw_submission_bind_other(DrawSubmissionState* state) noexcept {
    state->pipeline = state->input_pipeline = state->views_pipeline = DrawPipeline::none;
    state->pipeline_bound = true;
}

// The background effect bound its shaders, pixel constant slot 0 and blend
// state, and cleared the pixel views when `clears_views` (a plugin shader gets
// none). It left the input layout, instance buffer and constant slot 1 alone:
// the next pass binds only what changed.
inline void draw_submission_reset_pipeline(DrawSubmissionState* state, bool clears_views) noexcept {
    state->pipeline = DrawPipeline::none;
    state->blend_stale = state->shared_bound;
    state->ps_frame_bound = false;
    if (clears_views) state->views_pipeline = DrawPipeline::none;
}

// True when a pipeline needing the frame constants in slot 0 (`frame`) and
// `slot1` in slot 1 must bind them; they are then recorded as bound.
inline bool draw_submission_pixel_constants(DrawSubmissionState* state, bool frame, const void* slot1) noexcept {
    const bool stale = (frame && !state->ps_frame_bound) || !state->ps_slot1_valid || state->ps_slot1 != slot1;
    if (stale) {
        state->ps_frame_bound |= frame;
        state->ps_slot1_valid = true;
        state->ps_slot1 = slot1;
    }
    return stale;
}

// True when `pipeline`'s input layout and instance buffer are not the bound
// ones; they then are.
inline bool draw_submission_input(DrawSubmissionState* state, DrawPipeline pipeline) noexcept {
    if (state->input_pipeline == pipeline) return false;
    state->input_pipeline = pipeline;
    return true;
}

// True when `pipeline`'s pixel-stage views are not the bound ones; they then are.
inline bool draw_submission_views(DrawSubmissionState* state, DrawPipeline pipeline) noexcept {
    if (state->views_pipeline == pipeline) return false;
    state->views_pipeline = pipeline;
    return true;
}

// True when only the blend state must be bound again before drawing.
inline bool draw_submission_rebind_blend(DrawSubmissionState* state) noexcept {
    const bool stale = state->blend_stale;
    state->blend_stale = false;
    return stale;
}

// True when the shared state must be bound before drawing.
inline bool draw_submission_bind_shared(DrawSubmissionState* state) noexcept {
    if (state->shared_bound) return false;
    state->shared_bound = true;
    state->blend_stale = false;
    return true;
}

// True when `pipeline` is not the bound one and must be bound; it then is.
inline bool draw_submission_select(DrawSubmissionState* state, DrawPipeline pipeline) noexcept {
    if (state->pipeline == pipeline) return false;
    state->pipeline = pipeline;
    state->pipeline_bound = true;
    return true;
}

inline bool raster_clip_equal(const RasterClipRect& a, const RasterClipRect& b) noexcept {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// True when `scissor` differs from the bound rectangle and must be set.
inline bool draw_submission_scissor(DrawSubmissionState* state, const RasterClipRect& scissor) noexcept {
    if (state->scissor_valid && raster_clip_equal(state->scissor, scissor)) return false;
    state->scissor = scissor;
    state->scissor_valid = true;
    return true;
}

// Consecutive instance ranges of one pass under the same scissor draw as one
// call: the instances, their order and every pixel they touch are unchanged.
struct DrawRun {
    RasterClipRect scissor;
    u32 first, end;
};

// Extends a non-empty `run` by [first, first + count) when that continues it
// under the same scissor. Otherwise the run is unchanged and the caller draws
// it before starting the next one. first + count is an instance count: it does not wrap.
inline bool draw_run_extend(DrawRun* run, const RasterClipRect& scissor, u32 first, u32 count) noexcept {
    if (run->end <= run->first || run->end != first || !raster_clip_equal(run->scissor, scissor))
        return false;
    run->end = first + count;
    return true;
}

// Value of `sign_offset` for quads without a sign-gated field.
inline constexpr u32 kDrawQuadNoSign = ~0u;

// True when `count` > 0 quads (`stride` bytes apart, each starting with
// left, top, right, bottom in DIPs) all lie inside `clip`, a scissor in target
// pixels. A DIP coordinate maps to the pixel `scale` * it + `offset_x` (or `offset_y`): a moving layer's transform
// (the frame transform's) with the pixels per DIP. The scissor of such a batch only
// duplicates what the geometry already bounds, so it may use the whole target
// (and merge with its neighbours) without changing a pixel. A clip edge on
// the target's own edge bounds nothing: the target clips there. The float at
// byte `sign_offset` of a quad (a glyph's red channel) must not be negative:
// a negative one selects a shader that draws beyond the rectangle. When true,
// `*ink` holds the pixels the quads cover, rounded outward.
inline bool draw_quads_within(const void* quads, u32 stride, u32 count, const RasterClipRect& clip, float scale,
                              float offset_x, float offset_y, u32 width, u32 height, u32 sign_offset,
                              RasterClipRect* ink) noexcept {
    if (!count) return false;
    constexpr float kUnbounded = 1.0e30f;
    const float left = clip.left <= 0 ? -kUnbounded : static_cast<float>(clip.left);
    const float top = clip.top <= 0 ? -kUnbounded : static_cast<float>(clip.top);
    const float right = clip.right >= static_cast<i32>(width) ? kUnbounded : static_cast<float>(clip.right);
    const float bottom = clip.bottom >= static_cast<i32>(height) ? kUnbounded : static_cast<float>(clip.bottom);
    UiRect united{kUnbounded, kUnbounded, -kUnbounded, -kUnbounded};
    const u8* quad = static_cast<const u8*>(quads);
    for (u32 i = 0; i < count; ++i, quad += stride) {
        const float* rectangle = reinterpret_cast<const float*>(quad);
        const UiRect pixels{rectangle[0] * scale + offset_x, rectangle[1] * scale + offset_y,
                            rectangle[2] * scale + offset_x, rectangle[3] * scale + offset_y};
        // The four compares join with `&`: the compiler tests the edges with one vector multiply and compare, not
        // a branch for each. A NaN edge fails its compare.
        if (!((pixels.left >= left) & (pixels.top >= top) & (pixels.right <= right) & (pixels.bottom <= bottom)))
            return false;
        if (sign_offset != kDrawQuadNoSign && !(*reinterpret_cast<const float*>(quad + sign_offset) >= 0))
            return false;
        united = {minimum(united.left, pixels.left), minimum(united.top, pixels.top),
                  maximum(united.right, pixels.right), maximum(united.bottom, pixels.bottom)};
    }
    // The target bounds the pixels, as raster_clip_rectangle would: clamped first, a far quad stays a valid one.
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    *ink = raster_clip_rectangle({maximum(0.0f, minimum(united.left, w)), maximum(0.0f, minimum(united.top, h)),
                                  maximum(0.0f, minimum(united.right, w)), maximum(0.0f, minimum(united.bottom, h))},
                                 1.0f, width, height);
    return true;
}

} // namespace maicord
