#pragma once

#include "maicord/core/memory.hpp"

namespace maicord {

template <typename T> struct Slice {
    T* data;
    u32 count;
    static constexpr bool kZeroDefault = true; // a view is zero by default: reset_value clears its 16 bytes at once

    constexpr bool empty() const noexcept { return count == 0; }

    constexpr T& operator[](u32 index) const noexcept { return data[index]; }
};

template <typename T> struct ConstSlice {
    const T* data;
    u32 count;
    static constexpr bool kZeroDefault = true; // see Slice

    constexpr bool empty() const noexcept { return count == 0; }

    constexpr const T& operator[](u32 index) const noexcept { return data[index]; }
};

struct Utf8View {
    const char* data;
    u32 bytes;
    static constexpr bool kZeroDefault = true; // see Slice

    constexpr bool empty() const noexcept { return bytes == 0; }
};

inline bool utf8_equal(const Utf8View& left, const Utf8View& right) noexcept {
    return left.bytes == right.bytes && bytes_equal(left.data, right.data, left.bytes);
}

[[clang::no_outline]] inline bool utf8_starts_with(const Utf8View& text, const Utf8View& prefix) noexcept {
    return text.bytes >= prefix.bytes && bytes_equal(text.data, prefix.data, prefix.bytes);
}

// Bytes before the terminator of a C string; null is empty.
[[clang::no_outline]] constexpr u32 c_string_length(const char* text) noexcept {
    u32 bytes = 0;
    while (text && text[bytes] != 0) ++bytes;
    return bytes;
}

// Entry `index` of a '\0'-separated list of C strings.
constexpr Utf8View c_string_list_entry(const char* list, u32 index) noexcept {
    while (index--) list += c_string_length(list) + 1;
    return {list, c_string_length(list)};
}

inline bool c_string_equal(const char* left, const char* right) noexcept {
    while (*left && *left == *right) ++left, ++right;
    return *left == *right;
}

inline bool c_string_starts(const char* text, const char* prefix) noexcept {
    while (*prefix && *text == *prefix) ++text, ++prefix;
    return *prefix == 0;
}

// Copies the C string `text` (null is empty) into `output`, cut to capacity - 1 bytes, and terminates it; the
// bytes copied.
inline u32 c_string_copy(char* output, u32 capacity, const char* text) noexcept {
    u32 length = 0;
    while (text && text[length] && length + 1 < capacity) ++length;
    copy_bytes(output, text, length);
    output[length] = 0;
    return length;
}

template <usize Count> constexpr Utf8View utf8_literal(const char (&text)[Count]) noexcept {
    static_assert(Count > 0);
    static_assert(Count - 1 <= 0xFFFFFFFFull);
    return Utf8View{text, static_cast<u32>(Count - 1)};
}

} // namespace maicord
