#include "maicord/ui/text/native_text_candidate.hpp"
#include "maicord/text/fonts/session.hpp"
#include "../../support/test_output.hpp"
// Run with MAICORD_TEST_SCRATCH_FULL set: every line storage carve of the text context fails as on a full scratch arena.
// An Arabic line then reaches native_arabic_run with that storage: the shaping fails without a fault (the general
// path may still measure the text).
namespace maicord { namespace {
#define CHECK(x) do { if (!(x)) { test_write_text("FAIL scratch full: " #x "\n"); return false; } } while (0)
bool run() noexcept {
    TextSystem system{};
    CHECK(native_font_session_create(&system.native_fonts)&&native_text_context_initialize(&system.native_text,system.native_fonts));
    struct Release {TextSystem& system;~Release() noexcept {native_text_context_release(&system.native_text);native_font_session_release(&system.native_fonts);}} release{system};
    const u16 family[]{'S','e','g','o','e',' ','U','I'};
    CHECK(native_text_format_create(system.native_text,{{family,8},0,{400,5,0},16,64,true},&system.native_format));system.em_size=16;
    // "Arabic text" in Arabic: joined letters, one line.
    const auto arabic=utf8_literal("\xd9\x86\xd8\xb5 \xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a");
    TextMeasureResult measured{};
    CHECK(!native_text_candidate_line(system,{arabic,{},1000,1000},nullptr,&measured)||measured.ok());measured={};
    CHECK(!native_text_candidate_styled(system,{arabic,{},1000,1000},nullptr,&measured)||measured.ok());
    test_write_text("PASS scratch full: an Arabic line with no line storage shapes or fails without a fault\n");return true;
}
} }
extern "C" void maicord_scratch_full_entry(){maicord::test_process_exit(maicord::run()?0:1);}
