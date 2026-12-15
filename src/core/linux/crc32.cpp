#include "maicord/core/crc32.hpp"

#if defined(__aarch64__)
#include "maicord/core/byte_order.hpp"
#include "maicord/sys/neon.hpp"

namespace maicord {

// The CRC32 instructions of the arm64 baseline (this polynomial, bit-reflected): 8 bytes at a time, then the rest.
u32 crc32_extend(u32 crc, const void* bytes, u32 count) noexcept {
    const auto* data = static_cast<const u8*>(bytes);
    crc = ~crc;
    for (; count >= 8; data += 8, count -= 8) crc = __crc32d(crc, byte_load_le64(data));
    for (; count; --count) crc = __crc32b(crc, *data++);
    return ~crc;
}

} // namespace maicord
#else
#include "maicord/sys/simd.hpp"

namespace maicord {
namespace {
// The reflected Barrett step: the low 32 bits times x^32 mod P plus the high 32 bits (quotient by x^64 / P, then P).
__forceinline u64 barrett(u64 value) noexcept {
    const __m128i constants = _mm_set_epi32(1, static_cast<int>(0xF7011641u), 1, static_cast<int>(0xDB710641u));
    const __m128i quotient = _mm_clmulepi64_si128(_mm_cvtsi32_si128(static_cast<int>(value)), constants, 0x10);
    const __m128i product = _mm_clmulepi64_si128(_mm_blend_epi16(_mm_setzero_si128(), quotient, 3), constants, 0x00);
    return (value ^ static_cast<u64>(_mm_cvtsi128_si64(product))) >> 32;
}
__forceinline __m128i load16(const u8* data) noexcept {
    return _mm_loadu_si128(reinterpret_cast<const __m128i_u*>(data));
}
// One fold: the two 64-bit halves of `x` times the two halves of `k`, plus the next 16 bytes.
__forceinline __m128i fold16(__m128i x, __m128i k, __m128i next) noexcept {
    return _mm_xor_si128(_mm_xor_si128(_mm_clmulepi64_si128(x, k, 0x00), _mm_clmulepi64_si128(x, k, 0x11)), next);
}
} // namespace

// Carry-less multiplication (PCLMULQDQ is in the -mpclmul baseline): from 128 bytes four 16-byte lanes fold 64 bytes
// at a time and then fold into one (Gopal et al., "Fast CRC Computation for Generic Polynomials Using PCLMULQDQ
// Instruction", Intel 2009), 16-byte folds take the rest, one reduction gives 32 bits, then Barrett steps of 4 bytes
// and of the last 1 to 3. The constants are x^544 and x^480 mod P for the 64-byte folds, x^160 and x^96 mod P for the
// 16-byte folds and x^64 mod P for the last 64 bits, bit-reflected and shifted left by one as in zlib and the kernel.
u32 crc32_extend(u32 crc, const void* bytes, u32 count) noexcept {
    const auto* data = static_cast<const u8*>(bytes);
    u64 state = ~crc;
    while (count) {
        u64 value;
        if (count >= 16) {
            const __m128i fold = _mm_set_epi32(0, static_cast<int>(0xCCAA009Eu), 1, 0x751997D0);
            __m128i x = _mm_xor_si128(load16(data), _mm_cvtsi32_si128(static_cast<int>(state)));
            data += 16, count -= 16;
            if (count >= 112) {
                const __m128i fold4 = _mm_set_epi32(1, static_cast<int>(0xC6E41596u), 1, 0x54442BD4);
                __m128i y = load16(data), z = load16(data + 16), w = load16(data + 32);
                for (data += 48, count -= 48; count >= 64; data += 64, count -= 64) {
                    x = fold16(x, fold4, load16(data));
                    y = fold16(y, fold4, load16(data + 16));
                    z = fold16(z, fold4, load16(data + 32));
                    w = fold16(w, fold4, load16(data + 48));
                }
                x = fold16(fold16(fold16(x, fold, y), fold, z), fold, w);
            }
            for (; count >= 16; data += 16, count -= 16) x = fold16(x, fold, load16(data));
            x = _mm_xor_si128(_mm_clmulepi64_si128(x, fold, 0x10), _mm_srli_si128(x, 8));
            x = _mm_xor_si128(_mm_clmulepi64_si128(_mm_blend_epi16(_mm_setzero_si128(), x, 3),
                                                   _mm_cvtsi64_si128(0x163CD6124ll), 0x00),
                              _mm_srli_si128(x, 4));
            value = static_cast<u64>(_mm_cvtsi128_si64(x));
        } else {
            const u32 take = minimum(count, 4u);
            u32 word = 0;
            for (u32 index = 0; index < take; ++index) word |= static_cast<u32>(data[index]) << (8 * index);
            value = (state ^ word) << (32 - 8 * take);
            data += take;
            count -= take;
        }
        state = barrett(value);
    }
    return ~static_cast<u32>(state);
}

} // namespace maicord
#endif
