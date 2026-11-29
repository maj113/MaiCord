#pragma once
// The decoder state and the pieces aac.cpp (AAC-LC, the transform, the frame), aac_sbr.cpp (SBR and the QMF banks)
// and aac_ps.cpp (parametric stereo) share.
#include "maicord/core/memory.hpp"
#include "maicord/media/audio/aac.hpp"
#include "opus/vector.hpp"

namespace maicord::aac {

using namespace opus;
using i8 = signed char;

constexpr u32 kLines = 1024;
constexpr u32 kShortLines = 128;
constexpr u32 kShortWindows = 8;
constexpr u32 kMaximumBands = 120; // 8 groups of at most 15 short bands, or 51 long ones
constexpr u32 kPowerEntries = 8192;
constexpr u32 kSlots = 32;         // QMF time slots of a frame
constexpr u32 kBands = 64;         // QMF bands of the synthesis bank (32 in the analysis bank)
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

// A prefix code of SBR or PS in code order: per codeword its first 20 bits as a number (the codeword's bits, then
// zeros), its length and its symbol, as start << 12 | length << 7 | symbol.
i32 prefix_decode(const u32* code, u32 count, Bits& b) noexcept;

// cos and sin of `angle` (radians) in double precision, for the tables.
void cos_sin(double angle, double* cosine, double* sine) noexcept;
// 2^(quarters / 4) as a float, for exponents the bitstreams can produce.
float power_quarters(i32 quarters) noexcept;
// log2 and 2^x in double precision, for the SBR and PS tables (aac_sbr.cpp).
double log2_of(double x) noexcept;
double exp2_of(double x) noexcept;
// A square root without libm (the instruction).
__forceinline float root(float x) noexcept {
    return __builtin_elementwise_sqrt(x);
}

// The DCT-IV, y(k) = sum x(j) cos(pi / size (k + 1/2)(j + 1/2)), of 64, 128 and 1024 points, through a complex FFT of
// half the points between two rotations (P. Duhamel, Y. Mahieux and J. P. Petit, "A fast algorithm for the
// implementation of filter banks based on time domain aliasing cancellation", ICASSP 1991). The 1024- and 128-point
// rotations carry the IMDCT's scale; the 64-point one (the QMF banks') is unscaled.
struct Transform {
    alignas(64) float fft_re[kLines / 2], fft_im[kLines / 2];
    // Per size (1024, 128, 64): the pre- and post-rotation as [pre real, pre imaginary, post real, post imaginary]
    // [size / 2].
    alignas(64) float rotations[(kLines + kShortLines + 64) * 2];
    // FFT twiddles: exp(-2 pi i s j / (4 m)) of the radix-4 passes over sub-blocks of m = 4, 16 and 64, at 2 (m - 4)
    // as [s - 1][real, imaginary][j]; exp(-2 pi i j / 512) and exp(-2 pi i j / 32) of the radix-2 passes, as [real,
    // imaginary][j].
    alignas(64) float four[504];
    float two[2][kLines / 4];
    float two32[2][16];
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
    alignas(64) float coefficient[kLines];
};

// A canonical Huffman codebook of the core (aac.cpp).
struct Canonical {
    alignas(16) i32 limit[20]; // by length - 1, then 2^19 (above every w)
    i32 offset[19];            // by length - 1: the symbol index of its codeword 0 (first symbol - first codeword)
};

// ---- SBR (aac_sbr.cpp) ----------------------------------------------------------------------------------------------

constexpr u32 kMaximumEnvelopes = 5;
constexpr u32 kHighBands = 48; // the most QMF bands SBR replicates

struct SbrHeader {
    u8 amp_res, start_freq, stop_freq, xover_band, freq_scale, alter_scale, noise_bands;
    u8 limiter_bands, limiter_gains, interpol_freq, smoothing_mode;
};
// The frequency band tables of a header, as QMF band borders (ISO/IEC 14496-3 4.6.18.3), and the patches of the HF
// generator (4.6.18.6.3).
struct SbrTables {
    u8 k0, kx, m, n_high, n_low, n_noise, n_limit, patches;
    u8 high[kHighBands + 1], low[kHighBands / 2 + 2], noise[6], limit[kHighBands / 2 + 8];
    u8 patch_bands[6], patch_start[6];
};
// One channel's SBR data of the frame, as the bitstream gave it (the envelope and noise values already delta-decoded).
struct SbrFrame {
    u8 frame_class, envelopes, noises, amp_res, transient; // transient: l_A + 1, 0 for none
    u8 borders[kMaximumEnvelopes + 1], noise_borders[3], resolution[kMaximumEnvelopes];
    u8 time_delta[kMaximumEnvelopes], noise_time_delta[2];
    u8 invf[5], harmonic_flag, harmonic[kHighBands];
    u8 envelope[kMaximumEnvelopes][kHighBands];
    u8 noise[2][5];
};
// One channel's memory across frames. The filter banks' arrays start on cache lines.
struct SbrChannel {
    // Of the previous frame, as the parse of the next one reads them.
    u8 envelope[kHighBands], noise[5], resolution, envelopes, transient, end, invf[5];
    u8 sines[kHighBands]; // the sinusoids of the last envelope, per QMF band above kx
    u32 noise_index, sine_index;
    float chirp[5];
    alignas(64) float gains[42][kHighBands], noise_levels[42][kHighBands]; // per slot + 4, the last 4 slots kept
    alignas(64) float input[288 + aac::kLines];                           // the analysis bank's history and frame
    alignas(64) float low_re[40][32], low_im[40][32]; // X_low: 8 slots of history and the frame's 32
    alignas(64) float x_re[38][kBands], x_im[38][kBands]; // the synthesis bank's input, 6 slots carried over
    alignas(64) float synthesis[1152 + 32 * 128];
};

// ---- PS (aac_ps.cpp) ----------------------------------------------------------------------------------------------

constexpr u32 kPsBands = 20;  // parameter bands of the baseline decoder
constexpr u32 kHybridBands = 71;
constexpr u32 kHybridRow = 72; // the hybrid signals' rows: 71 bands and a zero, whole vectors of eight
constexpr u32 kAllpassBands = 30;
constexpr u32 kAllpassRow = 32; // the all-pass rows and coefficients: 30 bands and zeros, whole vectors of eight

struct PsFrame {
    bool present;
    u8 enable_iid, iid_quant, iid_bands, enable_icc, icc_bands, enable_extension, envelopes;
    i8 borders[6];
    i8 iid[5][34], icc[5][34];
};
struct Ps {
    bool started;
    u8 enable_iid, iid_quant, iid_bands, enable_icc, icc_bands, enable_extension;
    i8 iid[34], icc[34]; // the last envelope's, for the next frame's time deltas
    float mix[4][kPsBands]; // the last envelope's mixing matrix
    float peak[kPsBands], power[kPsBands], peak_difference[kPsBands];
    float history_re[6][3], history_im[6][3]; // QMF bands 0..2 of the last 6 slots, for the hybrid filters
    alignas(64) float s_re[14 + kSlots][kHybridRow], s_im[14 + kSlots][kHybridRow]; // 14 slots of history
    alignas(64) float allpass_re[3][5 + kSlots][kAllpassRow], allpass_im[3][5 + kSlots][kAllpassRow];
    // The frame's work: the decorrelated signal, the transient gains, the mixing matrices per hybrid band.
    alignas(64) float d_re[kSlots][kHybridRow], d_im[kSlots][kHybridRow];
    float transient[kSlots][kPsBands], band_mix[4][kHybridRow], band_step[4][kHybridRow];
    // Tables.
    float matrices[46][8][4];
    alignas(32) float hybrid_re[7][8], hybrid_im[7][8]; // [tap][band]: the eight bands of a tap in one vector
    // The decorrelator per all-pass band: the fractional delay, each link's fractional delay and its coefficient
    // (the link's all-pass factor times the band's decay slope).
    float fraction_re[kAllpassRow], fraction_im[kAllpassRow];
    float link_re[3][kAllpassRow], link_im[3][kAllpassRow], link_gain[3][kAllpassRow];
};

struct Sbr {
    u32 rate;                    // the output rate
    bool started, reset;         // a valid header seen; its tables changed this frame
    bool present, coupling;      // the frame carried SBR data; its stereo coupling
    bool header_present, staged_reset;
    u8 kx_previous, m_previous;
    SbrHeader header, staged_header;
    SbrTables tables, staged_tables;
    SbrFrame frame[2];
    PsFrame ps_frame;
    SbrChannel channel[2];
    Ps ps;
    // The frame's work.
    // The HF generator's output, rows of 64 bands and 4 floats of slack for its four-band steps.
    alignas(64) float high_re[38][kBands + 4], high_im[38][kBands + 4];
    float alpha_re[2][32], alpha_im[2][32];
    float levels[2][kMaximumEnvelopes][kHighBands], floors[2][2][5]; // dequantized, per band of their tables
    float energy[kMaximumEnvelopes][kHighBands], noise[kMaximumEnvelopes][kHighBands];
    float gain[kMaximumEnvelopes][kHighBands], noise_gain[kMaximumEnvelopes][kHighBands];
    float sine_gain[kMaximumEnvelopes][kHighBands];
    alignas(64) float work[3][kBands];
    // Tables.
    alignas(64) float analysis_window[320], synthesis_window[640];
    float noise_table[512][2];
    u32 codes[604 + 210];
};

void sbr_initialize(Sbr& s, u32 rate) noexcept;
void sbr_reset(Sbr& s) noexcept;
// Parses an SBR extension payload of `bits` bits (after its type) for `channels` core channels into the frame's data.
AacError sbr_parse(Sbr& s, Bits& b, u32 bits, bool crc, u32 channels) noexcept;
// The frame's SBR (and PS) over the core's output `pcm`: 2048 samples per output channel into `out`.
void sbr_apply(Aac& d, float (*out)[2 * aac::kLines]) noexcept;

void ps_initialize(Ps& p) noexcept;
AacError ps_parse(Sbr& s, Bits& b, u32 bits) noexcept;
// Turns the mono QMF signal of channel 0 into the stereo pair of channels 0 and 1; `top` is kx + M.
void ps_apply(Sbr& s, u32 top) noexcept;

} // namespace maicord::aac

namespace maicord {

struct Aac {
    u32 channels, core_channels, rate_index; // the output's channels, the core's, the core's frequency index
    bool sbr;
    u32 random_state, staged_random;
    u8 shape[2];
    aac::Channel channel[2];
    u8 mid_side[aac::kMaximumBands];
    i16 quantized[aac::kLines]; // escapes reach 8191, pulses 15 more
    // The filter bank's arrays start on cache lines.
    alignas(64) float overlap[2][aac::kLines];
    alignas(64) float pcm[2][aac::kLines];      // the core's output of the frame
    alignas(64) float windows[2 * aac::kLines]; // the eight short windows of a frame, overlapped
    alignas(64) float spectrum[aac::kLines];    // a DCT-IV's output
    aac::Transform transform;
    // Tables.
    aac::Canonical books[12];
    alignas(64) float power43[aac::kPowerEntries];
    alignas(64) float rise_long[2][aac::kLines]; // [0] sine, [1] Kaiser-Bessel-derived
    alignas(64) float rise_stop[2][aac::kLines]; // zeros, the short rise, ones: the left half of a stop window
    alignas(64) float rise_short[2][aac::kShortLines];
    u16 long_bands[52], short_bands[16]; // the scalefactor band offsets at the core's frequency, count + 1 each
    u8 long_count, short_count;
    // SBR and PS, last: an AAC-LC decoder's memory ends before them. On a cache line, as the filter banks' rows are.
    alignas(64) float output[2][2 * aac::kLines];
    aac::Sbr sbr_state;
};

} // namespace maicord
