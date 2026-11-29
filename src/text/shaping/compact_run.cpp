#include "compact_run.hpp"
#include "maicord/text/opentype/gpos_execute.hpp"
#include "maicord/core/memory.hpp"
namespace maicord {
SfntStatus script_run_begin(const Utf8View& text,const SfntShapeStorage& storage,const SfntShapeLimits& limits,float spacing) noexcept {
    if((text.bytes&&!text.data)||(storage.components.count&&!storage.components.data))return SfntStatus::invalid_input;
    if(!sfnt_trailing_spacing_valid(spacing))return SfntStatus::invalid_input;
    return text.bytes>limits.stage_work?SfntStatus::resource_limit:SfntStatus::ok;
}
SfntStatus script_run_finish(SfntStatus status,const SfntShapeStorage& storage,SfntShapeRunResult* result,const SfntShapeLimits& limits,float spacing,bool rtl) noexcept {
    if(status!=SfntStatus::ok||!spacing)return status;
    status=sfnt_trailing_spacing({storage.placements.data,result->glyph_count},{storage.flags.data,result->glyph_count},spacing,limits.stage_work,rtl);
    if(status!=SfntStatus::ok)result->glyph_count=result->source_units=result->target_count=0;
    return status;
}
SfntStatus compact_publish(const NativeAsciiStorage& storage,u32 glyphs,u32 units,u64 operations,NativeAsciiResult* result) noexcept {
    if(glyphs>storage.glyphs.count||glyphs>storage.placements.count)return SfntStatus::output_too_small;
    if(storage.character_glyphs.data!=storage.shaping.character_glyphs.data)
        copy_bytes(storage.character_glyphs.data,storage.shaping.character_glyphs.data,static_cast<usize>(units)*sizeof(u32));
    if(storage.placements.data!=storage.shaping.placements.data)
        copy_bytes(storage.placements.data,storage.shaping.placements.data,static_cast<usize>(glyphs)*sizeof(SfntPlacement));
    for(u32 i=0;i<glyphs;++i)storage.glyphs[i]=storage.shaping.glyphs[i].glyph.glyph;
    *result={glyphs,units,0,operations};return SfntStatus::ok;
}
SfntStatus compact_shape_result(const NativeAsciiStorage& storage,const SfntShapeRunResult& shaped,NativeAsciiResult* result) noexcept {
    // compact_run_begin already validated and cleared the result and borrowed views.
    if(shaped.glyph_count>storage.glyphs.count||shaped.glyph_count>storage.placements.count||shaped.source_units>storage.character_glyphs.count)
        return SfntStatus::output_too_small;
    for(u32 i=0;i<shaped.glyph_count;++i)if(!storage.shaping.glyphs[i].glyph.glyph)return SfntStatus::unsupported_sequence;
    return compact_publish(storage,shaped.glyph_count,shaped.source_units,shaped.lookup_operations,result);
}
SfntStatus compact_run_begin(const NativeAsciiStorage& storage,NativeAsciiResult* result) noexcept {
    reset_value(result);
    if((storage.glyphs.count&&!storage.glyphs.data)||(storage.placements.count&&!storage.placements.data)||
        (storage.character_glyphs.count&&!storage.character_glyphs.data))return SfntStatus::invalid_input;
    return SfntStatus::ok;
}
}
