#include "maicord/text/opentype/metric_variations.hpp"
#include "maicord/text/fonts/axes.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"
namespace maicord {namespace {
#include "../../generated/metric_variations_fixture.inc"
void print(Utf8View s) noexcept {DWORD n=0;WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),s.data,s.bytes,&n,nullptr);}
void number(i64 value) noexcept {if(value<0){print(utf8_literal("-"));value=-value;}u64 v=static_cast<u64>(value);char s[32];u32 n=0;do{s[n++]=static_cast<char>('0'+v%10);v/=10;}while(v);for(u32 i=0;i<n/2;++i){const char c=s[i];s[i]=s[n-i-1];s[n-i-1]=c;}print({s,n});}
struct Reader {ConstSlice<u8> bytes;u32 at=0;bool word(u32* v) noexcept {if(bytes.count-at<4)return false;*v=byte_load_le32(bytes.data+at);at+=4;return true;}bool take(u32 n,ConstSlice<u8>* v) noexcept {if(n>bytes.count-at)return false;*v={bytes.data+at,n};at+=n;return true;}};
u64 fonts=0,cases=0,advances_checked=0,decorations_checked=0;
double hscalars[32767],mscalars[32767];u16 advances[65536];i32 decorations[4];
bool fail(u32 font,u32 code) noexcept {print(utf8_literal("FAIL font="));number(font);print(utf8_literal(" code="));number(code);print(utf8_literal("\n"));return false;}
// QA boundary corresponding to Windows design-unit fields. Production layout
// integration still decides when to use these integer fields versus raw deltas.
i32 nearest(double value) noexcept {const double shifted=value+.5;const i32 i=static_cast<i32>(shifted);return i-(i>shifted?1:0);}
bool resolve(const SfntFace& face,u32 weight,u32* glyph_count) noexcept {
    FontAxes axes{};FontAxisMappings mappings{};AxisSegmentMap maps[16];double coordinates[16];SfntHorizontalMetrics metrics{};ConstSlice<u8> htable{},mtable{},post{},os2{};SfntHvar hvar{};SfntMvar mvar{};
    if(font_axes_open(face,&axes)!=SfntStatus::ok || axes.axis_count>16 || font_axis_mappings_open(face,axes.axis_count,{maps,16},&mappings)!=SfntStatus::ok)return false;
    const FontAxisSetting setting{sfnt_tag('w','g','h','t'),static_cast<double>(weight)};
    if(font_axis_coordinates(axes,mappings,{&setting,1},{coordinates,16})!=SfntStatus::ok || sfnt_horizontal_metrics_open(face,&metrics)!=SfntStatus::ok || sfnt_table(face,sfnt_tag('H','V','A','R'),&htable)!=SfntStatus::ok || sfnt_hvar_open(htable,&hvar)!=SfntStatus::ok || sfnt_table(face,sfnt_tag('M','V','A','R'),&mtable)!=SfntStatus::ok || sfnt_mvar_open(mtable,&mvar)!=SfntStatus::ok)return false;
    VariationInstance hi{},mi{};
    if(variation_instance_prepare(hvar.store,{coordinates,axes.axis_count},{hscalars,32767},&hi)!=SfntStatus::ok)return false;
    if(mvar.record_count && variation_instance_prepare(mvar.store,{coordinates,axes.axis_count},{mscalars,32767},&mi)!=SfntStatus::ok)return false;
    *glyph_count=metrics.glyph_count;
    for(u32 i=0;i<metrics.glyph_count;++i)if(sfnt_hvar_design_advance(hvar,hi.scalars,metrics,static_cast<u16>(i),advances+i)!=SfntStatus::ok)return false;
    if(sfnt_table(face,sfnt_tag('p','o','s','t'),&post)!=SfntStatus::ok || post.count<12 || sfnt_table(face,sfnt_tag('O','S','/','2'),&os2)!=SfntStatus::ok || os2.count<30)return false;
    const i16 base[]{static_cast<i16>(byte_load_be16(post.data+8)),static_cast<i16>(byte_load_be16(post.data+10)),static_cast<i16>(byte_load_be16(os2.data+28)),static_cast<i16>(byte_load_be16(os2.data+26))};
    constexpr u32 tags[]{sfnt_tag('u','n','d','o'),sfnt_tag('u','n','d','s'),sfnt_tag('s','t','r','o'),sfnt_tag('s','t','r','s')};
    for(u32 i=0;i<4;++i){double delta=0;if(sfnt_mvar_delta(mvar,mi.scalars,tags[i],&delta)!=SfntStatus::ok || !(delta>=-2147000000 && delta<=2147000000))return false;const i32 value=nearest(base[i]+delta);decorations[i]=(i&1)?static_cast<u16>(value):static_cast<i16>(value);}
    return true;
}
bool corpus() noexcept {
    Reader r{{metric_variations_fixture,sizeof(metric_variations_fixture)},8};u32 count=0;if(!bytes_equal(r.bytes.data,"MCVMET1\0",8) || !r.word(&count))return false;
    for(u32 f=0;f<count;++f){u32 size=0,n=0;ConstSlice<u8> data{};SfntFace face{};if(!r.word(&size)||!r.word(&n)||!r.take(size,&data)||sfnt_open(data,0,&face)!=SfntStatus::ok)return fail(f,1);++fonts;
        for(u32 c=0;c<n;++c){u32 weight=0,glyphs=0,actual=0;if(!r.word(&weight)||!r.word(&glyphs)||!resolve(face,weight,&actual)||actual!=glyphs)return fail(f,3);
            for(u32 i=0;i<4;++i){u32 expected=0;if(!r.word(&expected)||static_cast<i32>(expected)!=decorations[i])return fail(f,10+i);++decorations_checked;}
            for(u32 i=0;i<glyphs;++i){u32 expected=0;if(!r.word(&expected)||expected!=advances[i])return fail(f,100+i);++advances_checked;}++cases;}
    }return r.at==r.bytes.count;
}
int run() noexcept {
    const bool ok=corpus();print(utf8_literal("fonts="));number(fonts);print(utf8_literal("\ncases="));number(cases);print(utf8_literal("\nadvances="));number(advances_checked);print(utf8_literal("\ndecorations="));number(decorations_checked);print(ok?utf8_literal("\nPASS native metric variations\n"):utf8_literal("\nFAIL native metric variations\n"));return ok?0:1;}
}}
MAICORD_TEST_ENTRY(maicord_metric_variations_entry) {::maicord::test_process_exit(static_cast<UINT>(maicord::run()));}
