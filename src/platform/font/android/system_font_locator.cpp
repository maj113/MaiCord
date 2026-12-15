// The system font locator of the Android build, over fonts.xml and /system/fonts: src/platform/font/README.md (Android)
// describes the index, the lookups and the interface face.
#include "maicord/core/arena.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/linux/srwlock.hpp"
#include "maicord/platform/font/system_font_locator.hpp"
#include "maicord/sys/android/bionic.hpp"
#include "maicord/sys/android/font.hpp"
#include "maicord/sys/linux/path.hpp"
#include "maicord/text/fonts/candidates.hpp"
#include "maicord/text/fonts/family.hpp"
#include "maicord/text/opentype/sfnt.hpp"

#include "../linux/font_names.hpp"
#include "font_configuration.hpp"

namespace maicord {

struct SystemFontScan : AndroidFontConfiguration {
    AndroidFallbackKey key; // fonts.xml's; the hash covers its bytes only until the cache is loaded
    AndroidFallbackCache cache;
    AFontMatcher* matcher;
    bool cache_loaded;
};

namespace {

constexpr usize kStringReserve = 1024u * 1024u;
constexpr char kFontDirectory[] = "/system/fonts/";
// Offered for the interface after the configuration's sans-serif faces (fonts.xml does not list it): the face of a
// device whose sans-serif face the engine cannot use.
constexpr char kStaticInterface[] = "RobotoStatic-Regular.ttf";
// fonts.xml first: Android 15 keeps it for applications beside the newer font_fallback.xml, which only the system
// may read on some releases.
constexpr const char* const kConfigurations[] = {"/system/etc/fonts.xml", "/system/etc/font_fallback.xml"};

// The system's files open without a share lock: an app may not lock them (SELinux denies flock and logs each denial),
// and nothing writes them.
constexpr u32 kSystemFileShare = kFileShareRead | kFileShareWrite;

bool load_configuration(SystemFontScan* scan) noexcept {
    for (const char* configuration : kConfigurations) {
        wchar_t path[64];
        if (path_from_utf8(configuration, path, 64) == 0) continue;
        const FileHandle file = file_open(path, {FileAccess::read, FileCreate::existing, kSystemFileShare, 0});
        if (file == INVALID_HANDLE_VALUE) continue;
        FileMap map{};
        const bool mapped = file_map(file, false, 0, &map);
        u64 written = 0, changed = 0;
        file_times(file, &written, &changed);
        file_close(file);
        if (!mapped) continue;
        android_font_configuration_parse(scan, static_cast<const char*>(map.data), map.bytes);
        scan->key = {map.bytes, written, android_fallback_hash(0, map.data, map.bytes)};
        file_unmap(&map);
        if (scan->count) return true;
    }
    return false;
}

SRWLOCK g_lock;
SystemFontScan* g_scan;
bool g_scan_failed;

// The process's index, built by the first lookup and kept to the end (a few pages); under g_lock.
SystemFontScan* build() noexcept {
    if (g_scan || g_scan_failed) return g_scan;
    auto* scan = static_cast<SystemFontScan*>(pages_map(sizeof(SystemFontScan), true));
    if (!scan) {
        g_scan_failed = true;
        return nullptr;
    }
    if (!arena_initialize(&scan->fonts, kAndroidFontLimit * sizeof(AndroidFont), 0, 16 * 1024, ArenaTag::platform) ||
        !arena_initialize(&scan->strings, kStringReserve, 0, 16 * 1024, ArenaTag::platform)) {
        arena_release(&scan->fonts);
        pages_unmap(scan, sizeof(SystemFontScan));
        g_scan_failed = true;
        return nullptr;
    }
    scan->entries = reinterpret_cast<AndroidFont*>(scan->fonts.base);
    if (!load_configuration(scan)) log_write(LogLevel::warning, "fonts", "no readable font configuration");
    android_font_configuration_add(scan, kStaticInterface, static_cast<u8>(SystemFontRole::ui));
    g_scan = scan;
    log_u64(LogLevel::info, "fonts", "configured_faces", scan->count);
    return scan;
}

struct Locked {
    Locked() noexcept { AcquireSRWLockExclusive(&g_lock); }
    ~Locked() noexcept { ReleaseSRWLockExclusive(&g_lock); }
};

const char* file_name(const SystemFontScan& scan, const AndroidFont& font) noexcept {
    return reinterpret_cast<const char*>(scan.strings.base + font.file);
}

bool font_path(const SystemFontScan& scan, const AndroidFont& font, wchar_t (&path)[kSystemFontPathCapacity]) noexcept {
    if (font.matched) return path_from_utf8(file_name(scan, font), path, kSystemFontPathCapacity) != 0;
    char utf8[sizeof(kFontDirectory) + 201];
    u32 length = 0;
    for (const char* at = kFontDirectory; *at; ++at) utf8[length++] = *at;
    for (const char* at = file_name(scan, font); *at; ++at) utf8[length++] = *at;
    utf8[length] = 0;
    return path_from_utf8(utf8, path, kSystemFontPathCapacity) != 0;
}

// Maps the file at `path` and opens face `index` in it. On success the caller unmaps `map`.
bool open_at(const wchar_t* path, u32 index, FileMap* map, SfntFace* face) noexcept {
    const FileHandle file = file_open(path, {FileAccess::read, FileCreate::existing, kSystemFileShare, kFileRandom});
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool mapped = file_map(file, false, 0, map);
    file_close(file);
    if (!mapped) return false;
    const ConstSlice<u8> bytes{static_cast<const u8*>(map->data), static_cast<u32>(map->bytes)};
    if (map->bytes <= 0xFFFFFFFFull && sfnt_open(bytes, index, face) == SfntStatus::ok) return true;
    file_unmap(map);
    return false;
}

bool open_face(const SystemFontScan& scan, const AndroidFont& font, FileMap* map, SfntFace* face) noexcept {
    wchar_t path[kSystemFontPathCapacity];
    return font_path(scan, font, path) && open_at(path, font.index, map, face);
}

// Reads the family name of the face once and gives it, or the face's refusal, to every entry of the same face.
bool read_name(SystemFontScan* scan, AndroidFont* font) noexcept {
    if (font->name_units) return true;
    if (font->unreadable) return false;
    u16 name[512];
    NativeFontFamily family{};
    FileMap map{};
    SfntFace face{};
    NativeFontCandidates candidates{};
    const bool opened = open_face(*scan, *font, &map, &face);
    const bool usable = opened && native_font_family(face, {name, 512}, &family) == SfntStatus::ok && family.units &&
                        family.units <= kSystemFontNameCapacity &&
                        native_font_candidates_open(face, &candidates) == SfntStatus::ok;
    if (opened) file_unmap(&map);
    auto* stored = usable ? static_cast<u16*>(arena_allocate(&scan->strings, family.units * sizeof(u16), alignof(u16)))
                          : nullptr;
    if (stored) copy_bytes(stored, name, family.units * static_cast<u32>(sizeof(u16)));
    const u32 offset = stored ? static_cast<u32>(reinterpret_cast<u8*>(stored) - scan->strings.base) : 0;
    const char* path_name = file_name(*scan, *font);
    const u8 index = font->index;
    for (u32 i = 0; i < scan->count; ++i) {
        AndroidFont& same = scan->entries[i];
        if (same.index != index || !c_string_equal(file_name(*scan, same), path_name)) continue;
        same.name = offset;
        same.name_units = stored ? static_cast<u16>(family.units) : 0;
        same.unreadable = !stored;
    }
    return stored != nullptr;
}

SystemFontName name_of(const SystemFontScan& scan, const AndroidFont& font) noexcept {
    SystemFontName name{};
    copy_bytes(name.units, scan.strings.base + font.name, font.name_units * static_cast<u32>(sizeof(u16)));
    name.count = font.name_units;
    return name;
}

// Letters and digits, lower case: "Noto Sans CJK JP" and "NotoSansCJK-Regular.ttc" become "notosanscjkjp" and
// "notosanscjk" (the file name up to its first '-' or '.').
u32 squeeze(char (&output)[kSystemFontNameCapacity + 1], u32 (*next)(const void*, u32), const void* text,
            u32 count) noexcept {
    u32 length = 0;
    for (u32 i = 0; i < count && length < kSystemFontNameCapacity; ++i) {
        const u32 unit = next(text, i);
        if (unit == '-' || unit == '.' || unit == 0) break;
        if ((unit >= '0' && unit <= '9') || (unit >= 'a' && unit <= 'z'))
            output[length++] = static_cast<char>(unit);
        else if (unit >= 'A' && unit <= 'Z') output[length++] = static_cast<char>(unit | 0x20);
    }
    output[length] = 0;
    return length;
}

// Whether the file may hold the family: one squeezed name starts with the other.
bool file_may_hold(const char* family, u32 family_length, const char* file) noexcept {
    char stem[kSystemFontNameCapacity + 1];
    const u32 count = c_string_length(file);
    const u32 length =
        squeeze(stem, [](const void* text, u32 i) noexcept { return static_cast<u32>(static_cast<const u8*>(text)[i]); },
                file, count);
    const u32 shorter = length < family_length ? length : family_length;
    if (shorter == 0) return false;
    for (u32 i = 0; i < shorter; ++i)
        if (stem[i] != family[i]) return false;
    return true;
}

// LC_ALL and its relatives are not set in an app process: the device's locale is the persist.sys.locale property
// ("ja-JP", "zh-Hant-TW"), else the one the build was made for.
u32 locale_property(char (&value)[kAndroidPropertyValueBytes]) noexcept {
    int length = __system_property_get("persist.sys.locale", value);
    if (length <= 0) length = __system_property_get("ro.product.locale", value);
    return length > 0 ? static_cast<u32>(length) : 0u;
}

// The face the system's font matcher draws `scalar` with in the default family, for the user's locale
// (AndroidFontMatch). The matcher is made at the first question and kept for the process.
bool match(void* context, u32 scalar, char (&path)[kAndroidFontPathBytes], u32* index) noexcept {
    auto* scan = static_cast<SystemFontScan*>(context);
    if (!scan->matcher) {
        scan->matcher = AFontMatcher_create();
        char locale[kAndroidPropertyValueBytes];
        if (locale_property(locale)) AFontMatcher_setLocales(scan->matcher, locale);
        AFontMatcher_setStyle(scan->matcher, 400, false);
    }
    u16 text[2];
    u32 units = 1;
    if (scalar >= 0x10000) {
        text[0] = static_cast<u16>(0xD800 + ((scalar - 0x10000) >> 10));
        text[1] = static_cast<u16>(0xDC00 + ((scalar - 0x10000) & 0x3FF));
        units = 2;
    } else {
        text[0] = static_cast<u16>(scalar);
    }
    AFont* font = AFontMatcher_match(scan->matcher, "sans-serif", text, units, nullptr);
    const char* file = AFont_getFontFilePath(font);
    u32 length = 0;
    while (length < kAndroidFontPathBytes && file[length]) ++length;
    const bool fits = length < kAndroidFontPathBytes;
    if (fits) {
        copy_bytes(path, file, length + 1);
        *index = static_cast<u32>(AFont_getCollectionIndex(font));
    }
    AFont_close(font);
    return fits;
}

// Whether the face at `path` maps `scalar` to a glyph, by its cmap (AndroidFontCovers): the matcher names its default
// face for a scalar no face has.
bool covers(void*, const char* path, u32 index, u32 scalar) noexcept {
    wchar_t wide[kSystemFontPathCapacity];
    FileMap map{};
    SfntFace face{};
    if (!path_from_utf8(path, wide, kSystemFontPathCapacity) || !open_at(wide, index, &map, &face))
        return false;
    SfntCmap cmap{};
    u16 glyph = 0;
    const bool covered = sfnt_cmap_open(face, &cmap) == SfntStatus::ok &&
                         sfnt_cmap_glyph(cmap, scalar, 0, &glyph) == SfntStatus::ok && glyph != 0;
    file_unmap(&map);
    return covered;
}

constexpr wchar_t kCacheFile[] = L"font-fallback.bin";

// The answers of earlier launches (android_fallback_cache_read), read at the first fallback question. Their key adds
// the system build (ro.build.fingerprint, which an update changes) and the user's locale to fonts.xml's.
void load_cache(SystemFontScan* scan) noexcept {
    scan->cache_loaded = true;
    char property[kAndroidPropertyValueBytes];
    const int fingerprint_length = __system_property_get("ro.build.fingerprint", property);
    u64 hash = scan->key.hash;
    if (fingerprint_length > 0)
        hash = android_fallback_hash(hash, property, static_cast<usize>(fingerprint_length));
    scan->key.hash = android_fallback_hash(hash, property, locale_property(property));
    wchar_t path[kSystemFontPathCapacity];
    if (!cache_path(path, kSystemFontPathCapacity, kCacheFile).ok()) return;
    const FileHandle file = file_open(path, {FileAccess::read, FileCreate::existing, kFileShareRead, 0});
    if (file == INVALID_HANDLE_VALUE) return;
    u8 bytes[kAndroidFallbackCacheBytes];
    u32 read = 0;
    const bool whole = file_read(file, bytes, sizeof(bytes), &read);
    file_close(file);
    if (whole) android_fallback_cache_read(&scan->cache, bytes, read, scan->key);
}

// Rewrites the file after a new answer: under 140 bytes for each scalar asked. A torn write fails the checksum and
// only costs the next launch its questions.
void save_cache(const SystemFontScan& scan) noexcept {
    wchar_t path[kSystemFontPathCapacity];
    if (!cache_path(path, kSystemFontPathCapacity, kCacheFile, true).ok()) return;
    u8 bytes[kAndroidFallbackCacheBytes];
    const u32 size = android_fallback_cache_write(scan.cache, scan.key, bytes);
    file_write_new(path, bytes, size);
}

// The face the system draws `scalar` with when the requested family lacks it, its name read; null when no face of the
// system has it. A kept answer is taken as it is; a new one, or one whose face no longer opens (an updated font file
// moved), is asked for, kept and logged with its cost.
AndroidFont* system_face(SystemFontScan* scan, u32 scalar) noexcept {
    if (!scan->cache_loaded) load_cache(scan);
    const auto face = [scan](const AndroidFallbackEntry& entry) noexcept -> AndroidFont* {
        AndroidFont* font = entry.path_bytes ? android_font_configuration_face(scan, entry.path, entry.index) : nullptr;
        return font && read_name(scan, font) ? font : nullptr;
    };
    const AndroidFallbackEntry* entry = android_fallback_cache_find(scan->cache, scalar);
    AndroidFont* font = entry ? face(*entry) : nullptr;
    if (entry && (font || !entry->path_bytes)) return font;
    const i64 started = clock_now();
    entry = android_fallback_ask(&scan->cache, scalar, match, covers, scan);
    if (!entry) return nullptr;
    save_cache(*scan);
    font = face(*entry);
    log_u64(LogLevel::info, "fonts", "fallback_scalar", scalar);
    log_write(LogLevel::info, "fonts", entry->path_bytes ? entry->path : "no system face");
    log_u64(LogLevel::info, "fonts", "fallback_us", static_cast<u64>(clock_now() - started) / 1000);
    return font;
}

} // namespace

bool system_font_locator_find(SystemFontLocator*, const SystemFontRequest& request, SystemFontFile* output) noexcept {
    if (request.family.count == 0 || request.weight == 0) return false;
    Locked locked;
    SystemFontScan* scan = build();
    if (!scan) return false;
    char family[kSystemFontNameCapacity + 1];
    const u32 family_length =
        squeeze(family, [](const void* text, u32 i) noexcept { return static_cast<u32>(static_cast<const u16*>(text)[i]); },
                request.family.data, request.family.count);
    const AndroidFont* best = nullptr;
    u32 best_distance = 0xFFFFFFFFu;
    for (u32 i = 0; i < scan->count; ++i) {
        AndroidFont& font = scan->entries[i];
        // A face whose name is read already (the system's fallback face) may be in a file of any name
        // (SECCJK-Regular.ttc). Of two faces alike, the one the matcher named by its path wins: an updated
        // NotoColorEmoji.ttf under /data/fonts over the one in /system/fonts.
        if ((!font.name_units && !file_may_hold(family, family_length, file_name(*scan, font))) ||
            !read_name(scan, &font) || !font_locator::names_equal(name_of(*scan, font), request.family))
            continue;
        const u32 distance = (font.weight > request.weight ? font.weight - request.weight : request.weight - font.weight) +
                             ((font.italic != 0) != request.italic ? 1000u : 0u);
        if (distance < best_distance || (distance == best_distance && font.matched && !best->matched)) {
            best = &font;
            best_distance = distance;
        }
    }
    if (!best) return false;
    SystemFontFile located{};
    if (!font_path(*scan, *best, located.path)) return false;
    located.index = best->index;
    *output = located;
    return true;
}

// The generic families' faces come from fonts.xml; the emoji face is the one the system draws U+1F600 with
// (SamsungColorEmoji.ttf on a Galaxy whose fonts.xml lists only Noto's).
u32 system_font_locator_role(SystemFontLocator*, SystemFontRole role, SystemFontName* output) noexcept {
    Locked locked;
    SystemFontScan* scan = build();
    if (!scan) return 0;
    if (role == SystemFontRole::emoji) {
        const AndroidFont* font = system_face(scan, 0x1F600);
        if (font) *output = name_of(*scan, *font);
        return font ? output->count : 0;
    }
    for (u32 i = 0; i < scan->count; ++i) {
        AndroidFont& font = scan->entries[i];
        if (font.role == static_cast<u8>(role) && read_name(scan, &font)) {
            *output = name_of(*scan, font);
            return output->count;
        }
    }
    return 0;
}

// The face the system's font matcher draws the scalar with (system_face): what Android's own text shows when the
// requested family lacks it. The catalog asks once per range of its fallback table, and again for each scalar the
// range's families all miss.
u32 system_font_locator_fallbacks(SystemFontLocator*, u32 scalar, SystemFontName* output, u32 capacity) noexcept {
    Locked locked;
    SystemFontScan* scan = build();
    const AndroidFont* font = scan && capacity ? system_face(scan, scalar) : nullptr;
    if (font) *output = name_of(*scan, *font);
    return font ? 1 : 0;
}

// Nothing to close: the index is the process's (build).
void system_font_locator_idle(SystemFontLocator*) noexcept {}

void system_font_locator_release(SystemFontLocator*) noexcept {}

// "en", "ja", "zh-cn", "zh-tw", "zh-hk" from a BCP 47 tag: Chinese by script (Hans, Hant) or region.
u32 system_font_language(char (&output)[16]) noexcept {
    char value[kAndroidPropertyValueBytes];
    const u32 length = locale_property(value);
    u32 count = 0;
    if (length >= 2 && value[0] >= 'a' && value[0] <= 'z' && value[1] >= 'a' && value[1] <= 'z' &&
        (length == 2 || value[2] == '-' || value[2] == '_')) {
        output[count++] = value[0];
        output[count++] = value[1];
        if (value[0] == 'z' && value[1] == 'h') {
            const char* region = "cn";
            for (u32 i = 2; i + 3 <= length; ++i) {
                if (value[i] != '-' && value[i] != '_') continue;
                const char* part = value + i + 1;
                if (android_font_starts(part, value + length, "Hant")) region = "tw";
                else if (android_font_starts(part, value + length, "TW")) region = "tw";
                else if (android_font_starts(part, value + length, "HK") ||
                         android_font_starts(part, value + length, "MO"))
                    region = "hk";
            }
            output[count++] = '-';
            output[count++] = region[0];
            output[count++] = region[1];
        }
    }
    if (count == 0) {
        output[count++] = 'e';
        output[count++] = 'n';
    }
    output[count] = 0;
    return count;
}

} // namespace maicord
