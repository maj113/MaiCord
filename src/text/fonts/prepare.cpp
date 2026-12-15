#include "maicord/text/fonts/prepare.hpp"
#include "maicord/core/arena.hpp"
#include "maicord/core/memory.hpp"
namespace maicord {namespace {
// Every caller passes alignof, a power of two: the bump needs no test. A failed bump gives an empty slice, so no
// consumer sees a count without data.
void* take_data(Arena& a,u32 n,usize size,usize align) noexcept {return n?arena_allocate(&a,size*n,align):nullptr;}
template<class T> Slice<T> take(Arena& a,u32 n) noexcept {T* const data=static_cast<T*>(take_data(a,n,sizeof(T),alignof(T)));return {data,data?n:0};}
NativeFontResult failure(SfntStatus s) noexcept {return {NativeFontError::font,s,0};}
}
NativeFontResult native_font_prepare(NativeFontSession* session,NativeFontHandle face,ConstSlice<FontAxisSetting> settings,u32 simulations,bool outline_instructions,Arena* scratch,NativeFontInstanceHandle* output,bool* oblique,bool* bold) noexcept {
    reset_value(output);
    const auto* selected=native_font_get(*native_font_session_fonts(session),face);if(!selected)return {NativeFontError::invalid_input,SfntStatus::invalid_input,0};
    const auto& font=selected->geometry;const bool plain_bold=font_ignores_bold(font);
    if((simulations&1)&&font.kind==FontGeometryKind::truetype&&font.gvar.table.data)return failure(SfntStatus::unsupported);
    bool instructions=false;TtOutlineRequirements requirements{};
    if(outline_instructions&&font.kind==FontGeometryKind::truetype){SfntStatus status=SfntStatus::ok;
        // Bold prep policy affects widening even when glyphs have no bytecode.
        if(simulations&1){ConstSlice<u8> prep{};status=sfnt_table(font.face,sfnt_tag('p','r','e','p'),&prep);if(status!=SfntStatus::ok&&status!=SfntStatus::missing_table)return failure(status);if(prep.count)instructions=true;}
        if(!instructions){status=sfnt_truetype_has_instructions(font.outline.truetype,&instructions);if(status!=SfntStatus::ok)return failure(status);}
        if(instructions){status=tt_outline_requirements(font.face,&requirements);if(status!=SfntStatus::ok)return failure(status);}}
    NativeFontPrepareScratch prepare{take<AxisSegmentMap>(*scratch,font.axes.axis_count),take<double>(*scratch,font.axes.axis_count),
        take<i32>(*scratch,instructions?maximum<u32>(64,requirements.stack):0),take<TtCallFrame>(*scratch,instructions?64:0)};
    const auto result=native_font_session_instance(session,face,settings,instructions,prepare,output);
    if(result.ok()){*oblique=(simulations&2)!=0;*bold=(simulations&1)!=0&&!plain_bold;}return result;
}
}
