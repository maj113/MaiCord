#include "maicord/text/unicode/detail/thai_word_break.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {
// The Thai letters and marks of thai_word_break.cpp (Line_Break=SA in the Thai block).
bool thai_context(u32 cp) noexcept { return cp - 0xe01u < 58 || cp - 0xe40u < 15; }
constexpr u32 kWindow = 1024;
} // namespace

void native_thai_system_breaks(ConstSlice<u32> text, Slice<u8> breaks) noexcept {
    u16 units[kWindow];
    u8 found[kWindow];
    for (u32 at = 0; at < text.count;) {
        if (!thai_context(text[at])) {
            ++at;
            continue;
        }
        const u32 first = at;
        while (at < text.count && thai_context(text[at])) ++at;
        for (u32 start = first; start < at;) {
            const u32 count = minimum(at - start, kWindow);
            for (u32 i = 0; i < count; ++i) {
                units[i] = static_cast<u16>(text[start + i]);
                found[i] = 0;
            }
            if (!native_thai_segment({units, count}, found)) return;
            // The last window commits all its breaks; another one those up to its middle, and the next window starts
            // at the last of them (or at its middle when it has none there), where the segmenter sees a word start.
            const bool last = start + count == at;
            u32 next = start + count / 2;
            for (u32 i = 1; i < count; ++i) {
                if (!found[i]) continue;
                if (!last && i > count / 2) break;
                breaks[start + i] = 1;
                next = start + i;
            }
            start = last ? at : next;
        }
    }
}

} // namespace maicord
