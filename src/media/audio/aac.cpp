// AAC decoder: see include/maicord/media/audio/aac.hpp. The frame is read in the order of ISO/IEC 14496-3 4.4:
// elements (SCE, CPE, DSE, FIL, END), each channel as global gain, section data, scalefactors, pulse data, TNS data and
// Huffman-coded spectral data, and the SBR data of a fill element (aac_sbr.cpp); then inverse quantization with noise
// substitution, M/S, intensity stereo, TNS, the IMDCT with window selection and overlap-add, and SBR and PS. The
// numbers (codebooks, band layouts, TNS band limits) are in aac_tables.inc (the tables of ISO/IEC 14496-3, checked in).
// Nothing in the decoder state changes before the whole frame has parsed: the parse writes only the frame's own data,
// and the signal processing after it cannot fail.
#include "aac_internal.hpp"

namespace maicord::aac {
namespace {

#include "aac_tables.inc"

enum Window : u8 { kOnlyLong = 0, kLongStart = 1, kEightShort = 2, kLongStop = 3 };
enum Book : u8 { kZeroBook = 0, kReservedBook = 12, kNoiseBook = 13, kIntensityOutOfPhase = 14, kIntensityInPhase = 15 };
enum Element : u32 { kSingle = 0, kPair = 1, kData = 4, kFill = 6, kEnd = 7 };
constexpr u32 kScalefactorBook = 11; // the index of the scalefactor book beside the eleven spectral ones

constexpr u32 kSampleRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                  22050, 16000, 12000, 11025, 8000,  7350};

// I0(x) by its power series.
double bessel_i0(double x) noexcept {
    double term = 1.0, sum = 1.0;
    for (u32 k = 1; k < 60; ++k)
        sum += term *= x * x * 0.25 / (static_cast<double>(k) * k);
    return sum;
}

} // namespace

// ---- Mathematics without a library: the tables are built once per decoder, in double precision -------------------

// By their power series, after the whole turns are taken off: within half a turn 14 terms reach double precision.
__attribute__((minsize)) void cos_sin(double angle, double* cosine, double* sine) noexcept {
    const double turns = angle / (2.0 * kPi);
    const double x = angle - 2.0 * kPi * static_cast<double>(static_cast<i64>(turns + (turns >= 0 ? 0.5 : -0.5)));
    double c = 1.0, s = x, term_c = 1.0, term_s = x;
    for (u32 k = 1; k <= 14; ++k) {
        c += term_c *= -x * x / ((2.0 * k - 1.0) * (2.0 * k));
        s += term_s *= -x * x / ((2.0 * k) * (2.0 * k + 1.0));
    }
    *cosine = c, *sine = s;
}

float power_quarters(i32 quarters) noexcept {
    static constexpr float fraction[4] = {1.0f, 1.18920711500272f, 1.41421356237310f, 1.68179283050743f};
    i32 whole = quarters >> 2;
    whole = whole < -126 ? -126 : whole > 126 ? 126 : whole;
    return __builtin_bit_cast(float, static_cast<u32>(whole + 127) << 23) * fraction[quarters & 3];
}

// q^(4/3) as q times its cube root: Newton from a seed that divides the distance of q's bits from those of 1.0 by
// three (the bit pattern read as a logarithm). Four steps give the float of the exact cube root. For the table of
// the small values, and for larger escapes and pulses (rare).
__declspec(noinline) __attribute__((minsize)) float power43(u32 q) noexcept {
    constexpr u64 one = 0x3ff0000000000000ull;
    const double x = q;
    double cube_root = __builtin_bit_cast(double, one + (__builtin_bit_cast(u64, x) - one) / 3);
    for (u32 i = 0; i < 4; ++i)
        cube_root = (2 * cube_root + x / (cube_root * cube_root)) / 3;
    return q ? static_cast<float>(x * cube_root) : 0.0f;
}

// ---- The transform ------------------------------------------------------------------------------------------------

namespace {

template <typename V> __forceinline V load(const float* from) noexcept {
    V value;
    __builtin_memcpy(&value, from, sizeof(V));
    return value;
}
template <typename V> __forceinline void store(float* to, V value) noexcept {
    __builtin_memcpy(to, &value, sizeof(V));
}
MAICORD_HASWELL_FMA __forceinline F4 multiply_add(F4 a, F4 b, F4 c) noexcept {
    return _mm_fmadd_ps(a, b, c);
}
MAICORD_HASWELL_FMA __forceinline F8 multiply_add(F8 a, F8 b, F8 c) noexcept {
    return _mm256_fmadd_ps(a, b, c);
}
template <typename V> struct Complex {
    V re, im;
};
// The values at re / im times the factors at wr / wi.
template <typename V>
MAICORD_HASWELL_FMA __forceinline Complex<V> rotate(const float* re, const float* im, const float* wr,
                                                    const float* wi) noexcept {
    const V a = load<V>(re), b = load<V>(im), c = load<V>(wr), s = load<V>(wi);
    return {multiply_add(a, c, -(b * s)), multiply_add(a, s, b * c)};
}

// A radix-4 pass: in each block of 4 m points, the transforms of m points at s m (s < 4), rotated by the twiddles w
// of s, combine into one transform of 4 m points. Not inlined: one copy serves the passes over 16 and 64 points.
template <typename V>
__declspec(noinline) MAICORD_HASWELL_FMA __attribute__((sysv_abi)) void radix4(float* re, float* im, u32 points, u32 m,
                                                                               const float* w) noexcept {
#pragma clang fp contract(off)
    for (u32 p = 0; p < points; p += 4 * m)
        for (u32 j = 0; j < m; j += sizeof(V) / sizeof(float)) {
            float* const r = re + p + j;
            float* const i = im + p + j;
            const V a_re = load<V>(r), a_im = load<V>(i);
            const Complex<V> b = rotate<V>(r + m, i + m, w + j, w + m + j);
            const Complex<V> c = rotate<V>(r + 2 * m, i + 2 * m, w + 2 * m + j, w + 3 * m + j);
            const Complex<V> e = rotate<V>(r + 3 * m, i + 3 * m, w + 4 * m + j, w + 5 * m + j);
            const V ac_re = a_re + c.re, ac_im = a_im + c.im, ca_re = a_re - c.re, ca_im = a_im - c.im;
            const V be_re = b.re + e.re, be_im = b.im + e.im, eb_re = b.re - e.re, eb_im = b.im - e.im;
            store<V>(r, ac_re + be_re);
            store<V>(i, ac_im + be_im);
            store<V>(r + m, ca_re + eb_im);
            store<V>(i + m, ca_im - eb_re);
            store<V>(r + 2 * m, ac_re - be_re);
            store<V>(i + 2 * m, ac_im - be_im);
            store<V>(r + 3 * m, ca_re - eb_im);
            store<V>(i + 3 * m, ca_im + eb_re);
        }
}

// The last radix-2 pass of 32 and 512 points: the halves combine with the twiddles w.
MAICORD_HASWELL_FMA __attribute__((sysv_abi)) void radix2(float* re, float* im, u32 half, const float* wr,
                                                          const float* wi) noexcept {
#pragma clang fp contract(off)
    for (u32 j = 0; j < half; j += 8) {
        const Complex<F8> b = rotate<F8>(re + half + j, im + half + j, wr + j, wi + j);
        const F8 a_re = load8(re + j), a_im = load8(im + j);
        store8(re + j, a_re + b.re);
        store8(im + j, a_im + b.im);
        store8(re + half + j, a_re - b.re);
        store8(im + half + j, a_im - b.im);
    }
}

// The first pass reads points q + k quarter (k < 4) and writes their four outputs to the block of four whose index is
// q's digits reversed: the radices of the later passes, from the last, are (2, 4) for 32 points, (4, 4) for 64 and
// (2, 4, 4, 4) for 512. For q = 8 a + lane, that block is kFirstBlocks[lane] plus 0 (32 points), 2 a (64 points) or
// 4 (a % 4) + a / 4 (512 points).
constexpr u8 kFirstBlocks[3][8]{{0, 4, 1, 5, 2, 6, 3, 7}, {0, 4, 8, 12, 1, 5, 9, 13}, {0, 64, 16, 80, 32, 96, 48, 112}};

} // namespace

MAICORD_HASWELL_FMA __attribute__((sysv_abi)) void dct4(Transform& t, const float* in, float* out, u32 size) noexcept {
#pragma clang fp contract(off)
    const u32 points = size / 2, quarter = points / 4, kind = size == kLines ? 2 : size == kShortLines;
    const float* const pre_re = t.rotations + (kind == 2 ? 0 : kind == 1 ? 2 * kLines : 2 * (kLines + kShortLines));
    const float* const pre_im = pre_re + points;
    const float* const post_re = pre_im + points;
    const float* const post_im = post_re + points;
    float* const re = t.fft_re;
    float* const im = t.fft_im;
    // Lines 2 i and size - 1 - 2 i, rotated, are complex point i.
    for (u32 q = 0; q < quarter; q += 8) {
        Complex<F8> z[4];
        for (u32 k = 0; k < 4; ++k) {
            const u32 i = q + k * quarter;
            const F8 x = forward(in + 2 * i), y = backward(in + size - 1 - 2 * i);
            const F8 c = load8(pre_re + i), s = load8(pre_im + i);
            z[k] = {multiply_add(x, c, -(y * s)), multiply_add(x, s, y * c)};
        }
        const F8 sum02_re = z[0].re + z[2].re, sum02_im = z[0].im + z[2].im, sum13_re = z[1].re + z[3].re,
                 sum13_im = z[1].im + z[3].im;
        const F8 dif02_re = z[0].re - z[2].re, dif02_im = z[0].im - z[2].im, dif13_re = z[1].re - z[3].re,
                 dif13_im = z[1].im - z[3].im;
        const F8 parts[2][4]{{sum02_re + sum13_re, dif02_re + dif13_im, sum02_re - sum13_re, dif02_re - dif13_im},
                             {sum02_im + sum13_im, dif02_im - dif13_re, sum02_im - sum13_im, dif02_im + dif13_re}};
        const u32 a = q / 8, base = 4 * (kind == 2 ? 4 * (a & 3) + a / 4 : 2 * a);
        float* const block[2]{re + base, im + base};
        for (u32 part = 0; part < 2; ++part) {
            const F8* const o = parts[part];
            // Transpose: lanes k and k + 4 of the four outputs become two rows of four.
            const F8 t0 = __builtin_shufflevector(o[0], o[1], 0, 8, 1, 9, 4, 12, 5, 13);
            const F8 t1 = __builtin_shufflevector(o[0], o[1], 2, 10, 3, 11, 6, 14, 7, 15);
            const F8 t2 = __builtin_shufflevector(o[2], o[3], 0, 8, 1, 9, 4, 12, 5, 13);
            const F8 t3 = __builtin_shufflevector(o[2], o[3], 2, 10, 3, 11, 6, 14, 7, 15);
            const F8 rows[4]{__builtin_shufflevector(t0, t2, 0, 1, 8, 9, 4, 5, 12, 13),
                             __builtin_shufflevector(t0, t2, 2, 3, 10, 11, 6, 7, 14, 15),
                             __builtin_shufflevector(t1, t3, 0, 1, 8, 9, 4, 5, 12, 13),
                             __builtin_shufflevector(t1, t3, 2, 3, 10, 11, 6, 7, 14, 15)};
            for (u32 k = 0; k < 4; ++k) {
                store4(block[part] + 4 * kFirstBlocks[kind][k], low4(rows[k]));
                store4(block[part] + 4 * kFirstBlocks[kind][k + 4], high4(rows[k]));
            }
        }
    }
    radix4<F4>(re, im, points, 4, t.four);
    if (kind == 0) {
        radix2(re, im, 16, t.two32[0], t.two32[1]);
    } else {
        radix4<F8>(re, im, points, 16, t.four + 24);
        if (kind == 2) {
            radix4<F8>(re, im, points, 64, t.four + 120);
            radix2(re, im, kLines / 4, t.two[0], t.two[1]);
        }
    }
    // Rotated back, point j is outputs 2 j (real part) and size - 1 - 2 j (minus the imaginary part): a block of eight
    // points from the front and the mirrored block from the back give the sixteen outputs at each end.
    for (u32 k = 0; k < points / 2; k += 8) {
        const u32 back = points - 8 - k;
        const Complex<F8> f = rotate<F8>(re + k, im + k, post_re + k, post_im + k);
        const Complex<F8> b = rotate<F8>(re + back, im + back, post_re + back, post_im + back);
        const F8 odd_f = -reverse8(b.im), odd_b = -reverse8(f.im);
        store8(out + 2 * k, __builtin_shufflevector(f.re, odd_f, 0, 8, 1, 9, 2, 10, 3, 11));
        store8(out + 2 * k + 8, __builtin_shufflevector(f.re, odd_f, 4, 12, 5, 13, 6, 14, 7, 15));
        store8(out + 2 * back, __builtin_shufflevector(b.re, odd_b, 0, 8, 1, 9, 2, 10, 3, 11));
        store8(out + 2 * back + 8, __builtin_shufflevector(b.re, odd_b, 4, 12, 5, 13, 6, 14, 7, 15));
    }
}

namespace {

// The tables are built once per decoder: these builders take the smallest code.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
// `count` points of the unit circle from the angle `first` in steps of `step`, times `scale`: cosines and sines.
void circle(float* cosines, float* sines, u32 count, double first, double step, double scale = 1.0) noexcept {
    for (u32 n = 0; n < count; ++n) {
        double c, s;
        cos_sin(first + step * n, &c, &s);
        cosines[n] = static_cast<float>(c * scale), sines[n] = static_cast<float>(s * scale);
    }
}

// The rotations of each size and the FFT twiddles.
void build_transform(Transform& t) noexcept {
    float* rotation = t.rotations;
    for (u32 size = kLines; size >= 64; size = size == kLines ? kShortLines : size / 2) {
        const u32 points = size / 2;
        const double scale = size == 64 ? 1.0 : 1.0 / (size * 32768.0);
        circle(rotation, rotation + points, points, -kPi / (4.0 * size), -kPi / size);
        circle(rotation + size, rotation + size + points, points, 0, -kPi / size, scale);
        rotation += 2 * size;
    }
    for (u32 m = 4; m <= 64; m *= 4)
        for (u32 s = 1; s <= 3; ++s) {
            float* const twiddle = t.four + 2 * (m - 4) + (s - 1) * 2 * m;
            circle(twiddle, twiddle + m, m, 0, -kPi * s / (2.0 * m));
        }
    circle(t.two[0], t.two[1], kLines / 4, 0, -kPi / (kLines / 4));
    circle(t.two32[0], t.two32[1], 16, 0, -kPi / 16);
}

// The rises of the long and the short window: sine, and Kaiser-Bessel-derived with alpha 4 and 6.
void build_windows(Aac& d) noexcept {
    for (u32 kind = 0; kind < 2; ++kind) {
        const u32 n = kind == 0 ? kLines : kShortLines;
        float* const rise = kind == 0 ? d.rise_long[0] : d.rise_short[0]; // then the derived one, n floats on
        circle(d.windows, rise, n, kPi / (4.0 * n), kPi / (2.0 * n)); // the cosines: not used
        const auto term = [&](u32 j) noexcept {
            const double x = 2.0 * j / n - 1.0;
            return bessel_i0(kPi * (kind == 0 ? 4.0 : 6.0) * __builtin_elementwise_sqrt(1.0 - x * x));
        };
        double total = 0, sum = 0;
        for (u32 j = 0; j <= n; ++j)
            total += term(j);
        for (u32 j = 0; j < n; ++j)
            rise[n + j] = static_cast<float>(__builtin_elementwise_sqrt((sum += term(j)) / total));
    }
}

// ---- Entropy-coded data ------------------------------------------------------------------------------------------

// A symbol's row in symbol_power and symbol_signs: a quadruple (the first 324 symbols) has two rows, a pair one.
u32 symbol_row(u32 index) noexcept {
    return index < 324 ? 2 * index : index + 324;
}
// A codeword's entry: its symbol's row (for the scalefactor book, 11, its index) << 5 | the bits to pass, which
// are the codeword's `length` and a sign bit per marked value (symbol_signs, built before).
u32 symbol_entry(const Aac& d, u32 book, u32 index, u32 length) noexcept {
    const u32 row = book == 11 ? index : symbol_row(index);
    return row << 5 | (length + (book == 11 ? 0 : static_cast<u32>(__builtin_popcount(d.symbol_signs[row] & 15))));
}

// Canonical decoding (A. Moffat and A. Turpin, "On the implementation of minimum redundancy prefix codes", IEEE
// Trans. Commun. 45(10), 1997). The codebooks are canonical and complete (aac_tables.inc): the codewords of one length
// are consecutive, the first follows the last of the shorter lengths, and any 19 bits start with a codeword. With the
// next 19 bits as the number w, the codewords of length l + 1 end below limit[l] (their end extended to 19 bits):
// the codeword's length is one more than the count of limits at or below w, and it is the first l + 1 bits of w.
// A codeword of kCodeBits bits or fewer has its entry in a table at the stream's next kCodeBits bits: one load
// from the bits to the next symbol's bits.
void build_books(Aac& d) noexcept {
    for (u32 book = 0; book < 12; ++book) {
        Canonical& c = d.books[book];
        i32 first = 0, rank = kAacSymbolBase[book];
        for (u32 l = 0; l < 19; ++l) {
            const i32 count = kAacCodeCounts[book][l];
            for (i32 s = 0; l < kCodeBits && s < count; ++s) {
                const u32 entry = symbol_entry(d, book, static_cast<u32>(rank + s), l + 1), shift = kCodeBits - 1 - l;
                for (u32 at = static_cast<u32>(first + s) << shift; at < static_cast<u32>(first + s + 1) << shift; ++at)
                    d.codewords[book][at] = static_cast<u16>(entry);
            }
            c.limit[l] = (first + count) << (18 - l);
            c.offset[l] = rank - first;
            rank += count;
            first = (first + count) << 1;
        }
    }
}

// Per spectral symbol what read_band needs, at the symbol's row: its values as q^(4/3) with the sign of a signed
// book, and which values a sign bit follows (bits 0..3) or are book 11's escape, 16 (bits 4, 5). Per such set of
// sign bits and the stream's next four bits, the sign bit of each value's float, in its top byte.
void build_symbols(Aac& d) noexcept {
    float* const power = d.power43;
    for (u32 q = 0; q < kPowerEntries; ++q)
        power[q] = power43(q);
    for (u32 book = 0; book < 11; ++book) {
        const u32 values = book < 4 ? 4 : 2, bits = book < 4 ? 2 : book == 10 ? 5 : 4;
        const i32 offset = book < 2 ? -1 : book == 4 || book == 5 ? -4 : 0;
        const u32 first = kAacSymbolBase[book], count = book == 10 ? 289 : kAacSymbolBase[book + 1] - first;
        for (u32 s = 0; s < count; ++s) {
            const u32 raw = book == 10 ? kAacSymbols16[s] : kAacSymbols8[first + s], row = symbol_row(first + s);
            u32 signs = 0;
            for (u32 i = 0; i < values; ++i) {
                const i32 value = static_cast<i32>((raw >> bits * (values - 1 - i)) & ((1u << bits) - 1)) + offset;
                d.symbol_power[row + i / 2][i % 2] = value < 0 ? -power[-value] : power[value];
                signs |= (!offset && value ? 1u : 0u) << i | (value == 16 ? 16u : 0u) << i;
            }
            d.symbol_signs[row] = static_cast<u8>(signs);
        }
    }
    // The sign bits are the last of the bits passed: the first of them highest.
    for (u32 signs = 0; signs < 16; ++signs)
        for (u32 last = 0; last < 16; ++last)
            for (u32 i = 0, left = static_cast<u32>(__builtin_popcount(signs)); i < 4; ++i)
                if ((signs >> i) & 1)
                    d.sign_lanes[signs << 4 | last][i] = static_cast<u8>(((last >> --left) & 1) << 7);
}

// The scalefactor band offsets of layout `row` (offsets[0], zero, stays), from its widths (aac_tables.inc); its count.
u8 band_offsets(const u8* rows, const u8* widths, u32 row, u16* offsets) noexcept {
    for (u32 r = 0; r < row; ++r)
        widths += rows[r];
    for (u32 i = 0; i < rows[row]; ++i)
        offsets[i + 1] = static_cast<u16>(offsets[i] + 4 * widths[i]);
    return rows[row];
}
#pragma clang attribute pop

// The next codeword of `book` (0..10 spectral, 11 the scalefactors) in the window `w`, as symbol_entry() gives it;
// the codeword has at most 19 bits.
__declspec(noinline) __attribute__((minsize)) u32 long_codeword(const Aac& d, u32 book, u64 w) noexcept {
    const Canonical& c = d.books[book];
    const i32 next = static_cast<i32>(w >> 45);
    u32 l = kCodeBits;
    while (next >= c.limit[l]) // ends: the last limit is 2^19
        ++l;
    return symbol_entry(d, book, static_cast<u32>(c.offset[l] + (next >> (18 - l))), l + 1);
}
__forceinline u32 codeword(const Aac& d, u32 book, u64 w) noexcept {
    const u32 entry = d.codewords[book][w >> (64 - kCodeBits)];
    return entry ? entry : long_codeword(d, book, w);
}

} // namespace

u32 Bits::get(u32 n) noexcept {
    fill();
    const u32 value = static_cast<u32>(window >> (64 - n));
    advance(n);
    return value;
}

void Bits::seek(u32 position) noexcept {
    // Past the end, or after an error: to the last of the zeros, where error() holds.
    const bool past = position > total() || error();
    next = past ? end + 8 : data + (position >> 3), window = 0, count = 0;
    fill();
    advance(past ? 0 : position & 7);
}

// Binary search for the last codeword starting at or below the next 20 bits.
i32 prefix_decode(const u32* code, u32 count, Bits& b) noexcept {
    b.fill();
    const u32 w = static_cast<u32>(b.window >> 44);
    u32 low = 0;
    while (count > 1) {
        const u32 half = count / 2;
        if (code[low + half] >> 12 <= w)
            low += half;
        count -= half;
    }
    b.advance((code[low] >> 7) & 31);
    return static_cast<i32>(code[low] & 127);
}

namespace {

// Side information, once per channel and frame: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

AacError parse_ics_info(const Aac& d, Bits& b, Ics& ics) noexcept {
    b.get(1);
    ics.sequence = static_cast<u8>(b.get(2));
    ics.shape = static_cast<u8>(b.get(1));
    const bool is_short = ics.sequence == kEightShort;
    ics.max_sfb = static_cast<u8>(b.get(is_short ? 4 : 6));
    // A short block's seven grouping bits: a one keeps the next window in the group. A long block's one bit announces
    // predictor data: AAC Main, not LC.
    const u32 grouping = b.get(is_short ? 7 : 1);
    if (!is_short && grouping)
        return AacError::unsupported;
    ics.groups = 1, ics.group_length[0] = 1;
    for (u32 i = 0; is_short && i < 7; ++i) {
        if ((grouping >> (6 - i)) & 1u)
            ++ics.group_length[ics.groups - 1];
        else
            ics.group_length[ics.groups++] = 1;
    }
    ics.windows = is_short ? 8 : 1;
    ics.num_swb = is_short ? d.short_count : d.long_count;
    ics.bands = is_short ? d.short_bands : d.long_bands;
    ics.tns_max_bands = (is_short ? kAacTnsMaxBandsShort : kAacTnsMaxBandsLong)[d.rate_index];
    if (b.error())
        return AacError::truncated;
    return ics.max_sfb > ics.num_swb ? AacError::invalid_stream : AacError::none;
}

AacError parse_sections(Bits& b, Channel& c) noexcept {
    const Ics& ics = c.ics;
    const bool is_short = ics.sequence == kEightShort;
    const u32 length_bits = is_short ? 3 : 5, escape = (1u << length_bits) - 1;
    u32 index = 0;
    for (u32 g = 0; g < ics.groups; ++g) {
        u32 k = 0;
        while (k < ics.max_sfb) {
            if (b.error())
                return AacError::truncated;
            const u32 book = b.get(4);
            if (book == kReservedBook)
                return AacError::invalid_stream;
            u32 length = 0, increment;
            do {
                increment = b.get(length_bits);
                length += increment;
            } while (increment == escape && !b.error());
            if (k + length > ics.max_sfb)
                return AacError::invalid_stream;
            for (u32 i = 0; i < length; ++i)
                c.band_type[index + k + i] = static_cast<u8>(book);
            k += length;
        }
        index += ics.max_sfb;
    }
    return b.error() ? AacError::truncated : AacError::none;
}

AacError parse_scalefactors(const Aac& d, Bits& b, Channel& c, u32 global_gain) noexcept {
    const Ics& ics = c.ics;
    // The running scalefactor, noise energy and intensity position, with the limits of the last two.
    i32 running[3] = {static_cast<i32>(global_gain), static_cast<i32>(global_gain) - 90, 0};
    static constexpr i16 kLow[3] = {0, -100, -155}, kHigh[3] = {255, 155, 100};
    bool first_noise = true;
    const u32 bands = ics.groups * ics.max_sfb;
    for (u32 index = 0; index < bands; ++index) {
        const u32 book = c.band_type[index];
        i32 value = 0;
        if (book != kZeroBook) {
            const u32 kind = book < kNoiseBook ? 0 : book == kNoiseBook ? 1 : 2;
            i32 delta;
            if (kind == 1 && first_noise) {
                delta = static_cast<i32>(b.get(9)) - 256;
                first_noise = false;
            } else {
                b.fill();
                const u32 entry = codeword(d, kScalefactorBook, b.window);
                b.advance(entry & 31);
                delta = static_cast<i32>(kAacSymbols8[entry >> 5]) - 60;
            }
            value = running[kind] + delta;
            const i32 bounded = value < kLow[kind] ? kLow[kind] : value > kHigh[kind] ? kHigh[kind] : value;
            if (kind == 0 && bounded != value)
                return AacError::invalid_stream;
            running[kind] = value = bounded;
        }
        c.value[index] = static_cast<i16>(value);
    }
    return b.error() ? AacError::truncated : AacError::none;
}

AacError parse_pulses(Bits& b, Channel& c) noexcept {
    c.pulse_count = 0;
    if (!b.get(1))
        return AacError::none;
    const u32 count = b.get(2) + 1, start_band = b.get(6);
    if (c.ics.sequence == kEightShort || start_band >= c.ics.num_swb)
        return AacError::invalid_stream;
    u32 position = c.ics.bands[start_band];
    for (u32 i = 0; i < count; ++i) {
        position += b.get(5);
        const u32 amplitude = b.get(4);
        if (position >= kLines)
            return AacError::invalid_stream;
        c.pulse_position[i] = static_cast<u16>(position);
        c.pulse_amplitude[i] = static_cast<u8>(amplitude);
    }
    c.pulse_count = static_cast<u8>(count);
    return b.error() ? AacError::truncated : AacError::none;
}

// The TNS reflection coefficients (4.6.9.3): sin(index / ((2^(bits - 1) - 0.5) / (pi / 2))) of a 3- or 4-bit index
// from 0 up, the 0.5 added for a negative one; by resolution and the index's low 4 bits. As cos_sin gives them.
constexpr float kTnsSine[2][16] = {
    {0.0f, 0.433883727f, 0.781831503f, 0.974927902f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.98480773f,
     -0.866025388f, -0.642787635f, -0.342020154f},
    {0.0f, 0.207911685f, 0.406736642f, 0.587785244f, 0.74314481f, 0.866025388f, 0.95105654f, 0.994521916f,
     -0.995734155f, -0.961825669f, -0.895163298f, -0.798017204f, -0.673695624f, -0.526432157f, -0.361241668f,
     -0.183749512f},
};

AacError parse_tns(Bits& b, Channel& c) noexcept {
    const Ics& ics = c.ics;
    const bool is_short = ics.sequence == kEightShort;
    for (u32 w = 0; w < ics.windows; ++w) {
        c.tns_filters[w] = static_cast<u8>(b.get(is_short ? 1 : 2));
        if (!c.tns_filters[w])
            continue;
        const u32 resolution_bits = b.get(1) + 3;
        for (u32 f = 0; f < c.tns_filters[w]; ++f) {
            c.tns_length[w][f] = static_cast<u8>(b.get(is_short ? 4 : 6));
            const u32 order = b.get(is_short ? 3 : 5);
            if (order > (is_short ? 7u : 12u))
                return AacError::invalid_stream;
            c.tns_order[w][f] = static_cast<u8>(order);
            if (!order)
                continue;
            c.tns_direction[w][f] = static_cast<u8>(b.get(1));
            const u32 bits = resolution_bits - b.get(1); // less coefficient compression
            const u32 sign = 1u << (bits - 1);           // the index is signed: `bits` bits of two's complement
            for (u32 i = 0; i < order; ++i)
                c.tns_coefficient[w][f][i] = kTnsSine[resolution_bits - 3][((b.get(bits) ^ sign) - sign) & 15];
        }
        if (b.error())
            return AacError::truncated;
    }
    return AacError::none;
}

#pragma clang attribute pop

// The escapes of a symbol of book 11, at the values of `pair` that `signs` marks (each a signed 16^(4/3) gain): n - 4
// ones, a zero and n bits (n at most 12) are a magnitude. Rare: out of line, with the reader passed and returned by
// value. Clears `valid` for a malformed escape.
__declspec(noinline) __attribute__((minsize)) Bits read_escapes(Bits b, const Aac& d, float gain, float* pair,
                                                                u32 signs, bool& valid) noexcept {
    for (u32 i = 0; i < 2; ++i)
        if (signs & (0x10u << i)) {
            b.fill();
            const u64 escape = b.window;
            const u32 ones = static_cast<u32>(__builtin_clzll(~escape | 1));
            if (ones > 8) {
                valid = false;
                break;
            }
            b.advance(2 * ones + 5);
            const u32 magnitude = (1u << (ones + 4)) + static_cast<u32>(escape << (ones + 1) >> (60 - ones));
            const float power = (magnitude < kPowerEntries ? d.power43[magnitude] : power43(magnitude)) * gain;
            pair[i] = pair[i] < 0 ? -power : power;
        }
    return b;
}

// One band of spectral values of `book`, inverse-quantized and scaled by `gain`, into out[0 .. width); a book of pairs
// also writes the two floats after the band. Per symbol (four values, or two): the codeword, a sign bit per nonzero
// value of an unsigned book, then the escapes of book 11 (the values 16). False on a malformed escape. The values
// come from the symbol's table row at once; the reader works on a copy, which stays in registers, and from one
// symbol's bits to the next's there is one table load: the codeword's entry holds the bits to pass. A fill serves
// two symbols (at most 23 bits each).
bool read_band(const Aac& d, Bits& bits, u32 book, float gain, float* out, u32 width) noexcept {
    typedef u8 Bytes __attribute__((__vector_size__(4)));
    const u32 step = book <= 4 ? 4 : 2;
    const F4 scale = splat4(gain);
    bool valid = true;
    Bits b = bits;
    for (u32 k = 0; k < width; k += step) {
        if (!(k & step))
            b.fill();
        const u64 w = b.window;
        const u32 entry = codeword(d, book - 1, w), index = entry >> 5, passed = entry & 31;
        b.advance(passed);
        const u32 signs = d.symbol_signs[index];
        Bytes lanes;
        __builtin_memcpy(&lanes, d.sign_lanes[(signs & 15) << 4 | ((w >> (64 - passed)) & 15)], 4);
        const U4 flip = __builtin_convertvector(lanes, U4) << 24;
        store4(out + k, static_cast<F4>(static_cast<U4>(load4(d.symbol_power[index])) ^ flip) * scale);
        if (signs & 0x30) // rare
            b = read_escapes(b, d, gain, out + k, signs, valid);
    }
    bits = b;
    return valid && !b.error();
}

// The noise generator x' = kStep x + kAdd (libavcodec's), four values a step: the factors of one to four steps.
constexpr u32 kStep = 1664525u, kAdd = 1013904223u, kStep2 = kStep * kStep, kStep3 = kStep2 * kStep;
constexpr U4 kSteps = {kStep, kStep2, kStep3, kStep3 * kStep};
constexpr U4 kAdds = {kAdd, kAdd * (kStep + 1), kAdd * (kStep2 + kStep + 1), kAdd * (kStep3 + kStep2 + kStep + 1)};

// The pulses of a long window: a pulse adds to a positive quantized value, and subtracts from a negative value and
// from zero (ISO/IEC 14496-3 4.6.3.3). The quantized value q comes back from its coefficient, q^(4/3) gain, exactly:
// the values of q^(4/3) lie far apart for the float's precision.
__declspec(noinline) __attribute__((minsize)) void apply_pulses(Channel& c) noexcept {
    for (u32 i = 0; i < c.pulse_count; ++i) {
        u32 sfb = 0;
        while (c.ics.bands[sfb + 1] <= c.pulse_position[i])
            ++sfb;
        if (sfb >= c.ics.max_sfb || c.band_type[sfb] == kZeroBook || c.band_type[sfb] >= kNoiseBook)
            continue;
        const float gain = power_quarters(c.value[sfb] - 100);
        float& value = c.coefficient[c.pulse_position[i]];
        const float scaled = (value < 0 ? -value : value) / gain;
        const i32 q = static_cast<i32>(root(scaled * root(scaled)) + 0.5f);
        const bool up = q > 0 && value > 0;
        const i32 pulsed = (up ? q : -q) + (up ? c.pulse_amplitude[i] : -c.pulse_amplitude[i]);
        const float power = power43(static_cast<u32>(pulsed < 0 ? -pulsed : pulsed)) * gain;
        value = pulsed < 0 ? -power : power;
    }
}

// The channel's spectrum, band by band: the values of a spectral band, noise for a noise band. Zero and intensity
// bands stay zero: the second channel of an intensity band is derived from the first.
AacError read_spectrum(Aac& d, Bits& b, Channel& c, u32& random) noexcept {
    const Ics& ics = c.ics;
    clear_bytes(c.coefficient, sizeof(c.coefficient));
    u32 index = 0, window = 0;
    for (u32 g = 0; g < ics.groups; ++g) {
        for (u32 sfb = 0; sfb < ics.max_sfb; ++sfb, ++index) {
            const u32 book = c.band_type[index];
            if (book == kZeroBook || book > kNoiseBook)
                continue;
            const u32 start = ics.bands[sfb], width = ics.bands[sfb + 1] - start; // a multiple of 4 lines
            const float gain = power_quarters(c.value[index] - (book == kNoiseBook ? 0 : 100));
            for (u32 w = 0; w < ics.group_length[g]; ++w) {
                float* out = c.coefficient + (window + w) * kShortLines * (ics.windows > 1) + start;
                if (book == kNoiseBook) { // noise of the band's energy: the sum of its squares in four lanes
                    U4 state = random * kSteps + kAdds;
                    F4 energy = splat4(0.0f);
                    for (u32 k = 0; k < width; k += 4) {
                        const F4 noise = __builtin_convertvector(static_cast<I4>(state), F4);
                        store4(out + k, noise);
                        energy += noise * noise;
                        random = state[3];
                        state = state * kSteps[3] + kAdds[3];
                    }
                    const F4 scale = splat4(sum4(energy) > 0 ? gain / root(sum4(energy)) : 0.0f);
                    for (u32 k = 0; k < width; k += 4)
                        store4(out + k, load4(out + k) * scale);
                } else {
                    // The two floats after the band are another band's (or, at the end of a short window, the next
                    // window's): read_band's last pair runs over them.
                    const float after[2] = {out[width], out[width + 1]};
                    if (!read_band(d, b, book, gain, out, width))
                        return b.error() ? AacError::truncated : AacError::invalid_stream;
                    out[width] = after[0], out[width + 1] = after[1];
                }
            }
        }
        window += ics.group_length[g];
    }
    if (c.pulse_count)
        apply_pulses(c);
    return AacError::none;
}

// Mid/side (on the bands where both channels carry spectra) and intensity stereo of a pair, band by band. Mid/side
// needs a common window, so the right channel's window serves both. For size: one loop of four lines a step, not a
// copy of it per kind of band.
__attribute__((minsize)) void apply_stereo(Aac& d, Channel& left, Channel& right, bool mid_side_present) noexcept {
    const Ics& ics = right.ics;
    u32 index = 0, window = 0;
    for (u32 g = 0; g < ics.groups; window += ics.group_length[g++])
        for (u32 sfb = 0; sfb < ics.max_sfb; ++sfb, ++index) {
            const u32 book = right.band_type[index];
            const bool mid_side = mid_side_present && d.mid_side[index];
            const bool intensity = book == kIntensityInPhase || book == kIntensityOutOfPhase;
            if (!intensity && !(mid_side && left.band_type[index] < kNoiseBook && book < kNoiseBook))
                continue;
            const float sign = (book == kIntensityInPhase) != mid_side ? 1.0f : -1.0f;
            const float scale = intensity ? sign * power_quarters(-right.value[index]) : 0.0f;
            const u32 width = ics.bands[sfb + 1] - ics.bands[sfb]; // a multiple of 4 lines
            for (u32 w = 0; w < ics.group_length[g]; ++w) {
                const u32 base = (window + w) * kShortLines * (ics.windows > 1) + ics.bands[sfb];
                float* a = left.coefficient + base;
                float* b = right.coefficient + base;
                u32 k = 0;
                do { // the test at the end: one branch a step in a function compiled for size
                    const F4 m = load4(a + k), s = load4(b + k);
                    if (intensity) {
                        store4(b + k, m * splat4(scale));
                    } else {
                        store4(a + k, m + s);
                        store4(b + k, m - s);
                    }
                } while ((k += 4) < width);
            }
        }
}

// For size: the filter's time is the chain of its subtractions, which no unrolled or vector loop shortens.
__attribute__((minsize)) void apply_tns(Channel& c) noexcept {
    const Ics& ics = c.ics;
    const u32 limit = minimum<u32>(ics.tns_max_bands, ics.max_sfb);
    for (u32 w = 0; w < ics.windows; ++w) {
        u32 bottom = ics.num_swb;
        for (u32 f = 0; f < c.tns_filters[w]; ++f) {
            const u32 top = bottom;
            bottom = top > c.tns_length[w][f] ? top - c.tns_length[w][f] : 0;
            const u32 order = c.tns_order[w][f];
            if (!order)
                continue;
            // The reflection coefficients as the coefficients of the all-pole filter (the step-up recursion). These
            // loops stay plain: 12 taps at most.
            float lpc[13] = {1.0f}, next[13];
            for (u32 m = 1; m <= order; ++m) {
                const float k = c.tns_coefficient[w][f][m - 1];
#pragma clang loop vectorize(disable) unroll(disable)
                for (u32 i = 1; i < m; ++i)
                    next[i] = lpc[i] + k * lpc[m - i];
#pragma clang loop vectorize(disable) unroll(disable)
                for (u32 i = 1; i < m; ++i)
                    lpc[i] = next[i];
                lpc[m] = k;
            }
            const u32 start_line = ics.bands[minimum(bottom, limit)], end_line = ics.bands[minimum(top, limit)];
            if (end_line <= start_line)
                continue;
            // Upward from the first line, or downward from the last: each line less the filter of the lines before,
            // from the oldest to the newest, so only the last step waits for the line before (kept in a register).
            const i32 stride = c.tns_direction[w][f] ? -1 : 1;
            float* at = c.coefficient + w * kShortLines + (stride > 0 ? start_line : end_line - 1);
            float last = 0;
            for (u32 m = 0; m < end_line - start_line; ++m, at += stride) {
                float value = *at;
                u32 i = minimum(m, order);
                const float* past = at - stride * static_cast<i32>(i);
#pragma clang loop vectorize(disable) unroll(disable)
                for (; i > 1; --i, past += stride)
                    value -= *past * lpc[i];
                *at = last = value - last * lpc[1];
            }
        }
    }
}

// ---- The filterbank ----------------------------------------------------------------------------------------------

// The IMDCT x of `size` lines is the DCT-IV y unfolded: x(m) = y(size / 2 + m) below size / 2, -y(3 size / 2 - 1 - m)
// up to 3 size / 2, -y(m - 3 size / 2) above. Its first half times `rise` goes to `first` (added to `base`), its
// second half times `fall` read backwards to `second` (added to it when `accumulate`).
MAICORD_HASWELL void unfold(const float* y, u32 size, const float* base, const float* rise, const float* fall,
                            float* first, float* second, bool accumulate) noexcept {
    const u32 half = size / 2;
    for (u32 m = 0; m < half; m += 8) {
        const F8 front = load8(y + half + m), back = -reverse8(load8(y + half - 8 - m));
        store8(first + m, load8(base + m) + front * load8(rise + m));
        const F8 tail = -reverse8(load8(y + size - 8 - m));
        store8(first + half + m, load8(base + half + m) + tail * load8(rise + half + m));
        const F8 low = back * reverse8(load8(fall + size - 8 - m));
        const F8 high = -load8(y + m) * reverse8(load8(fall + half - 8 - m));
        store8(second + m, accumulate ? load8(second + m) + low : low);
        store8(second + half + m, accumulate ? load8(second + half + m) + high : high);
    }
}

// One channel's 1024 output samples into d.pcm and its new overlap. For size: its loops are calls and whole vectors.
__attribute__((minsize)) void synthesize(Aac& d, u32 ch, const Channel& c) noexcept {
    const Ics& ics = c.ics;
    const u32 previous = d.shape[ch], current = ics.shape;
    if (ics.sequence != kEightShort) {
        dct4(d.transform, c.coefficient, d.spectrum, kLines);
        // The left half: the previous frame's shape; the right half: this frame's. Next to a short block (a stop or
        // a start window) that half is zeros, the short rise and ones instead: d.rise_edge, made for the shape in use.
        const float* rise = d.rise_long[previous];
        const float* fall = d.rise_long[current];
        if (ics.sequence != kOnlyLong) {
            const bool stop = ics.sequence == kLongStop;
            const u32 shape = stop ? previous : current;
            if (d.edge_shape != shape + 1) {
                d.edge_shape = static_cast<u8>(shape + 1);
                clear_bytes(d.rise_edge, 448 * sizeof(float));
                copy_bytes(d.rise_edge + 448, d.rise_short[shape], sizeof(d.rise_short[0]));
                for (u32 n = 576; n < kLines; n += 8)
                    store8(d.rise_edge + n, splat8(1.0f));
            }
            (stop ? rise : fall) = d.rise_edge;
        }
        unfold(d.spectrum, kLines, d.overlap[ch], rise, fall, d.pcm[ch], d.overlap[ch], false);
    } else {
        float* z = d.windows;
        clear_bytes(z, sizeof(d.windows));
        for (u32 w = 0; w < kShortWindows; ++w) {
            dct4(d.transform, c.coefficient + w * kShortLines, d.spectrum, kShortLines);
            float* at = z + 448 + w * kShortLines;
            unfold(d.spectrum, kShortLines, at, w == 0 ? d.rise_short[previous] : d.rise_short[current],
                   d.rise_short[current], at, at + kShortLines, true);
        }
        for (u32 n = 0; n < kLines; n += 8)
            store8(d.pcm[ch] + n, load8(z + n) + load8(d.overlap[ch] + n));
        copy_bytes(d.overlap[ch], z + kLines, sizeof(d.overlap[ch]));
    }
    d.shape[ch] = static_cast<u8>(current);
}

// ---- Elements ----------------------------------------------------------------------------------------------------

// Element and channel glue, once per frame: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

AacError read_channel(Aac& d, Bits& b, Channel& c, bool common_window) noexcept {
    const u32 global_gain = b.get(8);
    AacError error = common_window ? AacError::none : parse_ics_info(d, b, c.ics);
    if (error != AacError::none)
        return error;
    if ((error = parse_sections(b, c)) != AacError::none)
        return error;
    if ((error = parse_scalefactors(d, b, c, global_gain)) != AacError::none)
        return error;
    if ((error = parse_pulses(b, c)) != AacError::none)
        return error;
    for (u32 w = 0; w < kShortWindows; ++w)
        c.tns_filters[w] = 0;
    if (b.get(1) && (error = parse_tns(b, c)) != AacError::none)
        return error;
    if (b.get(1))
        return AacError::unsupported; // gain control: SSR
    if (b.error())
        return AacError::truncated;
    return read_spectrum(d, b, c, d.staged_random);
}

AacError read_pair(Aac& d, Bits& b) noexcept {
    Channel& left = d.channel[0];
    Channel& right = d.channel[1];
    const bool common = b.get(1) != 0;
    u32 mask_present = 0;
    if (common) {
        AacError error = parse_ics_info(d, b, left.ics);
        if (error != AacError::none)
            return error;
        right.ics = left.ics;
        mask_present = b.get(2);
        if (mask_present == 3)
            return AacError::invalid_stream;
        const u32 bands = left.ics.groups * left.ics.max_sfb;
        for (u32 i = 0; i < bands; ++i)
            d.mid_side[i] = mask_present == 2 ? 1 : mask_present == 1 ? static_cast<u8>(b.get(1)) : 0;
    }
    AacError error = read_channel(d, b, left, common);
    if (error == AacError::none)
        error = read_channel(d, b, right, common);
    if (error != AacError::none)
        return error;
    apply_stereo(d, left, right, mask_present != 0);
    return AacError::none;
}

#pragma clang attribute pop

// The noise generator's state after a start or a reset.
constexpr u32 kNoiseSeed = 0x1f2e3d4cu;

// Corrupt scalefactors and TNS filters can produce huge or non-finite values; real audio stays far inside.
MAICORD_HASWELL __forceinline F8 sanitize(F8 value) noexcept {
    constexpr float kLimit = 1024.0f;
    value = value < -kLimit ? -kLimit : value > kLimit ? kLimit : value;
    return value != value ? 0.0f : value;
}
// `count` samples of each channel into `pcm`, clamped and interleaved: eight samples of each channel at a time. For
// size: one loop for both channel counts.
MAICORD_HASWELL __attribute__((minsize)) void emit(const float* left, const float* right, u32 count, u32 channels,
                                                  float* pcm) noexcept {
    u32 i = 0;
    do { // the test at the end: one branch a step in a function compiled for size
        const F8 l = sanitize(load8(left + i));
        if (channels == 1) {
            store8(pcm + i, l);
        } else {
            const F8 r = sanitize(load8(right + i));
            store8(pcm + 2 * i, __builtin_shufflevector(l, r, 0, 8, 1, 9, 2, 10, 3, 11));
            store8(pcm + 2 * i + 8, __builtin_shufflevector(l, r, 4, 12, 5, 13, 6, 14, 7, 15));
        }
    } while ((i += 8) < count);
}

} // namespace
} // namespace maicord::aac

namespace maicord {
using namespace aac;

usize aac_state_bytes(const AacConfiguration& configuration) noexcept {
    return configuration.sbr ? sizeof(Aac) : __builtin_offsetof(Aac, output);
}

__attribute__((minsize)) Aac* aac_initialize(void* memory, const AacConfiguration& configuration) noexcept {
    auto* d = static_cast<Aac*>(memory);
    clear_bytes(d, static_cast<u32>(aac_state_bytes(configuration)));
    d->channels = configuration.channels;
    d->core_channels = configuration.core_channels;
    for (u32 i = 0; i < 13; ++i)
        if (kSampleRates[i] == configuration.core_sample_rate)
            d->rate_index = i;
    build_windows(*d);
    build_transform(d->transform);
    build_symbols(*d);
    build_books(*d);
    d->long_count = band_offsets(kAacLongRows, kAacLongWidths, kAacLongBandRow[d->rate_index], d->long_bands);
    d->short_count = band_offsets(kAacShortRows, kAacShortWidths, kAacShortBandRow[d->rate_index], d->short_bands);
    // clear_bytes above cleared the overlap and the window shapes.
    d->random_state = kNoiseSeed;
    d->sbr = configuration.sbr;
    if (d->sbr)
        sbr_initialize(d->sbr_state, configuration.sample_rate);
    return d;
}

void aac_reset(Aac* d) noexcept {
    clear_bytes(d->overlap, sizeof(d->overlap));
    clear_bytes(d->shape, sizeof(d->shape));
    d->random_state = kNoiseSeed;
    if (d->sbr)
        sbr_reset(d->sbr_state);
}

// The frame's elements and the calls of its stages, once a frame: compiled for size.
__attribute__((minsize)) AacError aac_decode(Aac* d, ConstSlice<u8> frame) noexcept {
    if (frame.count > 8192)
        return AacError::invalid_input;
    // The reader's copy of the frame, with zeros after it, in the bytes of the output: the filter bank writes it later.
    u8* const copy = reinterpret_cast<u8*>(d->pcm);
    copy_bytes(copy, frame.data, frame.count);
    clear_bytes(copy + frame.count, 16);
    Bits b{copy, copy, copy + frame.count, 0, 0};
    d->staged_random = d->random_state;
    if (d->sbr)
        d->sbr_state.present = false;
    u32 decoded = 0;
    for (bool done = false; !done;) {
        const u32 element = b.get(3);
        if (b.error())
            return AacError::truncated;
        AacError error = AacError::none;
        switch (element) {
        case kSingle:
            if (decoded + 1 > d->core_channels)
                return AacError::invalid_stream;
            b.get(4);
            if ((error = read_channel(*d, b, d->channel[decoded], false)) == AacError::none)
                ++decoded;
            break;
        case kPair:
            if (decoded + 2 > d->core_channels)
                return AacError::invalid_stream;
            b.get(4);
            if ((error = read_pair(*d, b)) == AacError::none)
                decoded += 2;
            break;
        case kData: {
            b.get(4);
            const bool aligned = b.get(1) != 0;
            u32 count = b.get(8);
            if (count == 255)
                count += b.get(8);
            b.skip((aligned ? -b.position() & 7u : 0u) + count * 8);
            break;
        }
        case kFill: {
            u32 count = b.get(4);
            if (count == 15)
                count += b.get(8) - 1;
            // An SBR payload (extension types 13, and 14 with a CRC) follows its channel element.
            b.fill();
            const u32 type = count && !b.error() ? static_cast<u32>(b.window >> 60) : 0;
            if (d->sbr && decoded && (type == 13 || type == 14)) {
                b.get(4);
                error = sbr_parse(d->sbr_state, b, count * 8 - 4, type == 14, d->core_channels);
            } else {
                b.skip(count * 8);
            }
            break;
        }
        case kEnd:
            done = true;
            break;
        default: // coupling channel, LFE, program config: not in a mono or stereo AAC-LC stream
            return AacError::unsupported;
        }
        if (error != AacError::none)
            return error;
        if (b.error())
            return AacError::truncated;
    }
    if (decoded != d->core_channels)
        return AacError::invalid_stream;
    for (u32 ch = 0; ch < decoded; ++ch) {
        apply_tns(d->channel[ch]);
        synthesize(*d, ch, d->channel[ch]);
    }
    if (d->sbr)
        sbr_apply(*d, d->output);
    d->random_state = d->staged_random;
    return AacError::none;
}

void aac_output(const Aac* d, float* pcm) noexcept {
    if (d->sbr)
        emit(d->output[0], d->output[1], 2 * kLines, d->channels, pcm);
    else
        emit(d->pcm[0], d->pcm[1], kLines, d->channels, pcm);
}

} // namespace maicord
