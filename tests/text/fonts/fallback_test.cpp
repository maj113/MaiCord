#include "maicord/text/fonts/fallback.hpp"
#include "../../support/test_output.hpp"
namespace maicord {namespace {
u32 checks=0;
constexpr auto& print=test_write_text;constexpr auto& number=test_write_u64;
#define CHECK(x) do{++checks;if(!(x)){print("FAIL line=");number(__LINE__);print("\n");return false;}}while(0)
bool guards() noexcept {
    const u32 firsts[]{0,100,101,0x10ffff};
    const u16 lists[]{native_fallback_list(0,3),native_fallback_list(3,0),native_fallback_list(1,2),native_fallback_list(0,1)};
    const u16 tokens[]{2,0,1};NativeFallbackCascade c{};
    CHECK(native_fallback_cascade_open({firsts,4},{lists,4},{tokens,3},3,&c)==SfntStatus::ok);
    const u32 points[]{0,99,100,101,0x10fffe,0x10ffff},expected_ranges[]{0,0,1,2,2,3};
    for(u32 i=0;i<6;++i)CHECK(native_fallback_cascade_find(c,points[i])==expected_ranges[i]);
    const u32 offsets[]{0,3,1,0},counts[]{3,0,2,1};
    for(u32 i=0;i<4;++i)CHECK(native_fallback_list_offset(c.lists[i])==offsets[i]&&native_fallback_list_count(c.lists[i])==counts[i]);
    return true;
}
}}
MAICORD_TEST_ENTRY(maicord_font_fallback_entry) {
    using namespace maicord;const bool ok=guards();
    print(ok?"PASS native fallback cascade checks=":"FAIL native fallback cascade checks=");number(checks);print("\n");::maicord::test_process_exit(ok?0:1);
}
