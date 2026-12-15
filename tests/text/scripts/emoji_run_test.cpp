// The corpus expectations are HarfBuzz 15.0.0's (tools/font_reference/harfbuzz_fixture.py emoji, removed in
// 5d2c32982); a known divergent case (EMOJI_DIVERGENCES) holds the engine's output.
#include "maicord/text/scripts/emoji_run.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/test_output.hpp"
namespace maicord {namespace {
#include "../../generated/emoji_run_fixture.inc"
#include "emoji_test_support.inc"
// A line feed and a tag character outside a tag sequence leave the run to the caller; CGJ is hidden like the joiners
// and selectors: the space glyph without advance (hb_ot_hide_default_ignorables).
bool hidden_and_refused(const NativeEmojiPlan& plan) noexcept {
    NativeAsciiResult out{};const auto storage=ascii_buffers.storage();
    CHECK(native_emoji_run(store,plan,utf8_literal("\n"),17.5f,storage,&out)==SfntStatus::unsupported_sequence);
    CHECK(native_emoji_run(store,plan,utf8_literal("\xf3\xa0\x81\xa7"),17.5f,storage,&out)==SfntStatus::unsupported_sequence);
    CHECK(native_emoji_run(store,plan,utf8_literal("\xcd\x8f"),17.5f,storage,&out,{},true)==SfntStatus::ok&&out.glyph_count==1&&
          storage.glyphs[0]==plan.space_glyph&&storage.placements[0].advance==0);
    return true;
}
u64 known_divergent=0;
bool corpus(ConstSlice<u8> bytes,NativeRunPlanKind kind) noexcept {
    CHECK(bytes.count>=12&&bytes_equal(bytes.data,"MCEMOJI4",8));Reader reader{bytes,8};u32 count=0;CHECK(reader.word(&count));
    for(font_index=0;font_index<count;++font_index){u32 embedded=0,size=0,case_count=0,reject=0,weight=0;ConstSlice<u8> font{};
        CHECK(reader.word(&embedded)&&reader.word(&size)&&reader.word(&case_count)&&reader.word(&reject)&&reject<=1&&reader.word(&weight)&&reader.take(size,&font));const wchar_t* path=temporary;
        if(embedded){CHECK(embedded==1&&write_font(font));}
        else{CHECK(size<32768);const int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,reinterpret_cast<const char*>(font.data),static_cast<int>(size),font_path,32767);CHECK(n>0);font_path[n]=0;path=font_path;}
        NativeRunPlanHandle handle{};CHECK(acquire(path,&handle,reject!=0,weight,kind));if(reject){CHECK(!case_count&&!native_font_stats(fonts).files);++rejected_fonts;continue;}arena_reset(&state);CHECK(arena_allocate<u8>(&state,3));const auto scratch_mark=scratch.offset;
        NativeEmojiPlan plan{};CHECK(native_emoji_plan_prepare(store,handle,&state,&scratch,&plan)==SfntStatus::ok&&scratch.offset==scratch_mark&&plans[0].references==1);
        if(kind==NativeRunPlanKind::emoji){NativeAsciiResult rejected{};CHECK(!native_run_plan_nominal(store,handle).glyph_limit);
            CHECK(native_ascii_run(store,handle,utf8_literal("a"),false,17.5f,ascii_buffers.storage(),&rejected)==SfntStatus::invalid_input);}
        if(!font_index&&embedded)CHECK(hidden_and_refused(plan));
        for(case_index=0;case_index<case_count;++case_index){u32 em_bits=0,length=0,n=0,units=0,divergence=0;ConstSlice<u8> text{},glyphs{},placements{},map{},flags{},diacritics{};
            CHECK(reader.word(&em_bits)&&reader.word(&length)&&reader.word(&n)&&reader.word(&units)&&reader.word(&divergence)&&divergence<=3&&n<=1024&&units<=256&&reader.take(length,&text)&&reader.take(n*2,&glyphs)&&reader.take(n*12,&placements)&&reader.take(units*4,&map)&&reader.take(n,&flags)&&reader.take(n,&diacritics));
            float em=0;copy_bytes(&em,&em_bits,4);if(kind==NativeRunPlanKind::text&&divergence)++known_divergent;
            bool short_proof=false;
            for(u32 mode=0;mode<2+(short_proof?1u:0u);++mode){const auto s=mode==1?ascii_buffers.shared():ascii_buffers.storage();NativeAsciiResult result{};SfntShapeLimits limits{};if(mode==2)limits.stage_work=32;
                EQUAL(static_cast<u32>(native_emoji_run(store,plan,{reinterpret_cast<const char*>(text.data),text.count},em,s,&result,limits)),static_cast<u32>(SfntStatus::ok));EQUAL(result.glyph_count,n);EQUAL(result.source_units,units);
                nominal_runs+=result.nominal_ranges;
                if(!mode)short_proof=result.nominal_ranges&&n<=2&&units<=4&&text.count<=12&&plan.substitution_roots.count<=32&&plan.positioning_roots.count<=32;
                if(mode==2&&!result.nominal_ranges&&result.source_units)++proof_fallbacks;
                const auto* base=native_run_plan_get(store,handle);CHECK(base);
                for(u32 i=0;i<n;++i){EQUAL(s.glyphs[i],byte_load_le16(glyphs.data+i*2));EQUAL(s.shaping.flags[i],flags[i]);EQUAL(sfnt_gdef_glyph_class(base->gdef,s.glyphs[i])==SfntGlyphClass::mark?1u:0u,diacritics[i]);
                    u32 bits[3];copy_bytes(bits,s.placements.data+i,12);for(u32 k=0;k<3;++k)EQUAL(bits[k],byte_load_le32(placements.data+(i*3+k)*4));}
                for(u32 i=0;i<units;++i)EQUAL(s.character_glyphs[i],byte_load_le32(map.data+i*4));++runs;
            }++cases;
        }
        CHECK(native_run_plan_release(&store,handle)&&!native_font_stats(fonts).files);NativeAsciiResult stale{};
        CHECK(native_emoji_run(store,plan,{},17.5f,{},&stale)==SfntStatus::invalid_input&&!stale.glyph_count);NativeEmojiPlan invalid{};
        CHECK(native_emoji_plan_prepare(store,handle,&state,&scratch,&invalid)==SfntStatus::invalid_input&&!invalid.run.slot);
    }
    CHECK(reader.at==bytes.count);return true;
}
bool run() noexcept {
    CHECK(arena_initialize(&scratch,16*1024*1024,0,4096)&&arena_initialize(&state,1024*1024,0,4096));wchar_t folder[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH,folder)&&GetTempFileNameW(folder,L"mce",0,temporary));
    return corpus({emoji_fixture,sizeof(emoji_fixture)},NativeRunPlanKind::text)&&corpus({emoji_fixture,sizeof(emoji_fixture)},NativeRunPlanKind::emoji);
}
}}
extern "C" void maicord_emoji_run_entry() noexcept {
    using namespace maicord;bool ok=emoji_cleanup(run());
    print("cases=");number(cases);print("\nruns=");number(runs);print("\nchecks=");number(checks);print("\nrejected_fonts=");number(rejected_fonts);print("\nnominal_runs=");number(nominal_runs);print("\nproof_fallbacks=");number(proof_fallbacks);print("\nknown_divergent=");number(known_divergent);
    print(ok?"\nPASS native emoji frontend\n":"\nFAIL native emoji frontend\n");::maicord::test_process_exit(ok?0u:1u);
}
