#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {

constexpr char ascii_lower(char value) noexcept {
    return value >= 'A' && value <= 'Z' ? static_cast<char>(value + ('a' - 'A')) : value;
}

constexpr u8 ascii_lower(u8 value) noexcept {
    return value >= static_cast<u8>('A') && value <= static_cast<u8>('Z')
               ? static_cast<u8>(value + ('a' - 'A'))
               : value;
}

constexpr wchar_t ascii_lower(wchar_t value) noexcept {
    return value >= L'A' && value <= L'Z' ? static_cast<wchar_t>(value + (L'a' - L'A')) : value;
}

constexpr bool ascii_is_digit(char value) noexcept { return value >= '0' && value <= '9'; }

constexpr bool ascii_is_digit(u8 value) noexcept {
    return value >= static_cast<u8>('0') && value <= static_cast<u8>('9');
}

constexpr bool ascii_is_hex_digit(char value) noexcept {
    return ascii_is_digit(value) || (value >= 'a' && value <= 'f') || (value >= 'A' && value <= 'F');
}

constexpr bool ascii_is_lower_hex_digit(char value) noexcept {
    return ascii_is_digit(value) || (value >= 'a' && value <= 'f');
}

// Space, tab, CR or LF.
constexpr bool ascii_is_space(char value) noexcept {
    return value == ' ' || value == '\t' || value == '\r' || value == '\n';
}

// 0-15 for a hexadecimal digit of either case, otherwise -1.
constexpr i32 ascii_hex_value(char value) noexcept {
    return ascii_is_digit(value)            ? value - '0'
           : value >= 'a' && value <= 'f' ? value - 'a' + 10
           : value >= 'A' && value <= 'F' ? value - 'A' + 10
                                          : -1;
}

// The digit for value & 15.
constexpr char ascii_hex_digit(u32 value) noexcept { return "0123456789abcdef"[value & 15]; }

constexpr char ascii_hex_digit_upper(u32 value) noexcept { return "0123456789ABCDEF"[value & 15]; }

// The 36 characters of the version-4 UUID (RFC 9562) made of 16 random bytes: lowercase hex digits in groups of
// 8-4-4-4-12, with the version (4) and variant (binary 10) bits in place of those random bits.
inline void uuid4_write(const u8* random, char* output) noexcept {
    for (u32 index = 0; index < 16; ++index) {
        const u8 byte = index == 6   ? static_cast<u8>((random[index] & 0x0Fu) | 0x40u)
                        : index == 8 ? static_cast<u8>((random[index] & 0x3Fu) | 0x80u)
                                     : random[index];
        if (index == 4 || index == 6 || index == 8 || index == 10) *output++ = '-';
        *output++ = ascii_hex_digit(byte >> 4);
        *output++ = ascii_hex_digit(byte);
    }
}

constexpr bool ascii_is_alnum(char value) noexcept {
    return static_cast<u8>(value - '0') < 10 || static_cast<u8>((static_cast<u8>(value) | 0x20) - 'a') < 26;
}

constexpr Utf8View ascii_trim(Utf8View text) noexcept {
    u32 first = 0, last = text.bytes;
    while (first < last && ascii_is_space(text.data[first])) ++first;
    while (last > first && ascii_is_space(text.data[last - 1])) --last;
    return {text.data + first, last - first};
}

__declspec(noinline) constexpr bool ascii_equal_ignore_case(const Utf8View& left, const Utf8View& right) noexcept {
    if (left.bytes != right.bytes) return false;
    for (u32 index = 0; index < left.bytes; ++index)
        if (ascii_lower(left.data[index]) != ascii_lower(right.data[index])) return false;
    return true;
}

constexpr bool ascii_starts_with_ignore_case(const Utf8View& text, const Utf8View& prefix) noexcept {
    return prefix.bytes <= text.bytes && ascii_equal_ignore_case({text.data, prefix.bytes}, prefix);
}

// The needle's bytes stand in the text in their order, case-insensitively.
constexpr bool ascii_subsequence_ignore_case(const Utf8View& text, const Utf8View& needle) noexcept {
    if (needle.bytes > text.bytes) return false;
    u32 at = 0;
    for (u32 index = 0; index < needle.bytes; ++index) {
        while (at < text.bytes && ascii_lower(text.data[at]) != ascii_lower(needle.data[index])) ++at;
        if (at++ == text.bytes) return false;
    }
    return true;
}

constexpr bool ascii_graphic_string(const Utf8View& value, u32 maximum_bytes,
                                    bool require_nonempty = false) noexcept {
    if ((!value.data && value.bytes != 0) || (require_nonempty && value.bytes == 0) ||
        value.bytes > maximum_bytes)
        return false;
    for (u32 index = 0; index < value.bytes; ++index) {
        const u8 byte = static_cast<u8>(value.data[index]);
        if (byte < 0x21u || byte > 0x7Eu) return false;
    }
    return true;
}

inline bool ascii_graphic_string(ConstSlice<u8> value, u32 maximum_bytes, bool require_nonempty = false) noexcept {
    return ascii_graphic_string(Utf8View{reinterpret_cast<const char*>(value.data), value.count}, maximum_bytes,
                                require_nonempty);
}

} // namespace maicord
