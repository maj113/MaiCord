#include "../../support/gsub_program_fixture.hpp"
#include "../../support/text_seams.hpp"
#include "maicord/core/byte_order.hpp"
#include "../../support/text_test_support.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"
namespace maicord {namespace {
#include "../../generated/gsub_execute_fixture.inc"
struct Reader {ConstSlice<u8> data;u32 at=0;
    bool word(u32* v) noexcept {if(at>data.count || data.count-at<4)return false;*v=byte_load_le32(data.data+at);at+=4;return true;}
    bool take(u32 n,ConstSlice<u8>* v) noexcept {if(at>data.count || n>data.count-at)return false;*v={data.data+at,n};at+=n;return true;}
};
SfntGsubExecutableLookup lookups[128]{};SfntGsubExecutableSubtable subtables[1024];SfntCoverage coverages[1024];SfntClassDef classes[128];
SfntGsubExecutionFrame frames[32];u32 positions[1024],rebased[1024],consumed[256];SfntComponentGlyph replacements[256];GsubRecords<1024> records;
u64 queries=0,checked=0,edits=0,windows_differences=0,budget_checks=0,shared_certificates=0;u32 failures=0;
SfntGsubExecutionScratch scratch() noexcept {return {{frames,32},{positions,1024},{rebased,1024},{consumed,256},{reinterpret_cast<u8*>(replacements),sizeof(replacements)}};}
GsubProgramStorage storage() noexcept {return {{lookups,128},{subtables,1024},{coverages,1024},{classes,128}};}
#include "gsub_direct_units.inc"
bool corpus(ConstSlice<u8> bytes) noexcept {
    if(bytes.count<12 || !bytes_equal(bytes.data,"MCGEX02\0",8))return false;Reader r{bytes,8};u32 cases=0;if(!r.word(&cases) || !cases || cases>100000)return false;
    for(u32 c=0;c<cases;++c){u32 limit=0,gs=0,gd=0,n=0,start=0,end=0,index=0,alt=0,expected_count=0,kind=0,windows_count=0;ConstSlice<u8> gsub{},gdef{},input{},expected{},windows{};
        if(!r.word(&limit)||!r.word(&gs)||!r.word(&gd)||!r.word(&n)||!r.word(&start)||!r.word(&end)||!r.word(&index)||!r.word(&alt)||!r.word(&expected_count)||!r.word(&kind)||!r.word(&windows_count)||!limit||limit>65536||n>512||expected_count>512||windows_count>512||kind>3||index>65535||!r.take(gs,&gsub)||!r.take(gd,&gdef)||!r.take(n*4,&input)||!r.take(expected_count*2,&expected)||!r.take(windows_count*2,&windows))return false;
        SfntLayout layout{};SfntGdef definition{};SfntGsubProgram program{};
        // Bit one selected a strict empty-sequence policy, which shaping never uses. Bit zero retains the existing
        // explicit-difference marker.
        if(sfnt_layout_open(gsub,SfntLayoutKind::substitution,&layout)!=SfntStatus::ok || sfnt_gdef_open(gdef,limit,&definition)!=SfntStatus::ok ||
           prepare_gsub_program(layout,definition,limit,storage(),&program)!=SfntStatus::ok)return false;kind&=1;
        if(!direct_preparation(layout,definition,limit))return false;
        const SfntGsubExecutableLookup* sparse_entries[128];SfntGsubLookupSource sparse{nullptr,sparse_entries};
        u16 prepared_bounds[128];for(u32 i=0;i<program.lookups.count;++i){sparse_entries[i]=direct_lookups+i;prepared_bounds[i]=lookups[i].bounds.ready;if(prepared_bounds[i]&2)++shared_certificates;}
        // Every gap location checks no certificate, interval-only bounds and
        // all certificates actually established by immutable preparation.
        for(u32 mode=0;mode<3;++mode){auto* directory=mode?direct_lookups:lookups;program.lookups.data=mode==2?nullptr:directory;program.source=mode==2?&sparse:nullptr;
        for(u32 gate=0;gate<3;++gate){for(u32 i=0;i<program.lookups.count;++i)directory[i].bounds.ready=gate==2?prepared_bounds[i]:static_cast<u16>(gate);
        for(u32 split=0;split<=n;++split){const u32 capacity=maximum(n,expected_count)+8;if(!records.open(input.data,n,capacity,split))return false;
            SfntGsubExecutionResult result{};const auto status=records.execute(program,static_cast<u16>(index),start,end,alt,scratch(),{1000000,100000},&result);
            const auto view=sfnt_glyph_buffer_view(records.buffer);bool pass=status==SfntStatus::ok && sfnt_glyph_count(view)==expected_count && result.input_end==expected_count;
            for(u32 i=0;i<minimum(expected_count,sfnt_glyph_count(view));++i){const u16 want=static_cast<u16>(expected.data[i*2]|(static_cast<u16>(expected.data[i*2+1])<<8));if(sfnt_glyph_at(view,i).glyph!=want)pass=false;++checked;}
            bool windows_match=sfnt_glyph_count(view)==windows_count;
            for(u32 i=0;i<minimum(windows_count,sfnt_glyph_count(view));++i){const u16 want=static_cast<u16>(windows.data[i*2]|(static_cast<u16>(windows.data[i*2+1])<<8));if(sfnt_glyph_at(view,i).glyph!=want)windows_match=false;}
            if(windows_match!=(kind==0))pass=false;if(!windows_match)++windows_differences;
            ++queries;edits+=result.edits;
            if(!pass){++failures;print(utf8_literal("case="));number(c);print(utf8_literal(" split="));number(split);print(utf8_literal(" status="));number(static_cast<u32>(status));print(utf8_literal(" actual="));for(u32 i=0;i<sfnt_glyph_count(view);++i){number(sfnt_glyph_at(view,i).glyph);print(utf8_literal(" "));}print(utf8_literal("\n"));}
            if(pass&&gate&&split==0&&directory[index].subtables.count>=16){const u64 budgets[]{result.operations-1,result.operations,result.operations+1};
                for(u64 budget:budgets){if(!records.open(input.data,n,capacity,0))return false;
                    SfntGsubExecutionResult check{};const auto limited_status=records.execute(program,static_cast<u16>(index),start,end,alt,scratch(),{budget,100000},&check);++budget_checks;
                    if(check.operations>budget||limited_status!=(budget<result.operations?SfntStatus::resource_limit:SfntStatus::ok))return false;
                }
            }
        }
        }
        }
    }return r.at==r.data.count;
}
// Segments (HarfBuzz per-syllable lookups): ligature 1,2 -> 4 over glyphs 1,2,1,2,1,2 with segment
// starts 0,2,3 forms in the first and last segments only; the first ligature shortens the run, so the
// later segment ends must follow the edit.
bool segment_units() noexcept {
    const u16 words[]{1,8,1,14,1,1,1,1,4,4,2,2};u8 data[24];
    for(u32 i=0;i<12;++i){data[i*2]=static_cast<u8>(words[i]>>8);data[i*2+1]=static_cast<u8>(words[i]);}
    SfntGsubExecutableSubtable subtable{};if(sfnt_gsub_subtable_open({data,24},4,16,&subtable.basic)!=SfntStatus::ok)return false;
    SfntGsubExecutableLookup lookup{};lookup.type=4;lookup.subtables={&subtable,1};const SfntGsubProgram program{{&lookup,1},{},16};
    SfntGsubExecutionFrame frames[4];u32 positions[16],rebased[16],consumed[8];u8 replacements[128];
    const SfntGsubExecutionScratch scratch{{frames,4},{positions,16},{rebased,16},{consumed,8},{replacements,128}};
    const u32 starts[]{0,1,2,3,4,5};
    const auto execute=[&](ConstSlice<u32> segments,u16* glyphs,u32* count,SfntGsubExecutionResult* result) noexcept {
        SfntGsubGlyph input[6];for(u32 i=0;i<6;++i)input[i]={static_cast<u16>(i%2?2:1),SfntGlyphClass::base,0};
        if(!records.open(input,6,8))return SfntStatus::malformed;
        const auto status=records.execute(program,0,0,6,0,scratch,{100000,100000},result,0,segments);
        *count=records.count();for(u32 i=0;i<*count;++i)glyphs[i]=records.glyph(i);
        return status;
    };
    u16 glyphs[8];u32 count=0;SfntGsubExecutionResult result{};const u32 segments[]{0,2,3};
    if(execute({segments,3},glyphs,&count,&result)!=SfntStatus::ok||count!=4||glyphs[0]!=4||glyphs[1]!=1||glyphs[2]!=2||glyphs[3]!=4||result.edits!=2||result.input_end!=4)return false;
    if(execute({},glyphs,&count,&result)!=SfntStatus::ok||count!=3||glyphs[0]!=4||glyphs[1]!=4||glyphs[2]!=4||result.edits!=3)return false;
    // One segment per glyph forms nothing.
    if(execute({starts,6},glyphs,&count,&result)!=SfntStatus::ok||count!=6||result.edits)return false;
    return true;
}
// HarfBuzz's joiner matching (matcher_t::may_skip): a ZWJ (7) the application may skip in input is passed over unless
// the rule matches it, in rule order; a ZWNJ (8) stays a mismatch when only ZWJ may be skipped. Ligatures 1,2 -> 4
// and 1,7 -> 5 in both orders.
bool joiner_units() noexcept {
    for(u32 order=0;order<2;++order){
        const u16 first=order?5:4,first_component=order?7:2,second=order?4:5,second_component=order?2:7;
        const u16 words[]{1,8,1,14,1,1,1,2,6,12,first,2,first_component,second,2,second_component};u8 data[32];
        for(u32 i=0;i<16;++i){data[i*2]=static_cast<u8>(words[i]>>8);data[i*2+1]=static_cast<u8>(words[i]);}
        SfntGsubExecutableSubtable subtable{};if(sfnt_gsub_subtable_open({data,32},4,16,&subtable.basic)!=SfntStatus::ok)return false;
        SfntGsubExecutableLookup lookup{};lookup.type=4;lookup.subtables={&subtable,1};
        SfntGsubExecutionFrame frames[4];u32 positions[16],rebased[16],consumed[8];u8 replacements[128];
        const SfntGsubExecutionScratch scratch{{frames,4},{positions,16},{rebased,16},{consumed,8},{replacements,128}};
        const auto execute=[&](u8 joiners,u16 middle,u16* glyphs,u32* count) noexcept {
            SfntGdef gdef{};gdef.zwj=7;gdef.zwnj=8;gdef.joiners=joiners;const SfntGsubProgram program{{&lookup,1},gdef,16};
            const SfntGsubGlyph input[3]{{1,SfntGlyphClass::base,0},{middle,SfntGlyphClass::base,0},{2,SfntGlyphClass::base,0}};SfntGsubExecutionResult result{};
            if(!records.open(input,3,4)||records.execute(program,0,0,3,0,scratch,{100000,100000},&result)!=SfntStatus::ok)return false;
            *count=records.count();for(u32 i=0;i<*count;++i)glyphs[i]=records.glyph(i);return true;
        };
        u16 glyphs[4];u32 count=0;
        // Without joiner skipping the ZWJ only forms 1,7.
        if(!execute(0,7,glyphs,&count)||count!=2||glyphs[0]!=5||glyphs[1]!=2)return false;
        // Skipping it, the first rule wins: 1,2 keeps the ZWJ after the ligature; 1,7 takes the ZWJ itself.
        if(!execute(sfnt_joiner_input_zwj,7,glyphs,&count)||count!=2)return false;
        if(order?(glyphs[0]!=5||glyphs[1]!=2):(glyphs[0]!=4||glyphs[1]!=7))return false;
        if(!execute(sfnt_joiner_input_zwj,8,glyphs,&count)||count!=3||glyphs[0]!=1||glyphs[1]!=8||glyphs[2]!=2)return false;
        if(!execute(sfnt_joiner_input_zwnj,8,glyphs,&count)||count!=2||glyphs[0]!=4||glyphs[1]!=8)return false;
        // A skippable joiner is matched or passed over; it never matches as a context it does not appear in.
        if(!execute(sfnt_joiner_context_zwj|sfnt_joiner_context_zwnj,8,glyphs,&count)||count!=3)return false;
    }
    return true;
}
int run() noexcept {
    if(!segment_units()){print(utf8_literal("FAIL execution segments\n"));return 5;}
    if(!joiner_units()){print(utf8_literal("FAIL execution joiners\n"));return 6;}
    const bool ok=corpus({gsub_execution_fixture,sizeof(gsub_execution_fixture)});
    print(utf8_literal("queries="));number(queries);print(utf8_literal("\nglyph_checks="));number(checked);print(utf8_literal("\nedits="));number(edits);print(utf8_literal("\nexplicit_windows_differences="));number(windows_differences);print(utf8_literal("\nbudget_checks="));number(budget_checks);print(utf8_literal("\nfailures="));number(failures);print(utf8_literal("\n"));
    print(utf8_literal("direct_entries="));number(direct_entries);print(utf8_literal("\ndirect_limits="));number(direct_limits);print(utf8_literal("\n"));
    print(utf8_literal("shared_certificates="));number(shared_certificates);print(utf8_literal("\n"));
    print(ok && !failures?utf8_literal("PASS native GSUB execution\n"):utf8_literal("FAIL native GSUB execution\n"));return ok && !failures?0:1;
}
}}
MAICORD_TEST_ENTRY(maicord_gsub_execute_entry) {::maicord::test_process_exit(static_cast<UINT>(maicord::run()));}
