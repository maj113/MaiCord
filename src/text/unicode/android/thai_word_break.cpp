// Thai line breaking on Android: the system's ICU line break iterator (libicu.so, API level 31) divides each Thai run,
// with the dictionary every other app's text uses, in place of the bundled one (thai_word_break.cpp, thai_lexical.cpp,
// thai_syllable.cpp, which Android does not build). The iterator is opened at the first Thai text and kept; one lock
// serializes the threads that lay text out.
#include "maicord/text/unicode/detail/thai_word_break.hpp"
#include "maicord/core/log.hpp"
#include "maicord/os/linux/srwlock.hpp"
#include "maicord/sys/android/icu.hpp"

namespace maicord {
namespace {

SRWLOCK g_lock{};
UBreakIterator* g_lines = nullptr;
bool g_unavailable = false;

} // namespace

bool native_thai_segment(ConstSlice<u16> run, u8* breaks) noexcept {
    const auto* text = reinterpret_cast<const char16_t*>(run.data);
    const int count = static_cast<int>(run.count);
    AcquireSRWLockExclusive(&g_lock);
    int status = kIcuZeroError;
    if (!g_lines && !g_unavailable) {
        g_lines = ubrk_open(kIcuBreakLine, "th", nullptr, 0, &status);
        if (status > kIcuZeroError || !g_lines) {
            g_lines = nullptr;
            g_unavailable = true;
            log_write(LogLevel::error, "text", "thai_line_break_iterator_unavailable");
        }
        status = kIcuZeroError;
    }
    bool segmented = false;
    if (g_lines) {
        ubrk_setText(g_lines, text, count, &status);
        segmented = status <= kIcuZeroError;
        if (segmented)
            for (int at = ubrk_first(g_lines); (at = ubrk_next(g_lines)) != kIcuBreakDone && at < count;)
                breaks[at] = 1;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return segmented;
}

void native_thai_word_breaks(ConstSlice<u32> text, Slice<u8> breaks) noexcept {
    native_thai_system_breaks(text, breaks);
}

} // namespace maicord
