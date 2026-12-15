#pragma once

// SIMD vector types and intrinsics: the SSE through AVX ones MaiCord uses (C as
// well as C++: the MP3 decoder is C). Defined as clang's headers define them, so the
// generated code is the same: vector extensions and the compiler's builtins,
// usable in C++ constant expressions where clang's are. Every unit compiles
// for the baseline (Haswell without AVX2 and FMA), so they need no target
// attributes. The AES intrinsics also need the C++ build's -maes. Add what you use.
//
// Other processors (AArch64) get the same intrinsics with x86's results bit for bit: those clang defines on x86
// builtins are portable C++ on the vector extensions at the end of this file (and of simd_haswell.hpp), with a NEON
// table lookup for the byte shuffle, UABD and pairwise adds for the sums of absolute differences, and the AES and
// PMULL instructions of the arm64 baseline for the AES and carry-less ones. MAICORD_SIMD_X86 selects x86's
// definitions; tests/core/simd_portable_twin.cpp defines MAICORD_SIMD_PORTABLE to check the portable ones against
// them, and tests/core/simd_neon.cpp checks the NEON sums against x86's definition on the device.

#if defined(__x86_64__) && !defined(MAICORD_SIMD_PORTABLE)
#define MAICORD_SIMD_X86 1
#else
#define MAICORD_SIMD_X86 0
#endif

#if defined(MAICORD_SDK_INCLUDES)
#include <immintrin.h>
#include <wmmintrin.h>
#else

#if MAICORD_SIMD_X86 && !defined(__AVX__)
#error "maicord/sys/simd.hpp needs /arch:AVX"
#endif

typedef float __m128 __attribute__((__vector_size__(16), __aligned__(16)));
typedef float __m128_u __attribute__((__vector_size__(16), __aligned__(1)));
typedef double __m128d __attribute__((__vector_size__(16), __aligned__(16)));
typedef long long __m128i __attribute__((__vector_size__(16), __aligned__(16)));
typedef long long __m128i_u __attribute__((__vector_size__(16), __aligned__(1)));
typedef float __m256 __attribute__((__vector_size__(32), __aligned__(32)));
typedef float __m256_u __attribute__((__vector_size__(32), __aligned__(1)));

typedef float __v4sf __attribute__((__vector_size__(16)));
typedef long long __v2di __attribute__((__vector_size__(16)));
typedef unsigned long long __v2du __attribute__((__vector_size__(16)));
typedef int __v4si __attribute__((__vector_size__(16)));
typedef unsigned int __v4su __attribute__((__vector_size__(16)));
typedef short __v8hi __attribute__((__vector_size__(16)));
typedef unsigned short __v8hu __attribute__((__vector_size__(16)));
typedef char __v16qi __attribute__((__vector_size__(16)));
typedef signed char __v16qs __attribute__((__vector_size__(16)));
typedef unsigned char __v16qu __attribute__((__vector_size__(16)));
typedef float __v8sf __attribute__((__vector_size__(32)));
typedef unsigned int __v8su __attribute__((__vector_size__(32)));

// MAICORD_SIMD functions are constexpr in C++, which also folds constant
// operands where they initialize a constant; MAICORD_SIMD_RUNTIME ones (memory
// access and a few others) are not, matching clang's headers.
#if defined(__cplusplus)
#define MAICORD_SIMD_CONSTEXPR constexpr
#else
#define MAICORD_SIMD_CONSTEXPR
#endif
#define MAICORD_SIMD_RUNTIME(width)                                                                                    \
    static __inline__ __attribute__((__always_inline__, __nodebug__, __min_vector_width__(width)))
#define MAICORD_SIMD(width) MAICORD_SIMD_RUNTIME(width) MAICORD_SIMD_CONSTEXPR

#define _MM_SHUFFLE(z, y, x, w) (((z) << 6) | ((y) << 4) | ((x) << 2) | (w))

#if MAICORD_SIMD_X86
// Immediate operands: macros, as the builtins need constants.
#define _mm256_blend_ps(V1, V2, M)                                                                                     \
    ((__m256)__builtin_ia32_blendps256((__v8sf)(__m256)(V1), (__v8sf)(__m256)(V2), (int)(M)))
#define _mm256_permute2f128_ps(V1, V2, M)                                                                              \
    ((__m256)__builtin_ia32_vperm2f128_ps256((__v8sf)(__m256)(V1), (__v8sf)(__m256)(V2), (int)(M)))
#define _mm256_shuffle_ps(a, b, mask)                                                                                  \
    ((__m256)__builtin_ia32_shufps256((__v8sf)(__m256)(a), (__v8sf)(__m256)(b), (int)(mask)))
#define _mm_blend_epi16(a, b, m)                                                                                       \
    ((__m128i)__builtin_ia32_pblendw128((__v8hi)(__m128i)(a), (__v8hi)(__m128i)(b), (int)(m)))
#define _mm_clmulepi64_si128(a, b, i)                                                                                  \
    ((__m128i)__builtin_ia32_pclmulqdq128((__v2di)(__m128i)(a), (__v2di)(__m128i)(b), (char)(i)))
#define _mm_shuffle_epi32(a, i) ((__m128i)__builtin_ia32_pshufd((__v4si)(__m128i)(a), (int)(i)))
#define _mm_shufflelo_epi16(a, i) ((__m128i)__builtin_ia32_pshuflw((__v8hi)(__m128i)(a), (int)(i)))
#define _mm_shuffle_ps(a, b, m) ((__m128)__builtin_ia32_shufps((__v4sf)(__m128)(a), (__v4sf)(__m128)(b), (int)(m)))
#define _mm_slli_si128(a, i) ((__m128i)__builtin_ia32_pslldqi128_byteshift((__v16qi)(__m128i)(a), (int)(i)))
#define _mm_srli_si128(a, i) ((__m128i)__builtin_ia32_psrldqi128_byteshift((__v16qi)(__m128i)(a), (int)(i)))
#define _mm_aeskeygenassist_si128(a, i) ((__m128i)__builtin_ia32_aeskeygenassist128((__v2di)(__m128i)(a), (char)(i)))

MAICORD_SIMD_RUNTIME(128) __m128i _mm_aesenc_si128(__m128i __V, __m128i __R) {
    return (__m128i)__builtin_ia32_aesenc128((__v2di)__V, (__v2di)__R);
}
MAICORD_SIMD_RUNTIME(128) __m128i _mm_aesenclast_si128(__m128i __V, __m128i __R) {
    return (__m128i)__builtin_ia32_aesenclast128((__v2di)__V, (__v2di)__R);
}
#endif

MAICORD_SIMD(128) __m128i _mm_setzero_si128(void) { return __extension__(__m128i)(__v2di){0, 0}; }
MAICORD_SIMD(128) __m128 _mm_setzero_ps(void) { return __extension__(__m128){0.0f, 0.0f, 0.0f, 0.0f}; }
MAICORD_SIMD(128) __m128d _mm_setzero_pd(void) { return __extension__(__m128d){0.0, 0.0}; }
MAICORD_SIMD(128) __m128 _mm_set_ss(float __w) { return __extension__(__m128){__w, 0.0f, 0.0f, 0.0f}; }
MAICORD_SIMD(128) __m128d _mm_set_sd(double __w) { return __extension__(__m128d){__w, 0.0}; }
MAICORD_SIMD(128) __m128i _mm_set1_epi8(char __b) {
    return __extension__(__m128i)(__v16qi){__b, __b, __b, __b, __b, __b, __b, __b,
                                           __b, __b, __b, __b, __b, __b, __b, __b};
}
MAICORD_SIMD(128) __m128i _mm_set1_epi16(short __w) {
    return __extension__(__m128i)(__v8hi){__w, __w, __w, __w, __w, __w, __w, __w};
}
MAICORD_SIMD(128) __m128i _mm_set1_epi32(int __i) { return __extension__(__m128i)(__v4si){__i, __i, __i, __i}; }
MAICORD_SIMD(128) __m128i _mm_set_epi32(int __i3, int __i2, int __i1, int __i0) {
    return __extension__(__m128i)(__v4si){__i0, __i1, __i2, __i3};
}
MAICORD_SIMD(128) __m128i _mm_set_epi8(char __b15, char __b14, char __b13, char __b12, char __b11, char __b10,
                                       char __b9, char __b8, char __b7, char __b6, char __b5, char __b4, char __b3,
                                       char __b2, char __b1, char __b0) {
    return __extension__(__m128i)(__v16qi){__b0, __b1, __b2,  __b3,  __b4,  __b5,  __b6,  __b7,
                                           __b8, __b9, __b10, __b11, __b12, __b13, __b14, __b15};
}
MAICORD_SIMD(128) __m128i _mm_setr_epi8(char __b0, char __b1, char __b2, char __b3, char __b4, char __b5, char __b6,
                                        char __b7, char __b8, char __b9, char __b10, char __b11, char __b12,
                                        char __b13, char __b14, char __b15) {
    return _mm_set_epi8(__b15, __b14, __b13, __b12, __b11, __b10, __b9, __b8, __b7, __b6, __b5, __b4, __b3, __b2,
                        __b1, __b0);
}
MAICORD_SIMD(128) __m128i _mm_cvtsi32_si128(int __a) { return __extension__(__m128i)(__v4si){__a, 0, 0, 0}; }
MAICORD_SIMD(128) __m128i _mm_cvtsi64_si128(long long __a) { return __extension__(__m128i)(__v2di){__a, 0}; }

// Loads and stores: unaligned and may-alias, as through memcpy.
MAICORD_SIMD_RUNTIME(128) __m128i _mm_loadu_si128(__m128i_u const* __p) {
    struct __loadu_si128 { __m128i_u __v; } __attribute__((__packed__, __may_alias__));
    return ((const struct __loadu_si128*)__p)->__v;
}
MAICORD_SIMD_RUNTIME(128) __m128i _mm_loadl_epi64(__m128i_u const* __p) {
    struct __loadl_epi64 { long long __u; } __attribute__((__packed__, __may_alias__));
    return __extension__(__m128i){((const struct __loadl_epi64*)__p)->__u, 0};
}
MAICORD_SIMD_RUNTIME(128) __m128i _mm_loadu_si32(void const* __p) {
    struct __loadu_si32 { int __v; } __attribute__((__packed__, __may_alias__));
    return __extension__(__m128i)(__v4si){((const struct __loadu_si32*)__p)->__v, 0, 0, 0};
}
MAICORD_SIMD_RUNTIME(128) __m128 _mm_loadu_ps(const float* __p) {
    struct __loadu_ps { __m128_u __v; } __attribute__((__packed__, __may_alias__));
    return ((const struct __loadu_ps*)__p)->__v;
}
MAICORD_SIMD_RUNTIME(128) void _mm_storeu_si128(__m128i_u* __p, __m128i __a) {
    struct __storeu_si128 { __m128i_u __v; } __attribute__((__packed__, __may_alias__));
    ((struct __storeu_si128*)__p)->__v = __a;
}
MAICORD_SIMD_RUNTIME(128) void _mm_storel_epi64(__m128i_u* __p, __m128i __a) {
    struct __storel_epi64 { long long __u; } __attribute__((__packed__, __may_alias__));
    ((struct __storel_epi64*)__p)->__u = __a[0];
}
MAICORD_SIMD_RUNTIME(128) void _mm_storeu_si32(void* __p, __m128i __a) {
    struct __storeu_si32 { int __v; } __attribute__((__packed__, __may_alias__));
    ((struct __storeu_si32*)__p)->__v = ((__v4si)__a)[0];
}
MAICORD_SIMD_RUNTIME(128) void _mm_storeu_ps(float* __p, __m128 __a) {
    struct __storeu_ps { __m128_u __v; } __attribute__((__packed__, __may_alias__));
    ((struct __storeu_ps*)__p)->__v = __a;
}

MAICORD_SIMD(128) float _mm_cvtss_f32(__m128 __a) { return __a[0]; }
MAICORD_SIMD(128) double _mm_cvtsd_f64(__m128d __a) { return __a[0]; }
MAICORD_SIMD(128) int _mm_cvtsi128_si32(__m128i __a) { return ((__v4si)__a)[0]; }
MAICORD_SIMD(128) long long _mm_cvtsi128_si64(__m128i __a) { return __a[0]; }
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) int _mm_cvtss_si32(__m128 __a) { return __builtin_ia32_cvtss2si((__v4sf)__a); }
MAICORD_SIMD(128) int _mm_cvt_ss2si(__m128 __a) { return __builtin_ia32_cvtss2si((__v4sf)__a); }
#endif
MAICORD_SIMD(128) __m128 _mm_cvtepi32_ps(__m128i __a) { return (__m128)__builtin_convertvector((__v4si)__a, __v4sf); }
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_cvtps_epi32(__m128 __a) { return (__m128i)__builtin_ia32_cvtps2dq((__v4sf)__a); }
#endif
MAICORD_SIMD(128) __m128 _mm_castsi128_ps(__m128i __a) { return (__m128)__a; }
MAICORD_SIMD(128) __m128i _mm_cvtepi16_epi32(__m128i __v) {
    return (__m128i)__builtin_convertvector(__builtin_shufflevector((__v8hi)__v, (__v8hi)__v, 0, 1, 2, 3), __v4si);
}
MAICORD_SIMD(128) __m128i _mm_cvtepu8_epi16(__m128i __v) {
    return (__m128i)__builtin_convertvector(
        __builtin_shufflevector((__v16qu)__v, (__v16qu)__v, 0, 1, 2, 3, 4, 5, 6, 7), __v8hi);
}

MAICORD_SIMD(128) __m128 _mm_add_ss(__m128 __a, __m128 __b) { __a[0] += __b[0]; return __a; }
MAICORD_SIMD(128) __m128 _mm_sub_ss(__m128 __a, __m128 __b) { __a[0] -= __b[0]; return __a; }
MAICORD_SIMD(128) __m128 _mm_mul_ss(__m128 __a, __m128 __b) { __a[0] *= __b[0]; return __a; }
MAICORD_SIMD(128) __m128 _mm_div_ss(__m128 __a, __m128 __b) { __a[0] /= __b[0]; return __a; }
#if MAICORD_SIMD_X86
MAICORD_SIMD_RUNTIME(128) __m128 _mm_cmpeq_ss(__m128 __a, __m128 __b) {
    return (__m128)__builtin_ia32_cmpeqss((__v4sf)__a, (__v4sf)__b);
}
#endif
MAICORD_SIMD_RUNTIME(128) __m128d _mm_sqrt_sd(__m128d __a, __m128d __b) {
    return __extension__(__m128d){__builtin_elementwise_sqrt(__b[0]), __a[1]};
}
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128 _mm_min_ps(__m128 __a, __m128 __b) { return __builtin_ia32_minps((__v4sf)__a, (__v4sf)__b); }
MAICORD_SIMD(128) __m128 _mm_max_ps(__m128 __a, __m128 __b) { return __builtin_ia32_maxps((__v4sf)__a, (__v4sf)__b); }
#endif
MAICORD_SIMD(128) __m128 _mm_andnot_ps(__m128 __a, __m128 __b) { return (__m128)(~(__v4su)__a & (__v4su)__b); }
MAICORD_SIMD(128) __m128 _mm_xor_ps(__m128 __a, __m128 __b) { return (__m128)((__v4su)__a ^ (__v4su)__b); }

// Integer arithmetic (wrapping), logic and comparison.
MAICORD_SIMD(128) __m128i _mm_add_epi8(__m128i __a, __m128i __b) { return (__m128i)((__v16qu)__a + (__v16qu)__b); }
MAICORD_SIMD(128) __m128i _mm_add_epi16(__m128i __a, __m128i __b) { return (__m128i)((__v8hu)__a + (__v8hu)__b); }
MAICORD_SIMD(128) __m128i _mm_add_epi32(__m128i __a, __m128i __b) { return (__m128i)((__v4su)__a + (__v4su)__b); }
MAICORD_SIMD(128) __m128i _mm_sub_epi8(__m128i __a, __m128i __b) { return (__m128i)((__v16qu)__a - (__v16qu)__b); }
MAICORD_SIMD(128) __m128i _mm_sub_epi16(__m128i __a, __m128i __b) { return (__m128i)((__v8hu)__a - (__v8hu)__b); }
MAICORD_SIMD(128) __m128i _mm_sub_epi32(__m128i __a, __m128i __b) { return (__m128i)((__v4su)__a - (__v4su)__b); }
MAICORD_SIMD(128) __m128i _mm_adds_epu16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_elementwise_add_sat((__v8hu)__a, (__v8hu)__b);
}
MAICORD_SIMD(128) __m128i _mm_subs_epu16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_elementwise_sub_sat((__v8hu)__a, (__v8hu)__b);
}
MAICORD_SIMD(128) __m128i _mm_mullo_epi32(__m128i __a, __m128i __b) { return (__m128i)((__v4su)__a * (__v4su)__b); }
MAICORD_SIMD(128) __m128i _mm_adds_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_elementwise_add_sat((__v8hi)__a, (__v8hi)__b);
}
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_hadd_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_phaddd128((__v4si)__a, (__v4si)__b);
}
MAICORD_SIMD(128) __m128i _mm_mul_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pmuldq128((__v4si)__a, (__v4si)__b);
}
MAICORD_SIMD(128) __m128i _mm_mulhi_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pmulhw128((__v8hi)__a, (__v8hi)__b);
}
MAICORD_SIMD(128) __m128i _mm_madd_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pmaddwd128((__v8hi)__a, (__v8hi)__b);
}
MAICORD_SIMD(128) __m128i _mm_maddubs_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pmaddubsw128((__v16qi)__a, (__v16qi)__b);
}
MAICORD_SIMD(128) __m128i _mm_sad_epu8(__m128i __a, __m128i __b) {
    return __builtin_ia32_psadbw128((__v16qu)__a, (__v16qu)__b);
}
MAICORD_SIMD(128) __m128i _mm_avg_epu8(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pavgb128((__v16qu)__a, (__v16qu)__b);
}
#endif
MAICORD_SIMD(128) __m128i _mm_max_epu8(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_elementwise_max((__v16qu)__a, (__v16qu)__b);
}
MAICORD_SIMD(128) __m128i _mm_abs_epi16(__m128i __a) { return (__m128i)__builtin_elementwise_abs((__v8hi)__a); }
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_sign_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_psignd128((__v4si)__a, (__v4si)__b);
}
#endif
MAICORD_SIMD(128) __m128i _mm_and_si128(__m128i __a, __m128i __b) { return (__m128i)((__v2du)__a & (__v2du)__b); }
MAICORD_SIMD(128) __m128i _mm_or_si128(__m128i __a, __m128i __b) { return (__m128i)((__v2du)__a | (__v2du)__b); }
MAICORD_SIMD(128) __m128i _mm_xor_si128(__m128i __a, __m128i __b) { return (__m128i)((__v2du)__a ^ (__v2du)__b); }
MAICORD_SIMD(128) __m128i _mm_cmpeq_epi8(__m128i __a, __m128i __b) { return (__m128i)((__v16qi)__a == (__v16qi)__b); }
MAICORD_SIMD(128) __m128i _mm_cmpgt_epi8(__m128i __a, __m128i __b) { return (__m128i)((__v16qs)__a > (__v16qs)__b); }
MAICORD_SIMD(128) __m128i _mm_cmplt_epi8(__m128i __a, __m128i __b) { return (__m128i)((__v16qs)__b > (__v16qs)__a); }
MAICORD_SIMD(128) __m128i _mm_cmpgt_epi16(__m128i __a, __m128i __b) { return (__m128i)((__v8hi)__a > (__v8hi)__b); }
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_blendv_epi8(__m128i __a, __m128i __b, __m128i __m) {
    return (__m128i)__builtin_ia32_pblendvb128((__v16qi)__a, (__v16qi)__b, (__v16qi)__m);
}
MAICORD_SIMD(128) int _mm_movemask_epi8(__m128i __a) { return __builtin_ia32_pmovmskb128((__v16qi)__a); }
#endif

#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_slli_epi16(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_psllwi128((__v8hi)__a, __n);
}
MAICORD_SIMD(128) __m128i _mm_slli_epi32(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_pslldi128((__v4si)__a, __n);
}
MAICORD_SIMD(128) __m128i _mm_slli_epi64(__m128i __a, int __n) { return __builtin_ia32_psllqi128((__v2di)__a, __n); }
MAICORD_SIMD(128) __m128i _mm_srli_epi16(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_psrlwi128((__v8hi)__a, __n);
}
MAICORD_SIMD(128) __m128i _mm_srli_epi32(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_psrldi128((__v4si)__a, __n);
}
MAICORD_SIMD(128) __m128i _mm_srli_epi64(__m128i __a, int __n) { return __builtin_ia32_psrlqi128((__v2di)__a, __n); }
MAICORD_SIMD(128) __m128i _mm_srai_epi16(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_psrawi128((__v8hi)__a, __n);
}
MAICORD_SIMD(128) __m128i _mm_srai_epi32(__m128i __a, int __n) {
    return (__m128i)__builtin_ia32_psradi128((__v4si)__a, __n);
}
#endif

// Packing, shuffles and interleaving.
#if MAICORD_SIMD_X86
MAICORD_SIMD(128) __m128i _mm_packs_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_packssdw128((__v4si)__a, (__v4si)__b);
}
MAICORD_SIMD(128) __m128i _mm_packus_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_packuswb128((__v8hi)__a, (__v8hi)__b);
}
MAICORD_SIMD(128) __m128i _mm_packus_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_packusdw128((__v4si)__a, (__v4si)__b);
}
MAICORD_SIMD(128) __m128i _mm_shuffle_epi8(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_ia32_pshufb128((__v16qi)__a, (__v16qi)__b);
}
#endif
MAICORD_SIMD(128) __m128i _mm_unpacklo_epi8(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v16qi)__a, (__v16qi)__b, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6,
                                            22, 7, 23);
}
MAICORD_SIMD(128) __m128i _mm_unpackhi_epi8(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v16qi)__a, (__v16qi)__b, 8, 16 + 8, 9, 16 + 9, 10, 16 + 10, 11,
                                            16 + 11, 12, 16 + 12, 13, 16 + 13, 14, 16 + 14, 15, 16 + 15);
}
MAICORD_SIMD(128) __m128i _mm_unpacklo_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v8hi)__a, (__v8hi)__b, 0, 8, 1, 9, 2, 10, 3, 11);
}
MAICORD_SIMD(128) __m128i _mm_unpackhi_epi16(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v8hi)__a, (__v8hi)__b, 4, 12, 5, 13, 6, 14, 7, 15);
}
MAICORD_SIMD(128) __m128i _mm_unpacklo_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v4si)__a, (__v4si)__b, 0, 4, 1, 5);
}
MAICORD_SIMD(128) __m128i _mm_unpackhi_epi32(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v4si)__a, (__v4si)__b, 2, 6, 3, 7);
}
MAICORD_SIMD(128) __m128i _mm_unpacklo_epi64(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v2di)__a, (__v2di)__b, 0, 2);
}
MAICORD_SIMD(128) __m128i _mm_unpackhi_epi64(__m128i __a, __m128i __b) {
    return (__m128i)__builtin_shufflevector((__v2di)__a, (__v2di)__b, 1, 3);
}

// 256-bit single precision.
MAICORD_SIMD(256) __m256 _mm256_setzero_ps(void) {
    return __extension__(__m256){0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
}
MAICORD_SIMD(256) __m256 _mm256_set1_ps(float __w) {
    return __extension__(__m256){__w, __w, __w, __w, __w, __w, __w, __w};
}
MAICORD_SIMD_RUNTIME(256) __m256 _mm256_loadu_ps(float const* __p) {
    struct __loadu_ps { __m256_u __v; } __attribute__((__packed__, __may_alias__));
    return ((const struct __loadu_ps*)__p)->__v;
}
MAICORD_SIMD_RUNTIME(256) void _mm256_storeu_ps(float* __p, __m256 __a) {
    struct __storeu_ps { __m256_u __v; } __attribute__((__packed__, __may_alias__));
    ((struct __storeu_ps*)__p)->__v = __a;
}
MAICORD_SIMD(256) __m256 _mm256_add_ps(__m256 __a, __m256 __b) { return (__m256)((__v8sf)__a + (__v8sf)__b); }
MAICORD_SIMD(256) __m256 _mm256_sub_ps(__m256 __a, __m256 __b) { return (__m256)((__v8sf)__a - (__v8sf)__b); }
MAICORD_SIMD(256) __m256 _mm256_mul_ps(__m256 __a, __m256 __b) { return (__m256)((__v8sf)__a * (__v8sf)__b); }
MAICORD_SIMD(256) __m256 _mm256_xor_ps(__m256 __a, __m256 __b) { return (__m256)((__v8su)__a ^ (__v8su)__b); }
#if MAICORD_SIMD_X86
MAICORD_SIMD(256) __m256 _mm256_max_ps(__m256 __a, __m256 __b) {
    return (__m256)__builtin_ia32_maxps256((__v8sf)__a, (__v8sf)__b);
}
MAICORD_SIMD(256) __m256 _mm256_min_ps(__m256 __a, __m256 __b) {
    return (__m256)__builtin_ia32_minps256((__v8sf)__a, (__v8sf)__b);
}
MAICORD_SIMD(256) __m256 _mm256_blendv_ps(__m256 __a, __m256 __b, __m256 __c) {
    return (__m256)__builtin_ia32_blendvps256((__v8sf)__a, (__v8sf)__b, (__v8sf)__c);
}
#endif
MAICORD_SIMD(256) __m256 _mm256_unpacklo_ps(__m256 __a, __m256 __b) {
    return __builtin_shufflevector((__v8sf)__a, (__v8sf)__b, 0, 8, 0 + 1, 8 + 1, 4, 12, 4 + 1, 12 + 1);
}
MAICORD_SIMD(256) __m256 _mm256_unpackhi_ps(__m256 __a, __m256 __b) {
    return __builtin_shufflevector((__v8sf)__a, (__v8sf)__b, 2, 10, 2 + 1, 10 + 1, 6, 14, 6 + 1, 14 + 1);
}

#if !MAICORD_SIMD_X86
// The intrinsics above that clang builds on x86 builtins, in portable C++ with x86's results: saturation, shift
// counts past the lane width, NaN and out-of-range conversions, the operand order of min and max.
#if defined(__aarch64__)
#include "maicord/sys/neon.hpp"
#endif
typedef int __v8si __attribute__((__vector_size__(32)));
typedef short __v16hi __attribute__((__vector_size__(32)));
typedef unsigned short __v16hu __attribute__((__vector_size__(32)));
#define MAICORD_SIMD_SPLAT(type, value) ((type){0} + (value))

// Conversion with the default rounding (to nearest even); x86 gives INT_MIN for NaN and values out of range.
MAICORD_SIMD(128) int _mm_cvtss_si32(__m128 __a) {
    float __r = __builtin_elementwise_roundeven(__a[0]);
    return __r >= -0x1p31f && __r < 0x1p31f ? (int)__r : -2147483647 - 1;
}
MAICORD_SIMD(128) int _mm_cvt_ss2si(__m128 __a) { return _mm_cvtss_si32(__a); }
MAICORD_SIMD(128) __m128i _mm_cvtps_epi32(__m128 __a) {
    __v4sf __r = __builtin_elementwise_roundeven((__v4sf)__a);
    __v4si __in = (__r >= -0x1p31f) & (__r < 0x1p31f);
    __r = (__v4sf)(((__v4si)__r & __in) | ((__v4si)MAICORD_SIMD_SPLAT(__v4sf, -0x1p31f) & ~__in));
    return (__m128i)__builtin_convertvector(__r, __v4si);
}

MAICORD_SIMD_RUNTIME(128) __m128 _mm_cmpeq_ss(__m128 __a, __m128 __b) {
    __v4si __r = (__v4si)__a;
    __r[0] = -(__a[0] == __b[0]);
    return (__m128)__r;
}
// a < b ? a : b and a > b ? a : b: b when either is NaN or both are zero.
MAICORD_SIMD(128) __m128 _mm_min_ps(__m128 __a, __m128 __b) {
    __v4si __s = __a < __b;
    return (__m128)(((__v4si)__a & __s) | ((__v4si)__b & ~__s));
}
MAICORD_SIMD(128) __m128 _mm_max_ps(__m128 __a, __m128 __b) {
    __v4si __s = __a > __b;
    return (__m128)(((__v4si)__a & __s) | ((__v4si)__b & ~__s));
}

MAICORD_SIMD(128) __m128i _mm_hadd_epi32(__m128i __a, __m128i __b) {
    return (__m128i)(__builtin_shufflevector((__v4su)__a, (__v4su)__b, 0, 2, 4, 6) +
                     __builtin_shufflevector((__v4su)__a, (__v4su)__b, 1, 3, 5, 7));
}
MAICORD_SIMD(128) __m128i _mm_mul_epi32(__m128i __a, __m128i __b) {
    return (__m128i)(__builtin_convertvector(__builtin_shufflevector((__v4si)__a, (__v4si)__a, 0, 2), __v2di) *
                     __builtin_convertvector(__builtin_shufflevector((__v4si)__b, (__v4si)__b, 0, 2), __v2di));
}
MAICORD_SIMD(128) __m128i _mm_mulhi_epi16(__m128i __a, __m128i __b) {
    __v8si __p = __builtin_convertvector((__v8hi)__a, __v8si) * __builtin_convertvector((__v8hi)__b, __v8si);
    return (__m128i)__builtin_convertvector(__p >> 16, __v8hi);
}
MAICORD_SIMD(128) __m128i _mm_madd_epi16(__m128i __a, __m128i __b) {
    __v8su __p = (__v8su)(__builtin_convertvector((__v8hi)__a, __v8si) * __builtin_convertvector((__v8hi)__b, __v8si));
    return (__m128i)(__builtin_shufflevector(__p, __p, 0, 2, 4, 6) + __builtin_shufflevector(__p, __p, 1, 3, 5, 7));
}
MAICORD_SIMD(128) __m128i _mm_maddubs_epi16(__m128i __a, __m128i __b) {
    __v16hi __p = __builtin_convertvector((__v16qu)__a, __v16hi) * __builtin_convertvector((__v16qs)__b, __v16hi);
    return (__m128i)__builtin_elementwise_add_sat(__builtin_shufflevector(__p, __p, 0, 2, 4, 6, 8, 10, 12, 14),
                                                  __builtin_shufflevector(__p, __p, 1, 3, 5, 7, 9, 11, 13, 15));
}
MAICORD_SIMD_RUNTIME(128) __m128i _mm_sad_epu8(__m128i __a, __m128i __b) {
#if defined(__aarch64__)
    // UABD, then pairwise widening adds: the sums stay in the vector unit.
    return (__m128i)vpaddlq_u32(vpaddlq_u16(vpaddlq_u8(vabdq_u8((uint8x16_t)__a, (uint8x16_t)__b))));
#else
    __v16qu __d = __builtin_elementwise_max((__v16qu)__a, (__v16qu)__b) -
                  __builtin_elementwise_min((__v16qu)__a, (__v16qu)__b);
    __v16hu __w = __builtin_convertvector(__d, __v16hu);
    return (__m128i)(__v2du){__builtin_reduce_add(__builtin_shufflevector(__w, __w, 0, 1, 2, 3, 4, 5, 6, 7)),
                             __builtin_reduce_add(__builtin_shufflevector(__w, __w, 8, 9, 10, 11, 12, 13, 14, 15))};
#endif
}
MAICORD_SIMD(128) __m128i _mm_avg_epu8(__m128i __a, __m128i __b) {
    __v16hu __s = __builtin_convertvector((__v16qu)__a, __v16hu) + __builtin_convertvector((__v16qu)__b, __v16hu) + 1;
    return (__m128i)__builtin_convertvector(__s >> 1, __v16qu);
}
MAICORD_SIMD(128) __m128i _mm_sign_epi32(__m128i __a, __m128i __b) {
    __v4su __n = (__v4su)((__v4si)__b >> 31);
    return (__m128i)((((__v4su)__a ^ __n) - __n) & (__v4su)((__v4si)__b != 0));
}
MAICORD_SIMD(128) __m128i _mm_blendv_epi8(__m128i __a, __m128i __b, __m128i __m) {
    __v16qu __s = (__v16qu)((__v16qs)__m >> 7);
    return (__m128i)(((__v16qu)__a & ~__s) | ((__v16qu)__b & __s));
}
MAICORD_SIMD(128) int _mm_movemask_epi8(__m128i __a) {
    __v16qu __bits = (__v16qu)((__v16qs)__a >> 7) & (__v16qu){1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    return __builtin_reduce_add(__builtin_shufflevector(__bits, __bits, 0, 1, 2, 3, 4, 5, 6, 7)) |
           __builtin_reduce_add(__builtin_shufflevector(__bits, __bits, 8, 9, 10, 11, 12, 13, 14, 15)) << 8;
}

// A count past the lane width clears the lane (logical) or fills it with the sign (arithmetic).
MAICORD_SIMD(128) __m128i _mm_slli_epi16(__m128i __a, int __n) {
    return (unsigned)__n > 15 ? _mm_setzero_si128() : (__m128i)((__v8hu)__a << __n);
}
MAICORD_SIMD(128) __m128i _mm_slli_epi32(__m128i __a, int __n) {
    return (unsigned)__n > 31 ? _mm_setzero_si128() : (__m128i)((__v4su)__a << __n);
}
MAICORD_SIMD(128) __m128i _mm_slli_epi64(__m128i __a, int __n) {
    return (unsigned)__n > 63 ? _mm_setzero_si128() : (__m128i)((__v2du)__a << __n);
}
MAICORD_SIMD(128) __m128i _mm_srli_epi16(__m128i __a, int __n) {
    return (unsigned)__n > 15 ? _mm_setzero_si128() : (__m128i)((__v8hu)__a >> __n);
}
MAICORD_SIMD(128) __m128i _mm_srli_epi32(__m128i __a, int __n) {
    return (unsigned)__n > 31 ? _mm_setzero_si128() : (__m128i)((__v4su)__a >> __n);
}
MAICORD_SIMD(128) __m128i _mm_srli_epi64(__m128i __a, int __n) {
    return (unsigned)__n > 63 ? _mm_setzero_si128() : (__m128i)((__v2du)__a >> __n);
}
MAICORD_SIMD(128) __m128i _mm_srai_epi16(__m128i __a, int __n) {
    return (__m128i)((__v8hi)__a >> ((unsigned)__n > 15 ? 15 : __n));
}
MAICORD_SIMD(128) __m128i _mm_srai_epi32(__m128i __a, int __n) {
    return (__m128i)((__v4si)__a >> ((unsigned)__n > 31 ? 31 : __n));
}

// Narrowing with saturation: a's lanes, then b's.
MAICORD_SIMD(128) __m128i _mm_packs_epi32(__m128i __a, __m128i __b) {
    __v8si __v = __builtin_shufflevector((__v4si)__a, (__v4si)__b, 0, 1, 2, 3, 4, 5, 6, 7);
    __v = __builtin_elementwise_min(__builtin_elementwise_max(__v, MAICORD_SIMD_SPLAT(__v8si, -32768)),
                                    MAICORD_SIMD_SPLAT(__v8si, 32767));
    return (__m128i)__builtin_convertvector(__v, __v8hi);
}
MAICORD_SIMD(128) __m128i _mm_packus_epi16(__m128i __a, __m128i __b) {
    __v16hi __v = __builtin_shufflevector((__v8hi)__a, (__v8hi)__b, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __v = __builtin_elementwise_min(__builtin_elementwise_max(__v, MAICORD_SIMD_SPLAT(__v16hi, 0)),
                                    MAICORD_SIMD_SPLAT(__v16hi, 255));
    return (__m128i)__builtin_convertvector(__v, __v16qu);
}
MAICORD_SIMD(128) __m128i _mm_packus_epi32(__m128i __a, __m128i __b) {
    __v8si __v = __builtin_shufflevector((__v4si)__a, (__v4si)__b, 0, 1, 2, 3, 4, 5, 6, 7);
    __v = __builtin_elementwise_min(__builtin_elementwise_max(__v, MAICORD_SIMD_SPLAT(__v8si, 0)),
                                    MAICORD_SIMD_SPLAT(__v8si, 65535));
    return (__m128i)__builtin_convertvector(__v, __v8hu);
}
// Byte i is a[b[i] & 15], or 0 where b[i] has its top bit set.
MAICORD_SIMD_RUNTIME(128) __m128i _mm_shuffle_epi8(__m128i __a, __m128i __b) {
#if defined(__aarch64__)
    // TBL gives 0 for an index past the table's 16 bytes.
    return (__m128i)vqtbl1q_u8((uint8x16_t)__a, (uint8x16_t)((__v16qu)__b & 0x8f));
#else
    __v16qs __r = {0};
    for (int __k = 0; __k < 16; ++__k)
        __r[__k] = ((__v16qs)__b)[__k] < 0 ? 0 : ((__v16qs)__a)[((__v16qs)__b)[__k] & 15];
    return (__m128i)__r;
#endif
}

// The immediate operands: constant after inlining.
MAICORD_SIMD(128) __m128i _mm_blend_epi16(__m128i __a, __m128i __b, int __m) {
    return _mm_blendv_epi8(__a, __b, (__m128i)(((__v8hi){1, 2, 4, 8, 16, 32, 64, 128} & (short)__m) != 0));
}
MAICORD_SIMD(128) __m128i _mm_shuffle_epi32(__m128i __a, int __i) {
    __v4si __s = (__v4si)__a;
    return (__m128i)(__v4si){__s[__i & 3], __s[__i >> 2 & 3], __s[__i >> 4 & 3], __s[__i >> 6 & 3]};
}
MAICORD_SIMD(128) __m128i _mm_shufflelo_epi16(__m128i __a, int __i) {
    __v8hi __s = (__v8hi)__a;
    return (__m128i)(__v8hi){__s[__i & 3], __s[__i >> 2 & 3], __s[__i >> 4 & 3], __s[__i >> 6 & 3],
                             __s[4],       __s[5],            __s[6],            __s[7]};
}
MAICORD_SIMD(128) __m128 _mm_shuffle_ps(__m128 __a, __m128 __b, int __m) {
    return __extension__(__m128){__a[__m & 3], __a[__m >> 2 & 3], __b[__m >> 4 & 3], __b[__m >> 6 & 3]};
}
// Whole-register byte shifts; a count past 15 clears it.
MAICORD_SIMD(128) __m128i _mm_slli_si128(__m128i __a, int __i) {
    __v16qu __r = {0};
    for (int __k = __i; __k < 16; ++__k) __r[__k] = ((__v16qu)__a)[__k - __i];
    return (__m128i)__r;
}
MAICORD_SIMD(128) __m128i _mm_srli_si128(__m128i __a, int __i) {
    __v16qu __r = {0};
    for (int __k = 0; __k + __i < 16; ++__k) __r[__k] = ((__v16qu)__a)[__k + __i];
    return (__m128i)__r;
}
// Carryless product of a's quadword (bit 0 of i) and b's (bit 4): PMULL on AArch64; elsewhere branch-free in the
// operands.
MAICORD_SIMD(128) __m128i _mm_clmulepi64_si128(__m128i __a, __m128i __b, int __i) {
#if defined(__aarch64__)
    return __builtin_bit_cast(__m128i, vmull_p64((poly64_t)__a[__i & 1], (poly64_t)__b[__i >> 4 & 1]));
#else
    unsigned long long __x = (unsigned long long)__a[__i & 1], __y = (unsigned long long)__b[__i >> 4 & 1];
    unsigned long long __low = __x & (0 - (__y & 1)), __high = 0;
    for (int __k = 1; __k < 64; ++__k) {
        unsigned long long __m = 0 - (__y >> __k & 1);
        __low ^= __x << __k & __m;
        __high ^= __x >> (64 - __k) & __m;
    }
    return (__m128i)(__v2du){__low, __high};
#endif
}

// AES (FIPS 197) on x86's state layout: column-major bytes. AArch64 has the instructions: AESE is AddRoundKey,
// ShiftRows and SubBytes, AESMC is MixColumns. The generic lookup serves the check against x86 only.
#if !defined(__aarch64__)
static const unsigned char __maicord_aes_sbox[256] = {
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
#endif
MAICORD_SIMD_RUNTIME(128) __v16qu __maicord_aes_sub_bytes(__v16qu __x) {
#if defined(__aarch64__)
    // AESE with a zero key after the inverse ShiftRows.
    __x = __builtin_shufflevector(__x, __x, 0, 13, 10, 7, 4, 1, 14, 11, 8, 5, 2, 15, 12, 9, 6, 3);
    return (__v16qu)vaeseq_u8((uint8x16_t)__x, (uint8x16_t)(__v16qu){0});
#else
    for (int __k = 0; __k < 16; ++__k) __x[__k] = __maicord_aes_sbox[__x[__k]];
    return __x;
#endif
}
// ShiftRows and SubBytes, then the round key.
MAICORD_SIMD_RUNTIME(128) __m128i _mm_aesenclast_si128(__m128i __V, __m128i __R) {
    __v16qu __s = (__v16qu)__V;
    __s = __maicord_aes_sub_bytes(__builtin_shufflevector(__s, __s, 0, 5, 10, 15, 4, 9, 14, 3, 8, 13, 2, 7, 12, 1, 6, 11));
    return (__m128i)__s ^ __R;
}
// MixColumns between them: byte j of a column becomes 2(a[j] ^ a[j+1]) ^ a[j+1] ^ a[j+2] ^ a[j+3].
MAICORD_SIMD_RUNTIME(128) __m128i _mm_aesenc_si128(__m128i __V, __m128i __R) {
    __v16qu __s = (__v16qu)_mm_aesenclast_si128(__V, _mm_setzero_si128());
#if defined(__aarch64__)
    return (__m128i)vaesmcq_u8((uint8x16_t)__s) ^ __R;
#else
    __v16qu __r1 = __builtin_shufflevector(__s, __s, 1, 2, 3, 0, 5, 6, 7, 4, 9, 10, 11, 8, 13, 14, 15, 12);
    __v16qu __r2 = __builtin_shufflevector(__s, __s, 2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
    __v16qu __r3 = __builtin_shufflevector(__s, __s, 3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14);
    __v16qu __t = __s ^ __r1;
    __t = (__t << 1) ^ ((__v16qu)((__v16qs)__t >> 7) & 0x1b);
    return (__m128i)(__t ^ __r1 ^ __r2 ^ __r3) ^ __R;
#endif
}
// SubWord and RotWord of dwords 1 and 3, the round constant into the rotated ones.
MAICORD_SIMD_RUNTIME(128) __m128i _mm_aeskeygenassist_si128(__m128i __a, int __i) {
    __v16qu __s = __maicord_aes_sub_bytes((__v16qu)__a);
    __v4su __r = (__v4su)__builtin_shufflevector(__s, __s, 4, 5, 6, 7, 5, 6, 7, 4, 12, 13, 14, 15, 13, 14, 15, 12);
    return (__m128i)(__r ^ (__v4su){0, (unsigned char)__i, 0, (unsigned char)__i});
}

// 256-bit single precision.
MAICORD_SIMD(256) __m256 _mm256_max_ps(__m256 __a, __m256 __b) {
    __v8si __s = __a > __b;
    return (__m256)(((__v8si)__a & __s) | ((__v8si)__b & ~__s));
}
MAICORD_SIMD(256) __m256 _mm256_min_ps(__m256 __a, __m256 __b) {
    __v8si __s = __a < __b;
    return (__m256)(((__v8si)__a & __s) | ((__v8si)__b & ~__s));
}
// b's lanes where c's sign bit is set.
MAICORD_SIMD(256) __m256 _mm256_blendv_ps(__m256 __a, __m256 __b, __m256 __c) {
    __v8si __s = (__v8si)__c >> 31;
    return (__m256)(((__v8si)__a & ~__s) | ((__v8si)__b & __s));
}
MAICORD_SIMD(256) __m256 _mm256_blend_ps(__m256 __a, __m256 __b, int __m) {
    return _mm256_blendv_ps(__a, __b, (__m256)(((__v8si){1, 2, 4, 8, 16, 32, 64, 128} & __m) != 0));
}
MAICORD_SIMD(256) __m256 _mm256_shuffle_ps(__m256 __a, __m256 __b, int __m) {
    return __extension__(__m256){__a[__m & 3],       __a[__m >> 2 & 3],       __b[__m >> 4 & 3],
                                 __b[__m >> 6 & 3],  __a[4 + (__m & 3)],      __a[4 + (__m >> 2 & 3)],
                                 __b[4 + (__m >> 4 & 3)], __b[4 + (__m >> 6 & 3)]};
}
// Each 128-bit half: bits 0-1 (4-5) select a half of a or b, bit 3 (7) clears it.
MAICORD_SIMD(256) __m128 __maicord_half_ps(__m256 __a, __m256 __b, int __m) {
    __m256 __s = __m & 2 ? __b : __a;
    __m128 __h = __m & 1 ? __builtin_shufflevector(__s, __s, 4, 5, 6, 7) : __builtin_shufflevector(__s, __s, 0, 1, 2, 3);
    return __m & 8 ? _mm_setzero_ps() : __h;
}
MAICORD_SIMD(256) __m256 _mm256_permute2f128_ps(__m256 __a, __m256 __b, int __m) {
    return __builtin_shufflevector(__maicord_half_ps(__a, __b, __m), __maicord_half_ps(__a, __b, __m >> 4), 0, 1, 2, 3,
                                   4, 5, 6, 7);
}
#endif

#undef MAICORD_SIMD
#undef MAICORD_SIMD_RUNTIME
#undef MAICORD_SIMD_CONSTEXPR

#endif
