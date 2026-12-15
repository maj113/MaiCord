#pragma once

#include "maicord/core/arena.hpp"

// The font configuration of Android (/system/etc/fonts.xml) as the Android locator indexes it: each <font> with its
// file, weight, slant and collection index and the generic family that lists it; and the system's answers for the
// scalars a requested family lacks (the face the system's font matcher draws each with), kept across launches.
// Nothing here opens a file, so the parse and the answers' cache hold on any host (tests/platform/font).

namespace maicord {

inline constexpr u32 kAndroidFontLimit = 8192;
inline constexpr u8 kAndroidNoRole = 0xFF;

// One <font> of the configuration, or a face the system's font matcher named.
struct AndroidFont {
    u32 file;       // offset of the file's UTF-8 name (NUL-terminated) in the string arena: a name in /system/fonts,
                    // or the whole path of a face the matcher named
    u32 name;       // offset of the face's UTF-16 family name once read
    u16 name_units; // 0 while unread
    u16 weight;
    u8 index;
    u8 italic;
    u8 role;        // the SystemFontRole whose family lists it, or kAndroidNoRole
    u8 unreadable;
    u8 matched;     // the matcher named it: `file` is its whole path
};

struct AndroidFontConfiguration {
    Arena fonts;
    Arena strings;
    AndroidFont* entries;
    u32 count;
};

// Adds the <font> entries of `xml` (fonts.xml) to the configuration, whose arenas the caller has initialized
// (`entries` is the fonts arena's base).
void android_font_configuration_parse(AndroidFontConfiguration* configuration, const char* xml, usize bytes) noexcept;
// Adds the plain file `name` (in /system/fonts) for `role`, outside any family of the configuration.
void android_font_configuration_add(AndroidFontConfiguration* configuration, const char* name, u8 role) noexcept;
// The entry of the face at the whole path `path`, collection index `index`, which the matcher named: the
// configuration's own entry of that face, else a new one. Null when the configuration is full.
AndroidFont* android_font_configuration_face(AndroidFontConfiguration* configuration, const char* path,
                                             u32 index) noexcept;

// `word` starts at `at` (before `end`).
inline bool android_font_starts(const char* at, const char* end, const char* word) noexcept {
    for (; *word; ++at, ++word)
        if (at >= end || *at != *word) return false;
    return true;
}

// The NUL-terminated `stored` is the `length` bytes of `name`.
inline bool android_font_same_text(const char* stored, const char* name, u32 length) noexcept {
    u32 i = 0;
    while (i < length && stored[i] == name[i]) ++i;
    return i == length && !stored[i];
}

// The system's answers kept across launches (a file in the cache directory), so a later launch takes the face of a
// scalar it asked before without asking the system: the first scalar of each range of the catalog's fallback table,
// each scalar the range's families miss, and U+1F600 for the emoji face. The key is what the answers depend on:
// fonts.xml's size, write time and a hash of its bytes, the system build and the user's locale. A face of an answer
// that no longer opens (an updated font file moves) is asked for again.
inline constexpr u32 kAndroidFontPathBytes = 128; // a path of at most 127 bytes and its NUL
inline constexpr u32 kAndroidFallbackCacheLimit = 128;
struct AndroidFallbackKey {
    u64 bytes;
    u64 written;
    u64 hash;
};
struct AndroidFallbackEntry {
    u32 scalar;
    u32 index;                       // the face's collection index
    u8 path_bytes;                   // 0: no face of the system has the scalar
    char path[kAndroidFontPathBytes]; // NUL-terminated
};
struct AndroidFallbackCache {
    u32 count;
    u32 next; // the entry a full cache replaces next
    AndroidFallbackEntry entries[kAndroidFallbackCacheLimit];
};
// The largest file android_fallback_cache_write makes: magic, version, key, count, the entries (scalar, index, path
// length, path), then the FNV-1a of what precedes.
inline constexpr u32 kAndroidFallbackCacheBytes =
    4 + 4 + sizeof(AndroidFallbackKey) + 4 + kAndroidFallbackCacheLimit * (4 + 4 + 1 + kAndroidFontPathBytes - 1) + 8;

// FNV-1a over `bytes`, continuing from `hash` (0 starts it): the key's hash.
u64 android_fallback_hash(u64 hash, const void* bytes, usize size) noexcept;
// Reads the cache file's bytes into `cache`. False, with `cache` empty, when they are not a cache of `key` (another
// fonts.xml, build or locale), another version, damaged, or hold a path that is not absolute.
bool android_fallback_cache_read(AndroidFallbackCache* cache, const u8* bytes, usize size,
                                 const AndroidFallbackKey& key) noexcept;
// The cache file's bytes for `key` into `output` (at least kAndroidFallbackCacheBytes); their count.
u32 android_fallback_cache_write(const AndroidFallbackCache& cache, const AndroidFallbackKey& key, u8* output) noexcept;
const AndroidFallbackEntry* android_fallback_cache_find(const AndroidFallbackCache& cache, u32 scalar) noexcept;

// The system's face for `scalar` (AFontMatcher_match): its whole path into `path` and its collection index. False
// when the matcher gives none, or a path longer than kAndroidFontPathBytes - 1.
using AndroidFontMatch = bool (*)(void* context, u32 scalar, char (&path)[kAndroidFontPathBytes],
                                  u32* index) noexcept;
// Whether the face at `path`, collection index `index`, maps `scalar` to a glyph (by its cmap).
using AndroidFontCovers = bool (*)(void* context, const char* path, u32 index, u32 scalar) noexcept;
// Asks the system for `scalar` and keeps the answer, in place of an earlier one for it: the face the matcher names
// when that face has the scalar, else no face (the matcher names its default face for a scalar nothing has, which
// draws a box). A full cache replaces its entries in turn, the oldest first. Null, keeping nothing, when the matcher
// gives no face.
const AndroidFallbackEntry* android_fallback_ask(AndroidFallbackCache* cache, u32 scalar, AndroidFontMatch match,
                                                 AndroidFontCovers covers, void* context) noexcept;

} // namespace maicord
