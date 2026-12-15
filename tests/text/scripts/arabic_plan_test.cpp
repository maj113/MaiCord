// Arabic joining plans. No argument runs the built-in corpora with the test's own prepared
// programs; --run first shapes them through the owned plan store and native_arabic_run.
// The corpora's expectations are HarfBuzz 15.0.0's (tools/font_reference/harfbuzz_fixture.py, removed in 5d2c32982).
#include "../../support/gsub_program_fixture.hpp"
#include "../../support/text_seams.hpp"
#include "../../support/component_queries.hpp"
#include "maicord/text/shaping/shape_run.hpp"
#include "maicord/text/scripts/arabic_shape_run.hpp"
#include "maicord/text/scripts/arabic_joining.hpp"
#include "maicord/text/unicode/unicode.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/text/scripts/arabic_run_plan.hpp"
#include "maicord/text/scripts/arabic_run.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/byte_order.hpp"
#include "../../support/text_test_support.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/virtual_memory.hpp"

namespace maicord {namespace {
#include "../../generated/arabic_plan_fixture.inc"
#include "../../generated/arabic_control_fixture.inc"
#include "../../generated/arabic_dotted_fixture.inc"
#include "../../generated/arabic_cgj_fixture.inc"
#include "../../generated/arabic_ltr_fixture.inc"
#include "../../generated/arabic_ltr_cgj_fixture.inc"
#include "../../generated/arabic_ltr_cgj_position_fixture.inc"
#include "../../generated/arabic_generic_fixture.inc"
struct Reader {ConstSlice<u8> bytes;u32 at=0;
    bool word(u32* out) noexcept {if(at>bytes.count || bytes.count-at<4)return false;*out=byte_load_le32(bytes.data+at);at+=4;return true;}
    bool take(u32 count,ConstSlice<u8>* out) noexcept {if(at>bytes.count || count>bytes.count-at)return false;*out={bytes.data+at,count};at+=count;return true;}
};
bool fail(u32 c,u32 code,u32 value=0) noexcept {print(utf8_literal("FAIL case="));number(c);print(utf8_literal(" code="));number(code);print(utf8_literal(" value="));number(value);print(utf8_literal("\n"));return false;}
SfntGsubExecutableLookup gs_lookups[256]{};SfntGsubExecutableSubtable gs_subs[512];SfntCoverage gs_cov[4096];SfntClassDef gs_classes[512];
SfntGposExecutableLookup gp_lookups[256]{};SfntGposSubtable gp_basic[512]{};SfntGposAttachment gp_attach[512];SfntContext gp_context[512];SfntCoverage gp_cov[4096];SfntClassDef gp_classes[512];
SfntGsubExecutionFrame gs_frames[16];u32 gs_positions[512],gs_rebased[512],gs_consumed[128];SfntComponentGlyph glyphs[256],replacements[128];SfntComponentNode nodes[128];SfntComponentUndo journal[4096];
SfntGposExecutionFrame gp_frames[16];u32 gp_positions[512];SfntCursiveChainNode chains[256];
ConstSlice<u8> fonts[512];
u64 runs=0,glyph_checks=0,cluster_checks=0,float_checks=0;
bool run_mode=false;
#include "arabic_owned_units.inc"
// Known divergent cases (harfbuzz_fixture.py ARABIC_DIVERGENCES) hold the engine's output.
u64 known_divergent=0;
bool corpus(ConstSlice<u8> corpus_bytes) noexcept {
    if(run_mode && !owned_close())return false;
    if(corpus_bytes.count<16 || !bytes_equal(corpus_bytes.data,"MCARPL4\0",8))return false;
    Reader r{corpus_bytes,8};u32 font_count=0,cases=0;
    if(!r.word(&font_count)||font_count>512||!r.word(&cases))return false;
    for(u32 i=0;i<font_count;++i){u32 n=0;if(!r.word(&n)||!r.take(n,&fonts[i]))return false;}
    for(u32 c=0;c<cases;++c) {
        u32 f=0,independent=0,n=0,expected_count=0,em_bits=0,rtl=0,divergence=0;ConstSlice<u8> scalar_bytes{},expected{},clusters{},floats{};
        if(!r.word(&em_bits)||!r.word(&rtl)||rtl>1||!r.word(&divergence)||divergence>2||!r.word(&f)||f>=font_count||!r.word(&independent)||independent>1||!r.word(&n)||n>128||!r.word(&expected_count)||expected_count>256||
           !r.take(n*4,&scalar_bytes)||!r.take(expected_count*2,&expected)||!r.take(n*4,&clusters)||!r.take(expected_count*12,&floats))return false;
        if(divergence)++known_divergent;
        SfntFace face{};SfntCmap cmap{};SfntHorizontalMetrics metrics{};SfntGdef gdef{};ConstSlice<u8> gdef_bytes{};
        if(sfnt_open(fonts[f],0,&face)!=SfntStatus::ok || sfnt_cmap_open(face,&cmap)!=SfntStatus::ok || sfnt_horizontal_metrics_open(face,&metrics)!=SfntStatus::ok ||
           sfnt_table(face,sfnt_tag('G','D','E','F'),&gdef_bytes)!=SfntStatus::ok || sfnt_gdef_open(gdef_bytes,metrics.glyph_count,&gdef)!=SfntStatus::ok)return fail(c,1);
        SfntGsubProgram gs{};SfntGposProgram gp{};SfntLookupStep steps[768],gp_steps[768];u16 gp_roots[768];u8 scratch[256];u32 gs_count=0,gp_count=0;
        for(u32 kind=0;kind<2;++kind) {
            ConstSlice<u8> bytes{};const auto table=sfnt_table(face,kind?sfnt_tag('G','P','O','S'):sfnt_tag('G','S','U','B'),&bytes);
            if(table==SfntStatus::missing_table)continue;if(table!=SfntStatus::ok)return fail(c,2);
            SfntLayout layout{};SfntLookupPlanResult result{};auto* out=kind?gp_steps:steps;
            if(sfnt_layout_open(bytes,kind?SfntLayoutKind::positioning:SfntLayoutKind::substitution,&layout)!=SfntStatus::ok ||
               sfnt_arabic_lookup_plan(layout,{},independent!=0,{scratch,256},{out,768},&result)!=SfntStatus::ok)return fail(c,3,kind);
            if(kind) {
                gp_count=result.lookup_count;for(u32 i=0;i<gp_count;++i){if(out[i].feature_mask || out[i].stage)return fail(c,5);gp_roots[i]=out[i].lookup;}
                if(sfnt_gpos_program_prepare(layout,gdef,metrics.glyph_count,{{gp_lookups,256},{gp_basic,512},{gp_attach,512},{gp_context,512},{gp_cov,4096},{gp_classes,512}},&gp)!=SfntStatus::ok)return fail(c,6);
            } else {
                gs_count=result.lookup_count;if(prepare_gsub_program(layout,gdef,metrics.glyph_count,{{gs_lookups,256},{gs_subs,512},{gs_cov,4096},{gs_classes,512}},&gs)!=SfntStatus::ok)return fail(c,7);
            }
        }
        // As native_arabic_run: clusters start at HarfBuzz's graphemes (a mark or ZWJ continues one); mirrored where the
        // font has the mirror, otherwise marked for rtlm after the joining forms.
        u32 scalars[128],starts[128],start_count=0;SfntClusterGlyph input[128];bool rtlm[128]{};
        for(u32 i=0;i<n;++i){scalars[i]=byte_load_le32(scalar_bytes.data+i*4);u16 glyph=0;const u32 mirror=unicode_bidi_mirror(scalars[i]);
            if(mirror!=scalars[i]&&sfnt_cmap_glyph(cmap,mirror,0,&glyph)!=SfntStatus::ok)return fail(c,8);rtlm[i]=!glyph;
            if(!glyph&&sfnt_cmap_glyph(cmap,scalars[i],0,&glyph)!=SfntStatus::ok)return fail(c,8);input[i]={{glyph,sfnt_gdef_glyph_class(gdef,glyph),0},i};
            const auto category=unicode_properties(scalars[i])->general_category();
            if(!i||!(scalars[i]==0x200d||category==UnicodeGeneralCategory::mn||category==UnicodeGeneralCategory::mc||category==UnicodeGeneralCategory::me))starts[start_count++]=i;}
        char utf8[512];u32 utf8_count=0;
        if(run_mode)for(u32 i=0;i<n;++i){const u8 encoded=utf8_encode(scalars[i],utf8+utf8_count);if(!encoded || utf8_count+encoded>sizeof(utf8))return fail(c,18);utf8_count+=encoded;}
        if(arabic_joining_forms({scalars,n},&input[0].glyph.reserved,sizeof(input[0]))!=ArabicJoiningStatus::ok)return fail(c,9);
        for(u32 i=0;i<n;++i)if(rtlm[i])input[i].glyph.reserved|=sfnt_arabic_rtlm_mask;
        SfntShapePlan plan{};plan.substitutions=&gs;plan.positioning=&gp;plan.positioning_roots={gp_roots,gp_count};plan.gdef=gdef;plan.units_per_em=metrics.units_per_em;
        plan.metric_context=&metrics;plan.advance=+[](void* context,u16 glyph,double* value) noexcept {SfntGlyphMetrics m{};const auto s=sfnt_horizontal_metrics(*static_cast<SfntHorizontalMetrics*>(context),glyph,&m);*value=m.advance;return s;};
        ConstSlice<SfntLookupStep> scheduled{steps,gs_count};
        if(run_mode){NativeArabicPlanView owned{};if(!owned_select(fonts[f],f,independent!=0,&owned))return fail(c,16);
            if(owned.steps.count!=gs_count || !bytes_equal(owned.steps.data,steps,gs_count*sizeof(SfntLookupStep)) || owned.shape->positioning_roots.count!=gp_count || !bytes_equal(owned.shape->positioning_roots.data,gp_roots,gp_count*2))return fail(c,17);
            plan=*owned.shape;scheduled=owned.steps;cmap=*owned.cmap;}
        u64 bitmap[8],chain_bits[4];u32 character_map[256],targets[256];SfntMarkAssociation associations[256];u8 flags[256];double advances[256],prefix[256];SfntPosition positions[256];SfntPlacement placements[256];float em=0;copy_bytes(&em,&em_bits,4);
        SfntShapeStorage storage{{glyphs,256},{nodes,128},{bitmap,8},{character_map,256},{targets,256},{associations,256},{advances,256},{flags,256},{positions,256},{placements,256},
            {{gs_frames,16},{gs_positions,512},{gs_rebased,512},{gs_consumed,128},{reinterpret_cast<u8*>(replacements),sizeof(replacements)},{journal,4096}},
            {{gp_frames,16},{gp_positions,512},{chain_bits,4},{prefix,256},{chains,256}}};
        // Every case is Arabic; a left-to-right one is shaped by native_arabic_run alone (sfnt_arabic_shape_run is right to left).
        for(u32 gate=run_mode?1u:0u;gate<2&&(rtl||run_mode);++gate) {
            for(u32 i=0;i<gs.lookups.count;++i)gs_lookups[i].bounds.ready=static_cast<u16>(gate);
            for(u32 i=0;i<gp.lookups.count;++i)gp_lookups[i].bounds.ready=static_cast<u16>(gate);
            SfntShapeRunResult result{};
            const auto s=run_mode?native_arabic_run(owned_store,owned_handle,{utf8,utf8_count},independent!=0,rtl!=0,em,storage,&result):
                sfnt_arabic_shape_run(plan,cmap,{input,n},{scalars,n},n,{starts,start_count},true,em,storage,&result,scheduled);
            if(s!=SfntStatus::ok)return fail(c,10,static_cast<u32>(s));
            if(result.glyph_count!=expected_count)return fail(c,10,static_cast<u32>(s));
            for(u32 i=0;i<expected_count;++i){++glyph_checks;if(glyphs[i].glyph.glyph!=byte_load_le16(expected.data+i*2))return fail(c,11,i);}
            for(u32 i=0;i<n;++i){++cluster_checks;if(character_map[i]!=byte_load_le32(clusters.data+i*4))return fail(c,12,i);}
            for(u32 i=0;i<expected_count*3;++i){++float_checks;if(byte_load_le32(reinterpret_cast<const u8*>(placements)+i*4)!=byte_load_le32(floats.data+i*4))return fail(c,13,i);}
            ++runs;
        }
    }
    print(utf8_literal("cases="));number(cases);print(utf8_literal(" runs="));number(runs);print(utf8_literal(" glyph_checks="));number(glyph_checks);print(utf8_literal(" cluster_checks="));number(cluster_checks);print(utf8_literal(" float_checks="));number(float_checks);print(utf8_literal("\n"));
    if(run_mode && !owned_close())return false;
    return r.at==r.bytes.count;
}
int run() noexcept {
    const wchar_t* command=test_arguments();
    {constexpr wchar_t flag[]=L"--run";u32 i=0;while(flag[i]&&command[i]==flag[i])++i;
        if(!flag[i]&&(!command[i]||command[i]==' '||command[i]=='\t')){run_mode=true;command+=i;while(*command==' ' || *command=='\t')++command;}}
    if(run_mode && !owned_start())return 3;
    // harfbuzz_fixture.py ARABIC order; the run mode leaves out the plan corpus.
    const ConstSlice<u8> corpora[]{{arabic_plan_fixture,sizeof(arabic_plan_fixture)},{arabic_control_fixture,sizeof(arabic_control_fixture)},
        {arabic_dotted_fixture,sizeof(arabic_dotted_fixture)},{arabic_cgj_fixture,sizeof(arabic_cgj_fixture)},{arabic_ltr_fixture,sizeof(arabic_ltr_fixture)},
        {arabic_ltr_cgj_fixture,sizeof(arabic_ltr_cgj_fixture)},{arabic_ltr_cgj_position_fixture,sizeof(arabic_ltr_cgj_position_fixture)},{arabic_generic_fixture,sizeof(arabic_generic_fixture)}};
    bool ok=true;for(u32 i=run_mode?1u:0u;i<8;++i)ok=corpus(corpora[i])&&ok;
    print(utf8_literal("known_divergent="));number(known_divergent);print(utf8_literal("\n"));
    if(run_mode){
        if(!owned_close())ok=false;arena_release(&owned_scratch);if(!DeleteFileW(owned_path))ok=false;
    }
    if(!ok)return 1;print(utf8_literal("PASS native Arabic schedule and coordinated shaping\n"));return 0;
}
}}
MAICORD_TEST_ENTRY(maicord_arabic_plan_tests_entry) {::maicord::test_process_exit(static_cast<UINT>(maicord::run()));}
