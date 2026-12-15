#pragma once
#include "maicord/text/opentype/truetype_outline.hpp"
#include "maicord/text/opentype/cff_outline.hpp"
#include "maicord/text/fonts/axes.hpp"
namespace maicord {
// bitmap (not Windows): a colour bitmap font (CBLC/CBDT, or sbix without COLR) drawn from its images, not outlines; its
// metrics are in outline.truetype.metrics.
#if defined(_WIN32)
enum class FontGeometryKind : u8 { truetype, cff };
#else
enum class FontGeometryKind : u8 { truetype, cff, bitmap };
#endif
struct FontGeometry {
    SfntFace face;
    union Outline {SfntTrueType truetype;CffFont cff;} outline;
    FontAxes axes;
    SfntGvar gvar;
    FontGeometryKind kind;
};
// A bold request on a colour bitmap face (Linux only) has nothing to embolden: the face is drawn and measured as it is,
// as browsers and DirectWrite draw colour emoji in bold text. Every other face kind needs the simulation or refuses it.
#if defined(_WIN32)
constexpr bool font_ignores_bold(const FontGeometry&) noexcept {return false;}
#else
constexpr bool font_ignores_bold(const FontGeometry& font) noexcept {return font.kind==FontGeometryKind::bitmap;}
#endif
struct FontGeometryInstance {
    const FontGeometry* font;
    // Nonnull keeps the normalized fvar coordinates, including paint/layout-only
    // variation. Its SfntGvar payload is empty when outlines have no deltas;
    // only font->gvar.table.data allows calling outline-variation routines.
    const SfntGvarInstance* variation;
};
struct FontGeometryScratch {
    SfntOutlineScratch truetype;
    SfntGvarScratch variation;
    Slice<SfntGvarDelta> deltas;
    TtOutlineContext* instructions=nullptr;
};
// FontGeometry borrows the mapped font bytes, which are read-only. The mapping
// and this object must outlive every instance and every shaping/rendering user.
// Parse once per file face, prepare once per chosen axis instance. Base instances
// are shared by draw styles with equivalent preparation requirements.
SfntStatus font_geometry_open(const SfntFace& face,FontGeometry* output) noexcept;
// Output is normalized one-em raw/varied text contours; no rasterization or
// shaping. Scratch belongs to one active decode and can be reused across
// faces/instances. An optional prepared instruction context in scratch applies
// the implemented bytecode operations; the instance alone does not guarantee
// instruction/context compatibility. Optional oblique simulation transforms
// design geometry before emission; GlyphOutline bounds describe the
// transformed ink.
// Bold is supported for static TrueType text outlines, before oblique; it needs
// prepared instructions when the font's prep policy affects widening. CFF and
// CFF2 bold (cff_bold) applies after oblique, at any instance. Variable
// TrueType bold remains unsupported.
SfntStatus font_geometry_outline(const FontGeometryInstance& instance,u16 glyph,
    FontGeometryScratch* scratch,GlyphOutline* output,u32 work_limit=1000000,
    bool oblique=false,bool bold=false) noexcept;
static_assert(sizeof(FontGeometryInstance)==16);
} // namespace maicord
