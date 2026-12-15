#include "maicord/text/opentype/tt_outline.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/text/fonts/geometry.hpp"
#include "sfnt_read.hpp"
namespace maicord {namespace {
using namespace sfnt_read;
inline bool charge(u32* work,u64 cost) noexcept {if(cost>*work)return false;*work-=static_cast<u32>(cost);return true;}
template<class T> bool room(const Slice<T>& array,u32 count) noexcept {return array.count>=count && (!count || array.data);}
SfntStatus optional(const SfntFace& f,u32 tag,ConstSlice<u8>* bytes) noexcept {const auto s=sfnt_table(f,tag,bytes);return s==SfntStatus::missing_table?SfntStatus::ok:s;}
// A float times 64 only moves its exponent: the product is exact without double precision.
inline bool fixed(float value,i32* out) noexcept {const float v=value*64.0f;if(!(v>=-2147483648.0f && v<2147483648.0f))return false;*out=static_cast<i32>(v);return static_cast<float>(*out)==v;}
inline TtGraphicsState glyph_state(TtGraphicsState state) noexcept {
    const u32 control=state.instruction_control;if(control&2)reset_value(&state);state.instruction_control=control;
    state.projection_x=state.freedom_x=state.dual_x=16384;state.projection_y=state.freedom_y=state.dual_y=0;
    state.rp[0]=state.rp[1]=state.rp[2]=0;state.zp[0]=state.zp[1]=state.zp[2]=1;state.loop=1;return state;
}
// maxp and cvt declare the sizes of the instruction machine's arrays.
SfntStatus declared_sizes(const SfntFace& face,ConstSlice<u8>* maxp,ConstSlice<u8>* cvt) noexcept {
    auto status=sfnt_table(face,sfnt_tag('m','a','x','p'),maxp);if(status!=SfntStatus::ok)return status;
    status=optional(face,sfnt_tag('c','v','t',' '),cvt);if(status!=SfntStatus::ok)return status;
    if(maxp->count<32)return SfntStatus::truncated;
    return byte_load_be32(maxp->data)!=0x10000 || cvt->count%2?SfntStatus::malformed:SfntStatus::ok;
}
}
__attribute__((minsize))
SfntStatus tt_outline_requirements(const SfntFace& face,TtOutlineRequirements* output) noexcept {
    reset_value(output);ConstSlice<u8> maxp{},cvt{};
    const auto status=declared_sizes(face,&maxp,&cvt);if(status!=SfntStatus::ok)return status;
    *output={byte_load_be16(maxp.data+24),byte_load_be16(maxp.data+18),cvt.count/2,byte_load_be16(maxp.data+20),byte_load_be16(maxp.data+16)};return SfntStatus::ok;
}
__attribute__((minsize))
SfntStatus tt_outline_prepare(const FontGeometryInstance& instance,TtInterpreter* buffers,TtOutlineInstance* output,TtExecution* execution,u32 work,u32* used) noexcept {
    WorkReport report{work,work,used};
    reset_value(output);reset_value(execution);TtOutlineInstance result{};
    auto& s=*buffers;
    const auto& geometry=*instance.font;if(!geometry.face.file.data)return SfntStatus::invalid_input;
    if(geometry.kind!=FontGeometryKind::truetype)return SfntStatus::unsupported;
    const auto& face=geometry.face;result.font=geometry.outline.truetype;auto status=SfntStatus::ok;
    ConstSlice<u8> maxp{},cvt{},fpgm{},prep{},os2{},vertical{},cvar{};
    if((status=declared_sizes(face,&maxp,&cvt))!=SfntStatus::ok ||
       (status=optional(face,sfnt_tag('f','p','g','m'),&fpgm))!=SfntStatus::ok || (status=optional(face,sfnt_tag('p','r','e','p'),&prep))!=SfntStatus::ok ||
       (status=optional(face,sfnt_tag('v','m','t','x'),&vertical))!=SfntStatus::ok || (status=optional(face,sfnt_tag('c','v','a','r'),&cvar))!=SfntStatus::ok || (status=sfnt_table(face,sfnt_tag('O','S','/','2'),&os2))!=SfntStatus::ok)return status;
    if(os2.count<74)return SfntStatus::truncated;
    const u32 twilight=byte_load_be16(maxp.data+16),storage=byte_load_be16(maxp.data+18),functions=byte_load_be16(maxp.data+20),stack=byte_load_be16(maxp.data+24),values=cvt.count/2;
    if(!room(s.stack,stack)||!room(s.storage,storage)||!room(s.cvt,values)||!room(s.functions,functions)||!room(s.twilight,twilight))return SfntStatus::output_too_small;
    if(!charge(&work,static_cast<u64>(storage)+values+functions+twilight))return SfntStatus::resource_limit;
    // Some required fonts declare zero stack while prep sets scan controls.
    // Use the bounded caller-provided preparation stack; glyph execution still
    // uses the declared capacity stored in the prepared instance below.
    s.storage.count=storage;s.cvt.count=values;s.functions.count=functions;s.twilight.count=twilight;reset_value(&s.glyph);reset_value(&s.contour_ends);s.units_per_em=result.font.metrics.units_per_em;reset_value(&s.graphics);s.stack_count=0;
    s.coordinates=result.coordinates=instance.variation?instance.variation->coordinates:ConstSlice<double>{};
    // The arrays stay in locals: without strict aliasing, each store through a member would reload its pointer.
    i32* const cvt_values=s.cvt.data;for(u32 i=0;i<values;++i)cvt_values[i]=static_cast<i16>(byte_load_be16(cvt.data+i*2))*64;
    clear_bytes(s.storage.data,storage*static_cast<u32>(sizeof(i32)));clear_bytes(s.functions.data,functions*static_cast<u32>(sizeof(TtFunction)));clear_bytes(s.twilight.data,twilight*static_cast<u32>(sizeof(TtPoint)));
    status=tt_execute(&s,fpgm,TtPhase::font,execution,work);work-=execution->operations;if(status!=SfntStatus::ok)return status;
    reset_value(&s.graphics);s.stack_count=0;clear_bytes(s.twilight.data,twilight*static_cast<u32>(sizeof(TtPoint)));
    status=tt_execute(&s,prep,TtPhase::prep,execution,work);work-=execution->operations;
    // Windows disables glyph programs after prep calls an undefined function
    // (including Mongolian Baiti's absent fpgm), which differs from an absent but
    // unused font program. The partial graphics state is discarded; unsupported
    // opcodes and exhausted resources stay errors, so missing engine support
    // cannot select raw outlines.
    if(status==SfntStatus::malformed&&execution->missing_function){reset_value(&s.graphics);s.graphics.instruction_control=1;result.prep_recovered_missing_function=true;}
    else if(status!=SfntStatus::ok)return status;
    // A variable font draws its varied outlines unhinted when its glyph programs stay on: they would need the cvar
    // deltas and the varied phantom points, which DirectWrite applies by instancing the font. Every variable font in the
    // Windows set (Bahnschrift, Cascadia Code and Mono, Segoe UI Variable, Sitka) turns them off in prep at this size,
    // and its outlines then match DirectWrite's. Prep itself runs on the CVT without the cvar deltas.
    if((result.font.gvar.data||cvar.data) && !(s.graphics.instruction_control&1))s.graphics.instruction_control|=1;
    if(vertical.data && !(s.graphics.instruction_control&1)){
        result.reject_glyph_programs=true;s.graphics.instruction_control|=1;
    }
    result.cvt=s.cvt;result.storage=s.storage;result.functions=s.functions;result.twilight=s.twilight;result.graphics=s.graphics;result.stack_capacity=static_cast<u16>(stack);
    result.ascender=static_cast<i16>(byte_load_be16(os2.data+68));result.descender=static_cast<i16>(byte_load_be16(os2.data+70));*output=result;return SfntStatus::ok;
}
SfntStatus tt_outline_begin(TtOutlineContext* context,u32* work) noexcept {
    reset_value(&context->execution);const auto& instance=*context->instance;auto& s=context->scratch;
    if(instance.graphics.instruction_control&1)return SfntStatus::ok;
    if(!charge(work,static_cast<u64>(instance.storage.count)+instance.cvt.count+instance.twilight.count))return SfntStatus::resource_limit;
    copy_bytes(s.storage.data,instance.storage.data,instance.storage.count*sizeof(i32));copy_bytes(s.cvt.data,instance.cvt.data,instance.cvt.count*sizeof(i32));copy_bytes(s.twilight.data,instance.twilight.data,instance.twilight.count*sizeof(TtPoint));return SfntStatus::ok;
}
SfntStatus tt_outline_apply(TtOutlineContext* context,u16 glyph,ConstSlice<u8> program,Slice<SfntOutlinePoint> points,ConstSlice<u32> contours,u32 point_origin,float* origin,float vertical_offset,u32* work) noexcept {
    // Only the glyph decoder calls this, after tt_outline_begin.
    if(!program.count)return SfntStatus::ok;const auto& instance=*context->instance;
    if(instance.reject_glyph_programs)return SfntStatus::unsupported;
    if(instance.graphics.instruction_control&1)return SfntStatus::ok;auto s=context->scratch;
    if(points.count>0xfffffffb || !room(s.glyph,points.count+4)||!room(context->contour_ends,contours.count))return SfntStatus::output_too_small;
    if(!charge(work,static_cast<u64>(points.count)*2+contours.count+4))return SfntStatus::resource_limit;
    s.glyph.count=points.count+4;s.cvt.count=instance.cvt.count;s.storage.count=instance.storage.count;s.twilight.count=instance.twilight.count;s.functions=instance.functions;s.stack.count=instance.stack_capacity;s.stack_count=0;s.units_per_em=instance.font.metrics.units_per_em;s.graphics=glyph_state(instance.graphics);s.coordinates=instance.coordinates;
    // The arrays stay in locals: without strict aliasing, each store through a slice would reload its pointer.
    TtPoint* const zone=s.glyph.data;SfntOutlinePoint* const outline=points.data;u32* const ends=context->contour_ends.data;
    for(u32 i=0;i<points.count;++i){i32 x=0,y=0;if(!fixed(outline[i].x,&x)||!fixed(outline[i].y,&y))return SfntStatus::unsupported;zone[i]={x,y,x,y,0};}
    // The decoder's contour ends are absolute and lie inside [point_origin, point_origin+points.count).
    for(u32 i=0;i<contours.count;++i)ends[i]=contours[i]-point_origin;
    s.contour_ends={ends,contours.count};SfntGlyphMetrics metrics{};auto status=sfnt_horizontal_metrics(instance.font.metrics,glyph,&metrics);if(status!=SfntStatus::ok)return status;
    i32 left=0;if(!fixed(-*origin,&left))return SfntStatus::unsupported;const i64 right=static_cast<i64>(left)+metrics.advance*64,center=static_cast<i64>(left)+(metrics.advance/2)*64;
    if(right>2147483647 || center>2147483647)return SfntStatus::malformed;
    s.glyph[points.count]={left,0,left,0,0};s.glyph[points.count+1]={static_cast<i32>(right),0,static_cast<i32>(right),0,0};
    for(u32 i=0;i<2;++i){i32 y=0;if(!fixed((i?instance.descender:instance.ascender)-vertical_offset,&y))return SfntStatus::unsupported;s.glyph[points.count+2+i]={static_cast<i32>(center),y,static_cast<i32>(center),y,0};}
    status=tt_execute(&s,program,TtPhase::glyph,&context->execution,*work);*work-=context->execution.operations;if(status!=SfntStatus::ok)return status;
    for(u32 i=0;i<points.count;++i){outline[i].x=zone[i].x/64.f;outline[i].y=zone[i].y/64.f;}
    *origin=-(s.glyph[points.count].x/64.f);return SfntStatus::ok;
}
} // namespace maicord
