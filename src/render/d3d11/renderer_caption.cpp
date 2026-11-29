#include "maicord/core/hash.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/render/d3d11/renderer_presentation.hpp"
#include "maicord/render/media/atlas.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/widgets/tooltip.hpp"
#include "maicord/ui/widgets/spinner.hpp"
#include "maicord/ui/shell/caption_bar.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/ui/theme/style_projection.hpp"

namespace maicord {

// The connection indicator's spinner (kUiSpinnerSegments quads) adds to both paint capacities.
inline constexpr u32 kCaptionPaintCapacity = 64 + kUiSpinnerSegments;
inline constexpr u32 kCaptionGlyphCapacity = 128;
inline constexpr u32 kCaptionRunCapacity = 8;
inline constexpr u32 kCaptionTitleCapacity = 256;
// With the tab strip showing: more quads, the glyph quads each tab label may use, and the glyphs its scratch line
// shapes (the label's first kCaptionTabLineGlyphs bytes; the app keeps at most kChannelMemoryTabLabelBytes).
inline constexpr u32 kCaptionTabPaintCapacity = 128 + kUiSpinnerSegments;
inline constexpr u32 kCaptionTabGlyphs = 16;
inline constexpr u32 kCaptionTabLineGlyphs = 48;
// The effect pass's canvas index for the caption band (content quads use theirs).
inline constexpr u32 kCaptionEffectCanvas = ~0u;

// One shaped line: the title, the tooltip's label or a tab's.
template <u32 Glyphs>
struct CaptionLineOf {
    ShapedText shape;
    TextGlyph glyphs[Glyphs];
    TextRun runs[kCaptionRunCapacity];
    u16 clusters[Glyphs];
    bool shaped;
};
using CaptionLine = CaptionLineOf<kCaptionGlyphCapacity>;

// The tab labels, committed while the strip shows.
struct CaptionTabs {
    // The scratch each label is shaped in.
    CaptionLineOf<kCaptionTabLineGlyphs> line;
    // Each tab's quads: shaped for `keys`, sitting at `placed`, `counts` of them.
    GlyphQuad quads[kUiTabCapacity * kCaptionTabGlyphs];
    u64 keys[kUiTabCapacity];
    float placed[kUiTabCapacity];
    u8 counts[kUiTabCapacity];
    // The drawn tabs' quads in one buffer, and (OpenGL ES) the glyph page each samples.
    GpuBuffer* buffer;
    u8 glyph_pages[kUiTabCapacity * kCaptionTabGlyphs];
};

struct RendererCaption {
    PaintStream paint;
    CaptionLine title_line;
    CaptionLine tooltip_line;
    // Title glyphs, then the tooltip's.
    GlyphQuad glyphs[kCaptionGlyphCapacity * 2];
    // OpenGL ES (kGpuPagedBindings): the glyph page each quad samples; the uploaded quads hold v in its rows.
    u8 glyph_pages[kCaptionGlyphCapacity * 2];
    char title[kCaptionTitleCapacity];
    CaptionTabs* tabs;
    u32 paint_capacity;
    // The hovered tab or button its tooltip is shaped for: kind and index, 0 for none.
    u32 tooltip_hit;
    GpuBuffer* paint_buffer;
    GpuBuffer* glyph_buffer;
    // The app icon: one immutable texture, replaced only when its size changes.
    GpuSrv* icon_view;
    GpuBuffer* icon_quad;
    u32 icon_extent;
    // The title's glyph, or a server icon from the media atlas once resident
    // (image_drawn: its quad is in image_quad).
    UiIcon title_glyph;
    MediaAssetKey title_image;
    GpuBuffer* image_quad;
    GpuSrv* image_view; // the page of the identity atlas the image lies in (not owned)
    bool image_drawn;
    UiCaptionBarState state;
    u64 stamp;
    u64 text_key;
    u32 title_bytes;
    // The tooltip below the bar: its quads follow the bar's, and the target
    // pixels it covers (with shadow and arrow) when drawn, else empty.
    UiCaptionPart tooltip_part;
    u32 tooltip_first_quad;
    // The content's full-window scrims of the current draw, composited: the
    // band dims under them, the window buttons stay above.
    Color scrim;
    u32 buttons_first_quad;
    u32 scrim_quad;
    RECT tooltip_pixels;
    // The uploaded quads, reused while appearance, theme and the atlas cells
    // they sample are unchanged.
    u64 built_theme_serial; // renderer_theme_serial
    u64 built_key;
    u32 builds, draws;
    u32 title_glyphs, tooltip_glyphs, tab_glyphs;
    bool built;
    // Appearance changed since the last Present, and before it (the other
    // back buffer still shows the older caption).
    bool dirty;
    bool dirty_previous;
    bool drawn;
};

namespace {

float dips(u32 pixels, u32 dpi) noexcept {
    return static_cast<float>(pixels) * 96.0f / static_cast<float>(maximum<u32>(dpi, 1));
}

// Whole device pixels, in DIPs.
float snap_pixel(float dip, float scale) noexcept {
    return static_cast<float>(static_cast<i32>(dip * scale + .5f)) / scale;
}

// The stamp, keys and text seed below are only compared in memory, so they hash words, not bytes.
u64 appearance_stamp(const D3D11Renderer& renderer, const RendererCaption& caption,
                     const Theme& theme) noexcept {
    const UiCaptionBarState& s = caption.state;
    // One block of every scalar input: no padding, so each byte is an input.
    struct {
        u32 values[28];
        Color colors[2];
    } inputs{{static_cast<u32>(s.hovered), static_cast<u32>(s.pressed), s.active, s.maximized,
              static_cast<u32>(s.update), s.settings, static_cast<u32>(s.frame * 96.0f),
              static_cast<u32>(s.tooltip), static_cast<u32>(s.tooltip_entrance * 255.0f),
              // Whole percent steps of download progress.
              static_cast<u32>(s.progress * 100.0f), static_cast<u32>(caption.title_glyph),
              // The backdrop gradient spans caption and content.
              renderer.width, renderer.caption_height, renderer.height, renderer.dpi, caption.icon_extent,
              static_cast<u32>(caption.scrim.red * 1000.0f), static_cast<u32>(caption.scrim.green * 1000.0f),
              static_cast<u32>(caption.scrim.blue * 1000.0f), static_cast<u32>(caption.scrim.alpha * 1000.0f),
              static_cast<u32>(ui_icon_theme_weight(theme) * 1000.0f),
              // The connection indicator's state and spinner step.
              static_cast<u32>(s.connection) | static_cast<u32>(s.spinner_phase) << 8},
             {theme.base_lowest, theme.text_primary}};
    static_assert(sizeof(inputs) == 28 * sizeof(u32) + 2 * sizeof(Color));
    // A server icon draws once resident, from where the atlas holds it.
    if (media_asset_key_valid(caption.title_image) && renderer.media_atlas) {
        const MediaAtlasResult image = media_atlas_peek(renderer.media_atlas, caption.title_image);
        u32* place = inputs.values + 22;
        place[0] = image.ok() ? 1u : 0u;
        place[1] = image.x;
        place[2] = image.y;
        place[3] = image.width;
        place[4] = renderer.media_gpu.width;
        place[5] = renderer.media_gpu.height;
    }
    u64 hash = hash64_words(kHash64Seed, &inputs, sizeof(inputs));
    hash = hash64_mix(hash, s.tabs ? ui_tab_strip_stamp(*s.tabs) : 0);
    hash = hash64_words(hash, caption.title, caption.title_bytes);
    return hash64_words(hash, &caption.title_image, sizeof(caption.title_image));
}

u64 build_key(const D3D11Renderer& renderer, const RendererCaption& caption) noexcept {
    const u32 atlases[5]{
        renderer.glyph_text.allocator.evicted_entries, renderer.glyph_text.allocator.full_resets,
        renderer.icon_atlas.allocator.evicted_entries, renderer.icon_atlas.allocator.full_resets,
        static_cast<u32>(renderer.glyph_text.ready) | static_cast<u32>(renderer.icon_atlas.ready) << 1};
    return hash64_words(hash64_mix(kHash64Seed, caption.stamp), atlases, sizeof(atlases));
}

// What the glyph atlas has evicted: quads made before it may point at rows since reused.
u64 atlas_key(const D3D11Renderer& renderer) noexcept {
    const u32 atlas[3]{renderer.glyph_text.allocator.evicted_entries, renderer.glyph_text.allocator.full_resets,
                       renderer.glyph_text.ready};
    return hash64_words(kHash64Seed, atlas, sizeof(atlas));
}

u64 caption_text_seed(const RendererCaption& caption) noexcept {
    // The icon's room limits the text.
    const u64 seed = hash64_words(kHash64Seed, caption.title, caption.title_bytes);
    return hash64_words(hash64_mix(seed, static_cast<u64>(caption.title_glyph)), &caption.title_image,
                        sizeof(caption.title_image));
}

// The band is exactly the reserved rows, whatever the scale rounded to.
UiCaptionBarLayout caption_layout(const D3D11Renderer& renderer, const RendererCaption& caption,
                                  const Theme& theme) noexcept {
    return ui_caption_bar_layout(theme, dips(renderer.width, renderer.dpi), caption.state,
                                 dips(renderer.caption_height, renderer.dpi),
                                 static_cast<float>(renderer.dpi) / 96.0f);
}

bool create_buffer(GpuDevice* device, u32 bytes, GpuBuffer** buffer) noexcept {
    if (*buffer)
        return true;
    return gpu_ok(gpu_buffer_create(device, {bytes, GpuUsage::dynamic, gpu_bind_vertex, false}, nullptr, buffer));
}

bool upload(GpuContext* context, GpuBuffer* buffer, const void* data, u32 bytes) noexcept {
    void* mapped = gpu_map(context, buffer, GpuMap::discard, nullptr);
    if (!mapped)
        return false;
    copy_bytes(mapped, data, bytes);
    gpu_unmap(context, buffer);
    return true;
}

// Settings and update icons resolve against the shared icon atlas.
bool upload_paint(D3D11Renderer* renderer, RendererCaption* caption, float weight) noexcept {
    auto* context = renderer->graphics.context;
    void* mapped = gpu_map(context, caption->paint_buffer, GpuMap::discard, nullptr);
    if (!mapped)
        return false;
    auto* destination = static_cast<PaintQuad*>(mapped);
    if (!icon_atlas_resolve(&renderer->icon_atlas, context, caption->paint.quads, destination,
                            caption->paint.count, renderer->dpi, weight))
        log_write(LogLevel::warning, "render", "caption_icon_raster_failed");
    gpu_unmap(context, caption->paint_buffer);
    return true;
}

// The app icon at its own pixel size, on whole pixels.
bool upload_icon_quad(D3D11Renderer* renderer, RendererCaption* caption,
                      const UiCaptionBarLayout& layout) noexcept {
    if (!caption->icon_view)
        return true;
    if (!create_buffer(renderer->graphics.device, static_cast<u32>(sizeof(MediaQuad)), &caption->icon_quad))
        return false;
    const float scale = static_cast<float>(renderer->dpi) / 96.0f;
    const float extent = static_cast<float>(caption->icon_extent) / scale;
    const float left = snap_pixel((layout.icon.left + layout.icon.right - extent) * .5f, scale);
    const float top = snap_pixel((layout.icon.top + layout.icon.bottom - extent) * .5f, scale);
    const UiRect box{left, top, left + extent, top + extent};
    const MediaQuad quad{box.left, box.top, box.right, box.bottom, 0, 0, 1, 1, 1, 0, 0, 0, box};
    return upload(renderer->graphics.context, caption->icon_quad, &quad, static_cast<u32>(sizeof(quad)));
}

template <u32 Glyphs>
bool shape_line(D3D11Renderer* renderer, CaptionLineOf<Glyphs>* line, Utf8View text, u32 flags, u8 size, float width,
                float height) noexcept {
    if (line->shaped)
        return true;
    const TextStyleSpan style{0, text.bytes, flags, size, {}};
    const TextShapeResult shaped =
        text_shape_utf8(&renderer->glyph_text.system,
                        {text, {&style, 1}, width, height, TextWrapping::no_wrap, TextOverflow::ellipsis}, &line->shape);
    line->shaped = shaped.ok();
    return line->shaped;
}

template <u32 Glyphs>
bool initialize_line(CaptionLineOf<Glyphs>* line) noexcept {
    return shaped_text_initialize(&line->shape, Slice<TextGlyph>{line->glyphs, Glyphs},
                                  Slice<TextRun>{line->runs, kCaptionRunCapacity},
                                  Slice<u16>{line->clusters, Glyphs});
}

void release_tabs(RendererCaption* caption) noexcept {
    CaptionTabs* tabs = caption->tabs;
    if (!tabs)
        return;
    gpu_release(tabs->buffer);
    shaped_text_reset(&tabs->line.shape);
    pages_release(tabs);
    caption->tabs = nullptr;
    caption->tab_glyphs = 0;
}

bool append_line(D3D11Renderer* renderer, const ShapedText& shape, GlyphQuad* output, Color color,
                 float origin_x, float origin_y, u32* count, u32 capacity = kCaptionGlyphCapacity) noexcept {
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        bool invalidated = false;
        *count = 0;
        const D3D11GlyphTextAppendRequest request{.text = &shape,
                                                  .output = output,
                                                  .count = count,
                                                  .atlas_invalidated = &invalidated,
                                                  .color = color,
                                                  .origin_x = origin_x,
                                                  .origin_y = origin_y,
                                                  .capacity = capacity,
                                                  .dpi = renderer->dpi};
        if (d3d11_glyph_text_append(&renderer->glyph_text, renderer->graphics.context, request) &&
            !invalidated)
            return true;
        if (!invalidated)
            return false;
        // The atlas had to evict: start it over; retained content text
        // re-rasterizes on the next frame.
        d3d11_glyph_text_reset_atlas(&renderer->glyph_text);
        renderer->retained_presentation.valid = false;
        presentation_damage_invalidate_full(&renderer->presentation_damage);
    }
    return false;
}

// The resident server icon of the title, if any.
bool title_image(const D3D11Renderer& renderer, const RendererCaption& caption, MediaAtlasResult* image) noexcept {
    if (!media_asset_key_valid(caption.title_image) || !renderer.media_atlas || !renderer.media_gpu.texture_view)
        return false;
    *image = media_atlas_peek(renderer.media_atlas, caption.title_image);
    return image->ok() && image->width && image->height;
}

// One title line after its icon, the two centred as a group in the band but
// kept inside the title span; the icon's box goes to `layout` for the paint
// pass (a glyph) or `image` (a server icon).
bool append_title(D3D11Renderer* renderer, RendererCaption* caption, UiCaptionBarLayout* layout, Color color,
                  u32* count, UiRect* image) noexcept {
    *count = 0;
    reset_value(image);
    if (!caption->title_bytes || !renderer->glyph_text.ready)
        return true;
    MediaAtlasResult resident_image{};
    const bool resident = title_image(*renderer, *caption, &resident_image);
    const bool icon = resident || caption->title_glyph != UiIcon::count;
    const float extent = resident ? kUiCaptionTitleImage : kUiCaptionTitleGlyph;
    const float limit = ui_caption_title_text_limit(*layout, icon, extent);
    if (limit <= 0)
        return true;
    CaptionLine& line = caption->title_line;
    if (!shape_line(renderer, &line, {caption->title, caption->title_bytes}, text_style_none, text_size_sm, limit,
                    layout->height))
        return false;
    const auto placement = ui_caption_title_place(*layout, line.shape.width, icon, extent);
    if (resident)
        *image = placement.icon;
    else if (icon) {
        layout->title_icon = placement.icon;
        layout->title_glyph = caption->title_glyph;
    }
    return append_line(renderer, line.shape, caption->glyphs, color, placement.text_left,
                       (layout->height - line.shape.height) * .5f, count);
}

// The tab labels. Each is shaped and rasterized into its quads only when its text, its room or the atlas changed;
// every build moves and tints them in place to where the tab is, so hover and sliding never shape again. The
// drawn tabs' quads go to one buffer, the dragged tab's last.
bool append_tabs(D3D11Renderer* renderer, RendererCaption* caption, const Theme& theme,
                 const UiCaptionBarLayout& layout) noexcept {
    caption->tab_glyphs = 0;
    CaptionTabs* tabs = caption->tabs;
    const UiTabStripView* view = caption->state.tabs;
    if (!tabs || !view || !renderer->glyph_text.ready)
        return true;
    const UiTabStripLayout& strip = layout.tabs;
    UiTabLabel place[kUiTabCapacity]{};
    // An atlas that evicted while the labels went in leaves the earlier ones stale: they go in again.
    for (u32 pass = 0; pass < 2; ++pass) {
        const u64 atlas = atlas_key(*renderer);
        for (u32 i = 0; i < kUiTabCapacity; ++i) {
            const Utf8View text = i < view->count ? view->items[i].label : Utf8View{};
            place[i] = ui_tab_strip_label(strip, i);
            if (!(place[i].limit > 0) || !text.bytes) {
                tabs->counts[i] = 0;
                tabs->keys[i] = 0;
                continue;
            }
            const u64 key = hash64_mix(
                hash64_mix(hash64_mix(hash64_words(atlas, text.data, text.bytes),
                                      static_cast<u64>(place[i].limit * 64.0f)),
                           static_cast<u64>((strip.area.top + strip.area.bottom) * 64.0f)),
                renderer->dpi);
            if (tabs->keys[i] == key)
                continue;
            // A label draws one quad per glyph at most (it has no decorations). One with more glyphs than its quads
            // at its width is shaped once more, as wide as its first 15 glyphs (stored in logical order): its
            // ellipsis (one glyph) takes room there, so at most 14 stay beside it. One that still has too many shows
            // none.
            const Utf8View shown{text.data, utf8_truncated_length(text, kCaptionTabLineGlyphs)};
            u32 count = 0;
            float width = place[i].limit;
            for (u32 shape = 0; shape < 2; ++shape) {
                tabs->line.shaped = false;
                if (!shape_line(renderer, &tabs->line, shown, text_style_none, text_size_sm, width, layout.height))
                    return false;
                if (tabs->line.shape.glyph_count <= kCaptionTabGlyphs) {
                    const float top = (strip.area.top + strip.area.bottom - tabs->line.shape.height) * .5f;
                    if (!append_line(renderer, tabs->line.shape, tabs->quads + i * kCaptionTabGlyphs, {},
                                     place[i].left, top, &count, kCaptionTabGlyphs))
                        return false;
                    break;
                }
                width = 0;
                for (u32 g = 0; g < kCaptionTabGlyphs - 1; ++g)
                    width += tabs->line.glyphs[g].advance;
            }
            tabs->counts[i] = static_cast<u8>(count);
            tabs->placed[i] = place[i].left;
            tabs->keys[i] = key;
        }
        if (atlas_key(*renderer) == atlas)
            break;
    }
    // The dragged tab covers the labels of the tabs it passes.
    u32 dragged = kUiTabCapacity;
    for (u32 i = 0; i < view->count && i < kUiTabCapacity; ++i)
        if (view->items[i].flags & kUiTabDragging)
            dragged = i;
    u32 total = 0;
    for (u32 i = 0; i < kUiTabCapacity; ++i) {
        const float shift = place[i].left - tabs->placed[i];
        const Color ink = ui_tab_strip_ink(theme, *view, strip, i, caption->state.active);
        GlyphQuad* quads = tabs->quads + i * kCaptionTabGlyphs;
        for (u32 quad = 0; quad < tabs->counts[i]; ++quad) {
            quads[quad].left += shift;
            quads[quad].right += shift;
            quads[quad].color = ink;
            // Glyphs fade out under the close button, and out of sight under the dragged tab.
            const float middle = (quads[quad].left + quads[quad].right) * .5f;
            const bool covered = dragged < kUiTabCapacity && i != dragged && middle >= strip.left[dragged] &&
                                 middle < strip.left[dragged] + strip.width[dragged];
            quads[quad].color.alpha *= covered ? 0.0f : ui_tab_strip_label_fade(*view, strip, i, quads[quad].right);
        }
        tabs->placed[i] = place[i].left;
        total += tabs->counts[i];
    }
    if (!total)
        return true;
    if (!create_buffer(renderer->graphics.device,
                       static_cast<u32>(sizeof(GlyphQuad)) * kUiTabCapacity * kCaptionTabGlyphs, &tabs->buffer))
        return false;
    auto* output = static_cast<GlyphQuad*>(gpu_map(renderer->graphics.context, tabs->buffer, GpuMap::discard, nullptr));
    if (!output)
        return false;
    const u32 pages = renderer->glyph_text.allocator.page_count;
    u32 written = 0;
    for (u32 pass = 0; pass < 2; ++pass) {
        for (u32 i = 0; i < kUiTabCapacity; ++i) {
            if (((view->items[i].flags & kUiTabDragging) != 0) != (pass == 1))
                continue;
            for (u32 quad = 0; quad < tabs->counts[i]; ++quad, ++written) {
                GlyphQuad copy = tabs->quads[i * kCaptionTabGlyphs + quad];
                if constexpr (kGpuPagedBindings) {
                    tabs->glyph_pages[written] = static_cast<u8>(glyph_quad_page(copy, pages));
                    glyph_quad_in_page(&copy, pages);
                }
                output[written] = copy;
            }
        }
    }
    gpu_unmap(renderer->graphics.context, tabs->buffer);
    caption->tab_glyphs = total;
    return true;
}

// The server icon on whole pixels, rounded like the official client's.
bool upload_image_quad(D3D11Renderer* renderer, RendererCaption* caption, UiRect box, float radius) noexcept {
    caption->image_drawn = false;
    MediaAtlasResult image{};
    if (!ui_rect_has_area(box) || !title_image(*renderer, *caption, &image))
        return true;
    if (!create_buffer(renderer->graphics.device, static_cast<u32>(sizeof(MediaQuad)), &caption->image_quad))
        return false;
    const float scale = static_cast<float>(renderer->dpi) / 96.0f;
    box = {snap_pixel(box.left, scale), snap_pixel(box.top, scale), snap_pixel(box.right, scale),
           snap_pixel(box.bottom, scale)};
    // v in the rows of the image's page, which the draw binds.
    const GpuPage page = gpu_paged_texture_page(renderer->media_gpu.surface, image.y);
    const float width = 1.0f / static_cast<float>(maximum<u32>(renderer->media_gpu.width, 1));
    const float height = 1.0f / static_cast<float>(maximum<u32>(page.rows, 1));
    const float top = static_cast<float>(image.y - page.first_row);
    const MediaQuad quad{box.left,
                         box.top,
                         box.right,
                         box.bottom,
                         (static_cast<float>(image.x) + .5f) * width,
                         (top + .5f) * height,
                         (static_cast<float>(image.x + image.width) - .5f) * width,
                         (top + static_cast<float>(image.height) - .5f) * height,
                         1,
                         radius,
                         0,
                         0,
                         box};
    if (!upload(renderer->graphics.context, caption->image_quad, &quad, static_cast<u32>(sizeof(quad))))
        return false;
    caption->image_view = page.view;
    caption->image_drawn = page.view != nullptr;
    return true;
}

// The title and tooltip glyphs. Where pages are separate textures the uploaded quads hold v in their page's rows
// and glyph_pages names each one's page.
bool upload_glyphs(D3D11Renderer* renderer, RendererCaption* caption, u32 count) noexcept {
    if (!count)
        return true;
    if constexpr (kGpuPagedBindings) {
        const u32 pages = renderer->glyph_text.allocator.page_count;
        for (u32 i = 0; i < count; ++i) {
            caption->glyph_pages[i] = static_cast<u8>(glyph_quad_page(caption->glyphs[i], pages));
            glyph_quad_in_page(&caption->glyphs[i], pages);
        }
    }
    return upload(renderer->graphics.context, caption->glyph_buffer, caption->glyphs,
                  count * static_cast<u32>(sizeof(GlyphQuad)));
}

// The content repaints the pixels a tooltip leaves; before the frame's
// content draw, which commits its damage.
void release_tooltip_pixels(D3D11Renderer* renderer, RendererCaption* caption) noexcept {
    const RECT& r = caption->tooltip_pixels;
    if (r.right <= r.left || r.bottom <= r.top)
        return;
    const float top = static_cast<float>(renderer->caption_height);
    const float scale = 96.0f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const PresentationDamageRect rectangle{static_cast<float>(r.left) * scale, (r.top - top) * scale,
                                           static_cast<float>(r.right) * scale, (r.bottom - top) * scale};
    const PresentationDamageRect clip{0, 0, dips(renderer->width, renderer->dpi),
                                      dips(renderer->height, renderer->dpi)};
    if (!presentation_damage_add(&renderer->presentation_damage, rectangle, clip))
        presentation_damage_invalidate_full(&renderer->presentation_damage);
    reset_value(&caption->tooltip_pixels);
}

// The hovered part's name in a tooltip below the bar, inside the window.
bool append_tooltip(D3D11Renderer* renderer, RendererCaption* caption, const Theme& theme,
                    const UiCaptionBarLayout& layout, u32 title_count, u32* count) noexcept {
    *count = 0;
    caption->tooltip_first_quad = caption->paint.count;
    const UiCaptionPart part = caption->state.tooltip;
    const Utf8View label = ui_caption_bar_part_name(part, caption->state);
    const UiRect anchor = ui_caption_bar_part_rect(layout, part);
    if (!ui_caption_bar_part_tooltip(part) || !label.bytes || !ui_rect_has_area(anchor) ||
        !renderer->glyph_text.ready) {
        reset_value(&caption->tooltip_pixels);
        return true;
    }
    const UiTooltipStyle style = ui_tooltip_style(ui_theme_metrics(theme.styles));
    CaptionLine& line = caption->tooltip_line;
    if (caption->tooltip_part != part)
        line.shaped = false;
    caption->tooltip_part = part;
    if (!shape_line(renderer, &line, label, text_style_subtext, 0, style.maximum_width - style.padding_x * 2,
                    style.maximum_height))
        return false;
    // Always below the band (caption DIPs continue into the content), kept
    // inside the window's sides.
    const float box_width = maximum(12.0f, line.shape.width) + style.padding_x * 2;
    const float box_height = line.shape.height + style.padding_y * 2;
    const float left = maximum(style.margin, minimum((anchor.left + anchor.right - box_width) * .5f,
                                                     layout.width - style.margin - box_width));
    const float top = anchor.bottom + style.gap;
    const UiRect box{left, top, left + box_width, top + box_height};
    if (!ui_tooltip_paint_box(&caption->paint, theme, box, anchor, UiTooltipPlacement::below, style) ||
        caption->paint.rejected)
        return false;
    // The entrance (the same pop as content tooltips, opacity only here): the box, its shadow and arrow and the
    // label draw at the shown fraction.
    const float shown = 1 - (caption->state.tooltip_entrance > 0 && caption->state.tooltip_entrance <= 1
                                 ? caption->state.tooltip_entrance
                                 : 0);
    for (u32 i = caption->tooltip_first_quad; shown < 1 && i < caption->paint.count; ++i) {
        caption->paint.quads[i].fill.alpha *= shown;
        caption->paint.quads[i].border.alpha *= shown;
    }
    Color ink = theme.text_primary;
    ink.alpha *= shown;
    const float scale = static_cast<float>(renderer->dpi) / 96.0f;
    // Shadow and arrow reach beyond the box.
    const float reach = style.arrow_size + 2;
    const RECT pixels{static_cast<LONG>((box.left - reach) * scale), static_cast<LONG>((box.top - reach) * scale),
                      static_cast<LONG>((box.right + reach) * scale + 1),
                      static_cast<LONG>((box.bottom + reach) * scale + 1)};
    caption->tooltip_pixels = pixels;
    return append_line(renderer, line.shape, caption->glyphs + title_count, ink,
                       (box.left + box.right - line.shape.width) * .5f,
                       (box.top + box.bottom - line.shape.height) * .5f, count);
}

// The scrim quad over the whole band, after the window buttons in the stream
// but drawn before them.
bool append_scrim(RendererCaption* caption, const UiCaptionBarLayout& layout) noexcept {
    if (!(caption->scrim.alpha > 0))
        return true;
    caption->scrim_quad = caption->paint.count;
    return paint_stream_push(&caption->paint, 0, 0, layout.width, layout.height, caption->scrim) &&
           caption->paint.count == caption->scrim_quad + 1;
}

// This frame's content draw covered part of the shown tooltip.
bool content_covers_tooltip(const D3D11Renderer& renderer, const RendererCaption& caption) noexcept {
    const RECT& t = caption.tooltip_pixels;
    if (t.right <= t.left || t.bottom <= t.top)
        return false;
    if (renderer.present_full)
        return true;
    const RECT& d = *renderer.present_dirty_rect.native();
    const LONG top = static_cast<LONG>(renderer.caption_height);
    return d.left < t.right && d.right > t.left && d.top + top < t.bottom && d.bottom + top > t.top;
}

} // namespace

bool renderer_set_caption(D3D11Renderer* renderer, const UiCaptionBarState& state, Utf8View title) noexcept {
    return renderer_set_caption(renderer, state, UiCaptionTitle{title, UiIcon::count, {}});
}

bool renderer_set_caption(D3D11Renderer* renderer, const UiCaptionBarState& state,
                          const UiCaptionTitle& title_content) noexcept {
    const Utf8View title = title_content.text;
    auto* caption = renderer->caption;
    const u32 capacity = state.tabs ? kCaptionTabPaintCapacity : kCaptionPaintCapacity;
    if (!caption) {
        caption = static_cast<RendererCaption*>(commit_pages(sizeof(RendererCaption)));
        if (!caption || !paint_stream_initialize(&caption->paint, capacity) || !initialize_line(&caption->title_line) ||
            !initialize_line(&caption->tooltip_line)) {
            if (caption) {
                paint_stream_release(&caption->paint);
                pages_release(caption);
            }
            return false;
        }
        caption->paint_capacity = capacity;
        caption->dirty = true;
        renderer->caption = caption;
    }
    // The strip's quads and labels exist only while it shows.
    if (caption->paint_capacity != capacity) {
        paint_stream_release(&caption->paint);
        gpu_release(caption->paint_buffer);
        caption->paint_capacity = paint_stream_initialize(&caption->paint, capacity) ? capacity : 0;
        caption->built = false;
    }
    if (!state.tabs != !caption->tabs) {
        if (state.tabs) {
            caption->tabs = commit_pages<CaptionTabs>();
            if (!caption->tabs || !initialize_line(&caption->tabs->line)) {
                release_tabs(caption);
                return false;
            }
        } else {
            release_tabs(caption);
        }
        caption->built = false;
    }
    // A hidden, moved, relabelled or still fading-in tooltip (the content under it repaints, so each step
    // blends over a clean picture); geometry and theme changes repaint the whole target.
    const UiCaptionBarState& old = caption->state;
    const u32 hit = state.tabs ? static_cast<u32>(state.tabs->hovered.kind) << 8 | state.tabs->hovered.index : 0;
    if (old.tooltip != state.tooltip || old.update != state.update || old.maximized != state.maximized ||
        old.settings != state.settings || old.tooltip_entrance != state.tooltip_entrance || hit != caption->tooltip_hit)
        release_tooltip_pixels(renderer, caption);
    // The tooltip of another tab or button is another text.
    if (hit != caption->tooltip_hit)
        caption->tooltip_line.shaped = false;
    caption->tooltip_hit = hit;
    caption->state = state;
    const u32 bytes = minimum<u32>(title.bytes, kCaptionTitleCapacity);
    if (bytes != caption->title_bytes || !bytes_equal(caption->title, title.data, bytes)) {
        copy_bytes(caption->title, title.data, bytes);
        caption->title_bytes = bytes;
        caption->title_line.shaped = false;
    }
    caption->title_glyph = title_content.glyph;
    caption->title_image = title_content.image;
    return true;
}

bool renderer_set_caption_icon(D3D11Renderer* renderer, const u32* pixels, u32 extent) noexcept {
    auto* caption = renderer->caption;
    // The only caller decodes the icon first (app_icon_decode: 1 to 64 pixels square).
    if (!caption || !renderer->graphics.device)
        return false;
    if (caption->icon_view && caption->icon_extent == extent)
        return true;
    const GpuInitialData data{pixels, extent * 4};
    GpuTexture* texture = nullptr;
    GpuSrv* view = nullptr;
    const bool created =
        gpu_ok(gpu_texture_create(renderer->graphics.device,
                                  {extent, extent, GpuFormat::bgra8, GpuUsage::immutable, gpu_bind_srv}, &data,
                                  &texture)) &&
        gpu_ok(gpu_srv_create(renderer->graphics.device, texture, {GpuViewKind::texture, GpuFormat::bgra8}, &view));
    gpu_release(texture);
    if (!created)
        return false;
    gpu_release(caption->icon_view);
    caption->icon_view = view;
    caption->icon_extent = extent;
    caption->dirty = true;
    caption->built = false;
    return true;
}

bool d3d11_renderer_caption_pending(D3D11Renderer* renderer, const Theme& theme) noexcept {
    auto* caption = renderer->caption;
    if (!renderer->caption_height || !caption)
        return false;
    const u64 stamp = appearance_stamp(*renderer, *caption, theme);
    // A theme change restyles the bar (backdrop, tooltip, every tier): the draw builds it again.
    const bool restyled = caption->built_theme_serial != renderer_theme_serial(theme);
    if (restyled)
        caption->built = false;
    if (stamp != caption->stamp || restyled) {
        caption->stamp = stamp;
        caption->dirty = true;
        const u64 text_key =
            hash64_mix(hash64_mix(hash64_mix(caption_text_seed(*caption), renderer->width), renderer->dpi),
                       hash64_words(kHash64Seed, &theme.scale, sizeof(theme.scale)));
        // A server icon turning resident narrows the text's room too.
        if (text_key != caption->text_key || media_asset_key_valid(caption->title_image)) {
            caption->text_key = text_key;
            caption->title_line.shaped = caption->tooltip_line.shaped = false;
        }
    }
    return caption->dirty || caption->dirty_previous;
}

bool d3d11_renderer_caption_draw(D3D11Renderer* renderer, const Theme& theme) noexcept {
    auto* caption = renderer->caption;
    if (!renderer->caption_height || !caption || !gpu_surface_target(&renderer->graphics.surface))
        return true;
    // The back buffer still holds the bar unless it changed since that buffer
    // was presented (scrims of this frame's content draw included), the
    // content covered its tooltip or an animated backdrop moved under it.
    // The bar's effect continues the content's: it moves whenever the content
    // drew the effect this frame, full or partial present alike.
    const bool animated = (renderer->background_fx.source != BackgroundFxSource::none || renderer->effect.active) &&
                          (renderer->present_full || renderer->background_fx.drawn_count != 0 ||
                           renderer->effect.drawn_count != 0);
    if (!d3d11_renderer_caption_pending(renderer, theme) && !animated &&
        !content_covers_tooltip(*renderer, *caption))
        return true;
    auto* context = renderer->graphics.context;
    auto& pipeline = renderer->pipeline;
    UiCaptionBarLayout layout = caption_layout(*renderer, *caption, theme);
    const float scale = static_cast<float>(renderer->dpi) / 96.0f;
    // A theme change cleared `built` in d3d11_renderer_caption_pending above.
    if (!caption->built || caption->built_key != build_key(*renderer, *caption)) {
        caption->built = false;
        u32 glyph_count = 0, tooltip_glyphs = 0;
        UiRect image{};
        caption->buttons_first_quad = 0;
        caption->scrim_quad = ~0u;
        // The stream culls to its viewport: the band and the content a tooltip
        // hangs into.
        // The title first: its icon's box depends on the shaped text. `stage`
        // names the step that failed in the log.
        u64 stage = 0;
        if (!(++stage, append_tabs(renderer, caption, theme, layout)) ||
            !(++stage, append_title(renderer, caption, &layout, ui_caption_bar_title_color(theme, caption->state),
                                    &glyph_count, &image)) ||
            !(++stage, paint_stream_reset(&caption->paint, layout.width,
                                          layout.height + dips(renderer->height, renderer->dpi))) ||
            !(++stage, ui_caption_bar_paint(&caption->paint, theme, layout, caption->state, scale,
                                            &caption->buttons_first_quad)) ||
            (++stage, caption->paint.rejected) || !(++stage, append_scrim(caption, layout)) ||
            !(++stage, append_tooltip(renderer, caption, theme, layout, glyph_count, &tooltip_glyphs)) ||
            (++stage, caption->paint.count > caption->paint_capacity) ||
            !(++stage, create_buffer(renderer->graphics.device,
                                     static_cast<u32>(sizeof(PaintQuad)) * caption->paint_capacity,
                                     &caption->paint_buffer)) ||
            !(++stage, create_buffer(renderer->graphics.device,
                                     static_cast<u32>(sizeof(GlyphQuad)) * kCaptionGlyphCapacity * 2,
                                     &caption->glyph_buffer)) ||
            !(++stage, upload_paint(renderer, caption, ui_icon_theme_weight(theme))) ||
            !(++stage, upload_icon_quad(renderer, caption, layout)) ||
            !(++stage, upload_image_quad(renderer, caption, image, theme.scale.radius_sm)) ||
            !(++stage, upload_glyphs(renderer, caption, glyph_count + tooltip_glyphs))) {
            log_u64(LogLevel::error, "render", "caption_build_failed", stage);
            return false;
        }
        caption->title_glyphs = glyph_count;
        caption->tooltip_glyphs = tooltip_glyphs;
        // Keyed after the build: its own glyph and icon rasters may evict.
        caption->built_key = build_key(*renderer, *caption);
        caption->built_theme_serial = renderer_theme_serial(theme);
        caption->built = true;
        ++caption->builds;
    }
    const u32 glyph_count = caption->title_glyphs, tooltip_glyphs = caption->tooltip_glyphs;

    // Caption rows: their own viewport and frame transform, then the content's again.
    const GpuRect scissor{0, 0, static_cast<i32>(renderer->width), static_cast<i32>(renderer->caption_height)};
    const auto frame = [&](bool content_space) noexcept {
        return d3d11_draw_pipeline_update_caption(pipeline, context, renderer->width, renderer->caption_height,
                                                  renderer->height, renderer->dpi, content_space);
    };
    const float blend_factor[4]{};
    const u32 paint_stride = sizeof(PaintQuad);
    // The paint pipeline over the shared state (target, topology, rasterizer,
    // blend, frame constants, sampler), which other pipelines here leave bound.
    const auto bind_paint_pipeline = [&]() noexcept {
        GpuBuffer* pixel_constants[2]{pipeline.ui_frame_buffer,
                                      pipeline.background_active ? pipeline.background_buffer : nullptr};
        gpu_set_constants(context, GpuStage::pixel, 0, 2, pixel_constants);
        gpu_set_input_layout(context, pipeline.ui_input_layout);
        gpu_set_vertex_buffer(context, caption->paint_buffer, paint_stride, 0);
        gpu_set_shader(context, pipeline.ui_vertex_shader);
        gpu_set_shader(context, pipeline.ui_pixel_shader);
        GpuSrv* icon_view = renderer->icon_atlas.gpu.texture_view;
        gpu_set_srvs(context, GpuStage::pixel, 0, 1, &icon_view);
    };
    const auto bind_paint = [&]() noexcept {
        gpu_set_render_target(context, gpu_surface_target(&renderer->graphics.surface));
        gpu_set_strip_topology(context);
        gpu_set_raster(context, pipeline.ui_rasterizer_state);
        gpu_set_viewport(context, 0, 0, static_cast<float>(renderer->width), static_cast<float>(renderer->caption_height));
        gpu_set_scissor(context, scissor);
        gpu_set_blend(context, pipeline.ui_blend_state, blend_factor);
        gpu_set_constants(context, GpuStage::vertex, 0, 1, &pipeline.ui_frame_buffer);
        gpu_set_samplers(context, GpuStage::pixel, 0, 1, &pipeline.glyph_sampler);
        bind_paint_pipeline();
    };
    if (!frame(false))
        return false;
    bind_paint();
    // The backdrop canvas first; the content's background effect continues
    // over it in content DIPs, then the bar's own items.
    u32 first = 0;
    if (caption->paint.count && ui_background_canvas_quad(caption->paint.quads[0])) {
        gpu_draw_instanced(context, 4, 1, 0, 0);
        ++renderer->draw_calls_last_frame;
        first = 1;
        const float top = -layout.height;
        const bool package = renderer->effect.active;
        if ((package || renderer->background_fx.source != BackgroundFxSource::none) && frame(true)) {
            // The effect binds its shaders, input, pixel constants, view and blend.
            const UiRect canvas{0, top, layout.width, 0};
            if (package ? d3d11_effect_draw(&renderer->effect, context, canvas, kCaptionEffectCanvas)
                        : d3d11_background_fx_draw(&renderer->background_fx, context, canvas, kCaptionEffectCanvas)) {
                ++renderer->draw_calls_last_frame;
                gpu_set_blend(context, pipeline.ui_blend_state, blend_factor);
                bind_paint_pipeline();
            }
            if (!frame(false))
                return false;
        }
    }
    const u32 bar_end = caption->tooltip_first_quad;
    const bool scrim = caption->scrim_quad < bar_end;
    const u32 buttons = scrim ? caption->buttons_first_quad : bar_end;
    if (buttons > first) {
        gpu_draw_instanced(context, 4, buttons - first, 0, first);
        ++renderer->draw_calls_last_frame;
    }
    // The app icon and a resident server icon: one media quad each.
    const auto draw_media_quad = [&](GpuBuffer* quad, GpuSrv* view) noexcept {
        gpu_set_input_layout(context, pipeline.media_input_layout);
        gpu_set_vertex_buffer(context, quad, sizeof(MediaQuad), 0);
        gpu_set_shader(context, pipeline.media_vertex_shader);
        gpu_set_shader(context, pipeline.media_pixel_shader);
        GpuSrv* media_views[3]{view, nullptr, nullptr};
        gpu_set_srvs(context, GpuStage::pixel, 0, 3, media_views);
        gpu_draw_instanced(context, 4, 1, 0, 0);
        ++renderer->draw_calls_last_frame;
    };
    if (caption->icon_view)
        draw_media_quad(caption->icon_quad, caption->icon_view);
    if (caption->image_drawn && renderer->media_gpu.texture_view)
        draw_media_quad(caption->image_quad, caption->image_view);
    const auto draw_glyphs = [&](GpuBuffer* buffer, const u8* glyph_pages, u32 first_glyph, u32 count) noexcept {
        gpu_set_input_layout(context, pipeline.glyph_input_layout);
        gpu_set_vertex_buffer(context, buffer, sizeof(GlyphQuad), 0);
        gpu_set_shader(context, pipeline.glyph_vertex_shader);
        gpu_set_shader(context, pipeline.glyph_pixel_shader);
        const GpuPagedTexture* color = d3d11_glyph_text_color_surface(renderer->glyph_text);
        const auto bind = [&](u32 page) noexcept {
            GpuSrv* views[2]{gpu_paged_texture_binding_view(renderer->glyph_text.gpu.surface, page),
                             color ? gpu_paged_texture_binding_view(color, page) : nullptr};
            gpu_set_srvs(context, GpuStage::pixel, 0, 2, views);
        };
        // One draw per run of glyphs on one page (one draw on Direct3D 11).
        u32 first = first_glyph, page = kGlyphQuadNoPage;
        for (u32 glyph = first_glyph; kGpuPagedBindings && glyph < first_glyph + count; ++glyph) {
            const u32 glyph_page = glyph_pages[glyph];
            if (glyph_page == kGlyphQuadNoPage)
                continue;
            if (page != kGlyphQuadNoPage && page != glyph_page) {
                bind(page);
                gpu_draw_instanced(context, 4, glyph - first, 0, first);
                ++renderer->draw_calls_last_frame;
                first = glyph;
            }
            page = glyph_page;
        }
        bind(page == kGlyphQuadNoPage ? 0u : page);
        gpu_draw_instanced(context, 4, first_glyph + count - first, 0, first);
        ++renderer->draw_calls_last_frame;
    };
    if (glyph_count)
        draw_glyphs(caption->glyph_buffer, caption->glyph_pages, 0, glyph_count);
    if (caption->tab_glyphs)
        draw_glyphs(caption->tabs->buffer, caption->tabs->glyph_pages, 0, caption->tab_glyphs);
    if (scrim) {
        // The scrim over band, icon, title and items; the window buttons
        // follow undimmed.
        bind_paint_pipeline();
        gpu_draw_instanced(context, 4, 1, 0, caption->scrim_quad);
        if (caption->scrim_quad > buttons)
            gpu_draw_instanced(context, 4, caption->scrim_quad - buttons, 0, buttons);
        renderer->draw_calls_last_frame += 2;
    }
    if (caption->paint.count > bar_end) {
        // The tooltip hangs below the band: caption DIPs over the whole target.
        const u32 target_height = renderer->caption_height + renderer->height;
        const RECT clip{maximum<LONG>(0, caption->tooltip_pixels.left),
                        maximum<LONG>(0, caption->tooltip_pixels.top),
                        minimum<LONG>(static_cast<LONG>(renderer->width), caption->tooltip_pixels.right),
                        minimum<LONG>(static_cast<LONG>(target_height), caption->tooltip_pixels.bottom)};
        if (!d3d11_draw_pipeline_update_caption(pipeline, context, renderer->width, target_height, 0,
                                                renderer->dpi, false))
            return false;
        bind_paint_pipeline();
        gpu_set_viewport(context, 0, 0, static_cast<float>(renderer->width), static_cast<float>(target_height));
        gpu_set_scissor(context, {clip.left, clip.top, clip.right, clip.bottom});
        gpu_draw_instanced(context, 4, caption->paint.count - bar_end, 0, bar_end);
        ++renderer->draw_calls_last_frame;
        if (tooltip_glyphs)
            draw_glyphs(caption->glyph_buffer, caption->glyph_pages, glyph_count, tooltip_glyphs);
    }
    GpuSrv* null_views[3]{};
    gpu_set_srvs(context, GpuStage::pixel, 0, 3, null_views);
    caption->drawn = true;
    ++caption->draws;
    return d3d11_draw_pipeline_update_transform(pipeline, context, renderer->width, renderer->height,
                                                renderer->dpi, renderer->target_origin_y);
}

u32 d3d11_renderer_caption_dirty_rect(const D3D11Renderer& renderer, RECT* rectangle) noexcept {
    if (!renderer.caption || !renderer.caption->drawn || !renderer.caption_height)
        return 0;
    // The band and the tooltip below it, as one rectangle.
    const RECT& tooltip = renderer.caption->tooltip_pixels;
    const LONG bottom = maximum(static_cast<LONG>(renderer.caption_height),
                                minimum(tooltip.bottom, static_cast<LONG>(renderer.caption_height + renderer.height)));
    *rectangle = {0, 0, static_cast<LONG>(renderer.width), bottom};
    return 1;
}

void d3d11_renderer_caption_presented(D3D11Renderer* renderer) noexcept {
    auto* caption = renderer->caption;
    if (!caption || !caption->drawn)
        return;
    caption->dirty_previous = caption->dirty;
    caption->dirty = false;
    caption->drawn = false;
}

void d3d11_renderer_caption_begin_scrim(D3D11Renderer* renderer) noexcept {
    if (renderer->caption)
        reset_value(&renderer->caption->scrim);
}

void d3d11_renderer_caption_note_scrim(D3D11Renderer* renderer, Color color, float opacity) noexcept {
    auto* caption = renderer->caption;
    if (!caption || !(opacity > 0 && opacity <= 1) || !(color.alpha > 0 && color.alpha < 1))
        return;
    // Source over the scrims before it, in straight alpha.
    const float a = color.alpha * opacity;
    Color& s = caption->scrim;
    const float alpha = a + s.alpha * (1 - a);
    const auto mix = [&](float top, float below) noexcept { return (top * a + below * s.alpha * (1 - a)) / alpha; };
    s = {mix(color.red, s.red), mix(color.green, s.green), mix(color.blue, s.blue), alpha};
}

void d3d11_renderer_caption_invalidate(D3D11Renderer* renderer) noexcept {
    if (!renderer->caption)
        return;
    // Both buffers draw the bar, and its tooltip, again.
    renderer->caption->dirty = true;
}

u32 d3d11_renderer_caption_builds(const D3D11Renderer& renderer) noexcept {
    return renderer.caption ? renderer.caption->builds : 0;
}

u32 d3d11_renderer_caption_draws(const D3D11Renderer& renderer) noexcept {
    return renderer.caption ? renderer.caption->draws : 0;
}

// The device was lost: the caption's buffers and textures went with it. The app icon is not kept (the app sets it
// again when the renderer's device generation moves); everything else is rebuilt on the next draw.
void d3d11_renderer_caption_release_device(D3D11Renderer* renderer) noexcept {
    auto* caption = renderer->caption;
    if (!caption)
        return;
    gpu_release(caption->paint_buffer);
    gpu_release(caption->glyph_buffer);
    gpu_release(caption->icon_view);
    gpu_release(caption->icon_quad);
    gpu_release(caption->image_quad);
    if (caption->tabs) {
        gpu_release(caption->tabs->buffer);
        // Its quads point into the lost atlas.
        for (u64& key : caption->tabs->keys)
            key = 0;
    }
    caption->icon_extent = 0;
    caption->image_drawn = false;
    caption->built = false;
    caption->drawn = false;
    caption->dirty = caption->dirty_previous = true;
}

void d3d11_renderer_caption_release(D3D11Renderer* renderer) noexcept {
    auto* caption = renderer->caption;
    if (!caption)
        return;
    d3d11_renderer_caption_release_device(renderer);
    release_tabs(caption);
    shaped_text_reset(&caption->title_line.shape);
    shaped_text_reset(&caption->tooltip_line.shape);
    paint_stream_release(&caption->paint);
    pages_release(caption);
    renderer->caption = nullptr;
}

} // namespace maicord
