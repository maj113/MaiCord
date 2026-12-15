// The AArch64 (NEON) bodies of the portable intrinsics in maicord/sys/simd.hpp and simd_haswell.hpp against x86's
// definition of each, on the device (tests/core/simd_portable.cpp checks the generic bodies against x86 itself):
// - _mm_sad_epu8 (UABD, UADDLP): every pair of byte values in every lane, then random operands with edge values.
// - _mm_shuffle_epi8 (TBL): every index byte in every lane over random tables.
// - _mm256_permutevar8x32_epi32 (TBL of two registers): every choice of lane in every lane, index bits above the
//   low three random.
// - _mm_clmulepi64_si128 (PMULL): each quadword choice on random and edge operands, against the bit loop.
// - _mm_aesenc_si128, _mm_aesenclast_si128, _mm_aeskeygenassist_si128 (AESE, AESMC): every byte value in every
//   lane and random states against FIPS 197's steps on x86's column-major state, every round constant, and the
//   AES-128 example of FIPS 197 appendix C.1.
#include "maicord/core/memory.hpp"
#include "maicord/sys/simd_haswell.hpp"
#include "../support/test_output.hpp"

namespace maicord {
namespace {

u64 g_state = 0x9E3779B97F4A7C15ull;
u64 random() noexcept {
    g_state ^= g_state << 13;
    g_state ^= g_state >> 7;
    g_state ^= g_state << 17;
    return g_state;
}

void random_bytes(u8* bytes, u32 count) noexcept {
    static constexpr u8 kEdges[] = {0, 1, 127, 128, 254, 255};
    for (u32 i = 0; i < count; ++i) {
        const u64 r = random();
        bytes[i] = r & 4 ? static_cast<u8>(r >> 8) : kEdges[(r >> 8) % 6];
    }
}

__m128i load(const u8* bytes) noexcept { return _mm_loadu_si128(reinterpret_cast<const __m128i_u*>(bytes)); }

bool equal(__m128i value, const u8* expected) noexcept {
    u8 got[16];
    _mm_storeu_si128(reinterpret_cast<__m128i_u*>(got), value);
    return bytes_equal(got, expected, 16);
}

// PSADBW: each 64-bit half is the sum of the absolute differences of its eight bytes.
bool sad_matches(const u8* a, const u8* b) noexcept {
    u64 expected[2]{};
    for (u32 i = 0; i < 16; ++i) expected[i / 8] += a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
    return equal(_mm_sad_epu8(load(a), load(b)), reinterpret_cast<const u8*>(expected));
}

u32 check_sad() noexcept {
    u32 mismatches = 0;
    u8 a[16], b[16];
    for (u32 x = 0; x < 256; ++x)
        for (u32 y = 0; y < 256; ++y) {
            for (u32 i = 0; i < 16; ++i) {
                a[i] = static_cast<u8>(i & 1 ? y : x);
                b[i] = static_cast<u8>(i & 1 ? x : y);
            }
            mismatches += !sad_matches(a, b);
        }
    for (u32 round = 0; round < 1000000; ++round) {
        random_bytes(a, 16);
        random_bytes(b, 16);
        mismatches += !sad_matches(a, b);
    }
    return mismatches;
}

// PSHUFB: byte i is a[b[i] & 15], or 0 where b[i] has its top bit set.
u32 check_shuffle() noexcept {
    u32 mismatches = 0;
    u8 a[16], b[16], expected[16];
    for (u32 round = 0; round < 4096; ++round) {
        random_bytes(a, 16);
        for (u32 index = 0; index < 256; ++index) {
            for (u32 i = 0; i < 16; ++i) {
                b[i] = static_cast<u8>(index + i * (round & 15));
                expected[i] = b[i] & 0x80 ? 0 : a[b[i] & 15];
            }
            mismatches += !equal(_mm_shuffle_epi8(load(a), load(b)), expected);
        }
    }
    return mismatches;
}

// VPERMD: lane k is a's lane b[k] & 7.
MAICORD_HASWELL u32 check_permute() noexcept {
    u32 mismatches = 0;
    u32 a[8], b[8], expected[8], got[8];
    for (u32 choice = 0; choice < (1u << 24); ++choice) {
        if ((choice & 255) == 0)
            for (u32& lane : a) lane = static_cast<u32>(random());
        for (u32 k = 0; k < 8; ++k) {
            b[k] = (choice >> (3 * k) & 7) | (static_cast<u32>(random()) & ~7u);
            expected[k] = a[b[k] & 7];
        }
        const __m256i result = _mm256_permutevar8x32_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(a)),
                                                           _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(b)));
        _mm256_storeu_si256(reinterpret_cast<__m256i_u*>(got), result);
        mismatches += !bytes_equal(got, expected, sizeof got);
    }
    return mismatches;
}

// PCLMULQDQ: the carry-less product of a's quadword (bit 0 of the immediate) and b's (bit 4).
void carryless(u64 x, u64 y, u64* product) noexcept {
    product[0] = product[1] = 0;
    for (u32 k = 0; k < 64; ++k)
        if (y >> k & 1) {
            product[0] ^= x << k;
            if (k) product[1] ^= x >> (64 - k);
        }
}

u64 random_quadword() noexcept {
    static constexpr u64 kEdges[] = {0, 1, ~0ull, 1ull << 63, 0x8000000000000001ull, 0x5555555555555555ull};
    const u64 r = random();
    return r & 3 ? random() : kEdges[(r >> 8) % 6];
}

u32 check_carryless() noexcept {
    u32 mismatches = 0;
    for (u32 round = 0; round < 1000000; ++round) {
        u64 a[2] = {random_quadword(), random_quadword()}, b[2] = {random_quadword(), random_quadword()};
        const __m128i va = load(reinterpret_cast<const u8*>(a)), vb = load(reinterpret_cast<const u8*>(b));
        u64 expected[2];
        carryless(a[0], b[0], expected);
        mismatches += !equal(_mm_clmulepi64_si128(va, vb, 0x00), reinterpret_cast<const u8*>(expected));
        carryless(a[1], b[0], expected);
        mismatches += !equal(_mm_clmulepi64_si128(va, vb, 0x01), reinterpret_cast<const u8*>(expected));
        carryless(a[0], b[1], expected);
        mismatches += !equal(_mm_clmulepi64_si128(va, vb, 0x10), reinterpret_cast<const u8*>(expected));
        carryless(a[1], b[1], expected);
        mismatches += !equal(_mm_clmulepi64_si128(va, vb, 0x11), reinterpret_cast<const u8*>(expected));
    }
    return mismatches;
}

// FIPS 197 on x86's state layout: byte 4c + r is row r of column c.
constexpr u8 kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9,
    0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f,
    0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15, 0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07,
    0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3,
    0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58,
    0xcf, 0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3,
    0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f,
    0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73, 0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88,
    0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac,
    0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a,
    0xae, 0x08, 0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70,
    0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
    0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf, 0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42,
    0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};

u8 times_two(u8 value) noexcept { return static_cast<u8>(value << 1 ^ (value & 0x80 ? 0x1b : 0)); }

// AESENCLAST (mix false) and AESENC: ShiftRows, SubBytes, MixColumns for AESENC, then the round key.
void aes_round(const u8* state, const u8* key, bool mix, u8* output) noexcept {
    u8 s[16];
    for (u32 c = 0; c < 4; ++c)
        for (u32 r = 0; r < 4; ++r) s[4 * c + r] = kSbox[state[4 * ((c + r) % 4) + r]];
    for (u32 c = 0; mix && c < 4; ++c) {
        const u8* column = s + 4 * c;
        const u8 a0 = column[0], a1 = column[1], a2 = column[2], a3 = column[3];
        s[4 * c + 0] = static_cast<u8>(times_two(a0) ^ times_two(a1) ^ a1 ^ a2 ^ a3);
        s[4 * c + 1] = static_cast<u8>(a0 ^ times_two(a1) ^ times_two(a2) ^ a2 ^ a3);
        s[4 * c + 2] = static_cast<u8>(a0 ^ a1 ^ times_two(a2) ^ times_two(a3) ^ a3);
        s[4 * c + 3] = static_cast<u8>(times_two(a0) ^ a0 ^ a1 ^ a2 ^ times_two(a3));
    }
    for (u32 i = 0; i < 16; ++i) output[i] = s[i] ^ key[i];
}

// AESKEYGENASSIST: SubWord of dwords 1 and 3, and each of them rotated right by a byte with the round constant.
void key_assist(const u8* state, u8 constant, u8* output) noexcept {
    for (u32 half = 0; half < 2; ++half) {
        const u8* word = state + 4 + 8 * half;
        u8* out = output + 8 * half;
        for (u32 i = 0; i < 4; ++i) out[i] = kSbox[word[i]];
        for (u32 i = 0; i < 4; ++i) out[4 + i] = out[(i + 1) % 4];
        out[4] ^= constant;
    }
}

__m128i key_assist_intrinsic(__m128i a, u32 constant) noexcept {
    switch (constant) { // the immediate operand
    case 0x01: return _mm_aeskeygenassist_si128(a, 0x01);
    case 0x02: return _mm_aeskeygenassist_si128(a, 0x02);
    case 0x04: return _mm_aeskeygenassist_si128(a, 0x04);
    case 0x08: return _mm_aeskeygenassist_si128(a, 0x08);
    case 0x10: return _mm_aeskeygenassist_si128(a, 0x10);
    case 0x20: return _mm_aeskeygenassist_si128(a, 0x20);
    case 0x40: return _mm_aeskeygenassist_si128(a, 0x40);
    case 0x80: return _mm_aeskeygenassist_si128(a, 0x80);
    case 0x1b: return _mm_aeskeygenassist_si128(a, 0x1b);
    case 0x36: return _mm_aeskeygenassist_si128(a, 0x36);
    case 0xff: return _mm_aeskeygenassist_si128(a, 0xff);
    default: return _mm_aeskeygenassist_si128(a, 0x00);
    }
}

u32 check_aes() noexcept {
    static constexpr u8 kConstants[] = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36, 0xff};
    u32 mismatches = 0;
    u8 state[16], key[16], expected[16];
    for (u32 round = 0; round < 300000; ++round) {
        if (round < 256 * 16) {
            // Every byte value in every lane, the other lanes random.
            random_bytes(state, 16);
            state[round % 16] = static_cast<u8>(round / 16);
        } else {
            random_bytes(state, 16);
        }
        random_bytes(key, 16);
        aes_round(state, key, true, expected);
        mismatches += !equal(_mm_aesenc_si128(load(state), load(key)), expected);
        aes_round(state, key, false, expected);
        mismatches += !equal(_mm_aesenclast_si128(load(state), load(key)), expected);
        const u8 constant = kConstants[round % sizeof kConstants];
        key_assist(state, constant, expected);
        mismatches += !equal(key_assist_intrinsic(load(state), constant), expected);
    }
    // FIPS 197 appendix C.1: AES-128, the key schedule through AESKEYGENASSIST.
    static constexpr u8 kKey[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
    static constexpr u8 kPlain[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                      0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    static constexpr u8 kCipher[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                       0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
    static constexpr u32 kRoundConstants[10] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};
    __m128i keys[11];
    keys[0] = load(kKey);
    for (u32 i = 0; i < 10; ++i) {
        __m128i k = keys[i];
        const __m128i assist = _mm_shuffle_epi32(key_assist_intrinsic(k, kRoundConstants[i]), 0xff);
        k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
        k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
        k = _mm_xor_si128(k, _mm_slli_si128(k, 4));
        keys[i + 1] = _mm_xor_si128(k, assist);
    }
    __m128i block = _mm_xor_si128(load(kPlain), keys[0]);
    for (u32 i = 1; i < 10; ++i) block = _mm_aesenc_si128(block, keys[i]);
    block = _mm_aesenclast_si128(block, keys[10]);
    mismatches += !equal(block, kCipher);
    return mismatches;
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_simd_neon_entry) {
    using namespace maicord;
    u32 failures = 0;
    test_check(&failures, check_sad() == 0, "_mm_sad_epu8 gives PSADBW's sums");
    test_check(&failures, check_shuffle() == 0, "_mm_shuffle_epi8 gives PSHUFB's bytes");
    test_check(&failures, check_permute() == 0, "_mm256_permutevar8x32_epi32 gives VPERMD's lanes");
    test_check(&failures, check_carryless() == 0, "_mm_clmulepi64_si128 gives PCLMULQDQ's products");
    test_check(&failures, check_aes() == 0, "the AES intrinsics give AESENC, AESENCLAST and AESKEYGENASSIST");
    test_exit(failures, "simd_neon");
}
