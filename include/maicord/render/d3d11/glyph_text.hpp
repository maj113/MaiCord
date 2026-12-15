#pragma once

#include "maicord/core/arena.hpp"
#include "maicord/render/text/glyph_atlas_gpu.hpp"
#include "maicord/render/text/glyph_quad.hpp"
#include "maicord/render/text/glyph_font_limits.hpp"
#include "maicord/ui/text/text.hpp"
#include "maicord/render/text/glyph_atlas.hpp"

namespace maicord {

struct MessageMarkdownSemantic;
struct D3D11Renderer;

inline constexpr u32 kRendererGlyphCapacity = 384;
inline constexpr u32 kRendererTextRunCapacity = 32;
inline constexpr u32 kRendererPathCapacity = 2048;
// A scrolling emoji picker can show 63 emoji including partial rows, and one
// COLR emoji cell is about 88 px at 192 DPI: a 1024x1024 atlas holds ~130 of
// them, so a short scroll back re-rasterizes every one. The atlas is a paged
// surface 1024 wide, four pages of 1024 rows (about 500 emoji at 192 DPI);
// a page is backed as glyphs need it. 1024 rows are kept beyond the glyphs
// used in the last kRendererGlyphProtectMs, which are never evicted; idle trim
// returns what nothing used for that long.
// Color glyphs use several entries, and complex layers need more than 512
// outline commands. Keep metadata capacity independent of the R8 texture.
inline constexpr u16 kRendererGlyphAtlasExtent = 1024;
inline constexpr u16 kRendererGlyphAtlasPageRows = 1024;
inline constexpr u8 kRendererGlyphAtlasPages = 4;
inline constexpr u32 kRendererGlyphProtectMs = 2'000;
inline constexpr u32 kRendererGlyphIdleTrimMs = 10'000;
inline constexpr u32 kRendererAtlasEntryCapacity = 2048;
inline constexpr u32 kRendererAtlasRowCapacity = 128;
inline constexpr u32 kRendererFontFaceCapacity = glyph_font_maximum_capacity;

struct D3D11GlyphTextFontFace {
    NativeFontRunHandle native_face;
    u16 id;
    u16 flags;
    // One recent empty outline, encoded as glyph ID + 1. Uses existing padding.
    u32 empty_glyph_plus_one;
};
static_assert(sizeof(D3D11GlyphTextFontFace)==16);

struct D3D11ColorGlyphOwner;
struct NativeGlyphOutlines;
struct ColrPaintBatch;
struct GlyphRasterOrigin { i32 x, y; };
struct D3D11GlyphTextOwner {
    NativeGlyphOutlines* native_outlines;
    D3D11ColorGlyphOwner* color;
    ColrPaintBatch* color_batch;
    Arena storage;
    TextSystem system;
    ShapedText title;
    GlyphAtlasAllocator allocator;
    GlyphAtlasGpu gpu;
    GlyphRasterOrigin* atlas_origins;
    GlyphQuad* title_quads;
    D3D11GlyphTextFontFace* font_faces;
    u32 title_quad_count;
    u32 font_face_count;
    bool ready;
    u16 font_face_capacity; // Uses tail padding; committed prefix of stable IDs.
#if defined(MAICORD_TOUCH_SHELL)
    // The budget of new colour glyphs of the text being built (0: none), those it drew, whether it left any out (and
    // whether for the budget, not for a decode still running), whether the last build did (the next frames build the
    // text again), and whether at once.
    u16 color_budget, color_built;
    bool color_deferred, color_over_budget, color_waiting, color_retry;
    u64 build_started; // the atlas clock where the latest text build began (glyph_atlas_begin_build)
    // Whether the rebuild under way has begun its atlas window (d3d11_glyph_text_begin_atlas_build), and the atlas
    // entries the glyphs of the latest picker command drew (up to four; more count four): a cached cell keeps them.
    bool build_begun;
    u8 used_count;
    u16 used_slots[4];
#endif
};

enum class D3D11GlyphTextInitializeError : u8 {
    none,
    invalid_input,
    text_system,
    shaped_storage,
    atlas_storage,
    atlas_gpu,
};

struct D3D11GlyphTextInitializeResult {
    GpuStatus native_error;
    D3D11GlyphTextInitializeError error;

    constexpr bool ok() const noexcept { return error == D3D11GlyphTextInitializeError::none; }
};

struct D3D11GlyphTextAppendRequest {
    const ShapedText* text;
    GlyphQuad* output;
    u32* count;
    bool* atlas_invalidated;
    Utf8View source;
    ConstSlice<MessageMarkdownSemantic> semantics;
    const Theme* theme;
    const Color* inline_role_color;
    // Resolves the role colours of mentions (null: a mention keeps its own colour) and their role gradients.
    D3D11Renderer* renderer;
    Color color;
    float origin_x;
    float origin_y;
    u64 message_id;
    u32 semantic_base;
    u32 capacity;
    u32 dpi;
    u32 selection_semantic_index;
    bool selection_active;
    bool cluster_effect = false;
    // The shaped styles; ```ansi colours ride in TextStyleSpan::reserved and
    // need the shaped cluster map (an uncached shape).
    ConstSlice<TextStyleSpan> styles = {};
    // Enhanced role gradients: role mentions take theirs from this theme (null: none); the inline role-coloured
    // run (a reply's author) takes inline_role_effect (a material slot plus one; 0: none).
    const Theme* role_theme = nullptr;
    u32 inline_role_effect = 0;
    // The rows the text can show in, in DIPs: a run whose line lies wholly outside (two ems from its baseline) is
    // neither rastered nor placed. A long message in the timeline shows a few of its lines at a time.
    float visible_top = -3.0e38f;
    float visible_bottom = 3.0e38f;
};

// Initializes reusable resources; the standalone title is shaped on its first rebuild.
// prestarted_atlas, when it holds a kRendererGlyphAtlasExtent atlas that another
// thread created on `device` with kRendererPathCapacity commands, is moved into
// the owner (and left empty) instead of creating a second one; otherwise it is
// left untouched for its creator to release.
D3D11GlyphTextInitializeResult d3d11_glyph_text_initialize(D3D11GlyphTextOwner* owner, GpuDevice* device,
                                                           GpuContext* context, u32 dpi,
                                                           GlyphAtlasGpu* prestarted_atlas = nullptr) noexcept;
bool d3d11_glyph_text_rebuild_title(D3D11GlyphTextOwner* owner, GpuContext* context, u32 dpi,
                                    bool reset_atlas) noexcept;
bool d3d11_glyph_text_append(D3D11GlyphTextOwner* owner, GpuContext* context,
                             const D3D11GlyphTextAppendRequest& request) noexcept;
// Why the last append failed: 1/2/16 quad capacity for a decoration; 3 no font face or a size out of range; 4 size or
// DPI outside the atlas key; 5/6 colour glyph run; 7 a run's glyphs outside the shaped text; 8 outline; 9 raster bounds;
// 10 atlas allocation (a full atlas is reset and the build retries); 11 raster upload; 12 atlas eviction or reset (the
// build retries); 13 quad capacity; 14 raster submit. Rasters queued before a failure that is not the atlas's are
// submitted, so it leaves the atlas as it was. 0 when the last call succeeded.
u32 d3d11_glyph_text_append_failure() noexcept;
bool d3d11_glyph_text_append_solid(const TextDecoration& decoration, float origin_x, float origin_y,
                                   const Color& color, GlyphQuad* output, u32 capacity,
                                   u32* count) noexcept;
GpuSrv* d3d11_glyph_text_color_view(const D3D11GlyphTextOwner& owner) noexcept;
// The colour glyph surface (null until a colour glyph is rasterized).
GpuPagedTexture* d3d11_glyph_text_color_surface(const D3D11GlyphTextOwner& owner) noexcept;

// Glyph quads keep v in the whole virtual surface. Where pages are separate textures (kGpuPagedBindings), the upload
// turns it into the rows of the quad's page and draws bind that page; quads with a negative u sample nothing.
inline constexpr u32 kGlyphQuadNoPage = 0xFFu;
__forceinline u32 glyph_quad_page(const GlyphQuad& quad, u32 pages) noexcept {
    if (quad.u0 < 0.0f) return kGlyphQuadNoPage;
    const float middle = (quad.v0 + quad.v1) * 0.5f * static_cast<float>(pages);
    return middle <= 0.0f ? 0u : minimum(static_cast<u32>(middle), pages - 1u);
}
__forceinline void glyph_quad_in_page(GlyphQuad* quad, u32 pages) noexcept {
    const u32 page = glyph_quad_page(*quad, pages);
    if (page == kGlyphQuadNoPage) return;
    quad->v0 = quad->v0 * static_cast<float>(pages) - static_cast<float>(page);
    quad->v1 = quad->v1 * static_cast<float>(pages) - static_cast<float>(page);
}
struct ColrPaintProgram;
// Programs compiled by the account module's media worker (Lottie stickers at their tile's extent, regional flags
// at 64 px), rasterized on the owning render thread into a square `allocation`.
bool d3d11_glyph_text_rasterize_program(D3D11GlyphTextOwner* owner, GpuContext* context,
    const ColrPaintProgram& program, const GlyphAtlasAllocation& allocation, float pixels_per_unit,
    u16 target_width, u16 target_height, u16 padding, GpuUav* target) noexcept;
void d3d11_glyph_text_reset_atlas(D3D11GlyphTextOwner* owner) noexcept;
// After a device loss: the atlas textures of the lost device go before it does (an OpenGL ES device reuses the handle
// slots of the last one, so a release after the new device is made frees the new device's objects); then new ones
// on `device` at the allocator's height, and an empty allocator. The caller rebuilds the retained text.
void d3d11_glyph_text_release_gpu(D3D11GlyphTextOwner* owner) noexcept;
bool d3d11_glyph_text_recreate_gpu(D3D11GlyphTextOwner* owner, GpuDevice* device) noexcept;
// Idle trim: the earliest deadline (0: none), and the trim itself, true when the
// texture size or placement changed, so every retained quad is stale and the
// caller must rebuild text.
u64 d3d11_glyph_text_trim_deadline(const D3D11GlyphTextOwner& owner) noexcept;
bool d3d11_glyph_text_trim(D3D11GlyphTextOwner* owner, GpuContext* context, u64 now_ms) noexcept;
// True once after a trim changed the atlas: retained quads are stale.
bool d3d11_glyph_text_take_stale(D3D11GlyphTextOwner* owner) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// New colour glyphs (emoji) the text between begin and end draws at most, over every attempt of a rebuild (which
// begin_color_rebuild starts): a fling's rows of new emoji go over the next frames instead of one. On Android the CBDT
// emoji of these builds take no count: a worker decodes them, and a build uploads those it finds decoded for a budget
// of time (BitmapUploadBudget). After the build, take_color_deferred says whether glyphs wait; color_waiting stays set
// until a build draws them all.
inline constexpr u16 kRendererColorGlyphsPerBuild = 8;
void d3d11_glyph_text_begin_color_rebuild(D3D11GlyphTextOwner* owner) noexcept;
// The rebuild is about to place glyphs: the atlas window of the text on screen (glyph_atlas_begin_build) moves here,
// once a rebuild. One that finds the text unchanged never gets here, so the glyphs on screen keep their protection.
void d3d11_glyph_text_begin_atlas_build(D3D11GlyphTextOwner* owner) noexcept;
void d3d11_glyph_text_begin_color_budget(D3D11GlyphTextOwner* owner) noexcept;
void d3d11_glyph_text_end_color_budget(D3D11GlyphTextOwner* owner) noexcept;
bool d3d11_glyph_text_take_color_deferred(D3D11GlyphTextOwner* owner) noexcept;
// Whether a build now draws more of the glyphs that wait: those the budget left, or a decode finished since the last
// build (the host draws a frame then, not while the worker still decodes).
bool d3d11_glyph_text_color_due(const D3D11GlyphTextOwner& owner) noexcept;
#if defined(__ANDROID__)
// The upload time of decoded emoji a text build may spend: while the grid moves (the frame has the motion to draw)
// and at rest (the visible rows complete within a couple of frames).
inline constexpr u64 kRendererColorUploadMovingNs = 1'500'000, kRendererColorUploadRestNs = 3'000'000;
void d3d11_glyph_text_set_color_upload_budget(D3D11GlyphTextOwner* owner, u64 budget_ns) noexcept;
// Queues the decode of the colour bitmap glyphs of `text` (shaped as a build would) that neither the atlas nor the
// worker has yet, as a prefetch that decodes first; `first` starts a new prefetch (a new fling's landing rows).
bool d3d11_glyph_text_prefetch_color(D3D11GlyphTextOwner* owner, const ShapedText& text, u32 dpi,
                                     bool first) noexcept;
// The fling came to rest: its prefetch stops outranking the builds' requests and holding its slots.
void d3d11_glyph_text_end_color_prefetch(D3D11GlyphTextOwner* owner) noexcept;
// Backs the first `pages` glyph atlas pages (both surfaces) ahead of use, the rest as the allocator needs them: the
// texture a page needs is made while the expression keyboard rests, not in a fling's frame. 0 returns them.
bool d3d11_glyph_text_prewarm_pages(D3D11GlyphTextOwner* owner, GpuContext* context, u32 pages) noexcept;
#endif
#endif
void d3d11_glyph_text_release(D3D11GlyphTextOwner* owner) noexcept;

// Size limit for the owner, including TextSystem's 8-byte typography pointer
// and the allocator's 8-byte recency threshold (Android: and the atlas's raster band).
#if defined(__ANDROID__)
static_assert(sizeof(D3D11GlyphTextOwner) <= 656);
#else
static_assert(sizeof(D3D11GlyphTextOwner) <= 632);
#endif

} // namespace maicord
