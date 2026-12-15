// The spell checker on Linux (include/maicord/platform/desktop/spell_checker.hpp): Enchant 2 (libenchant-2.so.2), opened
// with dlopen so a missing library is "unavailable", never a loader failure; MAICORD_LIBRARY_PATH adds the directories
// that hold it on an unusual install. Enchant finds the dictionaries (its Hunspell, Nuspell or Aspell provider).
//
// The language is the locale of LC_ALL, LC_MESSAGES or LANG (de_AT.UTF-8 is "de-AT": that dictionary, else the base
// language's, else en-US), the choice the Windows checker makes with spell_checker_choose_language. A base language
// ("de") opens its own dictionary, else de_DE, else the shortest (then first) de_* that Enchant lists. "Add" is Enchant's
// personal word list; "Ignore" lasts for the checker.
#include "maicord/platform/desktop/spell_checker.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/shared_library.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/sys/linux/process.hpp"

namespace maicord {
namespace {

constexpr u32 kNameBytes = 32;  // "de_DE"

// Enchant 2's C interface (enchant.h).
struct EnchantApi {
    void* (*broker_init)() noexcept;
    void (*broker_free)(void* broker) noexcept;
    void* (*request_dict)(void* broker, const char* tag) noexcept;
    void (*free_dict)(void* broker, void* dict) noexcept;
    int (*dict_exists)(void* broker, const char* tag) noexcept;
    int (*check)(void* dict, const char* word, long length) noexcept;
    char** (*suggest)(void* dict, const char* word, long length, usize* count) noexcept;
    void (*free_list)(void* dict, char** list) noexcept;
    void (*add)(void* dict, const char* word, long length) noexcept;
    void (*add_to_session)(void* dict, const char* word, long length) noexcept;
    void (*list_dicts)(void* broker,
                       void (*describe)(const char* tag, const char* provider, const char* description,
                                        const char* file, void* data) noexcept,
                       void* data) noexcept;
};

struct Backend {
    SharedLibrary library;
    EnchantApi enchant;
    void* broker;
};

bool open_enchant(Backend* backend) noexcept {
    if (!shared_library_open(&backend->library, "libenchant-2.so.2")) return false;
    // The functions of EnchantApi, in member order.
    static constexpr char kNames[] =
        "enchant_broker_init\0enchant_broker_free\0enchant_broker_request_dict\0enchant_broker_free_dict\0"
        "enchant_broker_dict_exists\0enchant_dict_check\0enchant_dict_suggest\0enchant_dict_free_string_list\0"
        "enchant_dict_add\0enchant_dict_add_to_session\0enchant_broker_list_dicts\0";
    static_assert(shared_library_name_count(kNames) * sizeof(void*) == sizeof(EnchantApi));
    if (!shared_library_resolve(backend->library, &backend->enchant, sizeof(EnchantApi), kNames))
        backend->broker = backend->enchant.broker_init();
    if (!backend->broker) {
        shared_library_close(&backend->library);
        return false;
    }
    return true;
}

// A language tag ("de-AT") as a dictionary name ("de_AT"); false when it holds anything but letters, digits, '-' and
// '_' or is too long.
bool tag_to_name(const wchar_t* tag, char (&name)[kNameBytes]) noexcept {
    u32 length = 0;
    for (; tag[length]; ++length) {
        const wchar_t c = tag[length];
        if (length + 1 >= kNameBytes) return false;
        if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9'))
            name[length] = static_cast<char>(c);
        else if (c == L'-' || c == L'_') name[length] = '_';
        else return false;
    }
    name[length] = 0;
    return length != 0;
}

// The dictionary of a language tag: its own, or for a base language ("de") the one of its main territory (de_DE),
// else the shortest, then first, de_* that Enchant lists.
bool dictionary_name(const Backend& backend, const wchar_t* tag, char (&name)[kNameBytes]) noexcept {
    if (!tag_to_name(tag, name)) return false;
    if (backend.enchant.dict_exists(backend.broker, name)) return true;
    const u32 length = c_string_length(name);
    for (u32 i = 0; i < length; ++i)
        if (name[i] == '_') return false;
    if (length * 2 + 1 >= kNameBytes) return false;
    name[length] = '_';
    for (u32 i = 0; i < length; ++i)
        name[length + 1 + i] = static_cast<char>(name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]);
    name[length * 2 + 1] = 0;
    if (backend.enchant.dict_exists(backend.broker, name)) return true;
    struct Search {
        char (&name)[kNameBytes];
        u32 base, best;
    } search{name, length + 1, 0};
    backend.enchant.list_dicts(
        backend.broker,
        [](const char* listed, const char*, const char*, const char*, void* data) noexcept {
            auto& s = *static_cast<Search*>(data);
            const u32 bytes = c_string_length(listed);
            if (bytes <= s.base || bytes >= kNameBytes || !bytes_equal(listed, s.name, s.base) ||
                (s.best && (bytes > s.best || (bytes == s.best && __builtin_memcmp(listed, s.name, bytes) >= 0))))
                return;
            copy_bytes(s.name, listed, bytes + 1);
            s.best = bytes;
        },
        &search);
    return search.best != 0;
}

bool backend_supports(void* context, const wchar_t* tag) noexcept {
    char name[kNameBytes];
    return dictionary_name(*static_cast<const Backend*>(context), tag, name);
}

// The locale of LC_ALL, LC_MESSAGES or LANG as a language tag ("de_AT.UTF-8" is "de-AT"); empty for none, "C" and
// "POSIX".
u32 environment_locale(wchar_t (&tag)[kSpellCheckerLanguageChars]) noexcept {
    static constexpr const char* variables[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    const char* value = nullptr;
    for (const char* variable : variables) {
        value = environment_get(variable);
        if (value && *value) break;
        value = nullptr;
    }
    tag[0] = 0;
    if (!value) return 0;
    u32 length = 0;
    while (value[length] && value[length] != '.' && value[length] != '@' && length < kSpellCheckerLanguageChars - 1) {
        const char c = value[length];
        tag[length] = c == '_' ? L'-' : static_cast<wchar_t>(static_cast<unsigned char>(c));
        ++length;
    }
    tag[length] = 0;
    // "C" and "POSIX" name no language.
    const bool c_locale = (length == 1 && tag[0] == L'C') ||
                          (length == 5 && tag[0] == L'P' && tag[1] == L'O' && tag[2] == L'S' && tag[3] == L'I' &&
                           tag[4] == L'X');
    if (c_locale) length = tag[0] = 0;
    return length;
}

bool valid_word(Utf8View word, char (&output)[kSpellCheckerWordBytes + 1]) noexcept {
    if (!word.bytes || word.bytes > kSpellCheckerWordBytes) return false;
    for (u32 i = 0; i < word.bytes; ++i)
        if (word.data[i] == 0) return false;
    if (!utf8_validate(word).valid) return false;
    copy_bytes(output, word.data, word.bytes);
    output[word.bytes] = 0;
    return true;
}

void release_backend(SpellChecker* spell) noexcept {
    auto* backend = static_cast<Backend*>(spell->factory);
    if (!backend) return;
    if (spell->checker) backend->enchant.free_dict(backend->broker, spell->checker);
    backend->enchant.broker_free(backend->broker);
    shared_library_close(&backend->library);
    heap_free(backend);
    spell->factory = nullptr;
    spell->checker = nullptr;
}

} // namespace

bool spell_checker_open(SpellChecker* spell) noexcept {
    if (spell->checker) return true;
    if (spell->attempted) return false;
    spell->attempted = true;
    auto* backend = static_cast<Backend*>(heap_allocate(sizeof(Backend), true));
    if (!backend) return false;
    if (!open_enchant(backend)) {
        heap_free(backend);
        return false;
    }
    spell->factory = backend;
    wchar_t locale[kSpellCheckerLanguageChars];
    environment_locale(locale);
    char name[kNameBytes];
    if (spell_checker_choose_language(locale, backend_supports, backend, {spell->language, kSpellCheckerLanguageChars}) &&
        dictionary_name(*backend, spell->language, name)) {
        spell->checker = backend->enchant.request_dict(backend->broker, name);
        if (spell->checker) return true;
    }
    release_backend(spell);
    spell->language[0] = 0;
    return false;
}

SpellCheckerVerdict spell_checker_check(SpellChecker* spell, Utf8View word) noexcept {
    char text[kSpellCheckerWordBytes + 1];
    if (!valid_word(word, text) || !spell_checker_open(spell)) return SpellCheckerVerdict::unavailable;
    const int result = static_cast<Backend*>(spell->factory)->enchant.check(spell->checker, text, -1);
    if (result < 0) return SpellCheckerVerdict::unavailable;
    return result == 0 ? SpellCheckerVerdict::correct : SpellCheckerVerdict::misspelled;
}

u32 spell_checker_suggest(SpellChecker* spell, Utf8View word, Slice<char> storage, Slice<Utf8View> output) noexcept {
    char text[kSpellCheckerWordBytes + 1];
    if (!storage.data || !output.data || !output.count || !valid_word(word, text) || !spell_checker_open(spell))
        return 0;
    const EnchantApi& enchant = static_cast<Backend*>(spell->factory)->enchant;
    usize available = 0;
    char** list = enchant.suggest(spell->checker, text, -1, &available);
    if (!list) return 0;
    u32 count = 0, used = 0;
    for (usize i = 0; i < available && count < output.count; ++i) {
        const u32 bytes = c_string_length(list[i]);
        // Empty, not UTF-8 or too long for the remaining storage: skipped, as the Windows checker does.
        if (bytes == 0 || bytes > storage.count - used || !utf8_validate({list[i], bytes}).valid) continue;
        copy_bytes(storage.data + used, list[i], bytes);
        output[count++] = {storage.data + used, bytes};
        used += bytes;
    }
    enchant.free_list(spell->checker, list);
    return count;
}

bool spell_checker_add(SpellChecker* spell, Utf8View word) noexcept {
    char text[kSpellCheckerWordBytes + 1];
    if (!valid_word(word, text) || !spell_checker_open(spell)) return false;
    static_cast<Backend*>(spell->factory)->enchant.add(spell->checker, text, -1);
    return true;
}

bool spell_checker_ignore(SpellChecker* spell, Utf8View word) noexcept {
    char text[kSpellCheckerWordBytes + 1];
    if (!valid_word(word, text) || !spell_checker_open(spell)) return false;
    static_cast<Backend*>(spell->factory)->enchant.add_to_session(spell->checker, text, -1);
    return true;
}

void spell_checker_release(SpellChecker* spell) noexcept {
    release_backend(spell);
    reset_value(spell);
}

} // namespace maicord
