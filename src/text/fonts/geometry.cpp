#include "maicord/text/fonts/geometry.hpp"
#include "maicord/core/memory.hpp"
namespace maicord {
__attribute__((minsize)) SfntStatus font_geometry_open(const SfntFace& face,FontGeometry* output) noexcept {
    reset_value(output);auto& font=*output;font.face=face;
    const bool cff=face.version==sfnt_tag('O','T','T','O');font.kind=cff?FontGeometryKind::cff:FontGeometryKind::truetype;
    auto status=cff?cff_open(face,&font.outline.cff):sfnt_truetype_open(face,&font.outline.truetype);
#if !defined(_WIN32)
    // A colour bitmap font has no outlines that draw it: CBLC/CBDT (Noto Color Emoji on Debian, Ubuntu and nixpkgs)
    // comes without glyf, and sbix (Noto Color Emoji in recent Android system images) with a glyf of placeholder boxes,
    // which would draw as solid rectangles in the text colour. Its cmap, layout tables and horizontal metrics are
    // everything the text engine reads of it, and bitmap_color.hpp the images. A COLR font keeps its outlines: its paints
    // draw them.
    if(!cff&&(status==SfntStatus::ok||status==SfntStatus::missing_table)){ConstSlice<u8> locations{},data{},sbix{},colr{};
        if((sfnt_table(face,sfnt_tag('s','b','i','x'),&sbix)==SfntStatus::ok&&sfnt_table(face,sfnt_tag('C','O','L','R'),&colr)!=SfntStatus::ok)||(status==SfntStatus::missing_table&&
            sfnt_table(face,sfnt_tag('C','B','L','C'),&locations)==SfntStatus::ok&&sfnt_table(face,sfnt_tag('C','B','D','T'),&data)==SfntStatus::ok)){
            reset_value(&font.outline.truetype);font.kind=FontGeometryKind::bitmap;status=sfnt_horizontal_metrics_open(face,&font.outline.truetype.metrics);}}
#endif
    // Paint/layout variation axes exist independently of outline deltas.
    if(status==SfntStatus::ok)status=font_axes_open(face,&font.axes);
    if(status==SfntStatus::ok&&!cff&&font.outline.truetype.gvar.data)
        status=sfnt_gvar_open(font.outline.truetype.gvar,font.axes.axis_count,font.outline.truetype.metrics.glyph_count,&font.gvar);
    if(status!=SfntStatus::ok)reset_value(output);
    return status;
}
namespace {
// A bold CFF or CFF2 glyph: the regular outline, then the bold simulation. Kept out of the regular path.
__declspec(noinline) SfntStatus cff_bold_outline(const FontGeometryInstance& instance,u16 glyph,GlyphOutline* output,u32 work,bool oblique) noexcept {
    const auto status=font_geometry_outline(instance,glyph,nullptr,output,work,oblique);
    if(status==SfntStatus::ok)cff_bold(output);
    return status;
}
}
SfntStatus font_geometry_outline(const FontGeometryInstance& instance,u16 glyph,
    FontGeometryScratch* scratch,GlyphOutline* output,u32 work,bool oblique,bool bold) noexcept {
    const auto& font=*instance.font;
#if !defined(_WIN32)
    if(font.kind==FontGeometryKind::bitmap){glyph_outline_reset(output);return SfntStatus::unsupported;}
#endif
    if(bold&&font.kind==FontGeometryKind::cff)return cff_bold_outline(instance,glyph,output,work,oblique);
#if !defined(_WIN32)
    // A CFF2 glyph blends its deltas at the instance's coordinates.
    if(font.kind==FontGeometryKind::cff&&font.outline.cff.cff2)
        return cff2_outline(font.outline.cff,glyph,output,instance.variation?instance.variation->coordinates:ConstSlice<double>{},work,oblique);
#endif
    if(font.kind==FontGeometryKind::cff)return cff_outline(font.outline.cff,glyph,output,work,oblique);
    scratch->truetype.work_limit=work;
    SfntOutlineVariation variation{instance.variation,scratch->variation,scratch->deltas};
    return sfnt_truetype_outline(font.outline.truetype,glyph,&scratch->truetype,output,SfntOutlineMode::text,font.gvar.table.data?&variation:nullptr,scratch->instructions,oblique,bold);
}
} // namespace maicord
