#pragma once
// Engine-internal interface shared with adapters and tests; not a stable API.
#include "maicord/text/base.hpp"
namespace maicord {
// Sets breaks[i] where a Thai word boundary allows a line break before
// scalar i; never clears an entry. breaks holds count+1 entries already
// filled by the general line-break policy and must not alias the scalars.
// Windows and Linux: the bundled dictionary, no allocation. Android: the
// system's ICU line break iterator (src/text/unicode/android), which
// allocates once, at the first Thai text.
void native_thai_word_breaks(ConstSlice<u32>,Slice<u8>) noexcept;
// The system's Thai segmenter (Android's ICU; the tests link a stand-in): sets
// breaks[i] for each line break opportunity 0 < i < run.count of `run` (UTF-16;
// the Thai block is in the BMP, so one unit per scalar). False when the system
// has none.
bool native_thai_segment(ConstSlice<u16> run,u8* breaks) noexcept;
// native_thai_word_breaks over native_thai_segment: each Thai run of `text`
// goes to it in windows of at most 1,024 scalars. A window that does
// not end the run commits its breaks up to its middle and the next window
// starts at the last of them. No allocation; a segmenter's failure leaves
// the general policy's breaks.
void native_thai_system_breaks(ConstSlice<u32>,Slice<u8>) noexcept;
}
