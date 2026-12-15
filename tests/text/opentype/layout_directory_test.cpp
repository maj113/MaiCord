// A required feature index past the feature list names no feature, as HarfBuzz reads it. Unifont writes 0 with no
// features, and before 1d607449f the engine refused the font: Linux showed its kana as missing-glyph boxes.
#include "maicord/text/opentype/layout_directory.hpp"
#include "maicord/core/byte_order.hpp"
#include "../../support/test_output.hpp"

namespace maicord {namespace {
#include "../../generated/layout_directory_fixture.inc"
void put(u8* p,u32 at,u16 v) noexcept {p[at]=static_cast<u8>(v>>8);p[at+1]=static_cast<u8>(v);}
bool required_feature_past_the_list() noexcept {
    constexpr u32 size=sizeof(layout_directory_fixture);u8 b[size];copy_bytes(b,layout_directory_fixture,size);
    SfntLayout l{};if(sfnt_layout_open({b,size},SfntLayoutKind::substitution,&l)!=SfntStatus::ok || l.feature_count!=3)return false;
    u32 tag=0;SfntScript script{};SfntLanguage lang{};
    if(sfnt_layout_script(l,0,&tag,&script)!=SfntStatus::ok || sfnt_script_language(script,l.feature_count,sfnt_default_language,&tag,&lang)!=SfntStatus::ok || lang.required_feature!=1)return false;
    const u32 required=static_cast<u32>(lang.feature_indices.data-b)-4;const u16 values[]{3,0xfffe};
    for(u16 value:values){put(b,required,value);SfntLanguage out{};
        if(sfnt_script_language(script,l.feature_count,sfnt_default_language,&tag,&out)!=SfntStatus::ok || out.required_feature!=0xffff || out.feature_indices.count!=4)return false;}
    return true;
}
}}
MAICORD_TEST_ENTRY(maicord_layout_directory_entry) {
    const bool ok=maicord::required_feature_past_the_list();
    maicord::test_write_line(ok?"PASS a required feature past the feature list names no feature":"FAIL a required feature past the feature list");
    ::maicord::test_process_exit(ok?0:1);
}
