// The adapter, including the header functions it instantiates, is compiled for
// size, except retained-layout publication in native_text_styled.inc and the
// single-line entry native_text_candidate_line_once, which pop this.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

#include "maicord/core/memory.hpp"
#include "maicord/platform/font/default_fonts.hpp"
#include "maicord/os/ordinal.hpp"
#include "native_text_span.hpp"
#include "native_text_script.hpp"
#include "maicord/text/unicode/bidi_ltr.hpp"
#include "maicord/ui/text/native_text_candidate.hpp"
#include "maicord/text/opentype/nominal_sources.hpp"
#include "maicord/text/scripts/ascii_line.hpp"
#include "maicord/text/scripts/latin_line.hpp"
#include "maicord/text/scripts/latin_paragraph.hpp"
#include "maicord/text/shaping/alphabetic_run.hpp"
#include "maicord/text/unicode/script.hpp"
#include "maicord/text/scripts/emoji_paragraph.hpp"
#include "maicord/ui/media/emoji_presentation.hpp"
#include "maicord/ui/text/regional_flag.hpp"
#include "maicord/ui/text/ansi_text.hpp"
#include "maicord/text/layout/detail/paragraph_layout.hpp"
#include "maicord/text/unicode/detail/bidi_internal.hpp"
#include "maicord/text/scripts/ascii_paragraph.hpp"
#include "maicord/text/scripts/arabic_run.hpp"
#include "maicord/text/scripts/arabic_paragraph.hpp"
#include "maicord/text/shaping/cluster_paragraph.hpp"
#include "maicord/text/scripts/detail/indic_form.hpp"
#include "maicord/text/layout/visibility.hpp"
#include "maicord/text/scripts/arabic_marks.hpp"
#include "maicord/text/unicode/unicode.hpp"
#include "maicord/text/unicode/grapheme.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/ui/text/native_text_catalog.hpp"
#include "maicord/text/fonts/run.hpp"
#include "maicord/sys/simd.hpp"

#include "maicord/core/virtual_memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {namespace {
constexpr u32 capacity=32;
constexpr u32 maximum_bindings=256;
constexpr u16 arabic_script=48;
constexpr u16 egyptian_script=464,runic_script=480,egyptian_missing_script=496;
// Simple scripts: native_text_script.hpp profiles, shifted by three.
constexpr u16 simple_script_first=native_simple_script_profile<<3,simple_script_end=simple_script_first+16*simple_script_count;
constexpr u16 devanagari_script=224,ethiopic_script=240,cherokee_script=256,tamil_script=272,bengali_script=288,odia_script=336,telugu_script=352,kannada_script=368,malayalam_script=384,sinhala_script=400,khmer_script=416,myanmar_script=432,tibetan_script=448;
// The nine modern Indic scripts share the HarfBuzz-model Indic engine and its form plan.
constexpr bool form_script(u16 script) noexcept {
    return script==devanagari_script||script==tamil_script||(script>=bengali_script&&script<=malayalam_script&&(script-bengali_script)%16==0);
}
constexpr SfntIndicProfile form_script_profile(u16 script) noexcept {
    return script==devanagari_script?SfntIndicProfile::devanagari:script==tamil_script?SfntIndicProfile::tamil:
        static_cast<SfntIndicProfile>(static_cast<u8>(SfntIndicProfile::bengali)+(script-bengali_script)/16);
}
static_assert(form_script_profile(devanagari_script)==SfntIndicProfile::devanagari&&form_script_profile(tamil_script)==SfntIndicProfile::tamil&&
    form_script_profile(odia_script)==SfntIndicProfile::odia&&form_script_profile(telugu_script)==SfntIndicProfile::telugu&&form_script_profile(kannada_script)==SfntIndicProfile::kannada&&form_script_profile(malayalam_script)==SfntIndicProfile::malayalam);
constexpr u16 han_script=80,kana_script=96,hangul_script=112,hiragana_script=120,armenian_script=160,georgian_script=176,thai_script=192,lao_script=208;
struct NativeFormatFont {ConstSlice<u16> family;u32 scope;NativeFontProperties properties;};
// family_handle fills tail padding (sizeof stays 48). It names the first format
// owning this exact family/scope/property string.
struct NativeFormat {NativeFormatFont font;float em,tab_stop;u64 identity;bool word_wrap;u32 family_handle;};
volatile LONG64 format_identity_sequence=0;
// A 63-bit sequence cannot wrap within a process lifetime; the high bit keeps it nonzero.
u64 next_format_identity() noexcept {return 0x8000000000000000ull|static_cast<u64>(InterlockedIncrement64(&format_identity_sequence));}
struct NativeFormatIndex {NativeFormatIndex* next;u32 offsets[64];};
static_assert(sizeof(NativeFormat)==48);
constexpr u32 emoji_font_flag=0x80000000u;
constexpr u32 binding_default=0x40000000u,binding_profile=0x80000000u,binding_face_mask=0x0fffffffu;
constexpr u32 binding_missing_family=0x10000000u;
// Profiles borrow the same retained parent plan. Only the selected profile's
// union member is active; emoji root storage belongs to the catalog arena.
struct Binding {const NativeFormat* format;NativeRunPlanHandle plan;union {NativeArabicPlanHandle arabic;NativeEmojiPlan* emoji;};NativeFontRunHandle font;u32 key,font_flags;};
constexpr usize plan_region_bytes=align_up(sizeof(NativeRunPlanSlot)*maximum_bindings,usize{4096});
constexpr usize arabic_region_bytes=align_up(sizeof(NativeArabicPlanSlot)*capacity,usize{4096});
// Coordinates are local to the frontend's bounded input, at most native_text_maximum_bytes.
using StyledSpan=NativeStyledSpan<Binding>;
struct AlphabeticProfile {AlphabeticProfile* next;NativeAlphabeticPlan plan;};
struct ClusterProfile {ClusterProfile* next;NativeClusterPlan plan;};
struct IndicFormProfile {IndicFormProfile* next;NativeIndicFormPlan plan;};
// Glyphs immediately follow this header in the catalog arena. The cache owns
// one native font reference and shares the immutable base-format identity.
struct NativeOmissionSign {NativeOmissionSign* next;const NativeFormat* format;NativeFontRunHandle font;float width,baseline;u32 glyphs;};
// A non-directional styled paragraph's shaping group: its source units and how native_latin_paragraph_shape shaped
// it (binding null: another shaper, not reshaped at an emergency break).
struct StyledGroup {u32 first_unit,end_unit;const Binding* binding;const NativeAlphabeticPlan* profile;float em;bool force;};
static_assert(sizeof(Binding)==40&&sizeof(StyledSpan)==24);
template<class T> __forceinline Slice<T> take(Arena& arena,u32 count) noexcept {return {count?arena_allocate<T>(&arena,count):nullptr,count};}
}
struct NativeTextContext {
    NativeTextCatalogs catalogs;
    NativeFontSession* fonts;Binding* bindings;
    NativeRunPlanStore store;Arena scratch;
    NativeArabicPlanStore arabic_store;
    u32 binding_count;u64 shaped,measured,prepare_failed,execute_failed;
    // Single-line work and styled paragraph reset metadata have disjoint cache
    // lifetimes, so they share storage.
    union {NativeAsciiLineStorage last_storage;ConstSlice<u8> styled_reset;};
    NativeAsciiLineResult last_line;ConstSlice<char> last_text;
    const NativeFormat* last_format;float last_em,last_tracking;bool last_independent,last_valid,prefer_multiline;
    // The line route line_once classified last_text into (route_epoch == text_epoch while last_text is unchanged):
    // 1 Arabic, 2 controls, 4 Latin, and the alphabetic script profile. Classification decodes the text several times.
    u8 route_flags,route_script;
    u64 arabic_shaped,arabic_measured;
    NativeAsciiParagraphStorage paragraph_storage;NativeParagraphShape paragraph_shape;
    Slice<NativeParagraphRun> paragraph_runs;bool last_paragraph;u32 storage_retries,text_epoch,route_epoch;const NativeFormat* route_format;
    u64 paragraphs_shaped,paragraphs_measured;
    u64 latin_shaped,latin_measured;
    ConstSlice<TextStyleSpan> last_styles;Slice<StyledSpan> styled_spans;Slice<SfntFontLineParts> styled_parts;
    float last_style_em;bool last_styled,last_fixed_weight;u8 last_mode;bool output_capacity_failed;
    Slice<NativeParagraphLine> styled_lines;
    NativeFormatIndex* formats;u32 format_count;u32 code_format;
    // Inline slot for the common first format. Its identity marks the slot;
    // overflow records never move it.
    NativeFormat first_format;u16 first_family[64];
    AlphabeticProfile* alphabetic_profiles;
    ClusterProfile* cluster_profiles[4];
    IndicFormProfile* form_profiles;
    NativeOmissionSign* omission_signs;
    Slice<u16> styled_analysis;
    // Non-directional styled paragraphs only: the shaping groups, in source order.
    Slice<StyledGroup> styled_groups;
    // Initially self; after recovery this owns the stable binding/plan backing.
    void* backing;
};
static_assert(sizeof(ConstSlice<u8>)<=sizeof(NativeAsciiLineStorage)&&alignof(ConstSlice<u8>)<=alignof(NativeAsciiLineStorage));
namespace {
struct CatalogOperation {
    NativeTextCatalogs* owner;
    explicit CatalogOperation(NativeTextContext* context) noexcept :owner(context?&context->catalogs:nullptr) {if(owner)++owner->operation_depth;}
    ~CatalogOperation() noexcept {if(owner)--owner->operation_depth;}
};
bool output_capacity_failure(NativeTextContext& owner) noexcept {owner.output_capacity_failed=true;return false;}
constexpr usize binding_region_bytes=align_up(sizeof(NativeTextContext)+sizeof(Binding)*maximum_bindings,usize{4096});
constexpr usize context_reserved_bytes=binding_region_bytes+plan_region_bytes+arabic_region_bytes;
static_assert(sizeof(NativeTextContext)%alignof(Binding)==0);
constexpr usize page_bytes(usize bytes) noexcept {return align_up(bytes,usize{4096});}
static_assert(sizeof(NativeTextCatalogScope)==120);
#if defined(_WIN32)
static_assert(sizeof(NativeTextContext)==2560);
#endif
static_assert(binding_region_bytes==16384&&context_reserved_bytes==36864);
static_assert(page_bytes(sizeof(NativeTextContext))==4096&&
    page_bytes(sizeof(NativeTextContext)+sizeof(Binding)*32)==4096&&
    page_bytes(sizeof(NativeTextContext)+sizeof(Binding)*64)==8192&&
    page_bytes(sizeof(NativeTextContext)+sizeof(Binding)*128)==8192);
bool tracking_valid(float value) noexcept {u32 bits=0;copy_bytes(&bits,&value,4);return (bits&0x7fffffffu)<0x7f800000u&&(!(bits&0x80000000u)||bits==0x80000000u);}
bool latin_text(Utf8View text,bool* has_controls=nullptr,bool require_letter=true,bool alphabetic=false,u8* single_script=nullptr) noexcept {
    bool letter=false;u8 scripts=0;if(single_script)*single_script=0;
    for(u32 at=0;at<text.bytes;){const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;
        const auto* p=unicode_properties(cp.codepoint);const auto script=p->script();
        // ZWSP is already a source-preserving, zero-glyph paragraph control.
        // Keep otherwise Latin text on that path, including independent-letter
        // caret geometry, rather than invoking the directional editor gate.
        if(cp.codepoint==9||cp.codepoint==10||cp.codepoint==13||cp.codepoint==0x85||cp.codepoint==0x2028||cp.codepoint==0x2029||cp.codepoint==0x200b||native_text_zero_width_control(cp.codepoint)){
            if(has_controls)*has_controls=true;at+=cp.width;continue;}
        if(p->general_category()==UnicodeGeneralCategory::cc)return false;
        if(script!=UnicodeScript::latn&&script!=UnicodeScript::zyyy&&script!=UnicodeScript::zinh&&(!alphabetic||(script!=UnicodeScript::grek&&script!=UnicodeScript::cyrl)))return false;
        if(single_script){const auto value=native_script_class(cp.codepoint);if(!(value.flags&native_script_contextual))scripts|=value.script==UnicodeScript::grek?16u:value.script==UnicodeScript::cyrl?32u:1u;if(scripts&(scripts-1))return false;}
        if(cp.codepoint>127&&p->has(UnicodeFlag::emoji))return false;
        // A keycap without VS16 still receives the emoji font override.
        // U+20E3 itself has no Emoji property, so the scalar-property gate alone
        // would incorrectly shape an ASCII-base keycap in the ordinary font.
        if(cp.codepoint==0x20e3&&at){const auto previous=static_cast<u8>(text.data[at-1]);if(previous=='#'||previous=='*'||previous-'0'<10u)return false;}
        // Nonvisual script items and variation sequences require the general
        // itemizer; they are not part of one resolved Latin glyph run.
        if(p->has(UnicodeFlag::variation_selector)||(p->general_category()==UnicodeGeneralCategory::cf&&cp.codepoint!=0x200c&&cp.codepoint!=0x200d))return false;
        switch(p->bidi_class()){
            case UnicodeBidiClass::l:case UnicodeBidiClass::en:case UnicodeBidiClass::es:case UnicodeBidiClass::et:
            case UnicodeBidiClass::cs:case UnicodeBidiClass::nsm:case UnicodeBidiClass::on:case UnicodeBidiClass::ws:case UnicodeBidiClass::bn:break;
            default:return false;}
        letter|=script==UnicodeScript::latn||(alphabetic&&(script==UnicodeScript::grek||script==UnicodeScript::cyrl));at+=cp.width;
    }if(single_script&&(scripts==16||scripts==32))*single_script=scripts;return letter||!require_letter;
}
bool single_script_text(Utf8View text,UnicodeScript script) noexcept {
    bool letter=false;
    for(u32 at=0;at<text.bytes;){const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;
        const auto* p=unicode_properties(cp.codepoint);const auto category=p->general_category();
        if(p->script()==script&&category>=UnicodeGeneralCategory::ll&&category<=UnicodeGeneralCategory::lu&&(script!=UnicodeScript::hani||category==UnicodeGeneralCategory::lo)&&p->bidi_class()==UnicodeBidiClass::l)letter=true;
        else if(p->script()!=UnicodeScript::zyyy||p->has(UnicodeFlag::emoji)||
            (p->bidi_class()!=UnicodeBidiClass::on&&p->bidi_class()!=UnicodeBidiClass::ws&&p->bidi_class()!=UnicodeBidiClass::cs)||
            (category!=UnicodeGeneralCategory::zs&&(category<UnicodeGeneralCategory::pc||category>UnicodeGeneralCategory::ps)))return false;
        at+=cp.width;
    }return letter;
}
bool arabic_text(Utf8View text) noexcept {
    if(!text.bytes || text.data[text.bytes-1]==' ')return false;
    for(u32 at=0;at<text.bytes;){const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;
        const auto* properties=unicode_properties(cp.codepoint);
        const auto category=properties->general_category();const auto script=properties->script();
        const bool letter=(category==UnicodeGeneralCategory::lo || category==UnicodeGeneralCategory::lm) && properties->bidi_class()==UnicodeBidiClass::al && (script==UnicodeScript::arab || cp.codepoint==0x640);
        const bool mark=(script==UnicodeScript::arab || script==UnicodeScript::zinh || script==UnicodeScript::zyyy) && sfnt_arabic_combining_mark(cp.codepoint);
        if(!at && (!letter || script!=UnicodeScript::arab))return false;
        if(!letter && cp.codepoint!=32 && cp.codepoint!=0x200c && cp.codepoint!=0x200d && !mark)return false;
        at+=cp.width;
    }
    return true;
}
bool hebrew_text(Utf8View text) noexcept {
    if(!text.bytes)return false;
    for(u32 at=0;at<text.bytes;){const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;const auto* p=unicode_properties(cp.codepoint);
        const bool letter=p->script()==UnicodeScript::hebr&&p->bidi_class()==UnicodeBidiClass::r;
        const bool mark=p->general_category()==UnicodeGeneralCategory::mn&&(p->script()==UnicodeScript::hebr||p->script()==UnicodeScript::zinh);
        if(!at&&!letter)return false;if(!letter&&!mark&&cp.codepoint!=32&&cp.codepoint!=0x200c&&cp.codepoint!=0x200d)return false;at+=cp.width;}
    return true;
}
bool itemized_text(Utf8View text,bool* has_emoji=nullptr) noexcept {
    bool hebrew=false,symbols=false,scanned=false,paired=true,common=true,non_ascii=false;u32 closing[61],depth=0;
    u16 previous_script=256;u8 profile=0;
    TextEmojiCursor cursor{};TextEmojiRange range{};auto next=TextEmojiNext::end;if(has_emoji)*has_emoji=false;
    for(u32 at=0;at<text.bytes;){const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;
        const auto* p=unicode_properties(cp.codepoint);const auto script=p->script();
        if(!scanned&&p->has(UnicodeFlag::emoji)){next=text_emoji_next(text,&cursor,&range);scanned=true;}
        if(next==TextEmojiNext::invalid_input)return false;
        if(next==TextEmojiNext::range&&at==range.first_byte){at=range.end_byte;if(has_emoji)*has_emoji=true;next=text_emoji_next(text,&cursor,&range);continue;}
        if(static_cast<u8>(script)!=previous_script){profile=native_text_script_profile(script,false);if(!profile)return false;previous_script=static_cast<u8>(script);
            hebrew|=profile==8||profile==6;symbols|=profile>8&&profile!=16;}
        // Standalone non-ASCII punctuation has no Latin letter to enter the
        // Latin frontend. Resolve its Common script and font fallback normally.
        common=common&&(script==UnicodeScript::zyyy||script==UnicodeScript::zzzz);non_ascii|=cp.codepoint>127;
        const auto category=p->general_category();
        symbols=symbols||script==UnicodeScript::brai||script==UnicodeScript::zzzz||cp.codepoint==0x200b||native_text_bidi_format(cp.codepoint)||p->has(UnicodeFlag::variation_selector)||(cp.codepoint>127&&(p->has(UnicodeFlag::emoji)||
            (script==UnicodeScript::zyyy&&(category==UnicodeGeneralCategory::sm||category==UnicodeGeneralCategory::sc||category==UnicodeGeneralCategory::so))));
        if((p->general_category()==UnicodeGeneralCategory::cf&&cp.codepoint!=0x200b&&cp.codepoint!=0x200c&&cp.codepoint!=0x200d&&!native_text_bidi_format(cp.codepoint))||
           (p->general_category()==UnicodeGeneralCategory::cc&&cp.codepoint!=9&&cp.codepoint!=10&&cp.codepoint!=13))return false;
        if(cp.codepoint==0x20e3&&at){const auto previous=static_cast<u8>(text.data[at-1]);if(previous=='#'||previous=='*'||previous-'0'<10u)return false;}
        // Hebrew with unmatched bracket pairs is rejected here and keeps the
        // general renderer route.
        if(paired&&p->has(UnicodeFlag::bidi_mirrored)){const auto bracket=unicode_bidi_bracket(cp.codepoint);
            if(bracket.type==UnicodeBracketType::open){if(depth==61)paired=false;else closing[depth++]=bracket.paired;}
            else if(bracket.type==UnicodeBracketType::close){if(!depth||closing[depth-1]!=cp.codepoint)paired=false;else --depth;}}
        at+=cp.width;
    }return (hebrew||symbols||(common&&non_ascii))&&(!hebrew||(paired&&!depth));
}
SfntStatus arabic_line(NativeTextContext& owner,const Binding& binding,Utf8View text,bool independent,float em,NativeAsciiLineStorage& buffers,NativeAsciiLineResult* output) noexcept {
    SfntShapeRunResult run{};auto& storage=buffers.run.shaping;auto status=native_arabic_run(owner.arabic_store,binding.arabic,text,independent,true,em,storage,&run);
    if(status!=SfntStatus::ok)return status;NativeAsciiLineResult line{};
    const auto* metrics=native_run_plan_metrics(owner.store,binding.plan);if(!metrics)return SfntStatus::invalid_input;
    status=sfnt_single_font_line(*metrics,em,&line.vertical);if(status!=SfntStatus::ok)return status;
    if(!run.glyph_count || !run.source_units || storage.character_glyphs[0])return SfntStatus::unsupported_sequence;
    for(u32 i=0;i<run.glyph_count;++i)if(!storage.glyphs[i].glyph.glyph)return SfntStatus::unsupported_sequence;
    float pen=0,width=0;
    for(u32 at=0;at<run.source_units;){const u32 first=storage.character_glyphs[at];u32 end=at+1;while(end<run.source_units && storage.character_glyphs[end]==first)++end;
        const u32 last=end<run.source_units?storage.character_glyphs[end]:run.glyph_count;if(last<=first || last>run.glyph_count)return SfntStatus::unsupported_sequence;
        float cluster=0;for(u32 glyph=first;glyph<last;++glyph){const float advance=storage.placements[glyph].advance;if(!(advance>=0))return SfntStatus::unsupported_sequence;cluster+=advance;pen+=advance;}
        width+=cluster;at=end;
    }
    if(!(width>=0) || width>1000000 || !(pen>=0) || pen>1000000)return SfntStatus::resource_limit;
    line.run={run.glyph_count,run.source_units,0,run.lookup_operations};line.width=line.width_including_trailing=width;line.caret_end=pen;line.geometry_flags=native_line_ordered_x;
    buffers.run.character_glyphs=storage.character_glyphs;buffers.run.placements=storage.placements;*output=line;return SfntStatus::ok;
}
const NativeFormat* format_at(const NativeTextContext&,u32) noexcept;
#if defined(_WIN32)
ConstSlice<u16> monospace_family() noexcept {static constexpr u16 mono[]{'C','o','n','s','o','l','a','s'};return {mono,8};}
ConstSlice<u16> emoji_family() noexcept {static constexpr u16 emoji[]{'S','e','g','o','e',' ','U','I',' ','E','m','o','j','i'};return {emoji,14};}
#else
ConstSlice<u16> monospace_family() noexcept {return default_font_name(DefaultFont::monospace);}
ConstSlice<u16> emoji_family() noexcept {return default_font_name(DefaultFont::emoji);}
#endif
NativeTextFontQuery font_query(const NativeTextContext& owner,const NativeFormat* format,u32 font_flags) noexcept {
    NativeTextFontQuery query{format->font.scope,format->font.family,format->font.properties};
    if(font_flags&text_style_bold)query.properties.weight=600;
    if(font_flags&text_style_italic)query.properties.style=2;
    if(font_flags&text_style_monospace){
        const auto* code=owner.code_format?format_at(owner,owner.code_format):nullptr;
        if(code){query.scope=code->font.scope;query.family=code->font.family;}
        else query.family=monospace_family();
    }
    // Emoji spans use the platform's emoji family (Segoe UI Emoji, Noto Color Emoji) at regular weight and style; the
    // requested stretch is kept.
    if(font_flags==emoji_font_flag){query.scope=0;query.family=emoji_family();query.properties.weight=400;query.properties.style=0;}
    return query;
}
bool acquire_plan_once(NativeTextContext& owner,const NativeFormat* format,u32 font_flags,NativeRunPlanHandle* output,NativeFontRunHandle* font,u32* key,const NativeTextFontRange* face,bool plain) noexcept {
    NativeFontInstanceHandle instance{};NativeFontSelection source{};const auto query=font_query(owner,format,font_flags);u32 candidate=0xffffffffu,simulations=0,scope=query.scope;bool missing_family=false;
    if(face){candidate=face->match.index;simulations=plain?0:face->match.simulations;scope=face->scope;if(!native_text_catalog_select_face(&owner.catalogs,scope,candidate,simulations,owner.fonts,&owner.scratch,&instance,&source))return false;}
    else if(!native_text_catalog_select_query(&owner.catalogs,query,owner.fonts,&owner.scratch,&instance,&source,&candidate,&simulations,&scope,&missing_family,plain))return false;
    struct Release {NativeFontInstanceStore* store;NativeFontInstanceHandle instance;~Release() noexcept {native_font_instance_release(store,instance);}} release{owner.store.instances,instance};
    if(scope>=32||candidate>0x1fffffu||simulations>3)return false;*key=(simulations<<26)|(scope<<21)|candidate|(missing_family?binding_missing_family:0);
    const auto prepared=native_run_plan_acquire(&owner.store,instance,&owner.scratch,output,1000000,16*1024*1024,simulations,font_flags==emoji_font_flag?NativeRunPlanKind::emoji:NativeRunPlanKind::text);
    if(!prepared.ok()){if(prepared.error==NativeFontError::capacity)++owner.catalogs.retryable_failures;return false;}
    const auto recorded=native_font_session_run(owner.fonts,instance,source,simulations,font);if(recorded.ok())return true;
    if(recorded.error==NativeFontError::capacity)++owner.catalogs.retryable_failures;
    native_run_plan_release(&owner.store,*output);reset_value(output);return false;
}
// A style the engine cannot simulate (a bold of a variable TrueType face) must not fail the text: the face draws
// without the simulation, at its own weight and slant. Capacity failures stay failures, so the caller retries them.
bool acquire_plan(NativeTextContext& owner,const NativeFormat* format,u32 font_flags,NativeRunPlanHandle* output,NativeFontRunHandle* font,u32* key,const NativeTextFontRange* face=nullptr) noexcept {
    const u32 failures=owner.catalogs.retryable_failures;
    if(acquire_plan_once(owner,format,font_flags,output,font,key,face,false))return true;
    const bool simulated=face?face->match.simulations!=0:(font_flags&(text_style_bold|text_style_italic))!=0&&font_flags!=emoji_font_flag;
    if(!simulated||owner.catalogs.retryable_failures!=failures||!acquire_plan_once(owner,format,font_flags,output,font,key,face,true))return false;
    // binding_face finds the binding again by the simulations its face asked for.
    if(face)*key=(*key&~(3u<<26))|(face->match.simulations<<26);
    return true;
}
bool same_font(const NativeFormatFont& a,const NativeFormatFont& b) noexcept {
    return a.scope==b.scope&&bytes_equal(&a.properties,&b.properties,sizeof(a.properties))&&a.family.count==b.family.count&&bytes_equal(a.family.data,b.family.data,a.family.count*2);
}
bool binding_capacity(NativeTextContext& owner) noexcept {
    if(owner.binding_count<owner.store.slots.count)return true;
    if(owner.binding_count==maximum_bindings)return false;
    const u32 count=minimum(owner.store.slots.count+capacity,maximum_bindings);
    // Stable addresses preserve retained span pointers and borrowed plan data.
    // Reserve once; only commit the prefix needed by actual font bindings.
    if(!pages_commit_at(owner.store.slots.data, sizeof(NativeRunPlanSlot)*count)||
       !pages_commit_at(owner.bindings, sizeof(Binding)*count))return false;
    owner.store.slots.count=count;return true;
}
// A new binding: of the format's font (a default binding, without `face`) or of a fallback face. A failure that a
// retry can fix leaves no slot. Any other failure keeps a slot without a plan, so a lookup does not prepare it again.
Binding* new_binding(NativeTextContext& owner,const NativeFormat* format,u32 font_flags,u32 key,const NativeTextFontRange* face) noexcept {
    if(!binding_capacity(owner))return nullptr;
    owner.last_valid=false;owner.prefer_multiline=false;
    const u32 failures=owner.catalogs.retryable_failures;
    auto& slot=owner.bindings[owner.binding_count++];slot.format=format;slot.font_flags=font_flags;slot.key=key;
    const bool ready=acquire_plan(owner,format,font_flags,&slot.plan,&slot.font,&slot.key,face);if(!face)slot.key|=binding_default;
    if(!ready){++owner.prepare_failed;if(owner.catalogs.retryable_failures!=failures){reset_value(&slot);--owner.binding_count;}return nullptr;}
    return &slot;
}
Binding* binding(NativeTextContext& owner,const NativeFormat* format,u32 font_flags=0) noexcept {
    for(u32 i=0;i<owner.binding_count;++i)if((owner.bindings[i].key&binding_default)&&owner.bindings[i].font_flags==font_flags&&(owner.bindings[i].format==format||
        (font_flags==emoji_font_flag?owner.bindings[i].format->font.properties.width==format->font.properties.width:same_font(owner.bindings[i].format->font,format->font))))return owner.bindings[i].plan.slot?owner.bindings+i:nullptr;
    // A slot past binding_count holds no key: binding_capacity commits zeroed pages and a removed slot is reset.
    return new_binding(owner,format,font_flags,0,nullptr);
}
Binding* binding_face(NativeTextContext& owner,const NativeFormat* format,u32 flags,const NativeTextFontRange& face) noexcept {
    if(face.match.index>0x1fffffu||face.scope>=32||face.match.simulations>3)return nullptr;
    const u32 key=(face.match.simulations<<26)|(face.scope<<21)|face.match.index;
    // An explicit fallback face is independent of the requesting family.
    // Default bindings retain family identity for nominal-layout policy.
    for(u32 i=0;i<owner.binding_count;++i){auto& slot=owner.bindings[i];if((slot.key&binding_face_mask)==key&&slot.font_flags==flags&&
        (!(slot.key&binding_default)||same_font(slot.format->font,format->font)))return slot.plan.slot?&slot:nullptr;}
    return new_binding(owner,format,flags,key,&face);
}
#if defined(MAICORD_TOUCH_SHELL)
// Whether the face a binding draws with maps `scalar`.
bool binding_covers(const NativeTextContext& owner,const Binding& binding,u32 scalar) noexcept {
    const auto* instance=native_font_instance_get(*owner.store.instances,owner.store.slots[binding.plan.slot-1].instance);
    const auto* font=instance?native_font_get(*owner.store.instances->fonts,instance->face):nullptr;u16 glyph=0;
    return font&&sfnt_cmap_glyph(font->cmap,scalar,0,&glyph)==SfntStatus::ok&&glyph;
}
// The face of an emoji item: the emoji family's, unless its face lacks the item's first scalar and another face
// does. Android splits its emoji: NotoColorEmojiFlags.ttf holds the regional indicators and the flags that
// NotoColorEmoji.ttf lacks, and Minikin takes the family's next font for them, as this does through the system's
// fallback. Only `create` (the counting pass of presentation_spans, before the spans take the scratch arena that
// the catalog resets) asks the catalog and binds a new face; later passes find the face bound then.
Binding* emoji_item_binding(NativeTextContext& owner,const NativeFormat* format,Binding& base,Utf8View item,bool create) noexcept {
    const auto first=utf8_decode_one(item.data,item.bytes);
    if(!first.valid||binding_covers(owner,base,first.codepoint))return &base;
    for(u32 i=0;i<owner.binding_count;++i){auto& slot=owner.bindings[i];
        if(slot.font_flags==emoji_font_flag&&!(slot.key&binding_default)&&slot.plan.slot&&binding_covers(owner,slot,first.codepoint))return &slot;}
    NativeTextFontRange choice{};
    if(!create||!native_text_catalog_range(&owner.catalogs,font_query(owner,format,emoji_font_flag),owner.fonts,&owner.scratch,item,&choice)||
       choice.match.index==native_fallback_missing)return &base;
    Binding* face=binding_face(owner,format,emoji_font_flag,choice);
    return face?face:&base;
}
#endif
bool emoji_profile(NativeTextContext& owner,Binding& selected) noexcept {
    if(selected.font_flags!=emoji_font_flag)return false;
    if(!(selected.key&binding_profile)){selected.key|=binding_profile;selected.emoji=nullptr;owner.last_valid=false;owner.prefer_multiline=false;
        auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);auto* plan=arena_allocate<NativeEmojiPlan>(&arena);
        if(!plan||native_emoji_plan_prepare(owner.store,selected.plan,&arena,&owner.scratch,plan)!=SfntStatus::ok){arena_rewind(&arena,mark);++owner.prepare_failed;return false;}
        selected.emoji=plan;}
    return selected.emoji!=nullptr;
}
const NativeAlphabeticPlan* alphabetic_profile(NativeTextContext& owner,const Binding& selected,u16 script,bool independent) noexcept {
    const bool allow_missing=script==egyptian_missing_script;
    u32 tag=0;switch(script){
        case 8:tag=sfnt_tag('l','a','t','n');break;case 16:tag=sfnt_tag('g','r','e','k');break;
        case 32:tag=sfnt_tag('c','y','r','l');break;case 64:tag=sfnt_tag('h','e','b','r');break;
        case han_script:tag=sfnt_tag('h','a','n','i');break;case hiragana_script:case kana_script:tag=sfnt_tag('k','a','n','a');break;
        case hangul_script:tag=sfnt_tag('h','a','n','g');break;
        case armenian_script:tag=sfnt_tag('a','r','m','n');break;case georgian_script:tag=sfnt_tag('g','e','o','r');break;
        case ethiopic_script:tag=sfnt_tag('e','t','h','i');break;case cherokee_script:tag=sfnt_tag('c','h','e','r');break;
        case egyptian_script:case egyptian_missing_script:tag=sfnt_tag('e','g','y','p');break;case runic_script:tag=sfnt_tag('r','u','n','r');break;
        case thai_script:tag=sfnt_tag('t','h','a','i');break;case lao_script:tag=sfnt_tag('l','a','o',' ');break;
        case 128:break;default:if(script<simple_script_first||script>=simple_script_end||script%16)return nullptr;
            tag=simple_script_tags.values[(script-simple_script_first)/16];
    }
    for(auto* p=owner.alphabetic_profiles;p;p=p->next)if(p->plan.run.slot==selected.plan.slot&&p->plan.run.generation==selected.plan.generation&&p->plan.script_tag==tag&&p->plan.independent==independent&&p->plan.allow_missing==allow_missing)return &p->plan;
    auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);auto* p=arena_allocate<AlphabeticProfile>(&arena);
    if(!p||native_alphabetic_plan_prepare(owner.store,selected.plan,tag,independent,&arena,&owner.scratch,&p->plan)!=SfntStatus::ok){arena_rewind(&arena,mark);++owner.prepare_failed;return nullptr;}
    p->plan.allow_missing=allow_missing;p->next=owner.alphabetic_profiles;owner.alphabetic_profiles=p;return &p->plan;
}
// Cluster-shaper plans are cached per script, font plan generation and letter
// policy. A face without the script's features is cached as unsupported, so a
// neutral fallback span returning to it does not prepare it again; capacity and
// work failures stay retryable.
const NativeClusterPlan* cluster_profile(NativeTextContext& owner,NativeClusterScript script,const Binding& selected,bool independent) noexcept {
    auto*& profiles=owner.cluster_profiles[static_cast<u32>(script)];
    for(auto* p=profiles;p;p=p->next)if(p->plan.run.slot==selected.plan.slot&&p->plan.run.generation==selected.plan.generation&&p->plan.independent_letters==independent)return p->plan.cmap?&p->plan:nullptr;
    auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);auto* p=arena_allocate<ClusterProfile>(&arena);
    const auto status=p?native_cluster_plan_prepare(script,owner.store,selected.plan,independent,&arena,&owner.scratch,&p->plan):SfntStatus::resource_limit;
    if(status!=SfntStatus::ok){++owner.prepare_failed;
        if(p&&status==SfntStatus::unsupported_sequence){p->plan.run=selected.plan;p->plan.independent_letters=independent;p->next=profiles;profiles=p;}
        else arena_rewind(&arena,mark);return nullptr;}
    p->next=profiles;profiles=p;return &p->plan;
}
// Sinhala, Khmer, Myanmar and Tibetan have consecutive script ids.
constexpr NativeClusterScript cluster_script(u16 script) noexcept {return static_cast<NativeClusterScript>((script-sinhala_script)/16);}
static_assert(cluster_script(sinhala_script)==NativeClusterScript::sinhala&&cluster_script(khmer_script)==NativeClusterScript::khmer&&
    cluster_script(myanmar_script)==NativeClusterScript::myanmar&&cluster_script(tibetan_script)==NativeClusterScript::tibetan);
SfntStatus cluster_run(NativeTextContext& owner,NativeClusterScript script,const Binding& binding,Utf8View text,float em,const NativeAsciiStorage& s,NativeAsciiResult* out,float spacing,bool rtl) noexcept {
    const auto* profile=cluster_profile(owner,script,binding,owner.last_independent);if(!profile)return SfntStatus::unsupported_sequence;
    return native_cluster_run(script,owner.store,*profile,text,em,s,out,{},rtl,spacing);
}
const NativeIndicFormPlan* form_profile(NativeTextContext& owner,const Binding& selected,SfntIndicProfile script) noexcept {
    for(auto* p=owner.form_profiles;p;p=p->next)if(p->plan.indic.run.slot==selected.plan.slot&&p->plan.indic.run.generation==selected.plan.generation&&p->plan.indic.profile==script)return p->plan.indic.cmap?&p->plan:nullptr;
    auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);auto* p=arena_allocate<IndicFormProfile>(&arena);
    const auto status=p?native_indic_plan_prepare(owner.store,selected.plan,script,&arena,&owner.scratch,&p->plan):SfntStatus::resource_limit;
    if(status!=SfntStatus::ok){++owner.prepare_failed;
        if(p&&status==SfntStatus::unsupported_sequence){p->plan.indic.run=selected.plan;p->plan.indic.profile=script;p->next=owner.form_profiles;owner.form_profiles=p;}
        else arena_rewind(&arena,mark);return nullptr;}
    p->next=owner.form_profiles;owner.form_profiles=p;return &p->plan;
}
SfntStatus form_run(SfntIndicProfile script,NativeTextContext& owner,const Binding& binding,Utf8View text,float em,const NativeAsciiStorage& s,NativeAsciiResult* out,float spacing,bool rtl) noexcept {
    const auto* profile=form_profile(owner,binding,script);if(!profile)return SfntStatus::unsupported_sequence;
    return indic_owned_run(script,owner.store,*profile,text,em,s,out,{},rtl,spacing);
}
bool prepare_script_profile(NativeTextContext& owner,Binding& selected,u16 script,bool independent) noexcept {
    if(form_script(script))return selected.font_flags!=emoji_font_flag&&form_profile(owner,selected,form_script_profile(script))!=nullptr;
    if(script>=sinhala_script&&script<=tibetan_script&&!(script%16))return selected.font_flags!=emoji_font_flag&&cluster_profile(owner,cluster_script(script),selected,independent)!=nullptr;
    if(script!=arabic_script)return !script||alphabetic_profile(owner,selected,script,independent)!=nullptr;
    if(selected.font_flags==emoji_font_flag)return false;
    if(!owner.arabic_store.slots.count){
        if(!pages_commit_at(owner.arabic_store.slots.data, arabic_region_bytes))return false;
        owner.arabic_store.slots.count=capacity;
    }
    if(!(selected.key&binding_profile)){owner.last_valid=false;owner.prefer_multiline=false;selected.key|=binding_profile;
        if(!native_arabic_plan_acquire(&owner.arabic_store,selected.plan,&owner.scratch,&selected.arabic).ok()){++owner.prepare_failed;return false;}}
    return selected.arabic.slot!=0;
}
const NativeFormat* format_at(const NativeTextContext& owner,u32 handle) noexcept {
    if(!handle)return nullptr; // every other handle was made by native_text_format_create on this context
    if(handle==1&&owner.first_format.identity)return &owner.first_format;
    --handle;const auto* page=owner.formats;
    for(u32 n=handle/64;n;--n)page=page->next;
    return reinterpret_cast<const NativeFormat*>(owner.catalogs.storage.base+page->offsets[handle%64]);
}
u32 append_format(NativeTextContext& owner,const NativeFormat& value,NativeFormatIndex*& page,
                  const u16* shared_name,u32 shared_handle) noexcept {
    if(!owner.format_count&&value.font.family.count<=64){
        copy_bytes(owner.first_family,value.font.family.data,value.font.family.count*2);
        owner.first_format=value;owner.first_format.identity=next_format_identity();owner.first_format.font.family.data=owner.first_family;owner.first_format.family_handle=1;
        return ++owner.format_count;
    }
    auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);const bool grow=!owner.formats||!(owner.format_count%64);
    auto* index=grow?arena_allocate_zero<NativeFormatIndex>(&arena):page;
    auto* saved=arena_allocate<NativeFormat>(&arena);auto* family=shared_name?nullptr:arena_allocate<u16>(&arena,value.font.family.count);
    if(!index||!saved||(!shared_name&&!family)){arena_rewind(&arena,mark);return 0;}*saved=value;
    saved->identity=next_format_identity();
    if(family)copy_bytes(family,value.font.family.data,value.font.family.count*2);saved->font.family.data=shared_name?shared_name:family;saved->family_handle=shared_name?shared_handle:owner.format_count+1;
    if(grow){if(page)page->next=index;else owner.formats=index;}page=index;
    index->offsets[owner.format_count%64]=static_cast<u32>(reinterpret_cast<u8*>(saved)-arena.base);return ++owner.format_count;
}
u32 intern_format(NativeTextContext& owner,const NativeFormat& value) noexcept {
    if(!value.font.family.data||!value.font.family.count||value.font.family.count>=256||value.font.scope>=owner.catalogs.count||
       !(value.em>0)||value.em>1000000||!(value.tab_stop>0)||value.tab_stop>1000000)return 0;
    const NativeFormat* shared=nullptr;auto* page=owner.formats;
    for(u32 i=0;i<owner.format_count;++i){if(i&&!(i%64))page=page->next;
        const auto& old=!i&&owner.first_format.identity?owner.first_format:*reinterpret_cast<const NativeFormat*>(owner.catalogs.storage.base+page->offsets[i%64]);if(same_font(old.font,value.font)){
            if(old.em==value.em&&old.tab_stop==value.tab_stop&&old.word_wrap==value.word_wrap)return i+1;shared=&old;}}
    // Canonical-family metadata is needed only for a new declaration, never
    // for a hit in the existing format table.
    return append_format(owner,value,page,shared?shared->font.family.data:nullptr,shared?shared->family_handle:0);
}
const NativeFormat* resolve_format(const TextSystem& system,TextWrapping wrapping) noexcept {
    const auto* value=format_at(*system.native_text,system.native_format);if(!value)return nullptr;
    return wrapping==TextWrapping::wrap&&!value->word_wrap?nullptr:value;
}
// The arrays of one line storage, carved from one block. The first pass (place false) finds the size and leaves
// each slice without data. A full arena gives empty slices: no consumer sees a count without data.
struct Carve {u8* base;usize offset;bool place;
    template<class T> Slice<T> take(u32 count) noexcept {offset=(offset+alignof(T)-1)&~(alignof(T)-1);
        T* const data=place&&count?reinterpret_cast<T*>(base+offset):nullptr;offset+=static_cast<usize>(count)*sizeof(T);return {data,count};}};
NativeAsciiLineStorage storage(Arena& arena,u32 source,u32 glyphs,bool arabic=false,bool full_actions=false) noexcept {
    // Each member is set below. A zeroed result costs a 416-byte fill for each line, and an arena call for each
    // of the twenty arrays cost a quarter of a short line.
    NativeAsciiLineStorage result;auto& out=result.run;auto& s=out.shaping;
    // Nested match positions and component undo are reused after each edit.
    // The first attempt caps this at 1024; the retry (full_actions) restores
    // the source-scaled capacity.
    const u32 actions=full_actions?maximum<u32>(256,source*16):minimum(maximum<u32>(256,source*16),1024u);
    for(Carve c{};;){
        result.clusters=c.take<NativeLineCluster>(arabic?0:source);
        // Every initial glyph owns a component node; dotted circles and split vowels can outnumber the source units.
        s.glyphs=c.take<SfntComponentGlyph>(glyphs);s.components=c.take<SfntComponentNode>(maximum(source,glyphs));s.cluster_bits=c.take<u64>((source+63)/64*2);
        s.character_glyphs=c.take<u32>(source);s.targets=c.take<u32>(glyphs);s.associations=c.take<SfntMarkAssociation>(glyphs);s.advances=c.take<double>(glyphs);
        s.flags=c.take<u8>(glyphs);s.positions=c.take<SfntPosition>(glyphs);s.placements=c.take<SfntPlacement>(glyphs);
        s.substitutions={c.take<SfntGsubExecutionFrame>(64),c.take<u32>(actions),c.take<u32>(actions),c.take<u32>(glyphs),
            c.take<u8>(glyphs*sizeof(SfntComponentGlyph)),c.take<SfntComponentUndo>(actions)};
        s.positioning={c.take<SfntGposExecutionFrame>(64),c.take<u32>(actions),c.take<u64>((glyphs+63)/64),c.take<double>(glyphs),c.take<SfntCursiveChainNode>(glyphs)};
        if(c.place)break;c={static_cast<u8*>(arena_allocate(&arena,c.offset,16)),0,true};
        if(!c.base){reset_value(&result);return result;}}
    if(arabic)out.mapped={},out.glyphs={},out.placements={},out.character_glyphs={};
    else{out.mapped={reinterpret_cast<SfntClusterGlyph*>(s.positions.data),source};out.glyphs={reinterpret_cast<u16*>(s.glyphs.data),glyphs};out.placements=s.placements;out.character_glyphs=s.character_glyphs;}
    return result;
}
// Retains the session and the font of each of the first count published runs, releasing what it took on failure.
bool retain_fonts(NativeFontSession* fonts,ShapedText* output,u32 count) noexcept {
    if(output->native_fonts()||output->run_count||!native_font_session_retain(fonts))return false;
    auto* store=native_font_session_runs(fonts);u32 retained=0;while(retained<count&&native_font_run_retain(store,output->runs[retained].native_face))++retained;
    if(retained!=count){while(retained--)native_font_run_release(store,output->runs[retained].native_face);native_font_session_release(&fonts);return false;}
    output->set_native_fonts(fonts);return true;
}
// Releases what retain_fonts took for a published output.
void release_fonts(ShapedText& output) noexcept {
    auto* fonts=output.native_fonts();if(!fonts)return;
    for(u32 i=0;i<output.run_count;++i)native_font_run_release(native_font_session_runs(fonts),output.runs[i].native_face);
    native_font_session_release(&fonts);
}
void publish_glyphs(TextGlyph* out,const NativeAsciiParagraphStorage& s,u32 first,u32 count) noexcept {
    for(u32 i=0;i<count;++i){const auto& p=s.placements[first+i];out[i]={p.advance,p.advance_offset,p.ascender_offset,s.glyphs[first+i],0};}
}
const NativeOmissionSign* omission_sign(const NativeTextContext& owner,const NativeFormat* format) noexcept {
    for(auto* sign=owner.omission_signs;sign;sign=sign->next)
        if(sign->format==format||(sign->format->em==format->em&&same_font(sign->format->font,format->font)))return sign;
    return nullptr;
}
// The new sign, the first that omission_sign finds for the format. Null when the sign cannot be shaped or saved.
const NativeOmissionSign* prepare_omission_sign(NativeTextContext& owner,const TextSystem& system,const NativeFormat* format) noexcept {
    // Overflow in the sign's own scratch must not leave output_capacity_failed set for the caller.
    struct RestoreFailure {bool& flag;bool previous;~RestoreFailure() noexcept {flag=previous;}} restore_failure{owner.output_capacity_failed,owner.output_capacity_failed};
    // One UTF-8 scalar fits the producer's 3*4+16 glyph retry bound.
    TextGlyph glyphs[32]{};TextRun runs[4]{};u16 clusters[1]{};ShapedText shaped{};
    shaped.glyphs=glyphs;shaped.glyph_capacity=32;shaped.runs=runs;shaped.run_capacity=4;shaped.clusters=clusters;shaped.cluster_capacity=1;
    struct Release {ShapedText& text;~Release() noexcept {release_fonts(text);}} release{shaped};
    auto plain=system;plain.native_format=intern_format(owner,*format);
    plain.independent_letters=false;plain.tracking=0;
    if(!plain.native_format||!native_text_candidate_line(plain,{utf8_literal("\xe2\x80\xa6"),{},1000000,1000000},&shaped,nullptr)||
        shaped.run_count!=1||!shaped.glyph_count||!shaped.runs[0].native_font||shaped.clusters[0])return nullptr;
    const auto font=shaped.runs[0].native_face;auto* store=native_font_session_runs(owner.fonts);
    auto& arena=owner.catalogs.storage;const auto mark=arena_mark(&arena);
    auto* saved=arena_allocate<NativeOmissionSign>(&arena);auto* payload=take<TextGlyph>(arena,shaped.glyph_count).data;
    if(!saved||!payload||!native_font_run_retain(store,font)){arena_rewind(&arena,mark);return nullptr;}
    *saved={owner.omission_signs,format,font,shaped.width,shaped.runs[0].baseline_y,shaped.glyph_count};
    copy_bytes(payload,glyphs,shaped.glyph_count*sizeof(TextGlyph));owner.omission_signs=saved;return saved;
}
struct NativeTrimPlanScratch {
    Arena* arena=nullptr;ArenaMark mark{};Slice<NativeParagraphLineFit> fit{};
    ~NativeTrimPlanScratch() noexcept {if(arena)arena_rewind(arena,mark);}
    bool allocate(NativeTextContext& owner,u32 clusters) noexcept {
        arena=&owner.scratch;mark=arena_mark(arena);fit=take<NativeParagraphLineFit>(*arena,clusters+1);return fit.data!=nullptr;
    }
};
// The plan a layout fills instead of publishing (prepare_trim_plan), and the
// storage for its line fits, sized after shaping.
struct TrimPlanTarget {NativeParagraphLayout* planning;NativeTrimPlanScratch* storage;};
// What a paragraph layout is for besides drawing or measuring: Latin
// boundaries (with a script profile), editor hits or a trim plan.
struct ParagraphMode {bool latin;const NativeAlphabeticPlan* profile;NativeParagraphHitStorage* hits;const TrimPlanTarget* plan;};
struct RtlLineOutput;
bool trim_single_line(const TextSystem& system,const Binding* binding,const NativeFormat* format,const NativeTextRequest& request,
    const NativeParagraphLayout& complete,ShapedText* output,TextMeasureResult* measure,RtlLineOutput* directional=nullptr) noexcept;
NativeLatinBoundaryStorage boundary_storage(Slice<NativeParagraphRun> runs) noexcept {
    // Runs are written after analysis. A run slot covers a scalar plus its
    // boundary byte, including the extra terminal boundary at capacity one.
    // Derive both borrowed views from the allocation, never the UTF-8 length.
    static_assert(sizeof(NativeParagraphRun)>=sizeof(u32)+2);
    if(!runs.count||!runs.data)return {};
    auto* scalars=reinterpret_cast<u32*>(runs.data);
    return {{scalars,runs.count},{reinterpret_cast<u8*>(scalars+runs.count),runs.count+1}};
}
// Whether the text at byte begins a paragraph: it starts the text or follows CR, LF, VT, FF, NEL, LS or PS.
bool begins_paragraph(Utf8View text,u32 byte) noexcept {
    if(!byte)return true;const u8 last=static_cast<u8>(text.data[byte-1]);if(last-10u<4)return true;
    return (byte>=2&&last==0x85&&static_cast<u8>(text.data[byte-2])==0xc2)||(byte>=3&&(last==0xa8||last==0xa9)&&static_cast<u8>(text.data[byte-2])==0x80&&static_cast<u8>(text.data[byte-3])==0xe2);
}
// The font a shaping segment used, for the cut test: its plan (nominal advances), nominal ASCII prefix, cmap and the
// font-unit-to-pixel scale positioning used.
struct CutFont {const SfntShapePlan* plan;NativeNominalPlan nominal;const SfntCmap* cmap;__m128 scale;};
CutFont cut_font(const NativeRunPlanStore& store,NativeRunPlanHandle handle,bool independent,float em) noexcept {
    const auto* instance=handle.slot&&handle.slot<=store.slots.count?native_font_instance_get(*store.instances,store.slots[handle.slot-1].instance):nullptr;
    const auto* font=instance?native_font_get(*store.instances->fonts,instance->face):nullptr;
    const auto* plan=native_run_plan_get(store,handle,independent);
    return {plan,native_run_plan_nominal(store,handle),font?&font->cmap:nullptr,
        _mm_div_ss(_mm_set_ss(em),_mm_set_ss(plan?static_cast<float>(plan->units_per_em):1.f))};
}
// The cut helper runs at every emergency break: compiled for speed inside the size-optimized adapter.
#pragma clang attribute pop
// A line that ends inside a word (an emergency break, the only break the line breaker takes between clusters it does
// not mark break_before) cuts that word's shaping. HarfBuzz shapes each line's text apart, and browsers reshape at a
// break that is unsafe to break: where the shaping crossed the cut, the text on each side reshapes alone, so a kerning
// pair or contextual form no longer spans two lines (Segoe UI's A before a wrapped V keeps its full advance). Lines
// broken at break opportunities are left alone, and so is a cut nothing crosses: both clusters at it are one nominal
// glyph (the cmap's, for one UTF-16 unit) at its nominal advance without offsets, as between unkerned letters of a URL.
// A crossed cut reshapes a window on each side, out to the nearest boundary between two such plain clusters (at most
// 16 clusters, within the run and its shaping segment), whose glyphs replace the window's. The published glyphs and
// the runs' widths and origins take the reshaped advances (a tab run absorbs the shift up to its width); the fitted
// line metrics stay, as in directional publication. A window keeps the paragraph shaping where its reshape fails or
// maps its clusters to other glyphs (the cluster map and hit geometry share the paragraph's glyph indices).
// source.segment(context,unit,&first,&end) names the shaping segment holding a source unit (its first and end units),
// or absent when that segment does not reshape; source.font(context,key) gives that segment's CutFont;
// source.shape(context,key,text,paragraph_start,work,&line) reshapes text of it as the paragraph shaping did. They are
// plain functions over the caller's context, so the line and the styled paths share this one body; none runs inside
// the scan of a segment's cuts. output.glyphs hold the paragraph glyphs; owner.paragraph_runs take the new origins and
// widths.
struct CutSource {
    void* context;
    u32 (*segment)(void*,u32 unit,u32* first,u32* end) noexcept;
    CutFont (*font)(void*,u32 key) noexcept;
    SfntStatus (*shape)(void*,u32 key,Utf8View piece,bool start,const NativeAsciiLineStorage& work,NativeAsciiLineResult* line) noexcept;
};
void reshape_emergency_cuts(NativeTextContext& owner,u32 run_count,ShapedText& output,const CutSource& source) noexcept {
    constexpr u32 absent=0xffffffffu,reach=16;
    const auto& s=owner.paragraph_storage;const auto& paragraph=owner.paragraph_shape;auto runs=owner.paragraph_runs;
    const Utf8View text{owner.last_text.data,owner.last_text.count};
    const auto mark=arena_mark(&owner.scratch);struct Rewind {Arena& arena;ArenaMark mark;~Rewind() noexcept {arena_rewind(&arena,mark);}} rewind{owner.scratch,mark};
    // The lookups below (cluster_at, byte_at, plain, font_of, segment_of) stay calls: inlined at each of their sites they
    // cost 4 KB, and the scan reaches them only past its own fast paths.
    // The cluster holding a source unit: the unit's own index where every earlier cluster is one unit (ASCII and other
    // simple text), else a binary search over the source-ordered clusters.
    const auto cluster_at=[&](u32 unit) __attribute__((noinline)) noexcept {
        if(unit<paragraph.cluster_count&&s.clusters[unit].source_first==unit)return unit;
        u32 lo=0,hi=paragraph.cluster_count;
        while(lo<hi){const u32 mid=lo+(hi-lo)/2;if(s.clusters[mid].source_end<=unit)lo=mid+1;else hi=mid;}return lo;};
    u32 byte=0,unit=0;
    // The byte of a source unit: itself in ASCII text, else walking from the previous answer (windows lie within a few
    // clusters of their cut).
    const bool ascii=text.bytes==paragraph.source_units;
    const auto byte_at=[&](u32 target) __attribute__((noinline)) noexcept {if(ascii)return target;
        while(unit>target&&byte){u32 lead=byte-1;while(lead&&(static_cast<u8>(text.data[lead])&0xc0u)==0x80u)--lead;unit-=byte-lead==4?2u:1u;byte=lead;}
        while(unit<target&&byte<text.bytes){const auto cp=utf8_decode_one(text.data+byte,text.bytes-byte);unit+=cp.codepoint>65535?2u:1u;byte+=cp.valid?cp.width:1u;}return byte;};
    // A plain cluster is one glyph for one UTF-16 unit at its nominal advance without offsets; a strict one is also the
    // cmap's glyph for that unit's scalar. The plan's affine ASCII prefix answers both with table reads (an ASCII
    // scalar's glyph is the prefix glyph at its offset). c is a valid cluster of a published run; f has a plan and cmap.
    // Nominal pixel advances of the current font as float bits (font_of clears them), direct-mapped by glyph: a variable
    // font's advance reads HVAR. Offsets and advances compare as bits (an offset is zero when its magnitude bits are).
    u32 memo_glyph[32],memo_bits[32];
    const auto bits=[](float value) noexcept {u32 out;__builtin_memcpy(&out,&value,4);return out;};
    const auto plain=[&](u32 c,const CutFont& f,bool strict) __attribute__((noinline)) noexcept {
        const auto& cluster=s.clusters[c];if(cluster.glyph_count!=1||cluster.source_end!=cluster.source_first+1)return false;
        const auto& p=output.glyphs[cluster.glyph_first];if((bits(p.advance_offset)|bits(p.ascender_offset))&0x7fffffffu)return false;
        const u32 glyph=p.index,prefix=glyph-f.nominal.ascii_first;
        if(strict&&ascii&&prefix<f.nominal.ascii_count){if(static_cast<u8>(text.data[cluster.source_first])-32u!=prefix)return false;strict=false;}
        const u32 slot=glyph&31u;
        if(memo_glyph[slot]!=glyph){double advance=0;
            if(f.nominal.ascii_advances&&prefix<f.nominal.ascii_count)advance=f.nominal.ascii_advances[prefix];
            else if(f.plan->advance(f.plan->metric_context,static_cast<u16>(glyph),&advance)!=SfntStatus::ok)return false;
            memo_glyph[slot]=glyph;memo_bits[slot]=bits(_mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(static_cast<float>(advance)),f.scale)));}
        if(memo_bits[slot]!=bits(p.advance))return false;
        if(!strict)return true;
        u32 scalar=0;
        if(ascii)scalar=static_cast<u8>(text.data[cluster.source_first]);
        else{const u32 at=byte_at(cluster.source_first);const auto cp=utf8_decode_one(text.data+at,text.bytes-at);if(!cp.valid)return false;scalar=cp.codepoint;}
        if(scalar-32u<f.nominal.ascii_count)return glyph==f.nominal.ascii_first+(scalar-32u);
        u16 mapped=0;return sfnt_cmap_glyph(*f.cmap,scalar,0,&mapped)==SfntStatus::ok&&mapped==glyph;
    };
    // The segment and font of the last cut: consecutive cuts usually share them. A segment whose font cannot be read
    // does not reshape.
    u32 cached_key=absent,segment_key=absent,segment_first=0,segment_end=0;CutFont cached{};
    const auto font_of=[&](u32 key) __attribute__((noinline)) noexcept -> const CutFont& {
        if(key!=cached_key){cached=source.font(source.context,key);cached_key=key;for(auto& glyph:memo_glyph)glyph=absent;}return cached;};
    const auto segment_of=[&](u32 at,u32* first,u32* end) __attribute__((noinline)) noexcept {
        if(segment_key==absent||at<segment_first||at>=segment_end){segment_key=source.segment(source.context,at,&segment_first,&segment_end);
            if(segment_key!=absent){const auto& f=font_of(segment_key);if(!f.plan||!f.cmap)segment_key=absent;}}
        *first=segment_first;*end=segment_end;return segment_key;};
    // A run that starts a line (x 0) at a cut: a cluster without a break opportunity after one the shaping did not end
    // at. Returns that cluster, else 0.
    constexpr u32 unshaped=native_paragraph_newline|native_paragraph_crlf_prefix|native_paragraph_nonvisual|native_paragraph_tab;
    const auto cut_cluster=[&](u32 i) noexcept -> u32 {
        if(runs[i].x!=0||!runs[i].glyph_count)return 0;const u32 c=cluster_at(runs[i].source_first);
        return c&&c<paragraph.cluster_count&&!(s.clusters[c].flags&(native_paragraph_break_before|unshaped|native_paragraph_space))&&!(s.clusters[c-1].flags&unshaped)?c:0;};
    // Whether the shaping crossed the cut at run i's start (cluster c).
    const auto crosses=[&](u32 i,u32 c) noexcept {u32 first=0,end=0;const u32 key=segment_of(runs[i].source_first,&first,&end);
        if(key==absent||first>=runs[i].source_first)return false;const auto& f=font_of(key);return !plain(c-1,f,true)||!plain(c,f,true);};
    // Most cuts cross nothing: the scan allocates nothing and keeps its state in locals.
    u32 crossings=0;
    {const NativeParagraphCluster* const clusters=s.clusters.data;const TextGlyph* const glyphs=output.glyphs;
        const u8* const bytes=reinterpret_cast<const u8*>(text.data);const u32 count=paragraph.cluster_count;
        constexpr u32 opens=native_paragraph_break_before|unshaped|native_paragraph_space;
        // The segment's ASCII prefix (advances, first glyph, count, scale) in ASCII text, else a null table: then a
        // cluster of a prefix byte is strictly plain when it holds that byte's prefix glyph without offsets at the
        // table's advance (plain's own answer).
        const u16* table=nullptr;u32 prefix_glyph=0,prefix_count=0;__m128 scale=_mm_setzero_ps();
        // 1 plain, 0 not, 2 for plain() to answer.
        const auto quick=[&](u32 k) __attribute__((always_inline)) noexcept -> u32 {
            const auto& cluster=clusters[k];
            if(!table||cluster.glyph_count!=1||cluster.source_end!=cluster.source_first+1)[[unlikely]]return 2;
            const u32 offset=bytes[cluster.source_first]-32u;if(offset>=prefix_count)[[unlikely]]return 2;
            const auto& p=glyphs[cluster.glyph_first];
            return !((bits(p.advance_offset)|bits(p.ascender_offset))&0x7fffffffu)&&p.index==prefix_glyph+offset
                &&bits(_mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(static_cast<float>(table[offset])),scale)))==bits(p.advance);};
        // The current segment admits cuts at units lo < at < lo + span + 1; span 0 admits none and asks again.
        u32 lo=0,span=0;
        for(u32 i=1;i<run_count;++i){const auto& run=runs[i];if(run.x!=0||!run.glyph_count)continue;
            const u32 at=run.source_first;u32 c=at;
            if(at>=count||clusters[at].source_first!=at){c=cluster_at(at);if(c>=count)continue;}
            if(!c||(clusters[c].flags&opens)||(clusters[c-1].flags&unshaped))continue;
            if(at-lo-1>=span)[[unlikely]]{u32 first=0,end=0;
                if(segment_of(at,&first,&end)==absent){span=0;continue;}
                lo=first;span=end-first-1;table=ascii?cached.nominal.ascii_advances:nullptr;
                prefix_glyph=cached.nominal.ascii_first;prefix_count=cached.nominal.ascii_count;scale=cached.scale;
                if(at-lo-1>=span)continue;}
            const u32 left=quick(c-1),right=quick(c);
            if(!left||!right)++crossings;
            else if((left|right)&2)[[unlikely]]{if((left==2&&!plain(c-1,cached,true))||(right==2&&!plain(c,cached,true)))++crossings;}}}
    if(!crossings)return;
    // Bit 1, a run starts a line (x 0); bit 0, it starts the line at a cut; bit 2, the shaping crossed that cut. The
    // fitted geometry decides before any run moves.
    constexpr u8 cut=1,line_start=2,crossed=4;
    auto starts=take<u8>(owner.scratch,run_count+1);if(!starts.data)return;
    crossings=0;
    for(u32 i=0;i<=run_count;++i){starts[i]=0;if(!i||i==run_count||runs[i].x!=0)continue;starts[i]=line_start;
        if(const u32 c=cut_cluster(i)){const bool through=crosses(i,c);crossings+=through;starts[i]|=static_cast<u8>(cut|(through?crossed:0));}}
    // The windows, in source order: the reshaped source range and its segment key.
    struct Window {u32 first,end,key;};
    auto windows=take<Window>(owner.scratch,crossings*2);if(!windows.data)return;u32 window_count=0,longest=0;
    for(u32 i=0;i<run_count;++i){const bool before=(starts[i]&crossed)!=0,after=(starts[i+1]&crossed)!=0;if(!before&&!after)continue;
        const u32 run_first=cluster_at(runs[i].source_first),run_end=cluster_at(runs[i].source_first+runs[i].source_count-1)+1;
        u32 right_end=run_first,before_key=absent,first=0,end=0;
        if(before){before_key=segment_of(runs[i].source_first,&first,&end);
            if(before_key!=absent){const auto& f=font_of(before_key);const u32 limit=minimum(minimum(run_end,cluster_at(end-1)+1),run_first+reach);
                right_end=run_first+1;while(right_end<limit&&!(plain(right_end-1,f,false)&&plain(right_end,f,false)))++right_end;}}
        u32 left_first=run_end,after_key=absent;
        if(after){after_key=segment_of(runs[i].source_first+runs[i].source_count-1,&first,&end);
            if(after_key!=absent){const auto& f=font_of(after_key);const u32 limit=maximum(maximum(run_first,cluster_at(first)),run_end>reach?run_end-reach:0u);
                left_first=run_end-1;while(left_first>limit&&!(plain(left_first-1,f,false)&&plain(left_first,f,false)))--left_first;}}
        // Windows that meet within one segment reshape the span from the first to the last together.
        if(before_key!=absent&&after_key==before_key&&left_first<=right_end){windows[window_count++]={run_first,run_end,before_key};continue;}
        if(before_key!=absent)windows[window_count++]={run_first,right_end,before_key};
        if(after_key!=absent)windows[window_count++]={left_first,run_end,after_key};}
    for(u32 w=0;w<window_count;++w){auto& window=windows[w];
        window.first=s.clusters[window.first].source_first;window.end=s.clusters[window.end-1].source_end;longest=maximum(longest,window.end-window.first);}
    // The paragraph shaping's line storage serves every window (each is a piece of a segment it shaped); where it fails
    // (or a cached line shape left none), the windows take storage of their own (a UTF-16 unit takes at most 3 bytes).
    NativeAsciiLineStorage own{};const NativeAsciiLineStorage* work=&s.work;
    const auto take_own=[&]() noexcept {own=storage(owner.scratch,longest*3,longest*12+16);work=&own;};
    if(!s.work.run.glyphs.count)take_own();
    for(u32 w=0;w<window_count;++w){const auto& window=windows[w];if(window.key==absent)continue;
        const u32 first_cluster=cluster_at(window.first),last_cluster=cluster_at(window.end-1);
        const u32 glyph_first=s.clusters[first_cluster].glyph_first,glyph_end=s.clusters[last_cluster].glyph_first+s.clusters[last_cluster].glyph_count;
        const u32 first_byte=byte_at(window.first),end_byte=byte_at(window.end);if(end_byte<=first_byte)continue;
        const Utf8View piece{text.data+first_byte,end_byte-first_byte};const bool start=begins_paragraph(text,first_byte);
        NativeAsciiLineResult line{};auto status=source.shape(source.context,window.key,piece,start,*work,&line);
        if(status!=SfntStatus::ok&&work!=&own){take_own();status=source.shape(source.context,window.key,piece,start,*work,&line);}
        bool same=status==SfntStatus::ok&&line.run.glyph_count==glyph_end-glyph_first&&line.run.source_units==window.end-window.first;
        for(u32 u=0;same&&u<window.end-window.first;++u)same=s.source_glyphs[window.first+u]==absent||work->run.character_glyphs[u]+glyph_first==s.source_glyphs[window.first+u];
        if(same)for(u32 g=0;g<line.run.glyph_count;++g){const auto& p=work->run.placements[g];output.glyphs[glyph_first+g]={p.advance,p.advance_offset,p.ascender_offset,work->run.glyphs[g],0};}
    }
    for(u32 i=0;i<run_count;++i){if(!((starts[i]|starts[i+1])&crossed))continue;
        // The run's width follows its published advances; the later runs of its line move by the change.
        float width=0;for(u32 g=0;g<runs[i].glyph_count;++g)width+=output.glyphs[runs[i].glyph_first+g].advance;
        float delta=width-runs[i].width;runs[i].width=width;
        for(u32 j=i+1;j<run_count&&delta!=0&&!(starts[j]&line_start);++j){runs[j].x+=delta;
            if(s.clusters[cluster_at(runs[j].source_first)].flags&native_paragraph_tab){const float left=runs[j].width-delta;
                runs[j].width=left>0?left:0;delta=left>0?0:-left;}}
    }
}
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
bool paragraph(const TextSystem& system,const Binding& binding,const NativeFormat* format,const NativeTextRequest& request,
    ShapedText* output,TextMeasureResult* measure,const ParagraphMode& mode) noexcept {
    auto& owner=*system.native_text;const Utf8View text=request.text;const float width=request.width,height=request.height;
    const TextWrapping wrapping=request.wrapping;const TextOverflow overflow=request.overflow;
    const bool latin=mode.latin;auto* hits=mode.hits;
    Slice<NativeParagraphLineFit> fit{};
    const float em=format->em;
    if(overflow==TextOverflow::ellipsis&&!(height>0))return false;
    // The text this context shaped last, as a paragraph or as a single printable line.
    const bool same=owner.last_valid&&!owner.last_styled&&owner.last_format==format&&owner.last_em==em&&owner.last_independent==system.independent_letters&&owner.last_tracking==system.tracking&&
       owner.last_text.count==text.bytes&&bytes_equal(owner.last_text.data,text.data,text.bytes);
    if(same&&owner.last_paragraph){}
    else if(same){
        owner.last_valid=false;owner.prefer_multiline=false;const auto& line=owner.last_line;const auto& source=owner.last_storage;
        NativeAsciiParagraphStorage s{};s.glyphs=source.run.glyphs;s.placements=source.run.placements;s.source_glyphs=source.run.character_glyphs;
        s.clusters=take<NativeParagraphCluster>(owner.scratch,line.cluster_count);auto runs=take<NativeParagraphRun>(owner.scratch,line.run.source_units);if(!s.clusters.data||!runs.data)return false;
        u32 first=0;for(u32 i=0;i<line.cluster_count;++i){const auto& c=source.clusters[i];const u32 g=source.run.character_glyphs[first],end=c.source_end==line.run.source_units?line.run.glyph_count:source.run.character_glyphs[c.source_end];
            s.clusters[i]={first,c.source_end,g,end-g,c.width,0};first=c.source_end;}
        if(!latin)native_ascii_paragraph_flags(text,{s.clusters.data,line.cluster_count});
        else if(native_latin_paragraph_boundaries(text,{s.clusters.data,line.cluster_count},boundary_storage(runs))!=SfntStatus::ok){++owner.execute_failed;return false;}
        owner.paragraph_storage=s;owner.paragraph_shape={line.run.source_units,line.run.glyph_count,line.cluster_count,line.vertical};owner.paragraph_runs=runs;owner.last_paragraph=true;owner.last_styled=false;owner.last_valid=true;
    }
    else{
        owner.last_valid=false;owner.prefer_multiline=false;u32 longest=0,segment=0,printable=0,units=latin?0:text.bytes;
        if(!latin)for(u32 i=0;i<text.bytes;++i){if(text.data[i]>=32){++segment;++printable;longest=maximum(longest,segment);}else segment=0;}
        else for(u32 i=0;i<text.bytes;){const auto cp=utf8_decode_one(text.data+i,text.bytes-i);if(!cp.valid)return false;
            if(cp.codepoint==9||cp.codepoint==10||cp.codepoint==13||cp.codepoint==0x85||cp.codepoint==0x2028||cp.codepoint==0x2029)segment=0;
            else{segment+=cp.width;printable+=cp.width;longest=maximum(longest,segment);}units+=cp.codepoint>65535?2u:1u;i+=cp.width;}
        NativeAsciiParagraphStorage s;NativeParagraphShape shape;Slice<char> saved{};Slice<NativeParagraphRun> runs{};SfntStatus status{}; // the shapers reset shape
        for(u32 attempt=0;attempt<2;++attempt){
            arena_reset(&owner.scratch);const u32 factor=attempt?4u:1u;const u32 glyphs=printable?printable*factor+16:0;
            saved=take<char>(owner.scratch,text.bytes);if(!saved.data)return false;
            if(longest)s.work=storage(owner.scratch,longest,longest*factor+16,false,attempt!=0);else reset_value(&s.work);s.glyphs=take<u16>(owner.scratch,glyphs);s.placements=take<SfntPlacement>(owner.scratch,glyphs);
            // Source maps, clusters and runs are bounded by UTF-16 units, not UTF-8 bytes.
            s.source_glyphs=take<u32>(owner.scratch,units);s.clusters=take<NativeParagraphCluster>(owner.scratch,units);
            runs=take<NativeParagraphRun>(owner.scratch,units);if(!runs.data)return false;
            status=latin?native_latin_paragraph_shape(owner.store,binding.plan,text,system.independent_letters,em,s,boundary_storage(runs),&shape,em*system.tracking,mode.profile):native_ascii_paragraph_shape(owner.store,binding.plan,text,system.independent_letters,em,s,&shape,em*system.tracking);
            if(status!=SfntStatus::output_too_small||attempt)break;++owner.storage_retries;
        }
        if(status!=SfntStatus::ok){++owner.execute_failed;return false;}
        copy_bytes(saved.data,text.data,text.bytes);owner.last_text={saved.data,text.bytes};++owner.text_epoch;owner.paragraph_storage=s;owner.paragraph_shape=shape;owner.paragraph_runs=runs;
        owner.last_format=format;owner.last_em=em;owner.last_independent=system.independent_letters;owner.last_tracking=system.tracking;owner.last_paragraph=true;owner.last_styled=false;owner.last_valid=true;
    }
    const auto& shape=owner.paragraph_shape;const auto& s=owner.paragraph_storage;NativeParagraphLayout layout; // the layout resets it
    if(mode.plan){if(!mode.plan->storage->allocate(owner,shape.cluster_count))return false;fit=mode.plan->storage->fit;}
    if(native_prepared_paragraph_layout(shape,{s.clusters.data,shape.cluster_count},{s.placements.data,shape.glyph_count},width,format->tab_stop,wrapping==TextWrapping::wrap,owner.paragraph_runs,&layout,hits,overflow==TextOverflow::ellipsis?height:0,fit)!=SfntStatus::ok){++owner.execute_failed;return false;}
    if(mode.plan){*mode.plan->planning=layout;return true;}
    // Windows trims overlong words instead of using the clip-mode emergency
    // wrap. Fitting aggregate metrics alone cannot establish no trimming.
    if(overflow==TextOverflow::ellipsis&&(layout.flags&native_paragraph_emergency_break||layout.width>width)){
        if(layout.line_count==1&&!hits&&trim_single_line(system,&binding,format,request,layout,output,measure))return true;
        return false;}
    if(output){
        const auto* final_run=layout.run_count?owner.paragraph_runs.data+layout.run_count-1:nullptr;
        const u32 visible_glyphs=(layout.flags&native_paragraph_height_trimmed)?(final_run?final_run->glyph_first+final_run->glyph_count:0):shape.glyph_count;
        const u32 visible_source=(layout.flags&native_paragraph_height_trimmed)?(final_run?static_cast<u32>(final_run->source_first)+final_run->source_count:0):shape.source_units;
        if(layout.run_count>output->run_capacity||visible_glyphs>output->glyph_capacity||shape.source_units>output->cluster_capacity||visible_glyphs>65535)return output_capacity_failure(owner);
        publish_glyphs(output->glyphs,s,0,visible_glyphs);
        // A cut word's sides reshape on their lines where the shaping crossed the cut; the shaping restarts only at
        // controls, which no run spans.
        if(layout.flags&native_paragraph_emergency_break){
            struct Cut {const NativeTextContext& owner;const Binding& binding;const TextSystem& system;const ParagraphMode& mode;float em;u32 units;bool latin;}
                cut{owner,binding,system,mode,em,shape.source_units,latin};
            reshape_emergency_cuts(owner,layout.run_count,*output,{&cut,
                [](void* context,u32,u32* first,u32* end) noexcept {*first=0;*end=static_cast<const Cut*>(context)->units;return 0u;},
                [](void* context,u32) noexcept {const auto& c=*static_cast<const Cut*>(context);return cut_font(c.owner.store,c.binding.plan,c.system.independent_letters,c.em);},
                [](void* context,u32,Utf8View piece,bool start,const NativeAsciiLineStorage& work,NativeAsciiLineResult* line) noexcept {const auto& c=*static_cast<const Cut*>(context);
                    return c.latin?native_latin_line(c.owner.store,c.binding.plan,piece,c.system.independent_letters,c.em,work,line,c.em*c.system.tracking,c.mode.profile,false,false,true,start):
                        native_ascii_line(c.owner.store,c.binding.plan,piece,c.system.independent_letters,c.em,work,line,c.em*c.system.tracking);}});}
        for(u32 i=0;i<shape.source_units;++i)output->clusters[i]=i<visible_source?static_cast<u16>(s.source_glyphs[i]):0xffffu;
        for(u32 i=0;i<layout.run_count;++i){const auto& run=owner.paragraph_runs[i];output->runs[i]={binding.font,run.x,run.baseline,em,run.glyph_first,run.glyph_count,run.source_first,run.source_count,0,0,true};}
        if(!retain_fonts(owner.fonts,output,layout.run_count))return false;
        output->glyph_count=visible_glyphs;output->run_count=layout.run_count;output->cluster_count=shape.source_units;output->width=layout.width;output->width_including_trailing_whitespace=layout.extent;output->height=layout.height;output->line_count=layout.line_count;
        ++owner.shaped;++owner.paragraphs_shaped;
    }else if(measure){*measure={layout.width,layout.extent,layout.height,shape.source_units,layout.line_count,TextShapeError::none,layout.reuse_limit};++owner.measured;++owner.paragraphs_measured;}
    else return false;return true;
}
}
bool native_text_context_initialize(NativeTextContext** output,NativeFontSession* fonts) noexcept {
    *output=nullptr;if(!fonts)return false;
    auto* reserved=static_cast<u8*>(pages_reserve(context_reserved_bytes));if(!reserved)return false;
    if(!pages_commit_at(reserved, sizeof(NativeTextContext))){pages_release(reserved);return false;}
    auto* owner=reinterpret_cast<NativeTextContext*>(reserved);reset_value(owner);owner->backing=owner;
    // Binding prefixes share the owner's final page; neither array ever moves.
    owner->bindings=reinterpret_cast<Binding*>(reserved+sizeof(NativeTextContext));
    owner->store={native_font_session_instances(fonts),{reinterpret_cast<NativeRunPlanSlot*>(reserved+binding_region_bytes),0}};
    owner->arabic_store={&owner->store,{reinterpret_cast<NativeArabicPlanSlot*>(reserved+binding_region_bytes+plan_region_bytes),0}};
    if(!arena_initialize(&owner->scratch,32*1024*1024,0,4096,ArenaTag::text)||!native_text_catalogs_initialize(&owner->catalogs)||!native_font_session_retain(fonts)){
        native_text_catalogs_release(&owner->catalogs);arena_release(&owner->scratch);pages_release(owner);return false;}
    owner->fonts=fonts;*output=owner;return true;
}
bool native_text_candidate_take_output_failure(const TextSystem& system) noexcept {
    if(!system.native_text)return false;const bool failed=system.native_text->output_capacity_failed;system.native_text->output_capacity_failed=false;return failed;
}
bool native_text_format_create(NativeTextContext* owner,const NativeTextFormatDescription& d,u32* handle) noexcept {
    *handle=0;if(!owner)return false;
    *handle=intern_format(*owner,{{d.family,d.scope,d.properties},d.em_size,d.tab_stop,0,d.word_wrap});return *handle!=0;
}
bool native_text_context_set_code_format(NativeTextContext* owner,u32 handle) noexcept {
    if(!owner||owner->binding_count||!format_at(*owner,handle))return false;
    owner->code_format=handle;return true;
}
bool native_text_format_prepare(NativeTextContext* owner,u32 handle) noexcept {
    if(!owner)return false;const auto* format=format_at(*owner,handle);
    const auto* prepared=format?binding(*owner,format,0):nullptr;
    return prepared&&!(prepared->key&binding_missing_family);
}
u64 native_text_format_identity(const TextSystem& system) noexcept {
    if(!system.native_text||!system.native_format)return 0;
    const auto* value=format_at(*system.native_text,system.native_format);return value?value->identity:0;
}
bool native_text_register_font_path(NativeTextContext* owner,const wchar_t* path,u32* scope) noexcept {
    return owner&&native_text_catalog_register_path(&owner->catalogs,path,scope);
}
namespace {
// The styled editor layout, with the stale-generation retry.
bool styled_hits(const TextSystem&,const NativeTextRequest&,NativeParagraphHitStorage&,TextMeasureResult*) noexcept;
}
bool native_text_candidate_hits_once(const TextSystem& system,const NativeTextRequest& request,NativeParagraphHitStorage& hits,TextMeasureResult* measure) noexcept {
    CatalogOperation catalog_operation(system.native_text);
    if(!hits.output)return false;reset_value(&(*hits.output));
    const Utf8View text=request.text;
    if(!system.native_text||!tracking_valid(system.tracking)||!text.bytes||text.bytes>native_text_maximum_bytes||!text.data)return false;
    if(text.bytes>16000)return styled_hits(system,request,hits,measure);
    const auto& cached=*system.native_text;
    if(cached.last_valid&&cached.last_styled&&(cached.last_mode&8)&&!cached.last_styles.count&&cached.last_text.count==text.bytes&&bytes_equal(cached.last_text.data,text.data,text.bytes)&&
        styled_hits(system,request,hits,measure))return true;
    bool latin=false;for(u32 i=0;i<text.bytes;++i){const auto c=static_cast<u8>(text.data[i]);if((c<32&&c!=9&&c!=10&&c!=13)||c>126)latin=true;}
    if(latin&&!latin_text(text))return styled_hits(system,request,hits,measure);
    const auto* format=resolve_format(system,request.wrapping);if(!format)return false;
    auto& owner=*system.native_text;auto* selected=binding(owner,format);if(!selected)return false;
    return paragraph(system,*selected,format,request,nullptr,measure,{latin,nullptr,&hits,nullptr})||styled_hits(system,request,hits,measure);
}
namespace {
void release_context_contents(NativeTextContext* o) noexcept {
    const u64 counts[]={o->shaped,o->measured,o->prepare_failed,o->execute_failed,o->storage_retries,o->arabic_shaped,o->arabic_measured,
                        o->paragraphs_shaped,o->paragraphs_measured,o->latin_shaped,o->latin_measured};
    LogEvent("native_text_released").fields("native_lines_shaped\0native_lines_measured\0native_line_prepare_failures\0native_line_execute_failures\0"
        "native_line_storage_retries\0native_arabic_lines_shaped\0native_arabic_lines_measured\0native_paragraphs_shaped\0"
        "native_paragraphs_measured\0native_latin_lines_shaped\0native_latin_lines_measured",counts).write(LogLevel::info,"text");
    for(auto* sign=o->omission_signs;sign;sign=sign->next)native_font_run_release(native_font_session_runs(o->fonts),sign->font);
    for(u32 i=0;i<o->binding_count;++i){auto& slot=o->bindings[i];if(slot.font_flags!=emoji_font_flag&&slot.arabic.slot)native_arabic_plan_release(&o->arabic_store,slot.arabic);if(slot.plan.slot)native_run_plan_release(&o->store,slot.plan);if(slot.font.slot)native_font_run_release(native_font_session_runs(o->fonts),slot.font);}
    if(!native_font_session_release(&o->fonts))log_write(LogLevel::error,"text","native_line_session_has_live_handles");
    native_text_catalogs_release(&o->catalogs);
    arena_release(&o->scratch);
}
}
void native_text_context_release(NativeTextContext** pointer) noexcept {
    if(!*pointer)return;auto* o=*pointer;auto* backing=o->backing;
    release_context_contents(o);if(backing!=o)pages_release(backing);
    pages_release(o);*pointer=nullptr;
}
#include "native_text_recovery.inc"
#include "native_text_styled.inc"
namespace {
bool trim_single_line(const TextSystem& system,const Binding* binding,const NativeFormat* format,const NativeTextRequest& request,
    const NativeParagraphLayout& complete,ShapedText* output,TextMeasureResult* measure,RtlLineOutput* directional) noexcept {
    auto& owner=*system.native_text;const float width=request.width;const ConstSlice<TextHitRange> hits=request.hits;
    const auto* sign=omission_sign(owner,format);
    if(!sign){
        // The first sign preparation can resolve a fallback font and replace
        // shape scratch. Cache it, then rebuild the original source once
        // (only the plain paragraph path has a binding; its request is unstyled).
        return binding&&prepare_omission_sign(owner,system,format)&&native_text_candidate_line(system,request,output,measure);
    }
    const auto& shape=owner.paragraph_shape;const auto& s=owner.paragraph_storage;
    const float baseline=complete.run_count?owner.paragraph_runs[0].baseline:shape.vertical.baseline;
    const auto mark=arena_mark(&owner.scratch);
    struct Rewind {Arena& arena;ArenaMark mark;~Rewind() noexcept {arena_rewind(&arena,mark);}} rewind{owner.scratch,mark};
    u32 tab_count=0;for(u32 i=0;i<shape.cluster_count;++i)tab_count+=(s.clusters[i].flags&native_paragraph_tab)!=0;
    auto tabs=take<float>(owner.scratch,tab_count);if(tab_count&&!tabs.data)return false;
    float pen=0;u32 tab_index=0;
    for(u32 i=0;i<shape.cluster_count;++i){const auto& c=s.clusters[i];
        if(c.flags&native_paragraph_tab){const float q=pen/format->tab_stop;if(!(q>=0)||q>1000000)return false;
            const float next=static_cast<float>(static_cast<u32>(q)+1)*format->tab_stop;
            tabs[tab_index++]=next-pen;pen+=tabs[tab_index-1];}
        else pen+=c.width;
    }
    NativeLineTrimCut cut{};
    if(native_line_trim_cut({s.clusters.data,shape.cluster_count},complete.width,complete.extent,width,sign->width,false,{tabs.data,tabs.count},&cut)!=SfntStatus::ok)return false;
    NativeParagraphShape prefix=shape;prefix.cluster_count=cut.clusters;
    prefix.source_units=cut.clusters?s.clusters[cut.clusters-1].source_end:0;
    prefix.glyph_count=cut.clusters?s.clusters[cut.clusters-1].glyph_first+s.clusters[cut.clusters-1].glyph_count:0;
    bool decorations=false;if(output&&!binding)for(u32 i=0;i<owner.last_styles.count;++i)decorations|=(owner.last_styles[i].flags&native_decoration_flags)!=0;
    NativeParagraphLayout placed{};
    NativeParagraphLineSink sink{};u32* written=nullptr;
    if(directional){
        directional->written=directional->byte=directional->source=directional->span=0;
        directional->omission=cut.sign;directional->omission_width=sign->width;directional->omission_x=0;
        u32 span=0;while(span+1<owner.styled_spans.count&&owner.styled_spans[span].end_unit<=prefix.source_units)++span;
        directional->omission_level=owner.last_mode&32?static_cast<u8>(owner.styled_analysis[span]):static_cast<u8>(1);
        if(cut.sign&&(decorations||hits.count)){auto zeroes=take<NativeOmissionZero>(owner.scratch,owner.styled_spans.count-span);if(!zeroes.data)return false;u32 count=0;
            for(u32 i=span;i<owner.styled_spans.count;++i){const auto& source=owner.styled_spans[i];const u8 level=owner.last_mode&32?static_cast<u8>(owner.styled_analysis[i]):static_cast<u8>(1);
                if(count&&zeroes[count-1].level==level)zeroes[count-1].end=source.end_unit;
                else zeroes[count++]={maximum(prefix.source_units,static_cast<u32>(source.first_unit)),source.end_unit,0,level};}
            directional->zeroes={zeroes.data,count};}
        sink={directional,output?publish_rtl_line:nullptr,owner.styled_reset,split_rtl_fallback_space};if(output)written=&directional->written;
    }
    if(sink.trailing_reset.count)sink.trailing_reset.count=prefix.cluster_count;
    const auto status=binding?
        native_prepared_paragraph_layout(prefix,{s.clusters.data,prefix.cluster_count},{s.placements.data,prefix.glyph_count},width,format->tab_stop,false,owner.paragraph_runs,&placed):
        native_prepared_styled_paragraph_layout(prefix,{s.clusters.data,prefix.cluster_count},{s.placements.data,prefix.glyph_count},{owner.styled_parts.data,owner.styled_parts.count},width,format->tab_stop,false,owner.paragraph_runs,&placed,owner.styled_lines,nullptr,sink);
    if(status!=SfntStatus::ok)return false;
    const auto style_for=[&](u32 run) noexcept -> const StyledSpan* {
        if(binding)return nullptr;u32 first=0,end=owner.styled_spans.count-1;
        while(first<end){const u32 middle=first+(end-first)/2;
            if(owner.styled_spans[middle].end_unit<=owner.paragraph_runs[run].source_first)first=middle+1;else end=middle;}
        return owner.styled_spans.data+first;
    };
    if(output){
        const u32 published_glyphs=written?*written:prefix.glyph_count;
        const u32 sign_runs=cut.sign?1u:0u,sign_glyphs=cut.sign?sign->glyphs:0u;
        if(placed.run_count+sign_runs>output->run_capacity||published_glyphs>output->glyph_capacity||sign_glyphs>output->glyph_capacity-published_glyphs||shape.source_units>output->cluster_capacity||published_glyphs+sign_glyphs>65535)return output_capacity_failure(owner);
        if(!output->glyphs||!output->clusters||!output->runs||output->run_count||output->native_fonts())return false;
        if(!written)publish_glyphs(output->glyphs,s,0,prefix.glyph_count);
        if(cut.sign)copy_bytes(output->glyphs+published_glyphs,sign+1,sign_glyphs*sizeof(TextGlyph));
        if(!written)for(u32 i=0;i<prefix.source_units;++i)output->clusters[i]=static_cast<u16>(s.source_glyphs[i]);
        for(u32 i=prefix.source_units;i<shape.source_units;++i)output->clusters[i]=0xffffu;
        const auto* last=placed.run_count?owner.paragraph_runs.data+placed.run_count-1:nullptr;
        float x=last?last->x+last->width:0;
        if(directional&&cut.sign)x=directional->omission_x;
        u32 decoration_count=0,hit_count=0;
        if(decorations||hits.count){
            if(!owner.styled_lines.count)return false;owner.styled_lines[0].height=complete.height;
            for(u32 i=0;i<placed.run_count;++i)owner.paragraph_runs[i].baseline=baseline;
            const NativeOmissionZero zero{prefix.source_units,shape.source_units,x+sign->width,0};
            const NativeStyledOmission omission{prefix.source_units,x,sign->width,complete.height,directional?directional->omission_visual:placed.run_count,
                directional?ConstSlice<NativeOmissionZero>{directional->zeroes.data,directional->zeroes.count}:ConstSlice<NativeOmissionZero>{&zero,1}};
            if(decorations&&!native_styled_decorations(owner,placed,width,format->tab_stop,{output->decorations,output->decoration_capacity},&decoration_count,written?output:nullptr,cut.sign?&omission:nullptr))return false;
            if(!native_collect_hit_regions(owner,placed,format->tab_stop,hits,true,output,&hit_count,written?output:nullptr,cut.sign?&omission:nullptr))return false;
        }
        for(u32 i=0;i<placed.run_count;++i){const auto& r=owner.paragraph_runs[i];const auto* style=style_for(i);
            const float origin=written?output->runs[i].baseline_x:r.x;const u32 first=written?output->runs[i].first_glyph:r.glyph_first,count=written?output->runs[i].glyph_count:r.glyph_count;const u8 level=written?output->runs[i].bidi_level:0;
            output->runs[i]={binding?binding->font:style->binding()->font,origin,baseline,style?style->em:format->em,first,count,r.source_first,r.source_count,style?style->flags:0,level,true};}
        const float y=baseline-sign->baseline+sign->baseline;
        if(cut.sign){output->runs[placed.run_count]={sign->font,x,y,format->em,published_glyphs,sign_glyphs,0,1,0,0,true};
            output->clusters[0]=static_cast<u16>(published_glyphs);}
        if(!retain_fonts(owner.fonts,output,placed.run_count+sign_runs))return false;
        output->glyph_count=published_glyphs+sign_glyphs;output->run_count=placed.run_count+sign_runs;
        output->cluster_count=shape.source_units;output->decoration_count=decoration_count;output->hit_region_count=hit_count;output->width=cut.width;output->width_including_trailing_whitespace=cut.extent;output->height=complete.height;output->line_count=1;
        ++owner.shaped;++owner.paragraphs_shaped;
    }else if(measure){*measure={cut.width,cut.extent,complete.height,shape.source_units,1,TextShapeError::none};++owner.measured;++owner.paragraphs_measured;}
    else return false;
    return true;
}
}

namespace {
// The omission sign of the plan, null when there is no plan. The line fits go to `storage`.
const NativeOmissionSign* prepare_trim_plan(const TextSystem& system,const NativeTextRequest& source,
    NativeParagraphLayout* output,NativeTrimPlanScratch* storage,bool require_styled) noexcept {
    CatalogOperation catalog_operation(system.native_text);
    reset_value(output);
    // The plan is the ellipsis layout's; hits never take part.
    NativeTextRequest request=source;request.overflow=TextOverflow::ellipsis;request.hits={};
    const Utf8View text=request.text;const float width=request.width,height=request.height;
    if(!system.native_text||!text.data||!text.bytes||text.bytes>native_text_maximum_bytes||!(height>0)||!tracking_valid(system.tracking))return nullptr;
    const auto* format=resolve_format(system,request.wrapping);if(!format)return nullptr;
    auto& owner=*system.native_text;TextMeasureResult prepared{};NativeParagraphLayout layout{};
    const auto* sign=omission_sign(owner,format);
    if(!sign&&!(sign=prepare_omission_sign(owner,system,format)))return nullptr;
    const TrimPlanTarget plan{&layout,storage};
    bool plain=!request.styles.count&&!require_styled&&text.bytes<=16000;for(u32 i=0;plain&&i<text.bytes;++i){const auto c=static_cast<u8>(text.data[i]);plain=(c>=32&&c<=126)||c==9||c==10||c==13;}
    if(plain){auto* selected=binding(owner,format);if(!selected||!paragraph(system,*selected,format,request,nullptr,&prepared,{false,nullptr,nullptr,&plan}))return nullptr;}
    else if(!native_text_styled_plan_or_output(system,request,nullptr,&prepared,nullptr,&plan,require_styled))return nullptr;
    const auto fit=storage->fit;
    const auto& shape=owner.paragraph_shape;const auto& s=owner.paragraph_storage;
    const auto mark=arena_mark(&owner.scratch);
    struct Rewind {Arena& arena;ArenaMark mark;~Rewind() noexcept {arena_rewind(&arena,mark);}} rewind{owner.scratch,mark};
    u32 tab_capacity=0;for(u32 i=0;i<shape.cluster_count;++i)tab_capacity+=(s.clusters[i].flags&native_paragraph_tab)!=0;
    auto tabs=take<float>(owner.scratch,tab_capacity);if(tab_capacity&&!tabs.data)return nullptr;
    layout.width=layout.extent=0;
    for(u32 i=0;i<layout.line_count;++i){auto& line=fit[i];
        if(line.flags&native_line_fit_hidden){line.visible_clusters=0;line.flags|=native_line_fit_trimmed;continue;}
        const u32 first=line.first_cluster;u32 end=first+line.cluster_count;
        while(end>first&&(s.clusters[end-1].flags&(native_paragraph_newline|native_paragraph_crlf_prefix)))--end;
        float pen=0;u32 count=0;
        for(u32 c=first;c<end;++c){const auto& cluster=s.clusters[c];
            if(cluster.flags&native_paragraph_tab){const float q=pen/format->tab_stop;if(!(q>=0)||q>1000000)return nullptr;
                const float next=static_cast<float>(static_cast<u32>(q)+1)*format->tab_stop;tabs[count++]=next-pen;pen=next;}
            else pen+=cluster.width;}
        const bool force=(line.flags&native_line_fit_force_sign)!=0;const bool trimmed=force||line.width>width;NativeLineTrimCut cut{};
        if(native_line_trim_cut({s.clusters.data+first,end-first},line.width,line.extent,width,sign->width,force,{tabs.data,count},&cut)!=SfntStatus::ok)return nullptr;
        line.visible_clusters=static_cast<u16>(cut.clusters);line.width=cut.width;line.extent=cut.extent;
        if(cut.sign)line.flags|=native_line_fit_sign;if(trimmed)line.flags|=native_line_fit_trimmed;
        layout.width=maximum(layout.width,line.width);layout.extent=maximum(layout.extent,line.extent);
    }
    *output=layout;return sign;
}

}
#include "native_text_multiline_draw.inc"

// Every single-line shape and measure enters here first, including cached
// emoji and styled text: compiled for speed inside the size-optimized adapter.
#pragma clang attribute pop
bool native_text_candidate_line_once(const TextSystem& system,const NativeTextRequest& request,ShapedText* output,TextMeasureResult* measure) noexcept {
    CatalogOperation catalog_operation(system.native_text);
    const Utf8View text=request.text;const float width=request.width,height=request.height;
    // The styled path is the general one; the line request carries no styles.
    const auto styled=[&]() noexcept {return native_text_candidate_styled(system,request,output,measure);};
    if(!system.native_text||!tracking_valid(system.tracking)||!text.bytes||text.bytes>native_text_maximum_bytes||!text.data)return false;
    if(text.bytes>16000)return styled();
    auto& owner=*system.native_text;
    if(owner.last_valid&&owner.last_styled&&(owner.last_mode&14)&&!owner.last_styles.count&&owner.last_text.count==text.bytes&&bytes_equal(owner.last_text.data,text.data,text.bytes)&&
        styled())return true;
    const auto* format=resolve_format(system,request.wrapping);
    bool arabic=false,controls=false,latin=false;u8 script=0;
    // The route this text took last time, while last_text still holds it: skips classification, which decodes
    // the text several times. Until the next shape last_text stays this text while last_valid holds.
    const bool known=format&&owner.last_valid&&!owner.last_styled&&owner.route_epoch==owner.text_epoch&&owner.route_format==format&&
       owner.last_tracking==system.tracking&&owner.last_text.count==text.bytes&&bytes_equal(owner.last_text.data,text.data,text.bytes);
    if(known){
        arabic=(owner.route_flags&1)!=0;controls=(owner.route_flags&2)!=0;latin=(owner.route_flags&4)!=0;script=owner.route_script;
    }else{
        for(u32 i=0;i<text.bytes;++i){const auto c=static_cast<u8>(text.data[i]);if(c==9||c==10||c==13)controls=true;else if(c<32||c>126)arabic=true;}
        if(arabic){const auto first=utf8_decode_one(text.data,text.bytes);
            const auto first_script=first.valid?unicode_properties(first.codepoint)->script():UnicodeScript::zzzz;
            u16 profile_script=0;switch(first_script){
                case UnicodeScript::hani:profile_script=han_script;break;case UnicodeScript::armn:profile_script=armenian_script;break;
                case UnicodeScript::geor:profile_script=georgian_script;break;case UnicodeScript::cher:profile_script=cherokee_script;break;
                case UnicodeScript::ethi:profile_script=ethiopic_script;break;case UnicodeScript::runr:profile_script=runic_script;break;default:break;}
            if(profile_script){
                if(!format)return false;
                const auto* selected=binding(owner,format);if(!selected)return false;
                const auto* instance=native_font_instance_get(*owner.store.instances,owner.store.slots[selected->plan.slot-1].instance);
                const auto* font=instance?native_font_get(*owner.store.instances->fonts,instance->face):nullptr;u16 glyph=0;
                if(font&&sfnt_cmap_glyph(font->cmap,first.codepoint,0,&glyph)==SfntStatus::ok&&glyph&&single_script_text(text,first_script)){
                    const auto* profile=alphabetic_profile(owner,*selected,profile_script,system.independent_letters);
                    if(profile&&paragraph(system,*selected,format,request,output,measure,{true,profile}))return true;
                }
                return styled();
            }
        }
        if(arabic&&!arabic_text(text)){
            if(hebrew_text(text)||itemized_text(text))return styled();
            if(!latin_text(text,&controls)&&(!latin_text(text,&controls,true,true,&script)||!script||controls))return styled();arabic=false;latin=true;}
        if(arabic&&system.tracking)return styled();
    }
    if(!format)return false;
    auto* selected=binding(owner,format);if(!selected)return false;
    const auto* profile=script?alphabetic_profile(owner,*selected,script,system.independent_letters):nullptr;if(script&&!profile)return false;
    const auto routed=[&]() noexcept {owner.route_epoch=owner.text_epoch;owner.route_format=format;
        owner.route_flags=static_cast<u8>((arabic?1:0)|(controls?2:0)|(latin?4:0));owner.route_script=script;return true;};
    // Arabic text has no controls here (arabic_text admits none); preparing its profile can invalidate the cache.
    if(arabic&&!prepare_script_profile(owner,*selected,arabic_script,system.independent_letters))return styled();
    const float em=format->em;
    // The text this context shaped last, unless a control sends it to the paragraph path anyway.
    const bool same=!controls&&owner.last_valid&&!owner.last_styled&&owner.last_format==format&&owner.last_em==em&&owner.last_independent==system.independent_letters&&owner.last_tracking==system.tracking&&
       owner.last_text.count==text.bytes&&(known||bytes_equal(owner.last_text.data,text.data,text.bytes));
    if(!arabic&&(controls||(same&&owner.last_paragraph)))
        return (paragraph(system,*selected,format,request,output,measure,{latin,profile})&&routed())||styled();
    if(!same||owner.last_paragraph){
        owner.last_valid=false;owner.prefer_multiline=false;NativeAsciiLineStorage buffers{};Slice<char> saved_text{};
        NativeAsciiLineResult line{};SfntStatus status{};
        for(u32 attempt=0;attempt<2;++attempt){
            arena_reset(&owner.scratch);saved_text=take<char>(owner.scratch,text.bytes);if(!saved_text.data)return false;
            buffers=storage(owner.scratch,text.bytes,text.bytes*(attempt?4u:1u)+16,arabic,attempt!=0);
            reset_value(&line);
            status=arabic?arabic_line(owner,*selected,text,system.independent_letters,em,buffers,&line):latin?native_latin_line(owner.store,selected->plan,text,system.independent_letters,em,buffers,&line,em*system.tracking,profile):native_ascii_line(owner.store,selected->plan,text,system.independent_letters,em,buffers,&line,em*system.tracking);
            if(status!=SfntStatus::output_too_small||attempt)break;++owner.storage_retries;
        }
        if(status!=SfntStatus::ok){++owner.execute_failed;return styled();}
        copy_bytes(saved_text.data,text.data,text.bytes);owner.last_text={saved_text.data,text.bytes};++owner.text_epoch;owner.last_storage=buffers;owner.last_line=line;
        owner.last_format=format;owner.last_em=em;owner.last_independent=system.independent_letters;owner.last_tracking=system.tracking;owner.last_paragraph=false;owner.last_styled=false;owner.last_valid=true;
    }
    const auto& buffers=owner.last_storage;const auto& line=owner.last_line;
    if(!(line.geometry_flags&native_line_ordered_x))return false;
    if(line.width_including_trailing>width||line.vertical.height>height){
        if(!arabic)return (paragraph(system,*selected,format,request,output,measure,{latin,profile})&&routed())||styled();
        return styled();}
    if(output){
        const bool split=line.trailing_source_units&&line.trailing_source_units<line.run.source_units;
        const u32 run_count=split?2u:1u;const u32 trim=line.run.source_units-line.trailing_source_units;
        NativeLinePosition tail{};if(split&&native_ascii_line_position({buffers.clusters.data,line.cluster_count},line,trim,false,&tail)!=SfntStatus::ok)return false;
        const u32 split_glyph=split?buffers.run.character_glyphs[trim]:line.run.glyph_count;
        if(run_count>output->run_capacity||line.run.glyph_count>output->glyph_capacity||line.run.source_units>output->cluster_capacity||line.run.glyph_count>65535)return output_capacity_failure(owner);
        // The loops read their pointers and counts from locals: without them each store forces a reload.
        TextGlyph* const out=output->glyphs;u16* const first_glyphs=output->clusters;const auto run=buffers.run;const u32 glyph_count=line.run.glyph_count,units=line.run.source_units;
        for(u32 i=0;i<glyph_count;++i){const auto& p=run.placements[i];out[i]={p.advance,p.advance_offset,p.ascender_offset,arabic?run.shaping.glyphs[i].glyph.glyph:run.glyphs[i],0};}
        for(u32 i=0;i<units;++i)first_glyphs[i]=static_cast<u16>(run.character_glyphs[i]);
        output->runs[0]={selected->font,arabic?line.caret_end:0,line.vertical.baseline,em,0,split_glyph,0,split?trim:line.run.source_units,0,static_cast<u8>(arabic?1:0),true};
        if(split){output->runs[1]={selected->font,tail.left,line.vertical.baseline,em,split_glyph,line.run.glyph_count-split_glyph,trim,line.trailing_source_units,0,0,true};}
        if(!retain_fonts(owner.fonts,output,run_count))return false;
        output->glyph_count=line.run.glyph_count;output->run_count=run_count;output->cluster_count=line.run.source_units;output->width=line.width;output->width_including_trailing_whitespace=line.width_including_trailing;output->height=line.vertical.height;output->line_count=1;++owner.shaped;
        if(arabic)++owner.arabic_shaped;
        if(latin)++owner.latin_shaped;
    }else if(measure){*measure={line.width,line.width_including_trailing,line.vertical.height,line.run.source_units,1,TextShapeError::none,__builtin_inff()};++owner.measured;if(arabic)++owner.arabic_measured;if(latin)++owner.latin_measured;}
    else return false;
    return routed();
}
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
namespace {
// Share the dispatcher between the first attempt and the erased retry callback.
// Inlining it into both callers duplicates the complete alternative tree.
__declspec(noinline) bool shape_request_attempt(const TextSystem& current,ShapedText* out,void* context) noexcept {
    const auto& r=*static_cast<const NativeTextRequest*>(context);
    // Each once helper already guards its nested calls against recovery.
    const bool trimmed=prefers_multiline(current,r);
    if(trimmed&&native_text_candidate_trimmed_once(current,r,out))return true;
    if(!r.styles.count&&!r.hits.count){if(native_text_candidate_line_once(current,r,out,nullptr))return true;}
    else if(native_text_candidate_styled_once(current,r,out,nullptr,nullptr))return true;
    return !trimmed&&native_text_candidate_trimmed_once(current,r,out);
}
bool styled_hits(const TextSystem& system,const NativeTextRequest& request,NativeParagraphHitStorage& hits,TextMeasureResult* measure) noexcept {
    if(native_text_candidate_styled_once(system,request,nullptr,measure,&hits))return true;
    return retry_stale(system,nullptr,[&](const TextSystem& s,ShapedText*) noexcept {return native_text_candidate_styled_once(s,request,nullptr,measure,&hits);});
}
}
bool native_text_candidate_ellipsis(const TextSystem& system,const NativeTextRequest& request,ShapedText* output) noexcept {
    auto* context=const_cast<NativeTextRequest*>(&request);
    return shape_request_attempt(system,output,context)||retry_stale_erased(system,output,shape_request_attempt,context);
}
bool native_text_candidate_line(const TextSystem& system,const NativeTextRequest& request,ShapedText* output,TextMeasureResult* measure) noexcept {
    if(native_text_candidate_line_once(system,request,output,measure))return true;
    return retry_stale(system,output,[&](const TextSystem& s,ShapedText* out) noexcept {return native_text_candidate_line_once(s,request,out,measure);});
}
bool native_text_candidate_styled(const TextSystem& system,const NativeTextRequest& request,ShapedText* output,TextMeasureResult* measure) noexcept {
    if(native_text_candidate_styled_once(system,request,output,measure,nullptr))return true;
    return retry_stale(system,output,[&](const TextSystem& s,ShapedText* out) noexcept {return native_text_candidate_styled_once(s,request,out,measure,nullptr);});
}
bool native_text_candidate_hits(const TextSystem& system,const NativeTextRequest& request,NativeParagraphHitStorage& hits,TextMeasureResult* measure) noexcept {
    if(request.styles.count)return styled_hits(system,request,hits,measure);
    if(native_text_candidate_hits_once(system,request,hits,measure))return true;
    return retry_stale(system,nullptr,[&](const TextSystem& s,ShapedText*) noexcept {return native_text_candidate_hits_once(s,request,hits,measure);});
}

}
#pragma clang attribute pop
