#define SIMD_OPERATIONS simd_native
#include "simd_operations.inc"

#include "maicord/core/memory.hpp"

namespace maicord {
namespace simd_portable {
bool run(unsigned op, const unsigned char* in, unsigned char* out) noexcept;
}

namespace {

// Float lanes x86 treats apart: signed zeros, halves (round to even), NaNs (quiet, signalling, signed, with a
// payload), infinities, denormals, the largest float and the bounds of the int and short ranges.
constexpr u32 kFloatEdges[]{0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x3F000000u, 0x3FC00000u,
                            0x40200000u, 0xC0200000u, 0x7FC00000u, 0xFFC00001u, 0x7F800001u, 0x7F800000u,
                            0xFF800000u, 0x00000001u, 0x807FFFFFu, 0x7F7FFFFFu, 0x4F000000u, 0xCF000000u,
                            0x4EFFFFFFu, 0xCF000001u, 0x46FFFF00u, 0xC7000080u};
// Short lanes at the saturation bounds of 16-, 8-bit signed and unsigned narrowing and multiplication.
constexpr u16 kShortEdges[]{0x0000, 0x0001, 0xFFFF, 0x7FFF, 0x8000, 0x007F, 0x0080, 0x00FF, 0x0100, 0xFF80};
// Shift counts at and past each lane width, and negative ones (x86 reads them unsigned).
constexpr signed char kCounts[]{0, 1, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, -1, -128};

u64 next(u64& state) noexcept {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

} // namespace

// The portable intrinsics (AArch64's) give x86's bytes for random operands and for each edge value.
void test_simd_portable(void (*check)(bool, const char*) noexcept) noexcept {
    u64 state = 0x9E3779B97F4A7C15ull;
    u32 operations = 0, mismatches = 0;
    unsigned first_mismatch = 0;
    for (u32 round = 0; round < 3000; ++round) {
        unsigned char in[96];
        for (u32 word = 0; word < 24; ++word) {
            const u64 r = next(state);
            u32 value = static_cast<u32>(r >> 32);
            if ((r & 3) == 2) {
                value = kFloatEdges[(r >> 8) % (sizeof kFloatEdges / sizeof *kFloatEdges)];
            } else if ((r & 3) == 3) {
                constexpr u32 count = sizeof kShortEdges / sizeof *kShortEdges;
                value = kShortEdges[(r >> 8) % count] | static_cast<u32>(kShortEdges[(r >> 16) % count]) << 16;
            }
            __builtin_memcpy(in + 4 * word, &value, sizeof value);
        }
        in[95] = static_cast<unsigned char>(kCounts[round % sizeof kCounts]);
        for (unsigned op = 0; op < 256; ++op) {
            unsigned char want[32]{}, got[32]{};
            if (!simd_native::run(op, in, want)) continue;
            simd_portable::run(op, in, got);
            ++operations;
            if (!bytes_equal(want, got, sizeof want) && mismatches++ == 0) first_mismatch = op;
        }
    }
    check(operations > 3000 * 100, "every SIMD operation ran");
    check(mismatches == 0 && first_mismatch == 0, "the portable SIMD intrinsics give x86's results");
}

} // namespace maicord
