#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/shared_library.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/font/fontconfig.hpp"
#include "maicord/platform/font/system_font_locator.hpp"
#include "maicord/sys/linux/path.hpp"
#include "maicord/sys/linux/process.hpp"

#include "font_names.hpp"
#include "font_scan.hpp"

namespace maicord {
namespace fc = fontconfig;

namespace {

constexpr const char kLibrary[] = "libfontconfig.so.1";
constexpr u32 kSortedFontLimit = 64;
// How long fontconfig stays open after the last locator went idle (system_font_locator_close_due).
constexpr u64 kLingerMs = 5'000;

// Releases a fontconfig object, when there is one, with its Api function.
template <class T, void (*fc::Api::*release)(T*) noexcept> struct Guard {
    const fc::Api& api;
    T* value;
    ~Guard() noexcept {
        if (value) (api.*release)(value);
    }
};
using PatternGuard = Guard<fc::Pattern, &fc::Api::pattern_destroy>;
using SetGuard = Guard<fc::FontSet, &fc::Api::font_set_destroy>;
using CharSetGuard = Guard<fc::CharSet, &fc::Api::char_set_destroy>;

// The symbol of each fc::Api member, in member order.
constexpr char kSymbols[] =
    "FcInit\0"
    "FcFini\0"
    "FcPatternCreate\0"
    "FcPatternDestroy\0"
    "FcPatternAddString\0"
    "FcPatternAddInteger\0"
    "FcPatternAddBool\0"
    "FcPatternAddCharSet\0"
    "FcPatternGetString\0"
    "FcPatternGetInteger\0"
    "FcPatternGetBool\0"
    "FcPatternGetCharSet\0"
    "FcConfigSubstitute\0"
    "FcDefaultSubstitute\0"
    "FcFontMatch\0"
    "FcFontSort\0"
    "FcFontSetDestroy\0"
    "FcCharSetCreate\0"
    "FcCharSetDestroy\0"
    "FcCharSetAddChar\0"
    "FcCharSetHasChar\0";
static_assert(shared_library_name_count(kSymbols) * sizeof(void*) == sizeof(fc::Api), "one symbol per fc::Api member");

// FcInit and FcFini act on one configuration for the whole process, so one load of the library serves every locator.
// A locator that is done with its lookups (system_font_locator_idle) leaves it open for kLingerMs: the lookups of a
// startup or a sign-in (the default families, then the batches of each text catalog, a few hundred milliseconds apart)
// then parse the configuration once, not once a batch (4.4 ms each on Ubuntu 24.04 with 443 fonts). Open, fontconfig
// holds about 100 KB of heap and 2.2 MB of mapped cache files (clean pages of the page cache). The UI thread is its
// only user, as the text system's.
struct Fontconfig {
    SharedLibrary library;
    fc::Api api;
    u64 close_at_ms; // when the last locator went idle, plus kLingerMs; 0 while a locator uses it
    u32 users;       // locators in state 1
    bool open;
    bool unavailable; // not installed or unusable: nothing tries the library again
};

Fontconfig g_fontconfig;

// Opens libfontconfig and initializes it, or takes the open one. False when it is not installed or unusable (then the
// directory scan answers).
bool open_fontconfig(SystemFontLocator* locator) noexcept {
    if (locator->state == 1) return true;
    if (locator->state == 3) return false;
    Fontconfig& f = g_fontconfig;
    if (!f.open) {
        SharedLibrary library{};
        if (f.unavailable || !shared_library_open(&library, kLibrary)) {
            f.unavailable = true;
            locator->state = 3;
            return false;
        }
        // Resolved in place: the table is read only while the library is open.
        const char* missing = shared_library_resolve(library, &f.api, sizeof(f.api), kSymbols);
        if (missing) shared_library_log_missing("fonts", kLibrary, missing);
        if (missing || !f.api.init()) {
            if (!missing) f.api.fini();
            shared_library_close(&library);
            f.unavailable = true;
            locator->state = 3;
            return false;
        }
        f.library = library;
        f.open = true;
    }
    f.close_at_ms = 0;
    ++f.users;
    locator->state = 1;
    return true;
}

// The first value of a string property.
const char* string_property(const fc::Api& api, const fc::Pattern* pattern, const char* object, int index) noexcept {
    u8* value = nullptr;
    if (api.pattern_get_string(pattern, object, index, &value) != fc::kResultMatch || !value)
        return nullptr;
    return reinterpret_cast<const char*>(value);
}

// Only formats the text engine reads: TrueType and OpenType-CFF outlines (a Type 1 or bitmap font is skipped).
bool readable_format(const fc::Api& api, const fc::Pattern* pattern) noexcept {
    const char* format = string_property(api, pattern, "fontformat", 0);
    return format && (c_string_equal(format, "TrueType") || c_string_equal(format, "CFF"));
}

// The pattern every lookup starts from: the family, the language and, for a request, the weight and slant.
bool add_language(const fc::Api& api, fc::Pattern* pattern) noexcept {
    char language[16];
    system_font_language(language);
    return api.pattern_add_string(pattern, "lang", reinterpret_cast<const u8*>(language)) != 0;
}

fc::Pattern* make_pattern(const fc::Api& api, const char* family) noexcept {
    fc::Pattern* pattern = api.pattern_create();
    if (!pattern) return nullptr;
    if (!api.pattern_add_string(pattern, "family", reinterpret_cast<const u8*>(family)) ||
        !api.pattern_add_bool(pattern, "outline", fc::kTrue) || !add_language(api, pattern)) {
        api.pattern_destroy(pattern);
        return nullptr;
    }
    return pattern;
}

bool substitute(const fc::Api& api, fc::Pattern* pattern) noexcept {
    if (!api.config_substitute(nullptr, pattern, fc::kMatchPattern)) return false;
    api.default_substitute(pattern);
    return true;
}

bool has_family(const fc::Api& api, const fc::Pattern* match, ConstSlice<u16> family) noexcept {
    for (int index = 0;; ++index) {
        const char* name = string_property(api, match, "family", index);
        if (!name) return false;
        SystemFontName converted{};
        if (font_locator::utf8_to_name(name, &converted) && font_locator::names_equal(converted, family))
            return true;
    }
}

bool locate(const fc::Api& api, const fc::Pattern* match, SystemFontFile* output) noexcept {
    const char* file = string_property(api, match, "file", 0);
    if (!file) return false;
    int index = 0;
    api.pattern_get_integer(match, "index", 0, &index);
    SystemFontFile located{};
    if (path_from_utf8(file, located.path, kSystemFontPathCapacity) == 0) return false;
    // fontconfig puts a named instance of a variable font in the upper 16 bits of the index.
    located.index = static_cast<u32>(index) & 0xFFFFu;
    *output = located;
    return true;
}

bool fontconfig_find(const SystemFontRequest& request, SystemFontFile* output) noexcept {
    const fc::Api& api = g_fontconfig.api;
    char family[4 * kSystemFontNameCapacity + 1];
    if (font_locator::utf16_to_utf8(request.family, family, sizeof(family)) == 0) return false;
    PatternGuard pattern{api, make_pattern(api, family)};
    if (!pattern.value ||
        !api.pattern_add_integer(pattern.value, "weight", fc::weight_from_open_type(request.weight)) ||
        !api.pattern_add_integer(pattern.value, "slant", request.italic ? fc::kSlantItalic : fc::kSlantRoman) ||
        !substitute(api, pattern.value))
        return false;
    int result = 0;
    PatternGuard match{api, api.font_match(nullptr, pattern.value, &result)};
    if (!match.value || result != fc::kResultMatch || !readable_format(api, match.value) ||
        !has_family(api, match.value, request.family))
        return false;
    return locate(api, match.value, output);
}

// The generic family names of the roles; the emoji one is fontconfig's own (45-generic.conf).
constexpr const char* const kRoleFamilies[static_cast<u32>(SystemFontRole::count)] = {
    "sans-serif", "serif", "monospace", "cursive", "emoji",
};

u32 fontconfig_role(SystemFontRole role, SystemFontName* output) noexcept {
    const fc::Api& api = g_fontconfig.api;
    PatternGuard pattern{api, make_pattern(api, kRoleFamilies[static_cast<u32>(role)])};
    if (!pattern.value || !substitute(api, pattern.value)) return 0;
    int result = 0;
    SetGuard sorted{api, api.font_sort(nullptr, pattern.value, fc::kFalse, nullptr, &result)};
    if (!sorted.value) return 0;
    for (int i = 0; i < sorted.value->count && i < static_cast<int>(kSortedFontLimit); ++i) {
        const fc::Pattern* font = sorted.value->fonts[i];
        if (!readable_format(api, font)) continue;
        if (role == SystemFontRole::emoji) {
            int color = 0;
            if (api.pattern_get_bool(font, "color", 0, &color) != fc::kResultMatch || !color) continue;
        }
        SystemFontName name{};
        if (font_locator::utf8_to_name(string_property(api, font, "family", 0), &name)) {
            *output = name;
            return name.count;
        }
    }
    return 0;
}

u32 fontconfig_fallbacks(u32 scalar, SystemFontName* output, u32 capacity) noexcept {
    const fc::Api& api = g_fontconfig.api;
    PatternGuard pattern{api, make_pattern(api, "sans-serif")};
    CharSetGuard wanted{api, api.char_set_create()};
    if (!pattern.value || !wanted.value || !api.char_set_add_char(wanted.value, scalar) ||
        !api.pattern_add_char_set(pattern.value, "charset", wanted.value) || !substitute(api, pattern.value))
        return 0;
    int result = 0;
    SetGuard sorted{api, api.font_sort(nullptr, pattern.value, fc::kFalse, nullptr, &result)};
    if (!sorted.value) return 0;
    u32 count = 0;
    for (int i = 0; i < sorted.value->count && i < static_cast<int>(kSortedFontLimit) && count < capacity; ++i) {
        const fc::Pattern* font = sorted.value->fonts[i];
        fc::CharSet* covered = nullptr;
        // Coverage first: a font that lacks the scalar then needs no format test.
        if (api.pattern_get_char_set(font, "charset", 0, &covered) != fc::kResultMatch || !covered ||
            !api.char_set_has_char(covered, scalar) || !readable_format(api, font))
            continue;
        SystemFontName name{};
        if (!font_locator::utf8_to_name(string_property(api, font, "family", 0), &name)) continue;
        bool known = false;
        for (u32 j = 0; j < count && !known; ++j) known = font_locator::names_equal(output[j], name);
        if (!known) output[count++] = name;
    }
    return count;
}

// LC_ALL, then LC_MESSAGES, then LANG, as the C library resolves a category; "C" and "POSIX" name no language.
const char* language_variable() noexcept {
    const char* const names[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (const char* name : names) {
        const char* value = environment_get(name);
        if (value && *value && !c_string_equal(value, "C") && !c_string_equal(value, "POSIX")) return value;
    }
    return nullptr;
}

} // namespace

namespace fontconfig {

int weight_from_open_type(u32 weight) noexcept {
    // fontconfig's FcWeightFromOpenType table: OpenType weights and the FC_WEIGHT_* values between which it
    // interpolates linearly.
    struct Point {
        u32 open_type;
        int fontconfig;
    };
    static constexpr Point points[] = {{0, 0},   {100, 0},   {200, 40},  {300, 50},  {350, 55},  {380, 75},  {400, 80},
                                       {500, 100}, {600, 180}, {700, 200}, {800, 205}, {900, 210}, {1000, 215}};
    constexpr u32 count = sizeof(points) / sizeof(points[0]);
    if (weight >= points[count - 1].open_type) return points[count - 1].fontconfig;
    for (u32 i = 1; i < count; ++i) {
        if (weight <= points[i].open_type) {
            const Point& low = points[i - 1];
            const Point& high = points[i];
            return low.fontconfig + static_cast<int>((high.fontconfig - low.fontconfig) * (weight - low.open_type) /
                                                     (high.open_type - low.open_type));
        }
    }
    return points[count - 1].fontconfig;
}

} // namespace fontconfig

u32 system_font_language(char (&output)[16]) noexcept {
    const char* value = language_variable();
    u32 length = 0;
    if (value) {
        // "ja_JP.UTF-8@modifier": the language, and for Chinese the territory that picks the script.
        char language[3] = {};
        u32 index = 0;
        for (; index < 2 && value[index] >= 'A' && value[index] <= 'z' && value[index] != '_'; ++index)
            language[index] = static_cast<char>(value[index] | 0x20);
        if (index == 2) {
            output[length++] = language[0];
            output[length++] = language[1];
            if (language[0] == 'z' && language[1] == 'h' && value[2] == '_') {
                const char* territory = value + 3;
                if (territory[0] && territory[1] && !(territory[2] && territory[2] != '.' && territory[2] != '@')) {
                    output[length++] = '-';
                    output[length++] = static_cast<char>(territory[0] | 0x20);
                    output[length++] = static_cast<char>(territory[1] | 0x20);
                }
            }
        }
    }
    if (length == 0) {
        output[0] = 'e';
        output[1] = 'n';
        length = 2;
    }
    output[length] = 0;
    return length;
}

bool system_font_locator_find(SystemFontLocator* locator, const SystemFontRequest& request,
                              SystemFontFile* output) noexcept {
    if (request.family.count == 0 || request.weight == 0) return false;
    if (open_fontconfig(locator)) return fontconfig_find(request, output);
    return font_locator::scan_find(locator, request, output);
}

u32 system_font_locator_role(SystemFontLocator* locator, SystemFontRole role, SystemFontName* output) noexcept {
    if (open_fontconfig(locator)) {
        const u32 count = fontconfig_role(role, output);
        if (count) return count;
    }
    return font_locator::scan_role(locator, role, output);
}

u32 system_font_locator_fallbacks(SystemFontLocator* locator, u32 scalar, SystemFontName* output,
                                  u32 capacity) noexcept {
    if (!open_fontconfig(locator)) return 0;
    return fontconfig_fallbacks(scalar, output, capacity);
}

void system_font_locator_idle(SystemFontLocator* locator) noexcept {
    if (locator->state != 1) return;
    locator->state = 2;
    // Never 0: that means "in use".
    if (--g_fontconfig.users == 0) g_fontconfig.close_at_ms = clock_monotonic_milliseconds() + kLingerMs;
}

u64 system_font_locator_close_due(u64 now_ms) noexcept {
    Fontconfig& f = g_fontconfig;
    if (!f.close_at_ms) return 0;
    if (now_ms < f.close_at_ms) return f.close_at_ms;
    f.api.fini();
    shared_library_close(&f.library);
    clear_bytes(&f.api, sizeof(f.api));
    f.open = false;
    f.close_at_ms = 0;
    // FcFini freed the parsed configuration into the C library's heap: hand the pages back, or the freed blocks stay
    // resident (about 600 KB on the login screen).
    heap_trim();
    return 0;
}

void system_font_locator_release(SystemFontLocator* locator) noexcept {
    system_font_locator_idle(locator);
    font_locator::scan_release(locator);
    clear_bytes(locator, sizeof(*locator));
}

} // namespace maicord
