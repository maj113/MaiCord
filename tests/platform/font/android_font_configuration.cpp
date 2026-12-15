// Android's fonts.xml and the system's fallback answers (src/platform/font/android/font_configuration.hpp) on every
// host. The parse of the Galaxy Tab A9+'s fonts.xml (an AOSP list without Samsung's emoji: its system draws emoji with
// SamsungColorEmoji.ttf from a configuration apps cannot read) gives the generic families' roles. A fake matcher
// answers as that tablet's `dumpsys font` does: SamsungColorEmoji.ttf for U+1F600, SECCJK face 2 for U+24C2 Ⓜ, an
// updated NotoColorEmoji.ttf under /data/fonts, and its default face (which has no glyph) for a scalar nothing has.
// The answers' cache keeps them across launches, and another fonts.xml, build or locale, another version, a damaged
// file or a relative path empties it.
#include "../../../src/platform/font/android/font_configuration.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/platform/font/system_font_locator.hpp"

namespace {
using namespace maicord;

// An excerpt of the tablet's /system/etc/fonts.xml, its order kept.
constexpr char kTablet[] = R"(<?xml version="1.0" encoding="utf-8"?>
<familyset version="23">
    <family name="sans-serif">
        <font weight="400" style="normal">Roboto-Regular.ttf
            <axis tag="wdth" stylevalue="100" />
        </font>
        <font weight="400" style="italic">Roboto-Regular.ttf</font>
    </family>
    <alias name="sans-serif-medium" to="sans-serif" weight="500" />
    <family name="serif">
        <font weight="400" style="normal" postScriptName="NotoSerif">NotoSerif-Regular.ttf</font>
    </family>
    <!-- Tai Le is kept last. <family name="cursive"><font>Commented.ttf</font></family> -->
    <family>
        <font weight="400" style="normal">SECFallback.ttf</font>
    </family>
    <family lang="zh-Hans">
        <font weight="400" style="normal" index="2" postScriptName="SECCJKjp-Regular">
             SECCJK-Regular.ttc
        </font>
    </family>
    <family lang="und-Zsye" ignore="true">
        <font weight="400" style="normal">NotoColorEmojiLegacy.ttf</font>
    </family>
    <family lang="und-Zsye">
        <font weight="400" style="normal">NotoColorEmoji.ttf</font>
    </family>
</familyset>
)";

constexpr char kUpdatedEmoji[] = "/data/fonts/files/~~qR4KA_tRyVxUSOR5Rg4D_w==/NotoColorEmoji.ttf";

struct System {
    u32 matches;
    bool updated; // the matcher names the updated Noto emoji for U+1F600, as when SamsungColorEmoji is not there
    bool fails;   // the matcher gives no face
};

void copy_path(char (&path)[kAndroidFontPathBytes], const char* text) noexcept {
    u32 at = 0;
    for (; text[at]; ++at) path[at] = text[at];
    path[at] = 0;
}

bool match(void* context, u32 scalar, char (&path)[kAndroidFontPathBytes], u32* index) noexcept {
    auto* system = static_cast<System*>(context);
    ++system->matches;
    if (system->fails) return false;
    *index = 0;
    if (scalar == 0x1F600) {
        copy_path(path, system->updated ? kUpdatedEmoji : "/system/fonts/SamsungColorEmoji.ttf");
    } else if (scalar == 0x24C2 || scalar == 0x9F3B) {
        copy_path(path, "/system/fonts/SECCJK-Regular.ttc");
        *index = 2;
    } else {
        copy_path(path, "/system/fonts/Roboto-Regular.ttf");
    }
    return true;
}

// The faces' coverage: Roboto (the default face) has none of the scalars asked here.
bool covers(void*, const char* path, u32, u32) noexcept {
    return !c_string_equal(path, "/system/fonts/Roboto-Regular.ttf");
}

const char* file_of(const AndroidFontConfiguration& configuration, const AndroidFont& font) noexcept {
    return reinterpret_cast<const char*>(configuration.strings.base + font.file);
}

void parse_cases(AndroidFontConfiguration* configuration) noexcept {
    check(configuration->count == 7, "the excerpt's 7 fonts are indexed, the commented family's none");
    bool roles = true, commented = false;
    for (u32 i = 0; i < configuration->count; ++i) {
        const AndroidFont& font = configuration->entries[i];
        const char* file = file_of(*configuration, font);
        commented = commented || c_string_equal(file, "Commented.ttf");
        if (c_string_equal(file, "Roboto-Regular.ttf"))
            roles = roles && font.role == static_cast<u8>(SystemFontRole::ui) && !font.matched;
        else if (c_string_equal(file, "NotoSerif-Regular.ttf"))
            roles = roles && font.role == static_cast<u8>(SystemFontRole::serif);
        else roles = roles && font.role == kAndroidNoRole;
    }
    check(!commented, "a family inside a comment is not read");
    check(roles, "the generic families give the roles; the emoji face is the matcher's, not the list's");
}

void face_cases(AndroidFontConfiguration* configuration) noexcept {
    const u32 listed = configuration->count;
    AndroidFont* cjk = android_font_configuration_face(configuration, "/system/fonts/SECCJK-Regular.ttc", 2);
    check(cjk && !cjk->matched && cjk->index == 2 && configuration->count == listed &&
              c_string_equal(file_of(*configuration, *cjk), "SECCJK-Regular.ttc"),
          "face: a face of /system/fonts that the list has is the list's entry");
    AndroidFont* other = android_font_configuration_face(configuration, "/system/fonts/SECCJK-Regular.ttc", 1);
    AndroidFont* samsung = android_font_configuration_face(configuration, "/system/fonts/SamsungColorEmoji.ttf", 0);
    check(other && other->matched && other->index == 1 && samsung && samsung->matched &&
              c_string_equal(file_of(*configuration, *samsung), "/system/fonts/SamsungColorEmoji.ttf") &&
              configuration->count == listed + 2,
          "face: another face of a listed file, and a file the list does not have, are new entries by path");
    AndroidFont* updated = android_font_configuration_face(configuration, kUpdatedEmoji, 0);
    check(updated && updated->matched && android_font_configuration_face(configuration, kUpdatedEmoji, 0) == updated &&
              android_font_configuration_face(configuration, "/system/fonts/SamsungColorEmoji.ttf", 0) == samsung &&
              configuration->count == listed + 3,
          "face: an updated file under /data/fonts is a new entry once, and each path keeps its entry");
}

bool answer_is(const AndroidFallbackEntry* entry, const char* path, u32 index) noexcept {
    return entry && entry->index == index && c_string_equal(entry->path, path) &&
           entry->path_bytes == static_cast<u8>(c_string_length(path));
}

void ask_cases() noexcept {
    static AndroidFallbackCache cache;
    cache = {};
    System system{};
    const auto* emoji = android_fallback_ask(&cache, 0x1F600, match, covers, &system);
    const auto* circled = android_fallback_ask(&cache, 0x24C2, match, covers, &system);
    check(answer_is(emoji, "/system/fonts/SamsungColorEmoji.ttf", 0) &&
              answer_is(circled, "/system/fonts/SECCJK-Regular.ttc", 2) && cache.count == 2 && system.matches == 2,
          "ask: emoji take Samsung's face and Ⓜ the CJK face 2, as the tablet's system draws them");
    const auto* none = android_fallback_ask(&cache, 0x10FFFD, match, covers, &system);
    check(none && none->path_bytes == 0 && !none->path[0] && cache.count == 3,
          "ask: the matcher's default face, which has no glyph, keeps an empty answer (the scalar is not asked again)");
    check(android_fallback_cache_find(cache, 0x24C2) == circled &&
              android_fallback_cache_find(cache, 0x10FFFD) == none &&
              !android_fallback_cache_find(cache, 0x4E00) && system.matches == 3,
          "ask: a kept answer is found without the matcher");
    system.updated = true;
    const auto* again = android_fallback_ask(&cache, 0x1F600, match, covers, &system);
    check(again == emoji && answer_is(again, kUpdatedEmoji, 0) && cache.count == 3,
          "ask: asking again (the kept face no longer opens) replaces the answer in place");
    system.fails = true;
    check(!android_fallback_ask(&cache, 0x4E00, match, covers, &system) && cache.count == 3 &&
              answer_is(android_fallback_cache_find(cache, 0x1F600), kUpdatedEmoji, 0),
          "ask: a matcher that gives no face keeps nothing");
    system.fails = false;
    for (u32 scalar = 0x20000; cache.count < kAndroidFallbackCacheLimit; ++scalar)
        android_fallback_ask(&cache, scalar, match, covers, &system);
    android_fallback_ask(&cache, 0x30000, match, covers, &system);
    check(cache.count == kAndroidFallbackCacheLimit && android_fallback_cache_find(cache, 0x30000) &&
              !android_fallback_cache_find(cache, 0x1F600) && android_fallback_cache_find(cache, 0x24C2),
          "ask: a full cache replaces its oldest answer");
}

void file_cases() noexcept {
    static AndroidFallbackCache cache, back;
    static u8 file[kAndroidFallbackCacheBytes];
    cache = {};
    System system{};
    android_fallback_ask(&cache, 0x1F600, match, covers, &system);
    android_fallback_ask(&cache, 0x24C2, match, covers, &system);
    android_fallback_ask(&cache, 0x10FFFD, match, covers, &system);
    const u64 hash = android_fallback_hash(android_fallback_hash(0, kTablet, sizeof(kTablet) - 1), "en-US", 5);
    const AndroidFallbackKey key{sizeof(kTablet) - 1, 1640995200, hash};
    const u32 bytes = android_fallback_cache_write(cache, key, file);
    check(bytes <= kAndroidFallbackCacheBytes && bytes < 160, "file: the file is tiny");
    const bool read = android_fallback_cache_read(&back, file, bytes, key);
    check(read && back.count == 3 &&
              answer_is(android_fallback_cache_find(back, 0x1F600), "/system/fonts/SamsungColorEmoji.ttf", 0) &&
              answer_is(android_fallback_cache_find(back, 0x24C2), "/system/fonts/SECCJK-Regular.ttc", 2) &&
              android_fallback_cache_find(back, 0x10FFFD) &&
              android_fallback_cache_find(back, 0x10FFFD)->path_bytes == 0,
          "file: the same key reads back each answer, the empty one too");
    const AndroidFallbackKey others[] = {{key.bytes + 1, key.written, key.hash},
                                         {key.bytes, key.written + 1, key.hash},
                                         {key.bytes, key.written, android_fallback_hash(hash, "x", 1)}};
    bool invalid = true;
    for (const AndroidFallbackKey& other : others)
        invalid = invalid && !android_fallback_cache_read(&back, file, bytes, other) && back.count == 0;
    check(invalid, "file: another size, write time or hash (fonts.xml, build, locale) empties it");
    file[40] ^= 1;
    const bool damaged = !android_fallback_cache_read(&back, file, bytes, key) && back.count == 0;
    file[40] ^= 1;
    check(damaged && !android_fallback_cache_read(&back, file, bytes - 1, key) &&
              !android_fallback_cache_read(&back, file, 0, key),
          "file: a damaged or cut file empties it");
    // Rewrites the file's version, or the first path's first byte, and its checksum.
    const auto patch = [&](u32 at, u8 value) noexcept {
        file[at] = value;
        const u64 sum = android_fallback_hash(0, file, bytes - 8);
        copy_bytes(file + bytes - 8, &sum, 8);
    };
    patch(4, 2);
    check(!android_fallback_cache_read(&back, file, bytes, key) && back.count == 0,
          "file: a file of version 2 (faces by their place in fonts.xml) empties it");
    patch(4, 3);
    constexpr u32 kFirstPath = 4 + 4 + sizeof(AndroidFallbackKey) + 4 + 4 + 4 + 1;
    patch(kFirstPath, 's');
    check(!android_fallback_cache_read(&back, file, bytes, key) && back.count == 0,
          "file: a relative path empties it");
    patch(kFirstPath, '/');
    check(android_fallback_cache_read(&back, file, bytes, key) && back.count == 3, "file: the restored file reads");
}

} // namespace

MAICORD_TEST_ENTRY(maicord_android_font_configuration_entry) {
    AndroidFontConfiguration configuration{};
    check(arena_initialize(&configuration.fonts, kAndroidFontLimit * sizeof(AndroidFont), 0, 16 * 1024,
                           ArenaTag::platform) &&
              arena_initialize(&configuration.strings, 64 * 1024, 0, 16 * 1024, ArenaTag::platform),
          "the arenas are reserved");
    configuration.entries = reinterpret_cast<AndroidFont*>(configuration.fonts.base);
    android_font_configuration_parse(&configuration, kTablet, sizeof(kTablet) - 1);
    parse_cases(&configuration);
    face_cases(&configuration);
    ask_cases();
    file_cases();
    arena_release(&configuration.strings);
    arena_release(&configuration.fonts);
    test_exit(g_failures, "android_font_configuration");
}
