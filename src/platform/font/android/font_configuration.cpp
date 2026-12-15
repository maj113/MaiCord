// fonts.xml as the Android locator indexes it, and the system's fallback answers kept across launches:
// font_configuration.hpp.
#include "font_configuration.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/platform/font/system_font_locator.hpp"

namespace maicord {
namespace {

constexpr char kSystemFonts[] = "/system/fonts/";

bool space(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// The value of attribute `name` in the tag that runs from `tag` to `end` (the '>'), without the quotes.
bool attribute(const char* tag, const char* end, const char* name, const char** value, u32* length) noexcept {
    for (const char* at = tag; at < end; ++at) {
        if (!space(at[-1])) continue;
        const char* field = at;
        const char* expected = name;
        while (*expected && field < end && *field == *expected) {
            ++field;
            ++expected;
        }
        if (*expected || field + 1 >= end || field[0] != '=' || (field[1] != '"' && field[1] != '\''))
            continue;
        const char quote = field[1];
        const char* begin = field + 2;
        const char* close = begin;
        while (close < end && *close != quote) ++close;
        *value = begin;
        *length = static_cast<u32>(close - begin);
        return true;
    }
    return false;
}

bool attribute_is(const char* tag, const char* end, const char* name, const char* text) noexcept {
    const char* value = nullptr;
    u32 length = 0;
    if (!attribute(tag, end, name, &value, &length)) return false;
    u32 i = 0;
    for (; i < length && text[i]; ++i)
        if (value[i] != text[i]) return false;
    return i == length && !text[i];
}

u32 attribute_number(const char* tag, const char* end, const char* name, u32 fallback) noexcept {
    const char* value = nullptr;
    u32 length = 0;
    if (!attribute(tag, end, name, &value, &length) || length == 0) return fallback;
    u32 number = 0;
    for (u32 i = 0; i < length; ++i) {
        if (value[i] < '0' || value[i] > '9' || number > 100000) return fallback;
        number = number * 10 + static_cast<u32>(value[i] - '0');
    }
    return number;
}

// The role of a <family> tag: a generic family by its name.
u8 family_role(const char* tag, const char* end) noexcept {
    struct Name {
        const char* name;
        SystemFontRole role;
    };
    static constexpr Name kNames[] = {{"sans-serif", SystemFontRole::ui},
                                      {"serif", SystemFontRole::serif},
                                      {"monospace", SystemFontRole::monospace},
                                      {"cursive", SystemFontRole::cursive}};
    for (const Name& entry : kNames)
        if (attribute_is(tag, end, "name", entry.name)) return static_cast<u8>(entry.role);
    return kAndroidNoRole;
}

// The offset of the NUL-terminated file name in the string arena. The fonts of a family follow each other (Roboto's
// nine weights of one variable file), so a name equal to the previous entry's shares its storage.
bool store_file(AndroidFontConfiguration* configuration, const char* name, u32 length, u32* offset) noexcept {
    if (configuration->count) {
        const u32 previous = configuration->entries[configuration->count - 1].file;
        if (android_font_same_text(reinterpret_cast<const char*>(configuration->strings.base + previous), name,
                                   length)) {
            *offset = previous;
            return true;
        }
    }
    auto* stored = static_cast<char*>(arena_allocate(&configuration->strings, length + 1, 1));
    if (!stored) return false;
    copy_bytes(stored, name, length);
    stored[length] = 0;
    *offset = static_cast<u32>(reinterpret_cast<u8*>(stored) - configuration->strings.base);
    return true;
}

AndroidFont* append(AndroidFontConfiguration* configuration, const AndroidFont& font) noexcept {
    auto* slot = arena_allocate<AndroidFont>(&configuration->fonts);
    if (!slot) return nullptr;
    *slot = font;
    ++configuration->count;
    return slot;
}

void add_font(AndroidFontConfiguration* configuration, const char* tag, const char* tag_end, const char* text,
              const char* text_end, u8 role) noexcept {
    while (text < text_end && space(*text)) ++text;
    const char* last = text;
    while (last < text_end && !space(*last)) ++last;
    const u32 length = static_cast<u32>(last - text);
    // A plain file name: the configuration names files of /system/fonts.
    if (length == 0 || length > 200 || configuration->count >= kAndroidFontLimit) return;
    for (u32 i = 0; i < length; ++i)
        if (text[i] == '/') return;
    AndroidFont font{};
    if (!store_file(configuration, text, length, &font.file)) return;
    font.weight = static_cast<u16>(attribute_number(tag, tag_end, "weight", 400));
    font.index = static_cast<u8>(attribute_number(tag, tag_end, "index", 0));
    font.italic = attribute_is(tag, tag_end, "style", "italic");
    font.role = role;
    append(configuration, font);
}

// Whether the tag from `tag` to `close` (its '>') opens element `name`: "<family>", "<family lang=…>".
bool element(const char* tag, const char* close, const char* name) noexcept {
    for (; *name; ++tag, ++name)
        if (tag >= close || *tag != *name) return false;
    return tag == close || space(*tag) || *tag == '/';
}

bool at_path(const AndroidFontConfiguration& configuration, const AndroidFont& font, const char* path) noexcept {
    const char* file = reinterpret_cast<const char*>(configuration.strings.base + font.file);
    if (!font.matched) {
        if (!c_string_starts(path, kSystemFonts)) return false;
        path += sizeof(kSystemFonts) - 1;
    }
    return c_string_equal(file, path);
}

constexpr u32 kCacheMagic = 0x4246434Du; // "MCFB"
// Version 3: an answer is the face the system's font matcher names, by its path.
constexpr u32 kCacheVersion = 3;

struct Writer {
    u8* at;
    template <typename T> void put(T value) noexcept {
        copy_bytes(at, &value, sizeof(T));
        at += sizeof(T);
    }
};

struct Reader {
    const u8* at;
    const u8* end;
    template <typename T> bool get(T* value) noexcept {
        if (static_cast<usize>(end - at) < sizeof(T)) return false;
        copy_bytes(value, at, sizeof(T));
        at += sizeof(T);
        return true;
    }
};

bool cache_entries(AndroidFallbackCache* cache, Reader* reader, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) {
        AndroidFallbackEntry& entry = cache->entries[i];
        entry = {};
        if (!reader->get(&entry.scalar) || !reader->get(&entry.index) || !reader->get(&entry.path_bytes) ||
            entry.path_bytes >= kAndroidFontPathBytes ||
            static_cast<usize>(reader->end - reader->at) < entry.path_bytes)
            return false;
        copy_bytes(entry.path, reader->at, entry.path_bytes);
        reader->at += entry.path_bytes;
        for (u32 at = 0; at < entry.path_bytes; ++at)
            if (!entry.path[at]) return false;
        if (entry.path_bytes && entry.path[0] != '/') return false;
    }
    return reader->at == reader->end;
}

} // namespace

void android_font_configuration_parse(AndroidFontConfiguration* configuration, const char* xml, usize bytes) noexcept {
    const char* const xml_end = xml + bytes;
    u8 role = kAndroidNoRole;
    for (const char* at = xml; at < xml_end; ++at) {
        if (*at != '<') continue;
        const char* tag = at + 1;
        // A comment may hold a '>' or a tag of its own.
        if (android_font_starts(tag, xml_end, "!--")) {
            while (at < xml_end && !android_font_starts(at, xml_end, "-->")) ++at;
            continue;
        }
        const char* close = tag;
        while (close < xml_end && *close != '>') ++close;
        if (close >= xml_end) return;
        if (element(tag, close, "family")) {
            role = family_role(tag, close);
        } else if (android_font_starts(tag, close, "/family")) {
            role = kAndroidNoRole;
        } else if (element(tag, close, "font")) {
            const char* text = close + 1;
            const char* text_end = text;
            while (text_end < xml_end && *text_end != '<') ++text_end;
            add_font(configuration, tag, close, text, text_end, role);
        }
        at = close;
    }
}

void android_font_configuration_add(AndroidFontConfiguration* configuration, const char* name, u8 role) noexcept {
    add_font(configuration, name, name, name, name + c_string_length(name), role);
}

AndroidFont* android_font_configuration_face(AndroidFontConfiguration* configuration, const char* path,
                                             u32 index) noexcept {
    for (u32 i = 0; i < configuration->count; ++i) {
        AndroidFont& font = configuration->entries[i];
        if (font.index == index && at_path(*configuration, font, path)) return &font;
    }
    const u32 length = c_string_length(path);
    AndroidFont font{};
    if (configuration->count >= kAndroidFontLimit || index > 0xFF ||
        !store_file(configuration, path, length, &font.file))
        return nullptr;
    font.weight = 400;
    font.index = static_cast<u8>(index);
    font.role = kAndroidNoRole;
    font.matched = 1;
    return append(configuration, font);
}

u64 android_fallback_hash(u64 hash, const void* bytes, usize size) noexcept {
    if (!hash) hash = 0xCBF29CE484222325ull;
    const u8* at = static_cast<const u8*>(bytes);
    for (usize i = 0; i < size; ++i) {
        hash ^= at[i];
        hash *= 0x100000001B3ull;
    }
    return hash;
}

bool android_fallback_cache_read(AndroidFallbackCache* cache, const u8* bytes, usize size,
                                 const AndroidFallbackKey& key) noexcept {
    cache->count = 0;
    cache->next = 0;
    if (size < 8 || size > kAndroidFallbackCacheBytes) return false;
    u64 sum = 0;
    copy_bytes(&sum, bytes + size - 8, 8);
    if (sum != android_fallback_hash(0, bytes, size - 8)) return false;
    Reader reader{bytes, bytes + size - 8};
    u32 magic = 0, version = 0, count = 0;
    AndroidFallbackKey stored{};
    if (!reader.get(&magic) || !reader.get(&version) || !reader.get(&stored.bytes) || !reader.get(&stored.written) ||
        !reader.get(&stored.hash) || !reader.get(&count))
        return false;
    if (magic != kCacheMagic || version != kCacheVersion || stored.bytes != key.bytes ||
        stored.written != key.written || stored.hash != key.hash || count > kAndroidFallbackCacheLimit)
        return false;
    if (!cache_entries(cache, &reader, count)) return false;
    cache->count = count;
    return true;
}

u32 android_fallback_cache_write(const AndroidFallbackCache& cache, const AndroidFallbackKey& key,
                                  u8* output) noexcept {
    Writer writer{output};
    writer.put(kCacheMagic);
    writer.put(kCacheVersion);
    writer.put(key.bytes);
    writer.put(key.written);
    writer.put(key.hash);
    writer.put(cache.count);
    for (u32 i = 0; i < cache.count; ++i) {
        const AndroidFallbackEntry& entry = cache.entries[i];
        writer.put(entry.scalar);
        writer.put(entry.index);
        writer.put(entry.path_bytes);
        copy_bytes(writer.at, entry.path, entry.path_bytes);
        writer.at += entry.path_bytes;
    }
    writer.put(android_fallback_hash(0, output, static_cast<usize>(writer.at - output)));
    return static_cast<u32>(writer.at - output);
}

const AndroidFallbackEntry* android_fallback_cache_find(const AndroidFallbackCache& cache, u32 scalar) noexcept {
    for (u32 i = 0; i < cache.count; ++i)
        if (cache.entries[i].scalar == scalar) return &cache.entries[i];
    return nullptr;
}

const AndroidFallbackEntry* android_fallback_ask(AndroidFallbackCache* cache, u32 scalar, AndroidFontMatch match,
                                                 AndroidFontCovers covers, void* context) noexcept {
    AndroidFallbackEntry answer{};
    answer.scalar = scalar;
    if (!match(context, scalar, answer.path, &answer.index)) return nullptr;
    const u32 length = c_string_length(answer.path);
    if (length && answer.path[0] == '/' && covers(context, answer.path, answer.index, scalar)) {
        answer.path_bytes = static_cast<u8>(length);
    } else {
        answer.path[0] = 0;
        answer.index = 0;
    }
    u32 slot = 0;
    while (slot < cache->count && cache->entries[slot].scalar != scalar) ++slot;
    if (slot == kAndroidFallbackCacheLimit) {
        slot = cache->next;
        cache->next = (cache->next + 1) % kAndroidFallbackCacheLimit;
    } else if (slot == cache->count) {
        ++cache->count;
    }
    cache->entries[slot] = answer;
    return &cache->entries[slot];
}

} // namespace maicord
