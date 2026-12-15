#pragma once
// Argument-checked wrappers over the engine's validated internal entry points,
// kept out of the shipped library: only the test programs call them.
#include "maicord/core/memory.hpp"
#include "maicord/text/unicode/bidi.hpp"
#include "maicord/text/opentype/context.hpp"
#include "maicord/text/fonts/geometry.hpp"
#include "maicord/text/opentype/gpos.hpp"
#include "maicord/text/opentype/gpos_execute.hpp"
#include "maicord/text/opentype/gsub.hpp"
#include "../../src/text/opentype/context_lookups.hpp"
#include "../../src/text/opentype/gpos_validated.hpp"
#include "../../src/text/opentype/gsub_validated.hpp"
#include "../../src/text/opentype/sfnt_read.hpp"

namespace maicord {
inline SfntGlyphView sfnt_glyph_view(ConstSlice<SfntGsubGlyph> glyphs) noexcept {return {glyphs.data,nullptr,glyphs.count,0,sizeof(SfntGsubGlyph)};}

// UAX #9 classes of scalars as working cells.
inline void unicode_bidi_classify(ConstSlice<u32> scalars,Slice<UnicodeBidiCell> cells) noexcept {
    for(u32 i=0;i<scalars.count;++i) {
        const auto type=unicode_properties(scalars[i])->bidi_class();cells[i]={scalars[i],~0u,~0u,type,type,0,0};
    }
}

// Flags are supplied by the shaping layer, not inferred from Unicode or GDEF.
// The first glyph must begin a cluster. Storage must not overlap other inputs.
inline SfntStatus sfnt_position_initialize(ConstSlice<double> advances,ConstSlice<u8> flags,Slice<SfntPosition> output,u64 work=1000000) noexcept {
    if(advances.count!=flags.count || (advances.count && (!advances.data || !flags.data)))return SfntStatus::invalid_input;if(output.count<advances.count)return SfntStatus::output_too_small;
    if(advances.count && !output.data)return SfntStatus::invalid_input;if(advances.count>work)return SfntStatus::resource_limit;
    for(u32 i=0;i<advances.count;++i)if(!is_finite(advances.data[i]) || (flags.data[i]&~3u) || (!i && !(flags.data[i]&sfnt_position_cluster_start)))return SfntStatus::invalid_input;
    for(u32 i=0;i<advances.count;++i){const bool zero=(flags.data[i]&sfnt_position_zero_advance)!=0;output.data[i]=sfnt_position_nominal(advances.data[i],zero);}return SfntStatus::ok;
}

// Instances without fvar axes need no variation storage and ignore axis settings.
// Maps are temporary preparation scratch. Coordinates, scalars and the variation
// object must stay unchanged for the resulting instance.
struct FontGeometryInstanceStorage {
    Slice<AxisSegmentMap> maps;
    Slice<double> coordinates,shared_scalars;
    SfntGvarInstance* variation;
};
inline SfntStatus font_geometry_instance(const FontGeometry& font,ConstSlice<FontAxisSetting> settings,
    FontGeometryInstanceStorage storage,FontGeometryInstance* output,u32 work=1000000,u32* used=nullptr) noexcept {
    const sfnt_read::WorkReport report{work,work,used};
    if(!output)return SfntStatus::invalid_input;reset_value(output);if(!font.face.file.data || (settings.count && !settings.data))return SfntStatus::invalid_input;
    if(!font.axes.axis_count){*output={&font,nullptr};return SfntStatus::ok;}
    if(!storage.variation)return SfntStatus::output_too_small;reset_value(&(*storage.variation));
    FontAxisMappings mappings{};u32 child=0;auto s=font_axis_mappings_open(font.face,font.axes.axis_count,storage.maps,&mappings,work,&child);work-=child;if(s!=SfntStatus::ok)return s;
    s=font_axis_coordinates(font.axes,mappings,settings,storage.coordinates,work,&child);work-=child;if(s!=SfntStatus::ok)return s;
    if(font.gvar.table.data){s=sfnt_gvar_instance_prepare(font.gvar,{storage.coordinates.data,font.axes.axis_count},storage.shared_scalars,storage.variation,work,&child);work-=child;if(s!=SfntStatus::ok)return s;}
    else *storage.variation={{},{storage.coordinates.data,font.axes.axis_count},{}};
    *output={&font,storage.variation};return SfntStatus::ok;
}
}
