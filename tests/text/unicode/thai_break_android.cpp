// Thai line breaking on a device: native_thai_word_breaks through the system's ICU line break iterator
// (src/text/unicode/android/thai_word_break.cpp). Words of the system dictionary end in a break, a run's first scalar
// and a combining mark take none, the text outside Thai keeps the general policy's breaks, and a run longer than one
// window of the shared driver breaks as the same text in short runs does.
#include "maicord/text/unicode/detail/thai_word_break.hpp"
#include "../../support/test_output.hpp"

namespace {
using namespace maicord;
bool mark(u32 cp) noexcept {
    return cp == 0xe31 || (cp >= 0xe34 && cp <= 0xe3a) || (cp >= 0xe47 && cp <= 0xe4e);
}
bool marks_kept(const u32* text, const u8* breaks, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (breaks[i] && mark(text[i])) return false;
    return true;
}
// สวัสดี|ครับ and ภาษา|ไทย.
constexpr u32 kHello[]{0xe2a, 0xe27, 0xe31, 0xe2a, 0xe14, 0xe35, 0xe04, 0xe23, 0xe31, 0xe1a};
constexpr u32 kLanguage[]{0xe20, 0xe32, 0xe29, 0xe32, 0xe44, 0xe17, 0xe22};
u32 text[2800];
u8 breaks[2801];
} // namespace

MAICORD_TEST_ENTRY(maicord_thai_break_android_entry) {
    u32 failures = 0;
    u8 hello[11]{};
    native_thai_word_breaks({kHello, 10}, {hello, 11});
    test_check(&failures, !hello[0] && hello[6], "สวัสดี|ครับ breaks after the greeting alone");
    test_check(&failures, marks_kept(kHello, hello, 10), "no break before a mark of สวัสดีครับ");
    u8 language[8]{};
    native_thai_word_breaks({kLanguage, 7}, {language, 8});
    test_check(&failures, !language[0] && language[4], "ภาษา|ไทย breaks after ภาษา");
    test_check(&failures, marks_kept(kLanguage, language, 7), "no break before a mark of ภาษาไทย");
    // "a b" before a Thai word: the general policy's break before 'b' stays, none is added outside Thai.
    const u32 mixed[]{'a', ' ', 'b', 0xe20, 0xe32, 0xe29, 0xe32, 0xe44, 0xe17, 0xe22};
    u8 mixed_breaks[11]{0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1};
    native_thai_word_breaks({mixed, 10}, {mixed_breaks, 11});
    test_check(&failures, !mixed_breaks[0] && !mixed_breaks[1] && mixed_breaks[2], "the text before Thai keeps its breaks");
    test_check(&failures, mixed_breaks[7], "the Thai word after Latin text breaks after ภาษา");
    // ภาษาไทย 400 times without a space: 2,800 scalars, three windows of the shared driver. Each copy's start and its
    // ไทย take a break, as in one copy alone.
    for (u32 i = 0; i < 2800; ++i) {
        text[i] = kLanguage[i % 7];
        breaks[i] = 0;
    }
    breaks[2800] = 1;
    native_thai_word_breaks({text, 2800}, {breaks, 2801});
    bool copies = true;
    for (u32 i = 7; i < 2800; i += 7) copies = copies && breaks[i] && breaks[i - 3];
    test_check(&failures, copies, "a 2,800-scalar run breaks at each word of each copy");
    test_check(&failures, marks_kept(text, breaks, 2800), "no break before a mark of the long run");
    test_exit(failures, "Thai line breaks (system ICU)");
}
