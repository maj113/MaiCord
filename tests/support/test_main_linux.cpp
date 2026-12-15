// The Linux counterpart of tests/test_main.cpp: the expectation sink and the ordered run of the core tests the Linux
// build has ported (the order of tests/core_test_cases.inc; rules/linux_tests.txt lists the sources).
#include "test_main_shared.hpp"

#include "test_output.hpp"

namespace maicord {
namespace {

u32 g_failures = 0;

} // namespace

void expect(bool condition, const char* name) noexcept {
    if (!condition) {
        ++g_failures;
        test_write_text("FAIL ");
        test_write_text(name);
        test_write_text("\n");
    }
}

// Defined in tests/core/mailbox_release_race.cpp.
void test_mailbox_release_races(void (*check)(bool, const char*) noexcept) noexcept;

} // namespace maicord

MAICORD_TEST_ENTRY(maicord_tests_entry) {
    maicord::test_runtime_memory();
    maicord::test_mailbox_release_races(maicord::expect);
    maicord::test_json_string_decode(maicord::expect);
    maicord::test_json_reader_visit(maicord::expect);
    maicord::test_utf8();
    maicord::test_json_scan();
    maicord::test_deflate_matches(maicord::expect);
    maicord::test_png_crc(maicord::expect);
    maicord::test_image_decode_corpus(maicord::expect);
    maicord::test_message_rich_index(maicord::expect);
    maicord::test_command_argument_editing(maicord::expect);
    maicord::test_attachment_upload(maicord::expect);
    maicord::test_profile_decode_scratch(maicord::expect);
    maicord::test_processor_check(maicord::expect);
    maicord::test_simd_portable(maicord::expect);
    maicord::test_owner_pages(maicord::expect);
    maicord::test_zlib_deflate();
    maicord::test_jpeg_baseline();
    maicord::test_webp_lossless();
    maicord::test_webp_alpha();
    maicord::test_vp8_bool_reader();
    maicord::test_vp8_keyframe_header();
    maicord::test_vp8_keyframe_control();
    maicord::test_lossy_webp_keyframe_decode();
    maicord::test_animated_webp_lossless();
    maicord::test_animated_webp_mixed_codecs();
    maicord::test_animated_webp_opaque_alpha_hint();
    maicord::test_apng_decode();
    maicord::test_gif_decode();
    maicord::test_png_decode();

    if (maicord::g_failures == 0) maicord::test_write_text("PASS maicord_core\n");
    maicord::test_process_exit(maicord::g_failures);
}
