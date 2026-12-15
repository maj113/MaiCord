#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/gpu/api.hpp"
#include "../text/d3d11_color_glyph_owner.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/theme/background_presentation.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/text/ansi_text.hpp"
#include "maicord/render/effects/colr_paint.hpp"
#include "maicord/render/text/native_glyph_outlines.hpp"
#include "maicord/text/layout/pill_extent.hpp"
#include "maicord/text/fonts/run.hpp"
#include "maicord/sys/simd.hpp"
#include "maicord/platform/font/default_fonts.hpp"
#if !defined(_WIN32)
#include "maicord/core/android/system_trace.hpp"
#include "maicord/text/opentype/bitmap_color.hpp"
#endif
#if defined(__ANDROID__)
#include "maicord/core/time.hpp"
#include "../text/bitmap_glyph_decoder.hpp"
#endif

#include "maicord/ui/chat/messages/markdown.hpp"
#include "renderer_text_internal.hpp"
// The file compiles for speed for d3d11_glyph_text_append's glyph loop; set-up, release, trim, decorations and
// glyph effects compile for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#include "../text/glyph_effect_ordinals.hpp"
#pragma clang attribute pop

namespace maicord {
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
GpuSrv* d3d11_glyph_text_color_view(const D3D11GlyphTextOwner& owner) noexcept {
    return owner.color ? owner.color->gpu.view : nullptr;
}
GpuPagedTexture* d3d11_glyph_text_color_surface(const D3D11GlyphTextOwner& owner) noexcept {
    return owner.color ? owner.color->gpu.surface : nullptr;
}
namespace {
D3D11ColorGlyphOwner* color_owner(D3D11GlyphTextOwner* owner) noexcept {
    if (!owner->color)
        owner->color = static_cast<D3D11ColorGlyphOwner*>(
            commit_pages(sizeof(D3D11ColorGlyphOwner)));
    return owner->color;
}
} // namespace
// Worker-compiled programs borrow account-module storage only for this call.
bool d3d11_glyph_text_rasterize_program(D3D11GlyphTextOwner* owner, GpuContext* context,
                                        const ColrPaintProgram& program, const GlyphAtlasAllocation& allocation,
                                        float pixels_per_unit, u16 target_width, u16 target_height, u16 padding,
                                        GpuUav* target) noexcept {
    if (!owner->gpu.width || !context || !target) return false;
    if (owner->color_batch) owner->color_batch->reset();
    if (!color_owner(owner)) return false;
    return colr_paint_rasterize_target(&owner->color->gpu, context, program, allocation, pixels_per_unit,
                                       target_width, target_height, padding, target);
}
#pragma clang attribute pop
namespace {
constexpr u16 color_face_flag = 2;
#if !defined(_WIN32)
// A colour bitmap face (CBLC/CBDT): its glyphs are decoded images placed in the colour atlas, not paint programs.
constexpr u16 bitmap_face_flag = 4;
#endif

// Colour tiles (RGBA, 4 bytes a texel) take pages of their own (a region of any size, GlyphAtlasPool), so the colour
// surface backs only those pages and the mono surface only the text's: a few emoji beside a page of text then back a
// band of colour rows, not every row the text holds.
constexpr GlyphAtlasPool kColorRegion[1]{{0, 0, 0, 0}};
constexpr u8 kColorPool = 1;

// The nearest integer (ties to even) in one conversion, for the hot glyph loop.
inline i32 nearest_i32(float value) noexcept { return _mm_cvtss_si32(_mm_set_ss(value)); }

// Horizontal pen positions per pixel. Glyphs keep the advances layout used and
// rasterize at the nearest quarter pixel, as Skia, WebRender and Qt do; a whole
// pixel per glyph made one gap in a word up to a pixel wider than its neighbours.
// Baselines stay on whole pixels.
constexpr i32 kSubpixelShift = 2, kSubpixelBins = 1 << kSubpixelShift;

struct GlyphTextStorage {
    TextGlyph glyphs[kRendererGlyphCapacity];
    TextRun runs[kRendererTextRunCapacity];
    u16 clusters[kRendererGlyphCapacity];
    GlyphPathCommand path_commands[kRendererPathCapacity];
    GlyphAtlasEntry atlas_entries[kRendererAtlasEntryCapacity];
    GlyphAtlasRow atlas_rows[kRendererAtlasRowCapacity];
    GlyphRasterOrigin atlas_origins[kRendererAtlasEntryCapacity];
    GlyphAtlasIndex atlas_index;
    u16 atlas_index_buckets[kRendererAtlasEntryCapacity * 2];
    GlyphQuad title_quads[kRendererGlyphCapacity];
    // The keys of the glyphs the last idle trim evicted, one bit per hash bucket (trimmed_bucket).
    u64 trimmed_keys[64];
    bool geometry_stale;
};

// The bucket of a glyph key in trimmed_keys: the top 12 bits of a Fibonacci hash.
inline u32 trimmed_bucket(u64 key) noexcept {
    return static_cast<u32>((key * 0x9E3779B97F4A7C15ull) >> 52);
}

// The owner header has a fixed size budget, so storage-resident state is
// reached through the storage block that owns atlas_origins.
inline GlyphTextStorage* text_storage(D3D11GlyphTextOwner* owner) noexcept {
    return reinterpret_cast<GlyphTextStorage*>(reinterpret_cast<u8*>(owner->atlas_origins) -
                                               offsetof(GlyphTextStorage, atlas_origins));
}

// Lookups run only on an initialized owner, whose storage holds the index until the release.
inline GlyphAtlasIndex* atlas_index(D3D11GlyphTextOwner* owner) noexcept {
    return &text_storage(owner)->atlas_index;
}

// u follows the atlas width, v the virtual height: both are fixed, so a quad
// stays valid while its glyph is resident.
struct AtlasTexel {
    float u, v;
};
inline AtlasTexel atlas_texel(const D3D11GlyphTextOwner& owner) noexcept {
    return {1.0f / owner.allocator.width, 1.0f / owner.allocator.height};
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
// Backs (or returns) the rows of each surface to match the pages of its region: the mono surface the general region's,
// the colour surface kColorPool's (on Android also the pages the expression keyboard warmed ahead,
// d3d11_glyph_text_prewarm_pages: the first ones the text does not hold). A page backs rows only while it is used, so
// its owner is current whenever it has rows.
bool sync_surfaces(D3D11GlyphTextOwner* owner, GpuContext* context) noexcept {
    bool ok = true;
    GpuPagedTexture* color = owner->color ? owner->color->gpu.surface : nullptr;
#if defined(__ANDROID__)
    u32 warm = owner->color ? owner->color->prewarm_pages : 0;
#endif
    for (u32 page = 0; page < owner->allocator.page_count; ++page) {
        const GlyphAtlasPage& state = owner->allocator.pages[page];
        const bool text = state.committed && state.owner == 0;
        u32 color_rows = text ? 0u : state.committed;
#if defined(__ANDROID__)
        if (!text && warm) {
            color_rows = owner->allocator.page_rows;
            --warm;
        }
#endif
        ok = gpu_ok(gpu_paged_texture_commit(context, owner->gpu.surface, page, text ? state.committed : 0u)) && ok;
        if (color) ok = gpu_ok(gpu_paged_texture_commit(context, color, page, color_rows)) && ok;
    }
    return ok;
}

#if defined(__ANDROID__)
} // namespace
// The pages a fling would add mid-flight (each a new texture on both surfaces, a GPU frame of tens of milliseconds on a
// phone) are backed ahead, one a call, while the expression keyboard rests; 0 returns the unused ones.
bool d3d11_glyph_text_prewarm_pages(D3D11GlyphTextOwner* owner, GpuContext* context, u32 pages) noexcept {
    if (!owner->color || !owner->color->gpu.surface || !owner->gpu.surface) return false;
    owner->color->prewarm_pages = static_cast<u8>(minimum<u32>(pages, owner->allocator.page_count));
    return sync_surfaces(owner, context);
}
namespace {
#endif
// A glyph the atlas does not hold yet, with its rows backed on both surfaces.
// Glyphs used within kRendererGlyphProtectMs count as shown and are kept.
GlyphAtlasAllocation allocate_glyph(D3D11GlyphTextOwner* owner, GpuContext* context, u64 key, u16 width,
                                    u16 height, u8 pool) noexcept {
    const bool armed = owner->allocator.trim_pending;
    GlyphAtlasAllocation allocation =
        glyph_atlas_allocate_unique_indexed(&owner->allocator, atlas_index(owner), key, width, height, pool);
    if (allocation.ok() && !sync_surfaces(owner, context)) {
        glyph_atlas_release(&owner->allocator, allocation.handle);
        allocation.error = GlyphAtlasError::no_capacity;
    }
    // A glyph the last idle trim evicted comes back because text on screen draws it, and the next trim would evict
    // it again: it does not arm one. Else every trim evicted the visible glyphs again, and the client built its text
    // and drew a frame every kRendererGlyphIdleTrimMs while idle.
    const u32 bucket = trimmed_bucket(key);
    if (allocation.ok() && (text_storage(owner)->trimmed_keys[bucket >> 6] >> (bucket & 63) & 1))
        owner->allocator.trim_pending = armed;
    return allocation;
}

__forceinline GlyphRasterBounds cached_bounds(const D3D11GlyphTextOwner& owner,
                                              const GlyphAtlasAllocation& allocation) noexcept {
    const auto origin = owner.atlas_origins[allocation.handle.slot];
    return {origin.x, origin.y, origin.x + allocation.width, origin.y + allocation.height, allocation.width,
            allocation.height};
}

#if defined(MAICORD_TOUCH_SHELL)
// The atlas entry a quad of the latest command draws: up to four, which the picker's cache keeps with the cell's quads.
__forceinline void note_used_entry(D3D11GlyphTextOwner* owner, u32 slot) noexcept {
    if (owner->used_count < 4) owner->used_slots[owner->used_count++] = static_cast<u16>(slot);
}
#endif

bool initialize_storage(D3D11GlyphTextOwner* owner) noexcept {
    if (!arena_initialize(&owner->storage,
                          sizeof(GlyphTextStorage) +
                              sizeof(D3D11GlyphTextFontFace) * kRendererFontFaceCapacity,
                          0, 4 * 1024))
        return false;
    // VirtualAlloc supplies zero bytes in this fresh arena. Do not touch unused pages.
    auto* storage = arena_allocate<GlyphTextStorage>(&owner->storage);
    if (!storage) return false;
    owner->atlas_origins = storage->atlas_origins;
    owner->title_quads = storage->title_quads;
    owner->font_faces =
        arena_allocate<D3D11GlyphTextFontFace>(&owner->storage, glyph_font_initial_capacity);
    if (!owner->font_faces) return false;
    owner->font_face_capacity = static_cast<u16>(glyph_font_initial_capacity);
    return true;
}

bool reserve_font_record(D3D11GlyphTextOwner* owner) noexcept {
    if (owner->font_face_count < owner->font_face_capacity) return true;
    if (owner->font_face_capacity >= kRendererFontFaceCapacity) return false;
    const u32 added =
        minimum(glyph_font_initial_capacity, kRendererFontFaceCapacity - owner->font_face_capacity);
    // Font records are the arena's final allocation. Append in place so live
    // font IDs, outline bindings, atlas keys and retained quads stay valid.
    auto* next = arena_allocate_zero<D3D11GlyphTextFontFace>(&owner->storage, added);
    if (!next || next != owner->font_faces + owner->font_face_capacity) return false;
    owner->font_face_capacity = static_cast<u16>(owner->font_face_capacity + added);
    return true;
}

D3D11GlyphTextInitializeResult initialize_result(D3D11GlyphTextInitializeError error,
                                                 GpuStatus native_error = kGpuOk) noexcept {
    return D3D11GlyphTextInitializeResult{native_error, error};
}
#pragma clang attribute pop

// Renderer font IDs are stable and retain one native run reference each.
u16 retain_run_font(D3D11GlyphTextOwner* owner, const ShapedText& text, const TextRun& run) noexcept {
    if (!run.native_font || !text.native_fonts() || text.native_fonts() != owner->system.native_fonts)
        return 0;
    const NativeFontRunHandle handle = run.native_face;
    // A recorded face holds a reference on its run, so its handle is live: no store lookup.
    for (u32 i = 0; i < owner->font_face_count; ++i) {
        const auto& face = owner->font_faces[i];
        if (face.native_face.slot == handle.slot && face.native_face.generation == handle.generation)
            return face.id;
    }
    auto* store = native_font_session_runs(owner->system.native_fonts);
    const auto* source = store ? native_font_run_get(*store, handle) : nullptr;
    if (!source) return 0;
    if (!reserve_font_record(owner)) {
        log_u64(LogLevel::error, "render", "glyph_font_face_capacity", owner->font_face_count);
        return 0;
    }
    if (!native_font_run_retain(store, handle)) return 0;
    auto& face = owner->font_faces[owner->font_face_count++];
    reset_value(&face);
    face.native_face = handle;
    face.id = static_cast<u16>(owner->font_face_count);
    const auto* font =
        native_font_get(*native_font_session_fonts(owner->system.native_fonts), source->source.face);
    ConstSlice<u8> colr{};
    if (font && sfnt_table(font->geometry.face, sfnt_tag('C', 'O', 'L', 'R'), &colr) == SfntStatus::ok &&
        colr.count)
        face.flags |= color_face_flag;
#if !defined(_WIN32)
    else if (font && font->geometry.kind == FontGeometryKind::bitmap)
        face.flags |= color_face_flag | bitmap_face_flag;
#endif
    return face.id;
}

bool retained_font_face_is_color(const D3D11GlyphTextOwner* owner, u16 face_id) noexcept {
    return face_id != 0 && face_id <= owner->font_face_count &&
           (owner->font_faces[face_id - 1u].flags & color_face_flag) != 0;
}

Color text_style_color(const Theme* theme, const Color& base, u32 flags,
                       const Color* inline_role_color) noexcept {
    if (!theme) return base;
    // Role colours are server data: no theme remaps them.
    if ((flags & text_style_inline_role_color) != 0 && inline_role_color &&
        inline_role_color->alpha > 0.0f)
        return *inline_role_color;
    if ((flags & text_style_syntax_comment) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.comment);
    if ((flags & text_style_syntax_string) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.string);
    if ((flags & text_style_syntax_number) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.number);
    if ((flags & text_style_syntax_keyword) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.keyword);
    if ((flags & text_style_syntax_type) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.type);
    if ((flags & text_style_syntax_builtin) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.builtin);
    if ((flags & text_style_syntax_preprocessor) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.preprocessor);
    if ((flags & text_style_syntax_operator) != 0)
        return ui_foreground_color(*theme, theme->tokens.syntax.operator_);
    if ((flags & text_style_spoiler) != 0) return theme->interactive;
    // A hovered mention or link chip is an accent pill with on-accent text; role
    // mentions keep their colour.
    constexpr u32 hovered_mention = text_style_mention | text_style_interactive_hover;
    if ((flags & hovered_mention) == hovered_mention) return theme->tokens.emphasis.text;
    if ((flags & text_style_mention) != 0) return ui_foreground_color(*theme, theme->tokens.mention.text);
    if ((flags & text_style_link) != 0) return ui_foreground_color(*theme, theme->tokens.text.link);
    if ((flags & text_style_subtext) != 0) return ui_background_muted_text_color(*theme);
    return base;
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
Color text_decoration_color(const Theme* theme, const Color& base,
                            const TextDecoration& decoration) noexcept {
    if (!theme) return base;
    if (decoration.kind == TextDecorationKind::quote_bar) return ui_background_muted_text_color(*theme);
    // ```ansi lines take their decorating tag's colour, faded like the glyphs.
    if (const u16 line = ansi_decoration_line_color(decoration)) {
        const Color color = ansi_palette_color(*theme, static_cast<u8>(line - 1u));
        return Color{color.red, color.green, color.blue, base.alpha};
    }
    if (decoration.kind != TextDecorationKind::background)
        return text_style_color(theme, base, decoration.style_flags, nullptr);
    if (const u16 background = ansi_decoration_background(decoration))
        return ansi_palette_color(*theme, static_cast<u8>(background - 1u));
    if ((decoration.style_flags & text_style_spoiler) != 0) return theme->interactive;
    if ((decoration.style_flags & text_style_mention) != 0) {
        return (decoration.style_flags & text_style_interactive_hover) ? theme->tokens.emphasis.fill
                                                                       : theme->tokens.mention.inline_background;
    }
    return theme->surface_high;
}

bool resolve_role_color(const D3D11GlyphTextAppendRequest& request, const MessageMarkdownSemantic& semantic,
                        Color* color) noexcept {
    return request.renderer && semantic.target != 0 &&
           renderer_text_detail::resolve_mention_color(request.renderer, request.message_id, semantic.kind,
                                                       semantic.target, color);
}

// The first mention semantic overlapping mention run `run` (null for other runs): a role mention with its role, or
// with `users` any role or user mention.
const MessageMarkdownSemantic* mention_for_run(const D3D11GlyphTextAppendRequest& request, const TextRun& run,
                                               bool users) noexcept {
    if ((run.style_flags & text_style_mention) == 0) return nullptr;
    const u32 run_end = run.text_position + run.text_length;
    for (u32 index = 0; index < request.semantics.count; ++index) {
        const MessageMarkdownSemantic& semantic = request.semantics[index];
        if (semantic.byte_count == 0 || !(semantic.kind == MessageMarkdownSemanticKind::role_mention
                                              ? users || semantic.target
                                              : users && semantic.kind == MessageMarkdownSemanticKind::user_mention))
            continue;
        u32 first = 0, last = 0;
        if (utf8_utf16_position_for_byte_offset(request.source, semantic.byte_offset, &first) &&
            utf8_utf16_position_for_byte_offset(request.source, semantic.byte_offset + semantic.byte_count, &last) &&
            first < run_end && last > run.text_position)
            return &semantic;
    }
    return nullptr;
}

// A mention's line holds its background: the layout's background box is its line box widened by one DIP each way
// (native_text_decorations.inc), so the hit region of the line above or below touches it by that one DIP, and the
// region of its own line overlaps it by the line's height.
bool same_line(const TextHitRegion& region, const TextDecoration& decoration) noexcept {
    const float overlap = minimum(region.bottom, decoration.bottom) - maximum(region.top, decoration.top);
    return overlap > (region.bottom - region.top) * .5f;
}

// The colour of the mention whose background `decoration` is: that of the mention on the decoration's own line. The
// second of two mentions on wrapped lines took the first's colour when the first lay over it on the line above.
bool role_color_for_decoration(const D3D11GlyphTextAppendRequest& request, const TextDecoration& decoration,
                               Color* color) noexcept {
    if ((decoration.style_flags & text_style_mention) == 0) return false;
    for (u32 index = 0; index < request.text->hit_region_count; ++index) {
        const TextHitRegion& region = request.text->hit_regions[index];
        if (region.semantic_index < request.semantic_base ||
            region.semantic_index - request.semantic_base >= request.semantics.count ||
            region.right <= decoration.left || region.left >= decoration.right || !same_line(region, decoration))
            continue;
        const MessageMarkdownSemantic& semantic =
            request.semantics[region.semantic_index - request.semantic_base];
        if ((semantic.kind == MessageMarkdownSemanticKind::role_mention ||
             semantic.kind == MessageMarkdownSemanticKind::user_mention) &&
            resolve_role_color(request, semantic, color))
            return true;
    }
    return false;
}

// A mention's background is a pill centred on its text, not the line box the layout reports (text_pill_extent), on the
// baseline the text is drawn on: that of the first mention run whose baseline lies in the box. A message's pill stays
// within its line box (the layout's box less its one-DIP margin): 1.4 ems is taller than a line's pitch, and a pill on
// a last line reached past the paragraph onto the attachment under it, as a pill on a first line did onto the next
// line's. The composer's draft (message 0) keeps the whole pill: its box has room around the line. Like the layout's
// decorations, the result is relative to the block (whose origin is a whole pixel, as the baseline below it is).
void mention_pill(const D3D11GlyphTextAppendRequest& request, TextDecoration* decoration, float pixel_scale) noexcept {
    if (decoration->kind != TextDecorationKind::background || !(decoration->style_flags & text_style_mention))
        return;
    for (u32 index = 0; index < request.text->run_count; ++index) {
        const TextRun& run = request.text->runs[index];
        if (!(run.style_flags & text_style_mention) || !(run.baseline_y > decoration->top) ||
            !(run.baseline_y < decoration->bottom))
            continue;
        const TextPillExtent extent = text_pill_extent(text_whole_pixels(run.baseline_y * pixel_scale) / pixel_scale,
                                                       run.em_size, kTextInlinePillHeight);
        const bool bounded = request.message_id != 0;
        decoration->top = bounded ? maximum(extent.top, decoration->top + 1) : extent.top;
        decoration->bottom = bounded ? minimum(extent.bottom, decoration->bottom - 1) : extent.bottom;
        return;
    }
}
#pragma clang attribute pop

#if !defined(_WIN32)
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
enum class BitmapGlyph : u8 { ready, absent, retry, failed, waiting };

// The scratch of one bitmap glyph (the decode, the scaled tile and the padded copy of the upload): the colour owner's
// arena, made on the first such glyph and rewound after each.
struct BitmapScratch {
    Arena& arena;
    ArenaMark start;
    explicit BitmapScratch(Arena& owned) noexcept : arena(owned), start{} {
        if (!arena.base) arena_initialize(&arena, 16u << 20, 0, 64u << 10);
        start = arena_mark(&arena);
    }
    ~BitmapScratch() noexcept {
        if (arena.base) arena_rewind(&arena, start);
    }
    BitmapScratch(const BitmapScratch&) = delete;
    BitmapScratch& operator=(const BitmapScratch&) = delete;
};

// A colour bitmap glyph that is not in the atlas: the image of the strike nearest the size, scaled to it, uploaded
// like a painted glyph (same atlas allocation, same invalidation rules). `absent`: the face has no image for it. On
// Android, in the expression keyboard's builds (`decoded_elsewhere`), the worker decodes it (`waiting` until it has)
// and the build only uploads it.
BitmapGlyph build_bitmap_glyph(D3D11GlyphTextOwner* owner, GpuContext* context,
                               const D3D11GlyphTextAppendRequest& request, const TextRun& run, u64 key, u16 glyph,
                               float pixels_per_em, bool decoded_elsewhere, GlyphAtlasAllocation* output) noexcept {
    auto& color = *owner->color;
    BitmapColorGlyph tile{};
#if defined(__ANDROID__)
    if (decoded_elsewhere && !color.decoder) bitmap_glyph_decoder_begin_build(&color.decoder);
    BitmapGlyphDecoder* const decoder = decoded_elsewhere ? color.decoder : nullptr;
    u32 slot = 0;
    const BitmapGlyphDecode found =
        decoder ? bitmap_glyph_decoder_find(decoder, key, &tile, &slot) : BitmapGlyphDecode::missing;
    if (found == BitmapGlyphDecode::pending) return BitmapGlyph::waiting;
    // A build uploads decoded emoji for a budget of time (each upload can evict a shelf and restart the build); the
    // slots keep the others for the next frames.
    const bool timed = found == BitmapGlyphDecode::ready || found == BitmapGlyphDecode::here;
    if (timed && !bitmap_upload_budget_allows(color.uploads)) {
        owner->color_over_budget = true;
        return BitmapGlyph::waiting;
    }
    struct Spent {
        BitmapUploadBudget* budget;
        i64 started;
        ~Spent() noexcept {
            if (budget) bitmap_upload_budget_spend(budget, static_cast<u64>(clock_now() - started));
        }
    } spent{timed ? &color.uploads : nullptr, timed ? clock_now() : 0};
#else
    (void)decoded_elsewhere;
#endif
    const auto* record = native_font_run_get(*native_font_session_runs(owner->system.native_fonts), run.native_face);
    const auto* face =
        record ? native_font_get(*native_font_session_fonts(owner->system.native_fonts), record->source.face) : nullptr;
    CbdtFont font{};
    if (!face || cbdt_open(face->geometry.face, &font) != SfntStatus::ok) return BitmapGlyph::failed;
#if defined(__ANDROID__)
    if (decoder && found == BitmapGlyphDecode::missing) {
        bitmap_glyph_decoder_queue(decoder, key, font, glyph, pixels_per_em, false);
        return BitmapGlyph::waiting;
    }
    // The slot holds the tile until the upload has copied it.
    struct Taken {
        BitmapGlyphDecoder* decoder;
        u32 slot;
        ~Taken() noexcept {
            if (decoder) bitmap_glyph_decoder_finish(decoder, slot);
        }
    } taken{decoder, slot};
#endif
    SystemTraceSection trace("mc:emoji"); // a phone's CBDT emoji: its decode (unless the worker's) and atlas upload
    BitmapScratch scratch{color.bitmap_scratch};
    if (!scratch.arena.base) return BitmapGlyph::failed;
#if defined(__ANDROID__)
    // The worker's tile, or one larger than its slots hold decoded here.
    const SfntStatus built = !decoder || found == BitmapGlyphDecode::here
                                 ? bitmap_color_glyph_build(font, glyph, pixels_per_em, &scratch.arena, &tile)
                             : found == BitmapGlyphDecode::ready  ? SfntStatus::ok
                             : found == BitmapGlyphDecode::absent ? SfntStatus::glyph_out_of_range
                                                                  : SfntStatus::malformed;
#else
    const SfntStatus built = bitmap_color_glyph_build(font, glyph, pixels_per_em, &scratch.arena, &tile);
#endif
    if (built == SfntStatus::glyph_out_of_range) return BitmapGlyph::absent;
    if (built != SfntStatus::ok) return BitmapGlyph::failed;
    const GlyphRasterBounds bounds{tile.left,
                                   tile.top,
                                   tile.left + static_cast<i32>(tile.width),
                                   tile.top + static_cast<i32>(tile.height),
                                   static_cast<u16>(tile.width),
                                   static_cast<u16>(tile.height)};
    if (!colr_paint_attach_surface(&color.gpu, gpu_context_device(context), owner->allocator))
        return BitmapGlyph::failed;
    const auto allocation = allocate_glyph(owner, context, key, bounds.width, bounds.height, kColorPool);
    // On a build's last attempt a glyph with no room left is left out (allocator.keep_resident). On touch one that
    // finds no room beside the text on screen waits for the next build, whose shown text holds less.
    if (!allocation.ok()) {
#if defined(MAICORD_TOUCH_SHELL)
        if (allocation.error == GlyphAtlasError::no_capacity && owner->allocator.guard_shown) {
            owner->color_deferred = owner->color_over_budget = true;
            return BitmapGlyph::waiting;
        }
#endif
        return owner->allocator.keep_resident ? BitmapGlyph::absent : BitmapGlyph::failed;
    }
    if (!colr_paint_upload_pixels(&color.gpu, context, allocation, tile.pixels, &scratch.arena, owner->color_batch)) {
        log_u64(LogLevel::error, "render", "bitmap_glyph_upload_failed", glyph);
        glyph_atlas_reset(&owner->allocator);
        return BitmapGlyph::failed;
    }
    owner->atlas_origins[allocation.handle.slot] = {bounds.left, bounds.top};
    *output = allocation;
    if (allocation.evicted_entries || allocation.atlas_reset) {
        *request.atlas_invalidated = true;
        return BitmapGlyph::retry;
    }
    return BitmapGlyph::ready;
}
#pragma clang attribute pop
#endif
// A new colour glyph past the content build's budget waits for the next build (d3d11_glyph_text_end_color_budget).
inline bool color_build_deferred(D3D11GlyphTextOwner* owner) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (owner->color_budget && owner->color_built >= owner->color_budget) {
        owner->color_deferred = owner->color_over_budget = true;
        return true;
    }
    ++owner->color_built;
#else
    (void)owner;
#endif
    return false;
}
// `origin_x`/`origin_y` are the block's origin on whole device pixels.
bool append_color_glyph_run(D3D11GlyphTextOwner* owner, GpuContext* context,
                            const D3D11GlyphTextAppendRequest& request, const TextRun& run,
                            const Color& foreground, float origin_x, float origin_y) noexcept {
    if (!color_owner(owner)) return false;
    auto& color = *owner->color;
    // UI opacity is applied once by the draw shader, including palette colors.
    const ColrColor text_color{foreground.red, foreground.green, foreground.blue, 1};
    const u16 face_id = retain_run_font(owner, *request.text, run);
    if (!face_id) return false;
    const float pixel_scale = request.dpi / 96.f, pixels_per_em = run.em_size * pixel_scale;
    const AtlasTexel texel = atlas_texel(*owner);
    const u32 em_fixed = static_cast<u32>(run.em_size * 64.f + .5f);
    float advance = 0;
    for (u32 i = 0; i < run.glyph_count; ++i) {
        const auto& glyph = request.text->glyphs[run.first_glyph + i];
        u64 key = (1ull << 63) | (static_cast<u64>(face_id) << 48) | (static_cast<u64>(request.dpi) << 32) |
                  (static_cast<u64>(em_fixed) << 16) | glyph.index;
        auto allocation = glyph_atlas_find_indexed(&owner->allocator, atlas_index(owner), key);
#if defined(_WIN32)
        if (!allocation.ok()) {
#else
        const bool bitmap_face = (owner->font_faces[face_id - 1u].flags & bitmap_face_flag) != 0;
        if (bitmap_face && !allocation.ok()) {
#if defined(__ANDROID__)
            // A picker's builds (those with a budget) leave the decode to the worker and only upload.
            const bool decoded_elsewhere = owner->color_budget != 0;
#else
            const bool decoded_elsewhere = false;
#endif
            if (!decoded_elsewhere && color_build_deferred(owner)) {
                advance += glyph.advance;
                continue;
            }
            const BitmapGlyph state = build_bitmap_glyph(owner, context, request, run, key, glyph.index,
                                                         pixels_per_em, decoded_elsewhere, &allocation);
            if (state == BitmapGlyph::absent || state == BitmapGlyph::waiting) {
#if defined(__ANDROID__)
                owner->color_deferred |= state == BitmapGlyph::waiting;
#endif
                advance += glyph.advance;
                continue;
            }
            if (state != BitmapGlyph::ready) return false;
        }
        if (!allocation.ok() && !bitmap_face) {
#endif
            const u32 identity = (static_cast<u32>(face_id) << 16) | glyph.index;
            auto& hint = color.foreground_hints[(glyph.index ^ (face_id * 31u)) & 255u];
            const u64 colored = hash64_words(key, &text_color, sizeof(text_color)) | (1ull << 63);
            if ((hint & 0x7fffffffu) == identity && (hint & 0x80000000u)) {
                key = colored;
                allocation = glyph_atlas_find_indexed(&owner->allocator, atlas_index(owner), key);
            }
            if (!allocation.ok()) {
                if (color_build_deferred(owner)) {
                    advance += glyph.advance;
                    continue;
                }
                bool uses_foreground = false;
                if (!native_color_glyph_build(
                        &owner->native_outlines, face_id, glyph.index, text_color, pixels_per_em,
                        &color.program, &uses_foreground, owner->system.native_fonts, run.native_face))
                    return false;
                hint = identity | (uses_foreground ? 0x80000000u : 0);
                if (uses_foreground) {
                    key = colored;
                    allocation = glyph_atlas_find_indexed(&owner->allocator, atlas_index(owner), key);
                }
            }
        }
        GlyphRasterBounds bounds; // each branch below writes it whole before a read
        if (allocation.ok()) {
            bounds = cached_bounds(*owner, allocation);
        } else {
            if (!color.program.bounds.has_bounds) {
                advance += glyph.advance;
                continue;
            }
            const auto& extent = color.program.bounds;
            if (!glyph_raster_bounds(extent.minimum_x, extent.minimum_y, extent.maximum_x, extent.maximum_y,
                                     pixels_per_em, &bounds))
                return false;
            GpuDevice* const device = gpu_context_device(context);
            [[clang::noinline]] if (!colr_paint_attach_surface(&color.gpu, device, owner->allocator))
                return false;
            allocation = allocate_glyph(owner, context, key, bounds.width, bounds.height, kColorPool);
            // On a build's last attempt a glyph with no room left is left out (allocator.keep_resident).
            if (!allocation.ok() && owner->allocator.keep_resident) {
                advance += glyph.advance;
                continue;
            }
            if (!allocation.ok()) return false;
            if (!colr_paint_rasterize(&color.gpu, context, color.program, bounds, allocation, pixels_per_em,
                                      owner->color_batch)) {
                log_u64(LogLevel::error, "render", "colrv1_raster_failed", glyph.index);
                glyph_atlas_reset(&owner->allocator);
                return false;
            }
            owner->atlas_origins[allocation.handle.slot] = {bounds.left, bounds.top};
            if (allocation.evicted_entries || allocation.atlas_reset) {
                *request.atlas_invalidated = true;
                return false;
            }
        }
#if defined(MAICORD_TOUCH_SHELL)
        note_used_entry(owner, allocation.handle.slot);
#endif
        if (*request.count >= request.capacity) return false;
        // Odd bidi levels carry a right-edge origin. Cached outlines/paint
        // programs use the ordinary left glyph origin, so consume this glyph's
        // advance before applying its directional offset.
        const bool rtl = (run.bidi_level & 1) != 0;
        const float x =
            origin_x + run.baseline_x +
            (rtl ? -(advance + glyph.advance + glyph.advance_offset) : advance + glyph.advance_offset);
        const float y = origin_y + run.baseline_y - glyph.ascender_offset;
        auto& q = request.output[(*request.count)++];
        q = {x + bounds.left / pixel_scale,
             y + bounds.top / pixel_scale,
             x + bounds.right / pixel_scale,
             y + bounds.bottom / pixel_scale,
             2.f + static_cast<float>(allocation.x) * texel.u,
             static_cast<float>(allocation.y) * texel.v,
             2.f + static_cast<float>(allocation.x + allocation.width) * texel.u,
             static_cast<float>(allocation.y + allocation.height) * texel.v,
             {1, 1, 1, foreground.alpha}};
        advance += glyph.advance;
    }
    return true;
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
// Empty hit-test rectangles are valid after trimming. Keep their validation off
// the visible-quad path; integer bits preserve NaN checks under /fp:fast.
__declspec(noinline) bool finite_decoration_bounds(const TextDecoration& decoration) noexcept {
    const float bounds[]{decoration.left, decoration.top, decoration.right, decoration.bottom};
    for (float bound : bounds) {
        u32 bits = 0;
        copy_bytes(&bits, &bound, sizeof(bits));
        if ((bits & 0x7f800000u) == 0x7f800000u) return false;
    }
    return true;
}

} // namespace

// The area test must preserve unordered comparisons before classifying empty
// geometry. /fp:fast otherwise permits NaN bounds to bypass the cold check.
#pragma float_control(precise, on, push)
#pragma clang fp contract(off)
bool d3d11_glyph_text_append_solid(const TextDecoration& decoration, float origin_x, float origin_y,
                                   const Color& color, GlyphQuad* output, u32 capacity,
                                   u32* count) noexcept {
    if (!(decoration.right > decoration.left) || !(decoration.bottom > decoration.top))
        return finite_decoration_bounds(decoration);
    if (*count >= capacity) return false;
    const bool circle = decoration.kind == TextDecorationKind::list_bullet;
    output[(*count)++] =
        GlyphQuad{origin_x + decoration.left,   origin_y + decoration.top, origin_x + decoration.right,
                  origin_y + decoration.bottom, circle ? -3.0f : -1.0f,    circle ? 0.0f : -1.0f,
                  circle ? -2.0f : -1.0f,       circle ? 1.0f : -1.0f,     color};
    return true;
}

#pragma float_control(pop)

// Why the last d3d11_glyph_text_append returned false (0: it did not): the rebuild's failure log names it.
static u32 g_append_failure;
// Out of line: the failure sites of an append then end in one shared call, not each in a store of its own.
static __declspec(noinline) bool append_fail(u32 cause) noexcept {
    g_append_failure = cause;
    return false;
}
u32 d3d11_glyph_text_append_failure() noexcept { return g_append_failure; }
#pragma clang attribute pop

// Caller-owned glyph buffers lend their reserved storage to effect preparation.
// No geometry or cluster-map field changes, and no submitted quad keeps a tag.
bool d3d11_glyph_text_append(D3D11GlyphTextOwner* owner, GpuContext* context,
                             const D3D11GlyphTextAppendRequest& request) noexcept {
    g_append_failure = 0;
    // Every caller passes its own context, text, output, count and flag. Each quad written checks the capacity.
    const u32 first_quad = *request.count;
    bool effect_glyphs = false;
    const float pixel_scale = static_cast<float>(request.dpi) / 96.0f;
    const AtlasTexel texel = atlas_texel(*owner);
    if (!(pixel_scale > 0.0f)) return false;
    // The block moves as one on whole device pixels and each glyph rounds only
    // its offset inside it. Rounding every glyph's absolute position instead
    // made the spacing inside a word depend on the block's fractional origin:
    // centred text at odd window sizes moved some letters a pixel and not
    // their neighbours.
    const float origin_x_pixels = text_whole_pixels(request.origin_x * pixel_scale);
    const float origin_y_pixels = text_whole_pixels(request.origin_y * pixel_scale);
    const float origin_x = origin_x_pixels / pixel_scale, origin_y = origin_y_pixels / pixel_scale;
    const float inverse_scale = 1.0f / pixel_scale, step_scale = pixel_scale * kSubpixelBins;
    GlyphAtlasIndex* const index = atlas_index(owner);
    GlyphOutline outline{};
    if (!glyph_outline_initialize(&outline,
                                  Slice<GlyphPathCommand>{text_storage(owner)->path_commands, kRendererPathCapacity}))
        return false;
    GlyphRasterBatch raster(&owner->gpu, context);
    // A failure with rasters queued submits them: their tiles are allocated and indexed, and a failure that is not the
    // atlas's (a caller's full quad buffer, a glyph without an outline) must not empty the atlas every other text
    // shares. A full atlas, or rasters that cannot be submitted, start the atlas over for the caller to lay out again.
    struct PendingRaster {
        GlyphRasterBatch& batch;
        D3D11GlyphTextOwner& owner;
        bool& invalidated;
        bool full = false;
        ~PendingRaster() noexcept {
            if (full || (batch.pending() && !batch.finish())) {
                glyph_atlas_reset(&owner.allocator);
                invalidated = true;
            }
        }
    } pending{raster, *owner, *request.atlas_invalidated};
    for (u32 index = 0; index < request.text->decoration_count; ++index) {
        const TextDecoration& decoration = request.text->decorations[index];
        if (decoration.kind != TextDecorationKind::background &&
            decoration.kind != TextDecorationKind::quote_bar &&
            decoration.kind != TextDecorationKind::list_bullet)
            continue;
        Color decoration_color = text_decoration_color(request.theme, request.color, decoration);
        Color role_color{};
        if (role_color_for_decoration(request, decoration, &role_color)) {
            role_color.alpha = (decoration.style_flags & text_style_interactive_hover) ? .3f : .18f;
            decoration_color = role_color;
        }
        TextDecoration pill = decoration;
        mention_pill(request, &pill, pixel_scale);
        if (!d3d11_glyph_text_append_solid(pill, origin_x, origin_y, decoration_color,
                                           request.output, request.capacity, request.count))
            return append_fail(1);
    }
    if (request.selection_active) {
        Color selected = request.theme ? request.theme->accent : Color{.3451f, .3961f, .9490f, 1};
        selected.alpha = .38f;
        for (u32 i = 0; i < request.text->hit_region_count; ++i) {
            const auto& region = request.text->hit_regions[i];
            if (region.semantic_index != request.selection_semantic_index || region.right <= region.left ||
                region.bottom <= region.top)
                continue;
            const TextDecoration highlight{region.left,   region.top, region.right,
                                           region.bottom, 0,          TextDecorationKind::background};
            if (!d3d11_glyph_text_append_solid(highlight, origin_x, origin_y, selected,
                                               request.output, request.capacity, request.count))
                return append_fail(2);
        }
    }
    // ansi colours are drawn as authored in every theme; a readability adjustment
    // would erase a light theme's white-on-black runs.
    const bool ansi_glyphs = request.theme && !request.cluster_effect &&
                             ansi_text_tag_glyphs(*request.text, request.source, request.styles);
    u16 ansi_code = kAnsiColorNone;
    Color ansi_color{};
    // The tiles this call met, by atlas key (0: none, as a glyph's face is never 0), as the quad's edges in DIPs
    // from the pen and its texture coordinates. The keys lie apart from the tiles, so a few wide stores clear them.
    struct GlyphTile {
        float left, top, right, bottom, u0, v0, u1, v1;
    };
    u64 recent_keys[64]{};
    GlyphTile recent_tiles[64];
    for (u32 run_index = 0; run_index < request.text->run_count; ++run_index) {
        const TextRun& run = request.text->runs[run_index];
        if ((run.style_flags & text_style_custom_emoji) != 0) continue;
        // A line that cannot reach the rows the text shows in takes no tile and no quad.
        const float baseline = origin_y + run.baseline_y, reach = run.em_size * 2.0f;
        if (baseline + reach < request.visible_top || baseline - reach > request.visible_bottom) continue;
        const u16 face_id = retain_run_font(owner, *request.text, run);
        if (face_id == 0 || !(run.em_size > 0.0f) || run.em_size > 256.0f) return append_fail(3);
        const u32 em_fixed = static_cast<u32>(run.em_size * 64.0f + 0.5f);
        // Atlas key: face, DPI (14 bits) above the subpixel bin, em size and glyph. The
        // bin sits in bits 32-33, which the atlas index hash spreads across its buckets.
        if (em_fixed == 0 || em_fixed > 0xFFFFu || request.dpi > 0x3FFFu) return append_fail(4);
        const u64 run_key = (static_cast<u64>(face_id) << 48) |
                            (static_cast<u64>(request.dpi) << (32 + kSubpixelShift)) |
                            (static_cast<u64>(em_fixed) << 16);
        Color foreground =
            text_style_color(request.theme, request.color, run.style_flags, request.inline_role_color);
        Color role_color{};
        if (const auto* mention = mention_for_run(request, run, true);
            mention && resolve_role_color(request, *mention, &role_color))
            foreground = role_color;
        // An enhanced role gradient: the inline role-coloured run takes the command's, a role mention resolves its
        // own at its first glyph (where the gradient starts).
        u32 role_effect = (run.style_flags & text_style_inline_role_color) ? request.inline_role_effect : 0u;
        const MessageMarkdownSemantic* role_mention =
            role_effect || !request.role_theme ? nullptr : mention_for_run(request, run, false);
        if (retained_font_face_is_color(owner, face_id)) {
            // A hidden spoiler shows only its cover. Its plain glyphs take the cover's colour; a colour glyph paints
            // its own, so it is left out until the spoiler is revealed.
            if (run.style_flags & text_style_spoiler) continue;
            if (!raster.finish()) return append_fail(5);
            if (!append_color_glyph_run(owner, context, request, run, foreground, origin_x, origin_y))
                return append_fail(6);
            continue;
        }
        // A run's glyphs lie within its text: checked once here, not once a glyph.
        if (run.first_glyph + run.glyph_count > request.text->glyph_count) return append_fail(7);
        // Fixed for the run: nothing below adds a font record.
        D3D11GlyphTextFontFace& face_cache = owner->font_faces[face_id - 1u];
        const float pixels_per_em = run.em_size * pixel_scale;
        float advance = 0.0f;
        const float baseline_y_pixels = origin_y_pixels + text_whole_pixels(run.baseline_y * pixel_scale);
        const TextGlyph* const glyphs = request.text->glyphs; // a local: each quad store would reload it
        for (u32 at = run.first_glyph, end = at + run.glyph_count; at < end; ++at) {
            const TextGlyph& glyph = glyphs[at];
            if (face_cache.empty_glyph_plus_one == static_cast<u32>(glyph.index) + 1u) {
                advance += glyph.advance;
                continue;
            }
            const float offset_x = (run.bidi_level & 1)
                                       ? run.baseline_x - (advance + glyph.advance + glyph.advance_offset)
                                       : run.baseline_x + advance + glyph.advance_offset;
            // The pen inside the block in quarter pixels: whole pixels (floored, also
            // for negative offsets) and the bin, the atlas tile's subpixel offset.
            const i32 steps = nearest_i32(offset_x * step_scale);
            const i32 whole = steps >> kSubpixelShift;
            const u32 bin = static_cast<u32>(steps & (kSubpixelBins - 1));
            const float pen_offset = static_cast<float>(bin) / kSubpixelBins;
            const u64 key = run_key | (static_cast<u64>(bin) << 32) | glyph.index;
            // Glyphs repeat within a block: a tile met earlier in this call needs no atlas lookup (only an
            // eviction or a reset changes a tile, and either ends the call).
            const u32 slot = static_cast<u32>((key * 0x9E3779B97F4A7C15ull) >> 58);
            if (recent_keys[slot] != key) {
                auto allocation = glyph_atlas_find_indexed(&owner->allocator, index, key);
                GlyphRasterBounds bounds; // each branch below writes it whole before a read
                if (allocation.ok()) {
                    bounds = cached_bounds(*owner, allocation);
                } else {
                    // Origin and dimensions are needed on a hit; the outline is only
                    // needed to populate a missing atlas tile. Origins share the same
                    // slots for monochrome and color glyphs and are rewritten on reuse.
                    if (!native_glyph_outline(&owner->native_outlines, face_id, glyph.index, &outline,
                                              owner->system.native_fonts, run.native_face))
                        return append_fail(8);
                    if (!outline.has_bounds || outline.count == 0) {
                        face_cache.empty_glyph_plus_one = static_cast<u32>(glyph.index) + 1u;
                        advance += glyph.advance;
                        continue;
                    }
                    const float shift = pen_offset / pixels_per_em;
                    if (!glyph_raster_bounds(outline.minimum_x + shift, outline.minimum_y, outline.maximum_x + shift,
                                             outline.maximum_y, pixels_per_em, &bounds))
                        return append_fail(9);
                    allocation = allocate_glyph(owner, context, key, bounds.width, bounds.height, 0);
                    // On a build's last attempt a glyph with no room left is left out (allocator.keep_resident).
                    if (!allocation.ok() && owner->allocator.keep_resident) {
                        advance += glyph.advance;
                        continue;
                    }
                    if (!allocation.ok()) {
                        log_u64(LogLevel::error, "render", "glyph_allocation_error",
                                static_cast<u64>(allocation.error));
                        pending.full = allocation.error == GlyphAtlasError::no_capacity;
                        return append_fail(10);
                    }
                    if (!allocation.cached) {
                        const GlyphAtlasGpuResult rasterized = raster.add(
                            outline, bounds, allocation, pixels_per_em, owner->allocator.padding, 0, pen_offset);
                        if (!rasterized.ok()) {
                            raster.cancel();
                            glyph_atlas_reset(&owner->allocator);
                            *request.atlas_invalidated = true;
                            return append_fail(11);
                        }
                    }
                    owner->atlas_origins[allocation.handle.slot] = {bounds.left, bounds.top};
                    if (allocation.evicted_entries || allocation.atlas_reset) {
                        // A retry may reuse these entries, so submit every pending tile first.
                        if (!raster.finish()) glyph_atlas_reset(&owner->allocator);
                        *request.atlas_invalidated = true;
                        return append_fail(12);
                    }
                }
                recent_keys[slot] = key;
#if defined(MAICORD_TOUCH_SHELL)
                note_used_entry(owner, allocation.handle.slot);
#endif
                recent_tiles[slot] = {static_cast<float>(bounds.left) * inverse_scale,
                                      static_cast<float>(bounds.top) * inverse_scale,
                                      static_cast<float>(bounds.right) * inverse_scale,
                                      static_cast<float>(bounds.bottom) * inverse_scale,
                                      static_cast<float>(allocation.x) * texel.u,
                                      static_cast<float>(allocation.y) * texel.v,
                                      static_cast<float>(allocation.x + allocation.width) * texel.u,
                                      static_cast<float>(allocation.y + allocation.height) * texel.v};
            }
            if (*request.count >= request.capacity) return append_fail(13);
            const GlyphTile& tile = recent_tiles[slot];
            const float baseline_x = (origin_x_pixels + static_cast<float>(whole)) * inverse_scale;
            const float baseline_y = baseline_y_pixels * inverse_scale - glyph.ascender_offset;
            GlyphQuad& quad = request.output[(*request.count)++];
            quad.left = baseline_x + tile.left;
            quad.top = baseline_y + tile.top;
            quad.right = baseline_x + tile.right;
            quad.bottom = baseline_y + tile.bottom;
            quad.u0 = tile.u0;
            quad.v0 = tile.v0;
            quad.u1 = tile.u1;
            quad.v1 = tile.v1;
            quad.color = foreground;
            if (ansi_glyphs && glyph.reserved != kAnsiColorNone) {
                if (glyph.reserved != ansi_code) {
                    ansi_code = glyph.reserved;
                    ansi_color = ansi_palette_color(*request.theme, static_cast<u8>(ansi_code - 1u));
                }
                quad.color = Color{ansi_color.red, ansi_color.green, ansi_color.blue, foreground.alpha};
            }
            if (role_mention) {
                role_effect = renderer_text_detail::resolve_role_effect(request.renderer, *request.role_theme,
                                                                        request.message_id, role_mention->target,
                                                                        quad.left, request.origin_y);
                role_mention = nullptr;
            }
            if (role_effect) quad.color = Color{-static_cast<float>(role_effect), 0, 0, foreground.alpha};
            // Filled with the final ordinal after all glyphs/fonts are ready.
            if (request.cluster_effect) {
                copy_bytes(&quad.color.green, &at, sizeof(at));
                effect_glyphs = true;
            }
            advance += glyph.advance;
        }
    }
    if (!raster.finish()) return append_fail(14);
    if (effect_glyphs) {
        struct EffectContext {
            D3D11GlyphTextOwner* owner;
            const ShapedText* text;
        } effect{owner, request.text};
        const auto colored = +[](void* opaque, u32 glyph) noexcept {
            auto& state = *static_cast<EffectContext*>(opaque);
            for (u32 i = 0; i < state.text->run_count; ++i) {
                const auto& run = state.text->runs[i];
                if (glyph >= run.first_glyph && glyph - run.first_glyph < run.glyph_count)
                    return retained_font_face_is_color(state.owner,
                                                       retain_run_font(state.owner, *state.text, run));
            }
            return false;
        };
        // Shaper output always satisfies the preparation limits: its glyph and
        // cluster counts are bounded by the renderer's storage capacities,
        // which stay below the 16-bit ordinal range.
        glyph_effect_prepare(*request.text, request.source, colored, &effect);
        for (u32 i = first_quad; i < *request.count; ++i) {
            auto& quad = request.output[i];
            // Decorations have negative u; color atlas tiles start at u=2.
            if (quad.u0 < 0 || quad.u0 >= 2) continue;
            u32 glyph = 0;
            copy_bytes(&glyph, &quad.color.green, sizeof(glyph));
            quad.color.green = static_cast<float>(request.text->glyphs[glyph].reserved);
        }
    }
    for (u32 index = 0; index < request.text->decoration_count; ++index) {
        const TextDecoration& decoration = request.text->decorations[index];
        if (decoration.kind != TextDecorationKind::underline &&
            decoration.kind != TextDecorationKind::strikethrough)
            continue;
        Color decoration_color = text_decoration_color(request.theme, request.color, decoration);
        Color role_color{};
        if (role_color_for_decoration(request, decoration, &role_color)) decoration_color = role_color;
        if (!d3d11_glyph_text_append_solid(decoration, origin_x, origin_y, decoration_color,
                                           request.output, request.capacity, request.count))
            return append_fail(16);
    }
    return true;
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
bool d3d11_glyph_text_rebuild_title(D3D11GlyphTextOwner* owner, GpuContext* context, u32 dpi,
                                    bool reset_atlas) noexcept {
    if (!context || !owner->gpu.surface || !owner->title.glyphs) return false;
    // Login/content normally replaces the bootstrap title before the first draw.
    // Keep its shape and atlas entries absent until a caller actually needs them.
    if (owner->title.run_count == 0 &&
        !text_shape_utf8(&owner->system, {utf8_literal("MaiCord - GPU text"), {}, 600.0f, 64.0f}, &owner->title).ok())
        return false;
    if (reset_atlas) glyph_atlas_reset(&owner->allocator);
    owner->title_quad_count = 0;
    bool invalidated = false;
    const D3D11GlyphTextAppendRequest request{.text = &owner->title,
                                              .output = owner->title_quads,
                                              .count = &owner->title_quad_count,
                                              .atlas_invalidated = &invalidated,
                                              .color = kDefaultTheme.text_primary,
                                              .capacity = kRendererGlyphCapacity,
                                              .dpi = dpi};
    return d3d11_glyph_text_append(owner, context, request) && !invalidated && owner->title_quad_count != 0;
}

D3D11GlyphTextInitializeResult d3d11_glyph_text_initialize(D3D11GlyphTextOwner* owner, GpuDevice* device,
                                                           GpuContext* context, u32 dpi,
                                                           GlyphAtlasGpu* prestarted_atlas) noexcept {
    if (!device || !context || dpi == 0 || owner->storage.base || owner->system.native_text ||
        owner->gpu.surface)
        return initialize_result(D3D11GlyphTextInitializeError::invalid_input, E_INVALIDARG);
    if (!initialize_storage(owner)) {
        d3d11_glyph_text_release(owner);
        return initialize_result(D3D11GlyphTextInitializeError::shaped_storage, E_OUTOFMEMORY);
    }
#if defined(_WIN32)
    const TextShapeResult system = text_system_initialize(&owner->system, L"Segoe UI", 16.0f);
#else
    const TextShapeResult system =
        text_system_initialize(&owner->system, default_font_family(DefaultFont::ui), 16.0f);
#endif
    if (!system.ok()) {
        d3d11_glyph_text_release(owner);
        return initialize_result(D3D11GlyphTextInitializeError::text_system);
    }
    GlyphTextStorage* const storage = text_storage(owner);
    if (!shaped_text_initialize(&owner->title, Slice<TextGlyph>{storage->glyphs, kRendererGlyphCapacity},
                                Slice<TextRun>{storage->runs, kRendererTextRunCapacity},
                                Slice<u16>{storage->clusters, kRendererGlyphCapacity})) {
        d3d11_glyph_text_release(owner);
        return initialize_result(D3D11GlyphTextInitializeError::shaped_storage, E_INVALIDARG);
    }
    // Both glyph surfaces back whole 256-row bands on Direct3D 11 (one tile row of R8, two of RGBA8).
    const u16 commit_rows = gpu_paged_commit_rows(1);
    const GlyphAtlasPaging paging{kRendererGlyphAtlasPageRows, kRendererGlyphAtlasPages, commit_rows == 0,
                                  commit_rows, kRendererGlyphAtlasPageRows, kRendererGlyphProtectMs, true, {}};
    if (!glyph_atlas_initialize(&owner->allocator, kRendererGlyphAtlasExtent, kRendererGlyphAtlasPageRows, 1,
                                Slice<GlyphAtlasEntry>{storage->atlas_entries, kRendererAtlasEntryCapacity},
                                Slice<GlyphAtlasRow>{storage->atlas_rows, kRendererAtlasRowCapacity}) ||
        !glyph_atlas_configure_paging(&owner->allocator, paging, {kColorRegion, 1}) ||
        !glyph_atlas_index_initialize(&storage->atlas_index,
                                      Slice<u16>{storage->atlas_index_buckets, kRendererAtlasEntryCapacity * 2})) {
        d3d11_glyph_text_release(owner);
        return initialize_result(D3D11GlyphTextInitializeError::atlas_storage, E_INVALIDARG);
    }
#if defined(MAICORD_TOUCH_SHELL)
    owner->allocator.shelves_per_eviction = kGlyphAtlasTouchShelvesPerEviction;
    // A fling's new emoji take no shelf of the text on screen: its rows stay drawn (glyph_atlas_begin_build).
    owner->allocator.guard_shown = true;
#endif
    const bool adopt = prestarted_atlas && prestarted_atlas->surface && prestarted_atlas->texture_view &&
                       prestarted_atlas->command_view && prestarted_atlas->raster_shader &&
                       prestarted_atlas->width == owner->allocator.width &&
                       prestarted_atlas->height == owner->allocator.height &&
                       prestarted_atlas->command_capacity == kRendererPathCapacity;
    GlyphAtlasGpuResult gpu{S_OK, GlyphAtlasGpuError::none};
    if (adopt) {
        owner->gpu = *prestarted_atlas;
        reset_value<GlyphAtlasGpu>(prestarted_atlas);
    } else {
        gpu = glyph_atlas_gpu_initialize_paged(&owner->gpu, device, kRendererGlyphAtlasExtent,
                                               kRendererGlyphAtlasPageRows, kRendererGlyphAtlasPages,
                                               kRendererPathCapacity);
    }
    if (!gpu.ok()) {
        d3d11_glyph_text_release(owner);
        return initialize_result(D3D11GlyphTextInitializeError::atlas_gpu, gpu.native_error);
    }
    owner->ready = true;
    return initialize_result(D3D11GlyphTextInitializeError::none);
}

void d3d11_glyph_text_reset_atlas(D3D11GlyphTextOwner* owner) noexcept {
    if (owner->color_batch) owner->color_batch->reset();
    glyph_atlas_reset(&owner->allocator);
}

// A lost device: its atlas textures and the colour rasterizer's objects go while it still exists.
void d3d11_glyph_text_release_gpu(D3D11GlyphTextOwner* owner) noexcept {
    if (owner->color_batch) owner->color_batch->reset();
    owner->color_batch = nullptr;
    if (owner->color) colr_paint_gpu_release(&owner->color->gpu);
    glyph_atlas_gpu_release(&owner->gpu);
}

// New atlas textures at the height the allocator holds, an empty allocator (every glyph is rasterized again on
// demand) and the stale-geometry flag so retained quads are rebuilt.
bool d3d11_glyph_text_recreate_gpu(D3D11GlyphTextOwner* owner, GpuDevice* device) noexcept {
    if (!device || !owner->atlas_origins) return false;
    owner->ready = glyph_atlas_gpu_initialize_paged(&owner->gpu, device, kRendererGlyphAtlasExtent,
                                                    kRendererGlyphAtlasPageRows, kRendererGlyphAtlasPages,
                                                    kRendererPathCapacity)
                       .ok();
    glyph_atlas_reset(&owner->allocator);
    ++owner->allocator.full_resets;
    text_storage(owner)->geometry_stale = true;
    owner->title_quad_count = 0;
    return owner->ready;
}

u64 d3d11_glyph_text_trim_deadline(const D3D11GlyphTextOwner& owner) noexcept {
    return owner.atlas_origins ? glyph_atlas_trim_deadline(owner.allocator, kRendererGlyphIdleTrimMs) : 0;
}

// Idle trim drops glyphs nothing used within kRendererGlyphProtectMs and returns the rows that empty; what stays
// keeps its place, so only quads of evicted glyphs are rebuilt. The title stream (the sign-in screen, the bootstrap
// title) is drawn every frame from quads nothing builds again after an eviction, so its glyphs stay: they are pinned.
bool d3d11_glyph_text_trim(D3D11GlyphTextOwner* owner, GpuContext* context, u64 now_ms) noexcept {
    if (!context || !owner->atlas_origins) return false;
    // The atlas has no clock until the first trim check observes the caller's: what the first screens allocated
    // before it counts as allocated now. (At clock zero that check found them idle since time zero and trimmed the
    // sign-in screen's glyphs in its first frames.)
    if (!owner->allocator.now_ms) owner->allocator.last_activity_ms = now_ms;
    glyph_atlas_observe_time(&owner->allocator, now_ms);
    const u64 deadline = glyph_atlas_trim_deadline(owner->allocator, kRendererGlyphIdleTrimMs);
    if (!deadline || now_ms < deadline) return false;
    if (owner->color_batch) owner->color_batch->reset();
    GlyphAtlasAllocator& atlas = owner->allocator;
    glyph_atlas_clear_pins(&atlas);
    for (u32 i = 0; i < owner->title_quad_count; ++i) {
        // Mono tiles take u in [0, 1), colour tiles in [2, 3); decorations and masks sample no tile.
        const GlyphQuad& quad = owner->title_quads[i];
        const float u = quad.u0 >= 2.0f ? quad.u0 - 2.0f : quad.u0;
        if (!(u >= 0.0f && u < 1.0f)) continue;
        const u32 x = static_cast<u32>(u * atlas.width + 0.5f), y = static_cast<u32>(quad.v0 * atlas.height + 0.5f);
        for (u32 slot = 0; slot < atlas.entry_capacity; ++slot) {
            const GlyphAtlasEntry& entry = atlas.entries[slot];
            if (entry.occupied && entry.x == x && entry.y == y) {
                glyph_atlas_pin(&atlas, GlyphAtlasHandle{static_cast<u16>(slot), entry.generation});
                break;
            }
        }
    }
    // The entries held before the trim, to name the ones it evicts.
    static_assert(kRendererAtlasEntryCapacity % 64 == 0);
    u64 held[kRendererAtlasEntryCapacity / 64]{};
    for (u32 slot = 0; slot < atlas.entry_capacity; ++slot)
        held[slot >> 6] |= u64{atlas.entries[slot].occupied} << (slot & 63);
    const bool evicted = glyph_atlas_trim(&atlas) != 0;
    sync_surfaces(owner, context);
    if (evicted) {
        GlyphTextStorage& storage = *text_storage(owner);
        storage.geometry_stale = true;
        clear_bytes(storage.trimmed_keys, sizeof(storage.trimmed_keys));
        for (u32 slot = 0; slot < atlas.entry_capacity; ++slot)
            if ((held[slot >> 6] >> (slot & 63) & 1) && !atlas.entries[slot].occupied) {
                const u32 bucket = trimmed_bucket(atlas.entries[slot].key);
                storage.trimmed_keys[bucket >> 6] |= u64{1} << (bucket & 63);
            }
    }
    return evicted;
}

bool d3d11_glyph_text_take_stale(D3D11GlyphTextOwner* owner) noexcept {
    if (!owner->atlas_origins || !text_storage(owner)->geometry_stale) return false;
    text_storage(owner)->geometry_stale = false;
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
void d3d11_glyph_text_begin_color_rebuild(D3D11GlyphTextOwner* owner) noexcept {
    owner->color_built = 0;
    owner->build_begun = false;
#if defined(__ANDROID__)
    if (owner->color) {
        auto& color = *owner->color;
        if (color.decoder) bitmap_glyph_decoder_begin_build(&color.decoder);
        bitmap_upload_budget_begin(&color.uploads,
                                   color.upload_budget_ns ? color.upload_budget_ns : kRendererColorUploadMovingNs);
    }
#endif
}

void d3d11_glyph_text_begin_atlas_build(D3D11GlyphTextOwner* owner) noexcept {
    if (owner->build_begun) return;
    owner->build_begun = true;
    glyph_atlas_begin_build(&owner->allocator, &owner->build_started);
}

#if defined(__ANDROID__)
void d3d11_glyph_text_set_color_upload_budget(D3D11GlyphTextOwner* owner, u64 budget_ns) noexcept {
    if (color_owner(owner)) owner->color->upload_budget_ns = budget_ns;
}

void d3d11_glyph_text_end_color_prefetch(D3D11GlyphTextOwner* owner) noexcept {
    if (owner->color && owner->color->decoder) bitmap_glyph_decoder_end_prefetch(owner->color->decoder);
}

bool d3d11_glyph_text_prefetch_color(D3D11GlyphTextOwner* owner, const ShapedText& text, u32 dpi,
                                     bool first) noexcept {
    if (!color_owner(owner)) return false;
    auto& color = *owner->color;
    if (!color.decoder) bitmap_glyph_decoder_begin_build(&color.decoder);
    if (!color.decoder) return false;
    if (first) bitmap_glyph_decoder_begin_prefetch(color.decoder);
    for (u32 r = 0; r < text.run_count; ++r) {
        const TextRun& run = text.runs[r];
        const u16 face_id = retain_run_font(owner, text, run);
        if (!face_id || !(owner->font_faces[face_id - 1u].flags & bitmap_face_flag)) continue;
        const auto* record =
            native_font_run_get(*native_font_session_runs(owner->system.native_fonts), run.native_face);
        const auto* face = record ? native_font_get(*native_font_session_fonts(owner->system.native_fonts),
                                                    record->source.face)
                                  : nullptr;
        CbdtFont font{};
        if (!face || cbdt_open(face->geometry.face, &font) != SfntStatus::ok) continue;
        // The keys append_color_glyph_run looks the glyphs up by.
        const u32 em_fixed = static_cast<u32>(run.em_size * 64.f + .5f);
        for (u32 i = 0; i < run.glyph_count; ++i) {
            const u16 index = text.glyphs[run.first_glyph + i].index;
            const u64 key = (1ull << 63) | (static_cast<u64>(face_id) << 48) | (static_cast<u64>(dpi) << 32) |
                            (static_cast<u64>(em_fixed) << 16) | index;
            BitmapColorGlyph tile{};
            u32 slot = 0;
            if (glyph_atlas_find_indexed(&owner->allocator, atlas_index(owner), key).ok() ||
                bitmap_glyph_decoder_find(color.decoder, key, &tile, &slot) != BitmapGlyphDecode::missing)
                continue;
            bitmap_glyph_decoder_queue(color.decoder, key, font, index, run.em_size * dpi / 96.f, true);
        }
    }
    return true;
}
#endif

void d3d11_glyph_text_begin_color_budget(D3D11GlyphTextOwner* owner) noexcept {
    owner->color_budget = kRendererColorGlyphsPerBuild;
}

void d3d11_glyph_text_end_color_budget(D3D11GlyphTextOwner* owner) noexcept { owner->color_budget = 0; }

bool d3d11_glyph_text_take_color_deferred(D3D11GlyphTextOwner* owner) noexcept {
    owner->color_waiting = owner->color_deferred;
    owner->color_retry = owner->color_over_budget;
    owner->color_deferred = owner->color_over_budget = false;
    return owner->color_waiting;
}

bool d3d11_glyph_text_color_due(const D3D11GlyphTextOwner& owner) noexcept {
#if defined(__ANDROID__)
    if (owner.color_waiting && !owner.color_retry)
        return owner.color && bitmap_glyph_decoder_ready(owner.color->decoder);
#endif
    return owner.color_waiting;
}
#endif

void d3d11_glyph_text_release(D3D11GlyphTextOwner* owner) noexcept {
#if defined(__ANDROID__)
    // The worker reads the fonts released below: it stops first.
    if (owner->color) bitmap_glyph_decoder_release(&owner->color->decoder);
#endif
    if (owner->color_batch) owner->color_batch->reset();
    owner->color_batch = nullptr;
    native_glyph_outlines_release(&owner->native_outlines);
    if (owner->color) {
        colr_paint_gpu_release(&owner->color->gpu);
        arena_release(&owner->color->program.storage);
#if !defined(_WIN32)
        arena_release(&owner->color->bitmap_scratch);
#endif
        pages_release(owner->color);
        owner->color = nullptr;
    }
    glyph_atlas_gpu_release(&owner->gpu);
    shaped_text_reset(&owner->title);
    for (u32 index = 0; owner->font_faces && index < owner->font_face_count; ++index) {
        native_font_run_release(native_font_session_runs(owner->system.native_fonts),
                                owner->font_faces[index].native_face);
        reset_value<D3D11GlyphTextFontFace>(&owner->font_faces[index]);
    }
    text_system_release(&owner->system);
    arena_release(&owner->storage);
    reset_value<D3D11GlyphTextOwner>(owner);
}
#pragma clang attribute pop

} // namespace maicord
