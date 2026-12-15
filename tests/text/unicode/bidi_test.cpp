#include "maicord/text/unicode/bidi.hpp"
#include "maicord/text/unicode/detail/bidi_internal.hpp"
#include "../../support/text_seams.hpp"
#include "maicord/text/unicode/bidi_ltr.hpp"
#include "../../support/text_test_support.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
using B=UnicodeBidiClass;
constexpr u32 capacity=512;
UnicodeBidiCell cells[capacity];u32 scratch[capacity];u8 levels[capacity];
bool candidate_cases() noexcept {
    // Captured Windows levels, explicitly separate from Unicode conformance.
    struct Case {u32 count;u32 text[8];u8 expected[8];};
    static const Case cases[]{
        {4,{0x5d0,'(',0x31,')'},{1,0,2,0}},
        {4,{'(',0x5d0,')',0x5d1},{1,1,1,1}},
        {4,{0x5d0,'(',')',0x31},{1,0,0,2}},
        {5,{0x5d0,'(',0x31,')',0x5d0},{1,1,2,1,1}},
        {5,{0x5d0,0x31,'(',0x5d0,')'},{1,2,1,1,1}}
    };
    for(const auto& test:cases) {
        unicode_bidi_classify({test.text,test.count},{cells,test.count});
        bidi_resolve_tailored({cells,test.count},scratch);
        unicode_bidi_line_levels({cells,test.count},levels);
        for(u32 i=0;i<test.count;++i)if(levels[i]!=test.expected[i])return false;
    }
    return true;
}
bool tailored_cases() noexcept {
    struct Case {u32 count;u32 text[32];u8 windows[32];};
    static const Case cases[]{
#include "bidi_tailored_weak_cases.inc"
#include "bidi_tailored_bracket_cases.inc"
#include "bidi_tailored_control_cases.inc"
    };
    for(const auto& test:cases) {
        unicode_bidi_classify({test.text,test.count},{cells,test.count});
        bidi_resolve_tailored({cells,test.count},scratch);
        unicode_bidi_line_levels({cells,test.count},levels);
        for(u32 i=0;i<test.count;++i)
            if(levels[i]!=test.windows[i] || cells[i].scalar!=test.text[i] || cells[i].original!=unicode_properties(test.text[i])->bidi_class())return false;
    }
    return true;
}
bool long_cases() noexcept {
    constexpr u32 depth=10000,count=depth*2+1;
    // Two more cells: the RLE and PDF around the embedded cases.
    auto* memory=static_cast<u8*>(pages_allocate((count+2)*20u));if(!memory)return false;
    auto* items=reinterpret_cast<UnicodeBidiCell*>(memory);auto* order=reinterpret_cast<u32*>(memory+(count+2)*16u);
    for(u32 i=0;i<depth;++i){items[i].scalar='(';items[i].original=B::on;}
    items[depth].scalar=0x5d0;items[depth].original=B::r;
    for(u32 i=depth+1;i<count;++i){items[i].scalar=')';items[i].original=B::on;}
    bidi_resolve_tailored({items,count},order);
    bool ok=true;
    for(u32 i=0;i<count;++i)if(items[i].level!=(i==depth?1:0)){ok=false;break;}
    if(ok) {
        // Long disjoint empty pairs exercise the candidate's successor map.
        // The final L supplies following context to every pair in one run.
        for(u32 i=0;i<count;++i){items[i].scalar=i+1==count?'a':i&1?')':'(';items[i].original=i+1==count?B::l:B::on;}
        bidi_resolve_tailored({items,count},order);
        for(u32 i=0;i<count;++i)if(items[i].level!=0){ok=false;break;}
    }
    // The next two cases run in an RLE embedding (odd level 1): items[1..count] between RLE and PDF.
    const auto embed=[&](u32 i,u32 scalar) noexcept {
        items[i].scalar=i==0?0x202b:i==count+1?0x202c:scalar;items[i].original=unicode_properties(items[i].scalar)->bidi_class();};
    if(ok) {
        // One long ET run preserves only its first element as neutral in the
        // observed AN/CS context. This also exercises constant scratch usage.
        for(u32 i=0;i<count+2;++i)embed(i,i==1?0x661:i==2?',':i==count?'1':'$');
        bidi_resolve_tailored({items,count+2},order);
        for(u32 i=1;i<=count;++i)if(items[i].level!=(i==2 || i==3?1:2)){ok=false;break;}
    }
    if(ok) {
        // Bracket context crosses a long separator span without suffix scans.
        for(u32 i=0;i<count+2;++i)
            embed(i,i==1?'a':i==2?'(':i==count-4 || i==count-3?'$':i==count-2?'1':i==count-1?0x5d0:i==count?')':' ');
        bidi_resolve_tailored({items,count+2},order);
        for(u32 i=1;i<=count;++i)if(items[i].level!=(i==1 || i==count-3 || i==count-2?2:1)){ok=false;break;}
    }
    if(ok) {
        // Isolate controls retain source identity but do not create levels or
        // isolate stacks.
        for(u32 i=0;i<count;++i) {
            const u32 scalar=i<depth?0x2068:i==depth?0x5d0:0x2069;
            items[i].scalar=scalar;items[i].original=unicode_properties(scalar)->bidi_class();
        }
        bidi_resolve_tailored({items,count},order);
        for(u32 i=0;i<count;++i)if(items[i].level!=(i==depth?1:255) || items[i].scalar!=(i<depth?0x2068u:i==depth?0x5d0u:0x2069u) ||
            items[i].original!=(i<depth?B::fsi:i==depth?B::r:B::pdi)){ok=false;break;}
    }
    pages_release(memory);return ok;
}
#include "bidi_ltr_elision.inc"
int run() noexcept {
    if(!ltr_elision_cases()){print(utf8_literal("FAIL LTR elision\n"));return 8;}
    if(!candidate_cases()){print(utf8_literal("FAIL tailored bracket cases\n"));return 6;}
    if(!tailored_cases()){print(utf8_literal("FAIL tailored weak cases\n"));return 7;}
    if(!long_cases()){print(utf8_literal("FAIL bidi long cases\n"));return 2;}
    print(utf8_literal("PASS bidi tests\n"));return 0;
}
}
}
MAICORD_TEST_ENTRY(maicord_bidi_tests_entry) {::maicord::test_process_exit(static_cast<UINT>(maicord::run()));}
