// Each intrinsic that maicord/sys/simd.hpp and simd_haswell.hpp define in portable C++ on other processors, once per
// immediate operand worth checking. Included twice (simd_portable.cpp, simd_portable_twin.cpp): with x86's
// definitions and with the portable ones. The case label is the line, so both units number the operations alike.

#include "maicord/sys/simd_haswell.hpp"

namespace maicord {
namespace SIMD_OPERATIONS {

inline void store(unsigned char* out, __m128i value) noexcept { _mm_storeu_si128(reinterpret_cast<__m128i_u*>(out), value); }
inline void store(unsigned char* out, __m128 value) noexcept { _mm_storeu_ps(reinterpret_cast<float*>(out), value); }
__attribute__((__target__("avx2"))) inline void store(unsigned char* out, __m256i value) noexcept {
    _mm256_storeu_si256(reinterpret_cast<__m256i_u*>(out), value);
}
__attribute__((__target__("avx"))) inline void store(unsigned char* out, __m256 value) noexcept {
    _mm256_storeu_ps(reinterpret_cast<float*>(out), value);
}
inline void store(unsigned char* out, unsigned value) noexcept { __builtin_memcpy(out, &value, sizeof value); }
inline void store(unsigned char* out, int value) noexcept { __builtin_memcpy(out, &value, sizeof value); }

// `in` holds three 32-byte operands; the last byte is also the shift count. False past the last operation.
__attribute__((__target__("avx2,fma"))) bool run(unsigned op, const unsigned char* in, unsigned char* out) noexcept {
    const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i_u*>(in));
    const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i_u*>(in + 32));
    const __m128i c = _mm_loadu_si128(reinterpret_cast<const __m128i_u*>(in + 64));
    const __m128 fa = _mm_castsi128_ps(a), fb = _mm_castsi128_ps(b), fc = _mm_castsi128_ps(c);
    const __m256i A = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(in));
    const __m256i B = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(in + 32));
    const __m256i C = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(in + 64));
    const __m256 FA = _mm256_loadu_ps(reinterpret_cast<const float*>(in));
    const __m256 FB = _mm256_loadu_ps(reinterpret_cast<const float*>(in + 32));
    const __m256 FC = _mm256_loadu_ps(reinterpret_cast<const float*>(in + 64));
    const int n = static_cast<signed char>(in[95]);
    unsigned word;
    __builtin_memcpy(&word, in, sizeof word);
    switch (op) {
#define OP(expression)                                                                                                 \
    case __LINE__: store(out, expression); return true;
    OP(_mm_cvtss_si32(fa))
    OP(_mm_cvt_ss2si(fb))
    OP(_mm_cvtps_epi32(fa))
    OP(_mm_cmpeq_ss(fa, fb))
    OP(_mm_cmpeq_ss(fa, fa))
    OP(_mm_min_ps(fa, fb))
    OP(_mm_max_ps(fa, fb))
    OP(_mm_hadd_epi32(a, b))
    OP(_mm_mul_epi32(a, b))
    OP(_mm_mulhi_epi16(a, b))
    OP(_mm_madd_epi16(a, b))
    OP(_mm_maddubs_epi16(a, b))
    OP(_mm_sad_epu8(a, b))
    OP(_mm_avg_epu8(a, b))
    OP(_mm_sign_epi32(a, b))
    OP(_mm_blendv_epi8(a, b, c))
    OP(_mm_movemask_epi8(a))
    OP(_mm_slli_epi16(a, n))
    OP(_mm_slli_epi32(a, n))
    OP(_mm_slli_epi64(a, n))
    OP(_mm_srli_epi16(a, n))
    OP(_mm_srli_epi32(a, n))
    OP(_mm_srli_epi64(a, n))
    OP(_mm_srai_epi16(a, n))
    OP(_mm_srai_epi32(a, n))
    OP(_mm_packs_epi32(a, b))
    OP(_mm_packus_epi16(a, b))
    OP(_mm_packus_epi32(a, b))
    OP(_mm_shuffle_epi8(a, b))
    OP(_mm_blend_epi16(a, b, 0x00))
    OP(_mm_blend_epi16(a, b, 0xA5))
    OP(_mm_blend_epi16(a, b, 0xFF))
    OP(_mm_shuffle_epi32(a, 0x1B))
    OP(_mm_shuffle_epi32(a, 0x4E))
    OP(_mm_shuffle_epi32(a, 0xE4))
    OP(_mm_shuffle_epi32(a, 0x00))
    OP(_mm_shufflelo_epi16(a, 0x1B))
    OP(_mm_shufflelo_epi16(a, 0xB1))
    OP(_mm_shuffle_ps(fa, fb, 0x44))
    OP(_mm_shuffle_ps(fa, fb, 0xEE))
    OP(_mm_shuffle_ps(fa, fb, 0x1B))
    OP(_mm_slli_si128(a, 0))
    OP(_mm_slli_si128(a, 1))
    OP(_mm_slli_si128(a, 4))
    OP(_mm_slli_si128(a, 8))
    OP(_mm_slli_si128(a, 15))
    OP(_mm_slli_si128(a, 16))
    OP(_mm_srli_si128(a, 0))
    OP(_mm_srli_si128(a, 1))
    OP(_mm_srli_si128(a, 4))
    OP(_mm_srli_si128(a, 8))
    OP(_mm_srli_si128(a, 15))
    OP(_mm_srli_si128(a, 16))
    OP(_mm_clmulepi64_si128(a, b, 0x00))
    OP(_mm_clmulepi64_si128(a, b, 0x01))
    OP(_mm_clmulepi64_si128(a, b, 0x10))
    OP(_mm_clmulepi64_si128(a, b, 0x11))
    OP(_mm_aesenc_si128(a, b))
    OP(_mm_aesenclast_si128(a, b))
    OP(_mm_aeskeygenassist_si128(a, 0x01))
    OP(_mm_aeskeygenassist_si128(a, 0x1B))
    OP(_mm_aeskeygenassist_si128(a, 0x80))
    OP(_mm256_max_ps(FA, FB))
    OP(_mm256_min_ps(FA, FB))
    OP(_mm256_blendv_ps(FA, FB, FC))
    OP(_mm256_blend_ps(FA, FB, 0x00))
    OP(_mm256_blend_ps(FA, FB, 0x5A))
    OP(_mm256_blend_ps(FA, FB, 0xFF))
    OP(_mm256_shuffle_ps(FA, FB, 0x44))
    OP(_mm256_shuffle_ps(FA, FB, 0xEE))
    OP(_mm256_shuffle_ps(FA, FB, 0x1B))
    OP(_mm256_permute2f128_ps(FA, FB, 0x20))
    OP(_mm256_permute2f128_ps(FA, FB, 0x31))
    OP(_mm256_permute2f128_ps(FA, FB, 0x13))
    OP(_mm256_permute2f128_ps(FA, FB, 0x08))
    OP(_mm256_permute2f128_ps(FA, FB, 0x82))
    OP(_mm256_testz_si256(A, B))
    OP(_mm256_testz_si256(A, _mm256_andnot_si256(A, B)))
    OP(_mm256_mul_epi32(A, B))
    OP(_mm256_permutevar8x32_epi32(A, B))
    OP(_mm256_mulhi_epu16(A, B))
    OP(_mm256_madd_epi16(A, B))
    OP(_mm256_sad_epu8(A, B))
    OP(_mm256_sign_epi16(A, B))
    OP(_mm256_sign_epi32(A, B))
    OP(_mm256_packs_epi32(A, B))
    OP(_mm256_packus_epi16(A, B))
    OP(_mm256_avg_epu8(A, B))
    OP(_mm256_maddubs_epi16(A, B))
    OP(_mm256_shuffle_epi8(A, B))
    OP(_mm256_blendv_epi8(A, B, C))
    OP(_mm256_movemask_epi8(A))
    OP(_mm256_slli_epi16(A, n))
    OP(_mm256_slli_epi32(A, n))
    OP(_mm256_srli_epi16(A, n))
    OP(_mm256_srli_epi32(A, n))
    OP(_mm256_srli_epi64(A, n))
    OP(_mm256_srai_epi16(A, n))
    OP(_mm256_srai_epi32(A, n))
    OP(_mm256_cvttps_epi32(FA))
    OP(_mm256_cvtps_epi32(FA))
    OP(_mm256_permute4x64_epi64(A, 0x4E))
    OP(_mm256_permute4x64_epi64(A, 0xD8))
    OP(_mm256_permute4x64_epi64(A, 0x1B))
    OP(_mm256_shuffle_epi32(A, 0x1B))
    OP(_mm256_shuffle_epi32(A, 0x93))
    OP(_mm256_permute2x128_si256(A, B, 0x20))
    OP(_mm256_permute2x128_si256(A, B, 0x31))
    OP(_mm256_permute2x128_si256(A, B, 0x03))
    OP(_mm256_permute2x128_si256(A, B, 0x8A))
    OP(_lzcnt_u32(word))
    OP(_lzcnt_u32(word >> (in[95] & 31)))
    OP(_mm_fmadd_ps(fa, fb, fc))
    OP(_mm_fmadd_ss(fa, fb, fc))
    OP(_mm256_fmadd_ps(FA, FB, FC))
#undef OP
    default: return false;
    }
}

} // namespace SIMD_OPERATIONS
} // namespace maicord
