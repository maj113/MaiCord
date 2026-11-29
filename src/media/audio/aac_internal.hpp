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
constexpr u32 kPowerEntries = 256; // of the q^(4/3) table; larger values (to 8191, rare) are computed
constexpr u32 kSlots = 32;         // QMF time slots of a frame
constexpr u32 kBands = 64;         // QMF bands of the synthesis bank (32 in the analysis bank)
constexpr double kPi = 3.14159265358979323846;

// The frame's bits through a 64-bit window: the unread bits lie at its top, `count` of them accounted for. The frame
// has 16 zero bytes after its end (the decoder reads its own copy): fill() tops the window up to 56 bits or more from
// the 8 bytes at `next` without a test for the end, a reader fills once and then reads `window` and advances up to
// 32 bits, and a read past the end gives zeros and shows as error(). (The bit buffer that reloads whole bytes
// without a branch on the bit count: F. Giesen, "Reading bits in far too many ways", 2018, the look-ahead window.)
struct Bits {
    const u8* data;
    const u8* next;
    const u8* end;
    u64 window;
    u32 count;

    __forceinline void fill() noexcept {
        u64 word;
        __builtin_memcpy(&word, next, 8);
        window |= __builtin_bswap64(word) >> count;
        next += (63 - count) >> 3;
        count |= 56;
        next = next > end + 8 ? end + 8 : next; // inside the zeros: then position() stays past total()
    }
    __forceinline void advance(u32 n) noexcept { // n <= 32, after a fill
        window <<= n;
        count -= n;
    }
    u32 get(u32 n) noexcept; // 1 <= n <= 25; a call, so that the parsers' many reads stay small
    u32 total() const noexcept {
        return static_cast<u32>(end - data) * 8;
    }
    u32 position() const noexcept {
        return static_cast<u32>(next - data) * 8 - count;
    }
    bool error() const noexcept { // a read past the frame's end; it stays
        return position() > total();
    }
    // To bit `position` of the frame; past its end is an error.
    void seek(u32 position) noexcept;
    void skip(u32 bits) noexcept { // any count of bits
        seek(position() + bits);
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
// With the System V calling convention on Windows too: a Windows function saves the vector registers xmm6..15 that
// it uses, here 20 moves in each of the 192 transforms of an HE-AAC frame; a System V callee saves none, and the
// callers keep nothing in them across the call (HE-AAC and HE-AAC v2 2.6% faster).
__attribute__((sysv_abi)) void dct4(Transform& t, const float* in, float* out, u32 size) noexcept;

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
    alignas(64) float coefficient[kLines + 4]; // read_band reads and writes four floats at a pair
};

// A canonical Huffman codebook of the core (aac.cpp), for its codewords longer than kCodeBits.
struct Canonical {
    i32 limit[19];  // by length - 1: the end of its codewords, extended to 19 bits
    i32 offset[19]; // by length - 1: the symbol index of its codeword 0 (first symbol - first codeword)
};
// The bits that index a book's table of short codewords: 9 (12 KB of tables) was as fast as 10 and 1% ahead of 8 on
// the transient fixture.
constexpr u32 kCodeBits = 9;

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
    alignas(64) float gains[4][2][kHighBands]; // the gains and noise levels of the last 4 slots, for the smoothing
    alignas(64) float input[288 + 288]; // the analysis bank's history, and the frame's start after it
    // X_low: 8 slots of history and the frame's 32, and a row of slack: the patches' whole vectors read past its bands.
    alignas(64) float low_re[40 + 1][32], low_im[40 + 1][32];
    // The high band, 6 slots carried over: band kx at column 8, 8 floats of slack at each end for whole vectors.
    alignas(64) float high_re[38][8 + kHighBands + 8], high_im[38][8 + kHighBands + 8];
    alignas(64) float x_re[kSlots][kBands], x_im[kSlots][kBands]; // X of the frame, the synthesis bank's input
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
    u8 top, shrunk; // the last frame's kx + M; frames left that clear the memories above a range that shrank
    i8 iid[34], icc[34]; // the last envelope's, for the next frame's time deltas
    float mix[4][kPsBands]; // the last envelope's mixing matrix
    float peak[kPsBands], power[kPsBands], peak_difference[kPsBands];
    float history_re[6][3], history_im[6][3]; // QMF bands 0..2 of the last 6 slots, for the hybrid filters
    alignas(64) float s_re[14 + kSlots][kHybridRow], s_im[14 + kSlots][kHybridRow]; // 14 slots of history
    alignas(64) float allpass_re[3][5 + kSlots][kAllpassRow], allpass_im[3][5 + kSlots][kAllpassRow];
    // The frame's work: the decorrelated signal, the transient gains, the mixing matrices per hybrid band.
    alignas(64) float d_re[kSlots][kHybridRow], d_im[kSlots][kHybridRow];
    float transient[kSlots][kPsBands];
    alignas(32) float band_mix[4][kHybridRow + 8], band_step[4][kHybridRow + 8]; // expand()'s rows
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
    // The HF generator's predictors [a0 real, a0 imaginary, a1 real, a1 imaginary], with slack for whole vectors.
    float alpha[4][32 + 8];
    float levels[2][kMaximumEnvelopes][kHighBands], floors[2][2][5]; // dequantized, per band of their tables
    float energy[kMaximumEnvelopes][kHighBands], noise[kMaximumEnvelopes][kHighBands];
    float gains[kMaximumEnvelopes][2][kHighBands]; // per envelope: the gains, the noise levels
    float sine_gain[kMaximumEnvelopes][kHighBands];
    alignas(64) float work[3][kBands];
    // Tables.
    alignas(64) float analysis_window[320], synthesis_window[640];
    float noise_re[512 + kHighBands], noise_im[512 + kHighBands];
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
    u8 shape[2], edge_shape; // the last frame's window shapes; the shape of rise_edge plus 1, 0 for none
    aac::Channel channel[2];
    u8 mid_side[aac::kMaximumBands];
    // The filter bank's arrays start on cache lines.
    alignas(64) float overlap[2][aac::kLines];
    // The core's output of the frame. Before that, its bytes hold the frame being decoded and zeros after it (Bits).
    alignas(64) float pcm[2][aac::kLines + 8];
    alignas(64) float windows[2 * aac::kLines]; // the eight short windows of a frame, overlapped
    alignas(64) float spectrum[aac::kLines];    // a DCT-IV's output
    aac::Transform transform;
    // Tables.
    // Per book and the stream's next kCodeBits bits: symbol row << 5 | bits to pass (the codeword and the sign
    // bits of its values), zero where the codeword is longer; then the books for those.
    alignas(64) u16 codewords[12][1 << aac::kCodeBits];
    aac::Canonical books[12];
    float power43[aac::kPowerEntries];
    // Per spectral symbol and per set of sign bits (build_symbols). A pair has one row of two values, a quadruple
    // (the first 324 symbols) two rows; read_band loads two rows, so one more follows.
    alignas(16) float symbol_power[2 * 324 + 917 + 1][2];
    u8 symbol_signs[2 * 324 + 917];
    u8 sign_lanes[256][4];
    alignas(64) float rise_long[2][aac::kLines]; // [0] sine, [1] Kaiser-Bessel-derived
    alignas(64) float rise_short[2][aac::kShortLines];
    alignas(64) float rise_edge[aac::kLines]; // zeros, a short rise, ones: the left half of a stop window
    u16 long_bands[52], short_bands[16]; // the scalefactor band offsets at the core's frequency, count + 1 each
    u8 long_count, short_count;
    // SBR and PS, last: an AAC-LC decoder's memory ends before them. On a cache line, as the filter banks' rows are.
    alignas(64) float output[2][2 * aac::kLines];
    aac::Sbr sbr_state;
};

} // namespace maicord
