#pragma once
// The decoder state and its pieces (aac.cpp: AAC-LC, the transform, the frame).
#include "maicord/core/memory.hpp"
#include "maicord/media/audio/aac.hpp"
#include "opus/vector.hpp"

namespace maicord::aac {

using namespace opus;

constexpr u32 kLines = 1024;
constexpr u32 kShortLines = 128;
constexpr u32 kShortWindows = 8;
constexpr u32 kMaximumBands = 120; // 8 groups of at most 15 short bands, or 51 long ones
constexpr u32 kPowerEntries = 8192;
constexpr double kPi = 3.14159265358979323846;

struct Bits {
    const u8* data;
    u32 bytes, total, position;
    bool error;
    // The 64 bits from `position` on, the first in the top bit; past the frame they are zeros. The last
    // position % 8 are zeros too, so the first 57 are the stream's.
    u64 peek() const noexcept {
        const u32 at = position >> 3;
        u64 word = 0;
        if (at + 8 <= bytes) {
            __builtin_memcpy(&word, data + at, 8);
            word = __builtin_bswap64(word);
        } else {
            for (u32 i = 0; i < 8; ++i)
                word = (word << 8) | (at + i < bytes ? data[at + i] : 0u);
        }
        return word << (position & 7);
    }
    void advance(u32 n) noexcept {
        position += n;
        if (position > total) {
            error = true;
            position = total;
        }
    }
    u32 get(u32 n) noexcept { // 1 <= n <= 25
        if (error || position + n > total) {
            error = true;
            position = total;
            return 0;
        }
        const u32 value = static_cast<u32>(peek() >> (64 - n));
        position += n;
        return value;
    }
};

// cos and sin of `angle` (radians) in double precision, for the tables.
void cos_sin(double angle, double* cosine, double* sine) noexcept;
// 2^(quarters / 4) as a float, for exponents the bitstreams can produce.
float power_quarters(i32 quarters) noexcept;
// A square root without libm (the instruction).
__forceinline float root(float x) noexcept {
    return __builtin_elementwise_sqrt(x);
}

// The DCT-IV, y(k) = sum x(j) cos(pi / size (k + 1/2)(j + 1/2)), of 128 and 1024 points, through a complex FFT of half
// the points between two rotations (P. Duhamel, Y. Mahieux and J. P. Petit, "A fast algorithm for the implementation
// of filter banks based on time domain aliasing cancellation", ICASSP 1991). The rotations carry the IMDCT's scale.
struct Transform {
    float fft_re[kLines / 2], fft_im[kLines / 2];
    // Per size (1024, 128): the pre- and post-rotation as [pre real, pre imaginary, post real, post imaginary][size / 2].
    float rotations[(kLines + kShortLines) * 2];
    // FFT twiddles: exp(-2 pi i s j / (4 m)) of the radix-4 passes over sub-blocks of m = 4, 16 and 64, at 2 (m - 4)
    // as [s - 1][real, imaginary][j]; exp(-2 pi i j / 512) of the radix-2 pass, as [real, imaginary][j].
    float four[504];
    float two[2][kLines / 4];
};
void dct4(Transform& t, const float* in, float* out, u32 size) noexcept;

struct Ics {
    u8 sequence, shape, max_sfb, groups, windows, num_swb, tns_max_bands;
    u8 group_length[kShortWindows];
    const u16* bands; // num_swb + 1 offsets within one window
};

struct Channel {
    Ics ics;
    u8 band_type[kMaximumBands];
    i16 value[kMaximumBands]; // scalefactor, noise energy offset or intensity position
    u8 tns_filters[kShortWindows], tns_length[kShortWindows][3], tns_order[kShortWindows][3];
    u8 tns_direction[kShortWindows][3];
    float tns_coefficient[kShortWindows][3][12];
    u8 pulse_count;
    u16 pulse_position[4];
    u8 pulse_amplitude[4];
    float coefficient[kLines];
};

// A canonical Huffman codebook of the core (aac.cpp).
struct Canonical {
    alignas(16) i32 limit[20]; // by length - 1, then 2^19 (above every w)
    i32 offset[19];            // by length - 1: the symbol index of its codeword 0 (first symbol - first codeword)
};

} // namespace maicord::aac

namespace maicord {

struct Aac {
    u32 channels, rate_index;
    u32 random_state, staged_random;
    u8 shape[2];
    aac::Channel channel[2];
    u8 mid_side[aac::kMaximumBands];
    i16 quantized[aac::kLines]; // escapes reach 8191, pulses 15 more
    float overlap[2][aac::kLines];
    float pcm[2][aac::kLines];        // the core's output of the frame
    float windows[2 * aac::kLines];   // the eight short windows of a frame, overlapped
    float spectrum[aac::kLines];      // a DCT-IV's output
    aac::Transform transform;
    // Tables.
    aac::Canonical books[12];
    float power43[aac::kPowerEntries];
    float rise_long[2][aac::kLines]; // [0] sine, [1] Kaiser-Bessel-derived
    float rise_stop[2][aac::kLines]; // zeros, the short rise, ones: the left half of a stop window
    float rise_short[2][aac::kShortLines];
};

} // namespace maicord
