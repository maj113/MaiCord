#pragma once

// The NDK's system font matcher (libandroid.so: <android/font_matcher.h>, <android/font.h>), declared as the NDK
// declares it: what the Android font locator (src/platform/font/android) asks for the face Android's own text draws a
// piece of text with, in the system's font collection (the OEM's merged configuration and updated font files
// included). The matcher lives for the process, so AFontMatcher_destroy is not declared.
// tools/check_android_abi.py compares every declaration with the NDK's.

#include <stddef.h>
#include <stdint.h>

struct AFont;
typedef struct AFont AFont;
struct AFontMatcher;
typedef struct AFontMatcher AFontMatcher;

extern "C" {

// <android/font_matcher.h>
AFontMatcher* AFontMatcher_create();
void AFontMatcher_setStyle(AFontMatcher* matcher, uint16_t weight, bool italic);
void AFontMatcher_setLocales(AFontMatcher* matcher, const char* languageTags);
AFont* AFontMatcher_match(const AFontMatcher* matcher, const char* familyName, const uint16_t* text,
                          const uint32_t textLength, uint32_t* runLengthOut);

// <android/font.h>
void AFont_close(AFont* font);
const char* AFont_getFontFilePath(const AFont* font);
size_t AFont_getCollectionIndex(const AFont* font);

} // extern "C"
