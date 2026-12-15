#pragma once

// The system's ICU break iterator (libicu.so, <unicode/ubrk.h>, API level 31), as the NDK declares it: Thai line
// breaking on Android (src/text/unicode/android/thai_word_break.cpp) follows the system's dictionary. Every import is
// in src/core/android/imports.txt; tools/check_android_abi.py compares these declarations with the NDK's by calling
// convention (each names UBreakIterator), the constants by value.

extern "C" {

typedef struct UBreakIterator UBreakIterator;

UBreakIterator* ubrk_open(int type, const char* locale, const char16_t* text, int textLength, int* status);
void ubrk_setText(UBreakIterator* bi, const char16_t* text, int textLength, int* status);
int ubrk_first(UBreakIterator* bi);
int ubrk_next(UBreakIterator* bi);

} // extern "C"

namespace maicord {

// UBreakIteratorType UBRK_LINE, UBRK_DONE and U_ZERO_ERROR; an error code above zero is a failure (U_FAILURE).
inline constexpr int kIcuBreakLine = 2;
inline constexpr int kIcuBreakDone = -1;
inline constexpr int kIcuZeroError = 0;

} // namespace maicord
