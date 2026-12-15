#pragma once

#include "maicord/core/win32_types.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/render/text/glyph_quad.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/shell/caption_bar.hpp"
#include "maicord/ui/shell/tab_strip.hpp"
#include "maicord/ui/text/text.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/widgets/spinner.hpp"

// The state of the window caption pass (renderer_caption.cpp), here for the tests that read what it kept.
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
    u32 title_glyphs, tooltip_glyphs, tab_glyphs;
    bool built;
    // Appearance changed since the last Present, and before it (the other
    // back buffer still shows the older caption).
    bool dirty;
    bool dirty_previous;
    bool drawn;
};

} // namespace maicord
