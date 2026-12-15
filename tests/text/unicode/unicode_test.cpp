#include "maicord/text/unicode/grapheme.hpp"
#include "maicord/text/unicode/unicode.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
#include "../../generated/grapheme_break_test.inc"
bool cases() noexcept {
    // Validate the pinned-data lower bounds used by Latin's cheap exclusions.
    for(u32 cp=0;cp<0x300;++cp)if(unicode_properties(cp)->combining_class())return false;
    for(u32 cp=0;cp<0xad;++cp){const auto* p=unicode_properties(cp);if(p->has(UnicodeFlag::default_ignorable_code_point)||p->has(UnicodeFlag::variation_selector))return false;}
    const auto* latin=unicode_properties('A');const auto* mark=unicode_properties(0x301);
    if(!latin || !mark || latin->bidi_class()!=UnicodeBidiClass::l || latin->general_category()!=UnicodeGeneralCategory::lu ||
       latin->script()!=UnicodeScript::latn || mark->combining_class()!=230)return false;
    if(unicode_properties(0x628)->joining_type()!=UnicodeJoiningType::d || unicode_properties(0x628)->bidi_class()!=UnicodeBidiClass::al ||
       unicode_properties(0x5d0)->bidi_class()!=UnicodeBidiClass::r || unicode_properties(0x5ff)->bidi_class()!=UnicodeBidiClass::r ||
       unicode_properties(0x1ecbf)->bidi_class()!=UnicodeBidiClass::al || unicode_properties(0x2066)->bidi_class()!=UnicodeBidiClass::lri)return false;
    if(!unicode_properties(0x1f469)->has(UnicodeFlag::extended_pictographic) || !unicode_properties(0x1f3fb)->has(UnicodeFlag::emoji) ||
       unicode_properties(0x1f1e6)->grapheme_break()!=UnicodeGraphemeBreak::ri || unicode_properties(0x94d)->indic_conjunct_break()!=UnicodeIndicConjunctBreak::linker)return false;
    if(!unicode_properties(0x628)->has(UnicodeFlag::arabic_script_extension) ||
       !unicode_properties(0x640)->has(UnicodeFlag::arabic_script_extension) ||
       latin->has(UnicodeFlag::arabic_script_extension))return false;
    // Thai word breaking takes the Line_Break=SA scalars of the Thai block to be exactly these ranges.
    for(u32 cp=0xe01;cp<=0xe5b;++cp)if((unicode_properties(cp)->line_break()==UnicodeLineBreak::sa)!=(cp-0xe01u<58||cp-0xe40u<15))return false;
    if(unicode_properties(0xd800)->general_category()!=UnicodeGeneralCategory::cs || unicode_is_scalar(0xd800) || unicode_is_scalar(0xdfff) ||
       !unicode_is_scalar(0x10ffff) || unicode_properties(0x10ffff)->general_category()!=UnicodeGeneralCategory::cn ||
       unicode_properties(0x110000) || unicode_properties(~0u) || unicode_is_scalar(~0u))return false;
    // Planes 4-13 share one plane's index blocks; check both sides of the fold.
    if(unicode_properties(0x3134a)->script()!=UnicodeScript::hani || unicode_properties(0x5fffe)->bidi_class()!=UnicodeBidiClass::bn ||
       unicode_properties(0xd1234)->bidi_class()!=UnicodeBidiClass::l || unicode_properties(0xdffff)->bidi_class()!=UnicodeBidiClass::bn ||
       !unicode_properties(0xe0001)->has(UnicodeFlag::default_ignorable_code_point) || unicode_properties(0xf0000)->general_category()!=UnicodeGeneralCategory::co)return false;
    // Unicode 17 has 428 mirror pairs and 64 paired-bracket pairs, all in the
    // BMP; each pairing is an involution and only mirrored scalars pair.
    u32 mirrored=0,opening=0,closing=0;
    for(u32 cp=0;cp<0x110000;++cp){const u32 paired=unicode_bidi_mirror(cp);const auto pair=unicode_bidi_bracket(cp);
        if(paired!=cp){++mirrored;if(cp>0xffff||unicode_bidi_mirror(paired)!=cp||!unicode_properties(cp)->has(UnicodeFlag::bidi_mirrored))return false;}
        if(pair.type==UnicodeBracketType::none){if(pair.paired!=cp)return false;continue;}
        // bidi_tailored_brackets finds the opener of a pair by its ON class.
        const auto back=unicode_bidi_bracket(pair.paired);
        if(pair.paired!=paired||back.paired!=cp||back.type==pair.type||unicode_properties(cp)->bidi_class()!=UnicodeBidiClass::on)return false;
        opening+=pair.type==UnicodeBracketType::open;closing+=pair.type==UnicodeBracketType::close;}
    if(mirrored!=428||opening!=64||closing!=64)return false;
    const auto bracket=unicode_bidi_bracket('(');
    return unicode_bidi_mirror('(')==')' && unicode_bidi_mirror(0x2208)==0x220b && bracket.paired==')' && bracket.type==UnicodeBracketType::open &&
           unicode_bidi_bracket('A').type==UnicodeBracketType::none && unicode_bidi_mirror('A')=='A';
}
bool vectors() noexcept {
    u32 at=0,cases=0;
    while(at<sizeof(grapheme_vectors)/sizeof(grapheme_vectors[0])) {
        const u32 count=grapheme_vectors[at++];UnicodeGraphemeState state{};
        if(count>sizeof(grapheme_vectors)/sizeof(grapheme_vectors[0])-at)return false;
        for(u32 i=0;i<count;++i) {
            const u32 value=grapheme_vectors[at++];
            if(unicode_grapheme_boundary(state,value&0x1fffff)!=((value&0x80000000)!=0))return false;
        }
        ++cases;
    }
    return cases==grapheme_vector_count;
}
bool long_contexts() noexcept {
    UnicodeGraphemeState state{};
    if(!unicode_grapheme_boundary(state,0x1f469))return false;
    for(u32 i=0;i<100000;++i)if(unicode_grapheme_boundary(state,0x301))return false;
    if(unicode_grapheme_boundary(state,0x200d)||unicode_grapheme_boundary(state,0x1f4bb))return false;
    state={};
    for(u32 i=0;i<100001;++i)if(unicode_grapheme_boundary(state,0x1f1e6)!=(i%2==0))return false;
    state={};
    if(!unicode_grapheme_boundary(state,0x915)||unicode_grapheme_boundary(state,0x94d))return false;
    for(u32 i=0;i<100000;++i)if(unicode_grapheme_boundary(state,0x93c))return false;
    return !unicode_grapheme_boundary(state,0x915);
}
int run() noexcept {
    if(!cases() || !vectors() || !long_contexts())return 1;
    test_write_line("PASS Unicode properties and graphemes");
    return 0;
}
}
}
MAICORD_TEST_ENTRY(maicord_unicode_tests_entry) {
    ::maicord::test_process_exit(static_cast<UINT>(maicord::run()));
}
