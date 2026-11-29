// System spell checker smoke test (CTest label system_spellcheck): the Windows checker, or Hunspell/Enchant on Linux.
// Skips when the checker or a language is unavailable. Read-only: it never adds or ignores words, so the user's
// dictionary is untouched.
#include "maicord/core/memory.hpp"
#include "maicord/platform/desktop/spell_checker.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
u32 g_failures;
void expect(bool condition, const char* name) noexcept {
    test_check(&g_failures, condition, name);
}
void run() noexcept {
    SpellChecker spell{};
    if (!spell_checker_open(&spell)) {
        spell_checker_release(&spell);
        test_write_line("SKIP system spell checker unavailable");
        return;
    }
    const bool english = spell.language[0] == L'e' && spell.language[1] == L'n';
    expect(spell_checker_check(&spell, utf8_literal("qzxvbnmqwk")) == SpellCheckerVerdict::misspelled,
           "nonsense word is misspelled");
    expect(spell_checker_check(&spell, {}) == SpellCheckerVerdict::unavailable, "empty word is not checked");
    if (english) {
        expect(spell_checker_check(&spell, utf8_literal("hello")) == SpellCheckerVerdict::correct,
               "common English word is correct");
        expect(spell_checker_check(&spell, utf8_literal("helo")) == SpellCheckerVerdict::misspelled,
               "English typo is misspelled");
        char storage[320];
        Utf8View suggestions[5]{};
        const u32 typo = spell_checker_suggest(&spell, utf8_literal("helo"), {storage, sizeof(storage)},
                                               {suggestions, 5});
        bool hello = false;
        for (u32 i = 0; i < typo; ++i)
            hello = hello || (suggestions[i].bytes == 5 && bytes_equal(suggestions[i].data, "hello", 5));
        expect(typo > 0 && typo <= 5 && hello, "English typo suggests the correction");
    }
    spell_checker_release(&spell);
}
} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_system_spellcheck_entry) {
    maicord::run();
    maicord::test_exit(maicord::g_failures, "system_spellcheck");
}
