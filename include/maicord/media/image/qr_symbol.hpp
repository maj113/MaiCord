#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

inline constexpr u32 kQrSymbolMaximumVersion = 10;

// Whether the data mask pattern `mask` (0 to 7, table 10) flips the module in column x and row y.
inline bool qr_mask_bit(u32 mask, u32 x, u32 y) noexcept {
    switch (mask) {
    case 0: return ((x + y) & 1u) == 0;
    case 1: return (y & 1u) == 0;
    case 2: return x % 3u == 0;
    case 3: return (x + y) % 3u == 0;
    case 4: return (x / 3u + y / 2u) % 2u == 0;
    case 5: return x * y % 2u + x * y % 3u == 0;
    case 6: return (x * y % 2u + x * y % 3u) % 2u == 0;
    default: return ((x + y) % 2u + x * y % 3u) % 2u == 0;
    }
}

// Format information: 2 level bits and 3 mask bits under the BCH(15,5) code, masked with 101010000010010.
constexpr u32 qr_format_code(u32 data) noexcept {
    u32 remainder = data;
    for (u32 i = 0; i < 10; ++i) remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537u);
    return ((data << 10) | (remainder & 0x3FFu)) ^ 0x5412u;
}

// Version information of versions 7 and up: the version under the BCH(18,6) code.
constexpr u32 qr_version_code(u32 version) noexcept {
    u32 remainder = version;
    for (u32 i = 0; i < 12; ++i) remainder = (remainder << 1) ^ ((remainder >> 11) * 0x1F25u);
    return (version << 12) | (remainder & 0xFFFu);
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

// Finder patterns with their separators and format information, timing patterns, version information and alignment
// patterns (section 6.3).
inline bool qr_function_module(u32 size, u32 version, u32 x, u32 y) noexcept {
    if ((x < 9 && y < 9) || (x >= size - 8 && y < 9) || (x < 9 && y >= size - 8) || x == 6 || y == 6)
        return true;
    if (version >= 7 && ((x >= size - 11 && x < size - 8 && y < 6) || (y >= size - 11 && y < size - 8 && x < 6)))
        return true;
    if (version < 2) return false;
    const u32 last = size - 7, middle = (6 + last) / 2;
    const auto near = [&](u32 v) noexcept {
        return (v + 2 >= last && v <= last + 2) ||
               (version >= 7 && ((v + 2 >= middle && v <= middle + 2) || (v >= 4 && v <= 8)));
    };
    // No alignment pattern sits at the corners of the finders: the row or column next to them stays data.
    return near(x) && near(y) && !(x < 9 && y == size - 9) && !(y < 9 && x == size - 9);
}

struct QrModule {
    u32 x, y;
};

// Format information bit i (0 to 14) beside the top left finder (copy 0), or beside the other two (copy 1).
inline QrModule qr_format_module(u32 size, u32 copy, u32 i) noexcept {
    if (copy) return i < 8 ? QrModule{size - 1 - i, 8} : QrModule{8, size - 15 + i};
    return i < 6 ? QrModule{8, i} : i < 8 ? QrModule{8, i + 1} : i == 8 ? QrModule{7, 8} : QrModule{14 - i, 8};
}

// The data modules, those `function` (x, y) does not claim, in placement order (section 7.7.3): two-module columns from
// the right, alternately upwards and downwards, past the timing column.
template <typename Function, typename Visit> void qr_data_modules(u32 size, Function function, Visit visit) noexcept {
    bool upward = true;
    for (i32 right = static_cast<i32>(size) - 1; right >= 1; right -= 2, upward = !upward) {
        if (right == 6) right = 5;
        for (u32 vertical = 0; vertical < size; ++vertical) {
            const u32 y = upward ? size - 1 - vertical : vertical;
            for (u32 x = static_cast<u32>(right); x + 2 > static_cast<u32>(right); --x)
                if (!function(x, y)) visit(x, y);
        }
    }
}

#pragma clang attribute pop

// Codewords of each version and, per level (L, M, Q, H), the error codewords of a block and the blocks (table 9).
inline constexpr u16 kQrCodewords[kQrSymbolMaximumVersion]{26, 44, 70, 100, 134, 172, 196, 242, 292, 346};
struct QrLevel {
    u8 error, blocks;
};
inline constexpr QrLevel kQrLevels[kQrSymbolMaximumVersion][4]{
    {{7, 1}, {10, 1}, {13, 1}, {17, 1}},  {{10, 1}, {16, 1}, {22, 1}, {28, 1}}, {{15, 1}, {26, 1}, {18, 2}, {22, 2}},
    {{20, 1}, {18, 2}, {26, 2}, {16, 4}}, {{26, 1}, {24, 2}, {18, 4}, {22, 4}}, {{18, 2}, {16, 4}, {24, 4}, {28, 4}},
    {{20, 2}, {18, 4}, {18, 6}, {26, 5}}, {{24, 2}, {22, 4}, {22, 6}, {26, 6}}, {{30, 2}, {22, 5}, {20, 8}, {24, 8}},
    {{18, 4}, {26, 5}, {24, 8}, {28, 8}}};

} // namespace maicord
