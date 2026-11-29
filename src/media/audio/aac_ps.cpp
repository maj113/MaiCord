// Parametric stereo (ISO/IEC 14496-3 8.6.4), the baseline decoder of the HE-AAC v2 profile (8.A): 20 stereo bands
// (34-band parameters mapped onto them), mixing procedure Ra, no IPD/OPD (their extension is skipped). The mono QMF
// signal of SBR is split into 71 hybrid bands (QMF band 0 into six, bands 1 and 2 into two each), decorrelated by
// fractional-delay all-pass filters with transient attenuation, mixed per stereo band and envelope into left and
// right, and merged back into QMF bands. The hybrid signals are kept slot by row, band by column, so each step runs
// over the bands of a slot.
#include "aac_internal.hpp"

namespace maicord::aac {
namespace {

// The stereo band of each hybrid band (Table 8.48): hybrid bands 0..3 have bands 1, 0, 0, 1; hybrid bands 4..15 have
// bands 2..13; bands 14..19 start at these hybrid bands, and band 19 ends at the last.
constexpr u8 kBandStart[7] = {16, 18, 21, 25, 30, 42, 71};

// A value per stereo band at each of its hybrid bands; `hybrid` has room for kHybridRow + 8 floats.
void expand(const float* bands, float* hybrid) noexcept {
    hybrid[0] = bands[1], hybrid[1] = bands[0], hybrid[2] = bands[0], hybrid[3] = bands[1];
    store8(hybrid + 4, load8(bands + 2));
    store4(hybrid + 12, load4(bands + 10));
    for (u32 i = 14; i < kPsBands; ++i)
        for (u32 k = kBandStart[i - 14]; k < kBandStart[i - 13]; k += 8)
            store8(hybrid + k, splat8(bands[i])); // past the band's end: the next band writes over it
}

// QMF bands 3..63 are hybrid bands 10..70: seven vectors of eight from QMF band 3, and one that ends at band 63.
__forceinline u32 chunk(u32 j) noexcept {
    return j < 7 ? 3 + 8 * j : kBands - 8;
}
// The centre frequencies of the ten hybrid bands of QMF bands 0..2, in eighths of a QMF band (Table 8.47).
constexpr i8 kHybridCentres[10] = {-3, -1, 1, 3, 5, 7, 10, 14, 18, 22};
// The hybrid filters' prototypes, taps 0..6 of 13 (symmetric): QMF band 0 into eight bands; bands 1 and 2 into two,
// whose taps 1, 3 and 5 are the only nonzero ones beside the centre tap 1/2.
constexpr float kPrototype8[7] = {0.00746082949812f, 0.02270420949825f, 0.04546865930473f, 0.07266113929591f,
                                  0.09885108575264f, 0.11793710567217f, 0.125f};
constexpr float kPrototype2[3] = {0.01899487526049f, -0.07293139167538f, 0.30596630545168f};
// The IID steps in dB, positive half: default (7) and fine (15) resolution (Tables 8.33 and 8.34).
constexpr u8 kIidSteps[22] = {2, 4, 7, 10, 14, 18, 25, 2, 4, 6, 8, 10, 13, 16, 19, 22, 25, 30, 35, 40, 45, 50};
// acos of the eight ICC values 1, 0.937, 0.84118, 0.60092, 0.36764, 0, -0.589, -1 (Table 8.35).
constexpr float kIccAngles[8] = {0.0f, 0.35685527f, 0.57133466f, 0.92614472f, 1.1943263f, 1.57079633f, 2.2006171f,
                                 3.14159265f};
constexpr float kAllpass[3] = {0.65143905753106f, 0.56471812200776f, 0.48954165955695f};

// The PS codes in Sbr::codes: iid_df1, iid_dt1, iid_df0, iid_dt0, icc_df, icc_dt.
constexpr u16 kCodeStart[6] = {604, 665, 726, 755, 784, 799};
constexpr u8 kCodeSize[6] = {61, 61, 29, 29, 15, 15};
constexpr u8 kCodeOffset[6] = {30, 30, 14, 14, 7, 7};
constexpr u8 kParameterCounts[6] = {10, 20, 34, 10, 20, 34};
constexpr u8 kEnvelopeCounts[2][4] = {{0, 1, 2, 4}, {1, 2, 3, 4}};

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

// One kind of parameter of every envelope, each as deltas over frequency or over time; `low` and `high` bound it.
AacError read_parameters(const Sbr& s, Bits& b, u32 envelopes, i8 (*values)[34], const i8* before, u32 count,
                         u32 code, i32 low, i32 high) noexcept {
    for (u32 e = 0; e < envelopes; ++e) {
        const bool time = b.get(1);
        const i8* previous = e ? values[e - 1] : before;
        const u32 table = code + time;
        i32 v = 0;
        for (u32 j = 0; j < count; ++j) {
            const i32 delta = prefix_decode(s.codes + kCodeStart[table], kCodeSize[table], b) - kCodeOffset[table];
            v = time ? previous[j] + delta : v + delta;
            if (v < low || v > high)
                return AacError::invalid_stream;
            values[e][j] = static_cast<i8>(v);
        }
    }
    return b.error() ? AacError::truncated : AacError::none;
}

// The 34- or 10-band parameters on the 20 bands of the baseline decoder (8.A.3).
void map_to_20(const i8* in, u32 count, i8* out) noexcept {
    if (count == 34) {
        static constexpr u8 kPairs[20][2] = {{0, 1},   {1, 2},   {3, 4},   {4, 5},   {6, 7},   {8, 9},   {10, 10},
                                             {11, 11}, {12, 13}, {14, 15}, {16, 16}, {17, 17}, {18, 18}, {19, 19},
                                             {20, 21}, {22, 23}, {24, 25}, {26, 27}, {28, 31}, {32, 33}};
        for (u32 b = 0; b < 20; ++b) {
            const u32 first = kPairs[b][0], last = kPairs[b][1];
            if (b < 4) // thirds: twice the band of its side, once the shared one
                out[b] = static_cast<i8>(b & 1 ? (in[first] + 2 * in[last]) / 3 : (2 * in[first] + in[last]) / 3);
            else if (b == 18)
                out[b] = static_cast<i8>((in[28] + in[29] + in[30] + in[31]) / 4);
            else
                out[b] = static_cast<i8>((in[first] + in[last]) / 2);
        }
    } else {
        for (u32 b = 0; b < 20; ++b)
            out[b] = in[count == 10 ? b / 2 : b];
    }
}

} // namespace

AacError ps_parse(Sbr& s, Bits& b, u32 bits) noexcept {
    const u32 start = b.position();
    const Ps& p = s.ps;
    PsFrame& f = s.ps_frame;
    f.enable_iid = p.enable_iid, f.iid_quant = p.iid_quant, f.iid_bands = p.iid_bands;
    f.enable_icc = p.enable_icc, f.icc_bands = p.icc_bands, f.enable_extension = p.enable_extension;
    const bool header = b.get(1);
    if (header) {
        f.enable_iid = static_cast<u8>(b.get(1));
        if (f.enable_iid) {
            const u32 mode = b.get(3);
            if (mode > 5)
                return AacError::invalid_stream;
            f.iid_bands = kParameterCounts[mode];
            f.iid_quant = mode > 2;
        }
        f.enable_icc = static_cast<u8>(b.get(1));
        if (f.enable_icc) {
            const u32 mode = b.get(3);
            if (mode > 5)
                return AacError::invalid_stream;
            f.icc_bands = kParameterCounts[mode];
        }
        f.enable_extension = static_cast<u8>(b.get(1));
    }
    const u32 frame_class = b.get(1);
    u32 envelopes = kEnvelopeCounts[frame_class][b.get(2)];
    f.borders[0] = -1;
    for (u32 e = 1; e <= envelopes; ++e) {
        f.borders[e] = static_cast<i8>(frame_class ? b.get(5) : (e * kSlots >> (envelopes >> 1)) - 1);
        if (f.borders[e] < f.borders[e - 1])
            return AacError::invalid_stream;
    }
    clear_bytes(f.iid, sizeof(f.iid));
    clear_bytes(f.icc, sizeof(f.icc));
    AacError error = AacError::none;
    if (f.enable_iid) {
        const i32 limit = f.iid_quant ? 15 : 7;
        error = read_parameters(s, b, envelopes, f.iid, p.iid, f.iid_bands, f.iid_quant ? 0 : 2, -limit, limit);
    }
    if (error == AacError::none && f.enable_icc)
        error = read_parameters(s, b, envelopes, f.icc, p.icc, f.icc_bands, 4, 0, 7);
    if (error != AacError::none)
        return error;
    if (f.enable_extension) { // IPD and OPD: not in the baseline decoder
        u32 count = b.get(4);
        if (count == 15)
            count += b.get(8);
        b.skip(count * 8);
    }
    // A last envelope ending before the frame's end repeats the parameters to it.
    if (!envelopes || f.borders[envelopes] < static_cast<i8>(kSlots - 1)) {
        const i8* iid = envelopes ? f.iid[envelopes - 1] : p.iid;
        const i8* icc = envelopes ? f.icc[envelopes - 1] : p.icc;
        if (f.enable_iid)
            copy_bytes(f.iid[envelopes], iid, 34);
        if (f.enable_icc)
            copy_bytes(f.icc[envelopes], icc, 34);
        ++envelopes;
        f.borders[envelopes] = kSlots - 1;
    }
    f.envelopes = static_cast<u8>(envelopes);
    if (b.error())
        return AacError::truncated;
    if (b.position() - start > bits)
        return AacError::invalid_stream;
    f.present = header || p.started;
    return AacError::none;
}

void ps_initialize(Ps& p) noexcept {
    // The mixing matrices Ra per IID (default steps 0..14, fine 15..45) and ICC (8.6.4.6.2).
    for (u32 i = 0; i < 46; ++i) {
        const bool fine = i >= 15;
        const i32 index = fine ? static_cast<i32>(i) - 30 : static_cast<i32>(i) - 7;
        const i32 magnitude = index < 0 ? -index : index;
        const i32 db = magnitude ? kIidSteps[(fine ? 7 : 0) + magnitude - 1] : 0;
        const double c = exp2_of((index < 0 ? -db : db) / 20.0 * 3.32192809488736234787);
        const double c1 = 1.41421356237309504880 / __builtin_elementwise_sqrt(1.0 + c * c), c2 = c * c1;
        for (u32 icc = 0; icc < 8; ++icc) {
            const double alpha = 0.5 * kIccAngles[icc], beta = alpha * (c1 - c2) * 0.70710678118654752440;
            double cos_sum, sin_sum, cos_difference, sin_difference;
            cos_sin(beta + alpha, &cos_sum, &sin_sum);
            cos_sin(beta - alpha, &cos_difference, &sin_difference);
            p.matrices[i][icc][0] = static_cast<float>(c2 * cos_sum);
            p.matrices[i][icc][1] = static_cast<float>(c1 * cos_difference);
            p.matrices[i][icc][2] = static_cast<float>(c2 * sin_sum);
            p.matrices[i][icc][3] = static_cast<float>(c1 * sin_difference);
        }
    }
    // The eight-band hybrid filters: the prototype modulated to (q + 1/2) / 8 (8.6.4.3), stored tap by tap with the
    // eight bands side by side.
    for (u32 q = 0; q < 8; ++q)
        for (u32 n = 0; n < 7; ++n) {
            double c, s;
            cos_sin(2 * kPi * (q + 0.5) * (static_cast<double>(n) - 6) / 8, &c, &s);
            p.hybrid_re[n][q] = static_cast<float>(kPrototype8[n] * c);
            p.hybrid_im[n][q] = static_cast<float>(-kPrototype8[n] * s);
        }
    // The decorrelator's fractional delays per all-pass band, and its link coefficients: the all-pass factors times
    // the decay slope, 1 up to band 10 and 0.05 less for each band above (8.6.4.5.2).
    static constexpr double kLinks[3] = {0.43, 0.75, 0.347};
    for (u32 k = 0; k < kAllpassBands; ++k) {
        const double centre = k < 10 ? kHybridCentres[k] * 0.125 : k - 6.5;
        const float slope = minimum(1.0f, 1.0f - 0.05f * (static_cast<i32>(k) - 10));
        double c, s;
        cos_sin(-kPi * 0.39 * centre, &c, &s);
        p.fraction_re[k] = static_cast<float>(c), p.fraction_im[k] = static_cast<float>(s);
        for (u32 m = 0; m < 3; ++m) {
            cos_sin(-kPi * kLinks[m] * centre, &c, &s);
            p.link_re[m][k] = static_cast<float>(c), p.link_im[m][k] = static_cast<float>(s);
            p.link_gain[m][k] = kAllpass[m] * slope;
        }
    }
}
#pragma clang attribute pop

void ps_apply(Sbr& s, u32 top) noexcept {
    Ps& p = s.ps;
    PsFrame& f = s.ps_frame;
    if (f.present) {
        p.started = true;
        p.enable_iid = f.enable_iid, p.iid_quant = f.iid_quant, p.iid_bands = f.iid_bands;
        p.enable_icc = f.enable_icc, p.icc_bands = f.icc_bands, p.enable_extension = f.enable_extension;
    } else { // no PS data in the frame: the last parameters over the whole frame
        f.envelopes = 1;
        f.borders[0] = -1, f.borders[1] = kSlots - 1;
        copy_bytes(f.iid[0], p.iid, 34);
        copy_bytes(f.icc[0], p.icc, 34);
    }
    SbrChannel& left = s.channel[0];
    // The bands above the SBR range carry nothing: their filter memories start empty. They stay empty; only in the
    // frame where the range shrinks and in the next one (its first slots still carry the old range) is there work.
    const u32 first_silent = top + 7;
    p.shrunk = top < p.top ? 2 : p.shrunk;
    p.top = static_cast<u8>(top);
    for (u32 row = 0; p.shrunk && row < 14; ++row)
        for (u32 k = first_silent; k < kHybridBands; ++k)
            p.s_re[row][k] = p.s_im[row][k] = 0;
    for (u32 m = 0; p.shrunk && m < 3; ++m)
        for (u32 row = 0; row < 5; ++row)
            for (u32 k = first_silent; k < kAllpassBands; ++k)
                p.allpass_re[m][row][k] = p.allpass_im[m][row][k] = 0;
    p.shrunk -= p.shrunk != 0;
    // Hybrid analysis (8.6.4.3): QMF bands 0..2 of slots n - 6 .. n + 6 through the 13-tap filters, the others as
    // they are, into row 14 + n. The six slots after the frame's are X_low's (bands 0..2 lie below kx).
    float in_re[3][44], in_im[3][44];
    for (u32 band = 0; band < 3; ++band) {
        for (u32 j = 0; j < 6; ++j)
            in_re[band][j] = p.history_re[j][band], in_im[band][j] = p.history_im[j][band];
        for (u32 j = 0; j < 38; ++j) {
            in_re[band][6 + j] = j < kSlots ? left.x_re[j][band] : left.low_re[j + 2][band];
            in_im[band][6 + j] = j < kSlots ? left.x_im[j][band] : left.low_im[j + 2][band];
        }
        for (u32 j = 0; j < 6; ++j)
            p.history_re[j][band] = left.x_re[26 + j][band], p.history_im[j][band] = left.x_im[26 + j][band];
    }
    for (u32 n = 0; n < kSlots; ++n) {
        float* const s_re = p.s_re[14 + n];
        float* const s_im = p.s_im[14 + n];
        const float* x_re = in_re[0] + n;
        const float* x_im = in_im[0] + n;
        // The eight bands of QMF band 0 at once, band q in lane q; the taps j and 12 - j share a coefficient.
        F8 t_re = load8(p.hybrid_re[6]) * splat8(x_re[6]), t_im = load8(p.hybrid_re[6]) * splat8(x_im[6]);
        for (u32 j = 0; j < 6; ++j) {
            const F8 fr = load8(p.hybrid_re[j]), fi = load8(p.hybrid_im[j]);
            t_re += fr * splat8(x_re[j] + x_re[12 - j]) - fi * splat8(x_im[j] - x_im[12 - j]);
            t_im += fr * splat8(x_im[j] + x_im[12 - j]) + fi * splat8(x_re[j] - x_re[12 - j]);
        }
        static constexpr u8 kOrder[6][2] = {{6, 6}, {7, 7}, {0, 0}, {1, 1}, {2, 5}, {3, 4}};
        for (u32 i = 0; i < 6; ++i) {
            const u32 a = kOrder[i][0], c = kOrder[i][1];
            s_re[i] = a == c ? t_re[a] : t_re[a] + t_re[c];
            s_im[i] = a == c ? t_im[a] : t_im[a] + t_im[c];
        }
        for (u32 band = 1; band < 3; ++band) {
            const float* r = in_re[band] + n;
            const float* i = in_im[band] + n;
            const float centre_re = 0.5f * r[6], centre_im = 0.5f * i[6];
            float side_re = 0, side_im = 0;
            for (u32 j = 0; j < 3; ++j) {
                side_re += kPrototype2[j] * (r[2 * j + 1] + r[11 - 2 * j]);
                side_im += kPrototype2[j] * (i[2 * j + 1] + i[11 - 2 * j]);
            }
            // Band 1 lists its upper half first.
            const u32 plus = band == 1 ? 7 : 8, minus = band == 1 ? 6 : 9;
            s_re[plus] = centre_re + side_re, s_im[plus] = centre_im + side_im;
            s_re[minus] = centre_re - side_re, s_im[minus] = centre_im - side_im;
        }
        for (u32 j = 0; j < 8; ++j) {
            store8(s_re + 7 + chunk(j), load8(left.x_re[n] + chunk(j)));
            store8(s_im + 7 + chunk(j), load8(left.x_im[n] + chunk(j)));
        }
    }
    // Transient attenuation (8.6.4.5.1): per stereo band and slot, from the decay of the band's peak power.
    float(&gain)[kSlots][kPsBands] = p.transient;
    for (u32 n = 0; n < kSlots; ++n) {
        float energy[kHybridRow], power[kPsBands];
        for (u32 k = 0; k < kHybridRow; ++k)
            energy[k] = p.s_re[14 + n][k] * p.s_re[14 + n][k] + p.s_im[14 + n][k] * p.s_im[14 + n][k];
        // Stereo bands 0 and 1 take hybrid bands 1, 2 and 0, 3; bands 2..13 one each; the others a run each.
        power[0] = energy[1] + energy[2];
        power[1] = energy[0] + energy[3];
        for (u32 i = 2; i < 14; ++i)
            power[i] = energy[i + 2];
        for (u32 i = 14; i < kPsBands; ++i) {
            float sum = 0;
            for (u32 k = kBandStart[i - 14]; k < kBandStart[i - 13]; ++k)
                sum += energy[k];
            power[i] = sum;
        }
        for (u32 i = 0; i < kPsBands; ++i) {
            p.peak[i] = maximum(0.76592833836465f * p.peak[i], power[i]);
            p.power[i] += 0.25f * (power[i] - p.power[i]);
            p.peak_difference[i] += 0.25f * (p.peak[i] - power[i] - p.peak_difference[i]);
            const float denominator = 1.5f * p.peak_difference[i];
            gain[n][i] = denominator > p.power[i] ? p.power[i] / denominator : 1.0f;
        }
    }
    // Decorrelation (8.6.4.5.2): two slots of delay, a fractional delay and three all-pass links below band 30; 14
    // slots of delay up to band 42 and one above. Each step runs over the bands of a slot.
    for (u32 n = 0; n < kSlots; ++n) {
        float* const d_re = p.d_re[n];
        float* const d_im = p.d_im[n];
        float transient[kHybridRow + 8];
        expand(gain[n], transient);
        const float* const a_re = p.s_re[12 + n];
        const float* const a_im = p.s_im[12 + n];
        // Over whole rows of 32: bands 30 and 31 have zero coefficients, and the delays below overwrite their output.
        float re[kAllpassRow], im[kAllpassRow];
        for (u32 k = 0; k < kAllpassRow; ++k) {
            re[k] = a_re[k] * p.fraction_re[k] - a_im[k] * p.fraction_im[k];
            im[k] = a_re[k] * p.fraction_im[k] + a_im[k] * p.fraction_re[k];
        }
        for (u32 m = 0; m < 3; ++m) {
            const float* const link_re = p.allpass_re[m][n + 2 - m];
            const float* const link_im = p.allpass_im[m][n + 2 - m];
            float* const to_re = p.allpass_re[m][n + 5];
            float* const to_im = p.allpass_im[m][n + 5];
            const float* const g = p.link_gain[m];
            for (u32 k = 0; k < kAllpassRow; ++k) {
                const float next_re = link_re[k] * p.link_re[m][k] - link_im[k] * p.link_im[m][k] - g[k] * re[k];
                const float next_im = link_re[k] * p.link_im[m][k] + link_im[k] * p.link_re[m][k] - g[k] * im[k];
                to_re[k] = re[k] + g[k] * next_re;
                to_im[k] = im[k] + g[k] * next_im;
                re[k] = next_re, im[k] = next_im;
            }
        }
        for (u32 k = 0; k < kAllpassRow; ++k)
            d_re[k] = transient[k] * re[k], d_im[k] = transient[k] * im[k];
        // Bands 30..41 from 14 slots before, bands 42..70 from one slot before: two and four vectors of eight.
        static constexpr u8 kDelayed[6] = {30, 34, 42, 50, 58, 63};
        for (u32 i = 0; i < 6; ++i) {
            const u32 k = kDelayed[i], row = i < 2 ? n : 13 + n;
            store8(d_re + k, load8(transient + k) * load8(p.s_re[row] + k));
            store8(d_im + k, load8(transient + k) * load8(p.s_im[row] + k));
        }
    }
    // Mixing (8.6.4.6): per envelope, the matrices of its parameters, reached by linear steps from the previous ones.
    float(&mix)[4][kHybridRow + 8] = p.band_mix;
    float(&step)[4][kHybridRow + 8] = p.band_step;
    for (u32 e = 0; e < f.envelopes; ++e) {
        i8 iid[kPsBands], icc[kPsBands];
        map_to_20(f.iid[e], p.iid_bands, iid);
        map_to_20(f.icc[e], p.icc_bands, icc);
        float next[4][kPsBands];
        for (u32 b = 0; b < kPsBands; ++b) {
            const float* matrix =
                p.matrices[(p.enable_iid ? iid[b] : 0) + 7 + 23 * p.iid_quant][p.enable_icc ? icc[b] : 0];
            for (u32 i = 0; i < 4; ++i)
                next[i][b] = matrix[i];
        }
        const i32 from = f.borders[e], to = f.borders[e + 1];
        const float width = to > from ? 1.0f / static_cast<float>(to - from) : 1.0f;
        for (u32 i = 0; i < 4; ++i) {
            float steps[kPsBands];
            for (u32 b = 0; b < kPsBands; ++b)
                steps[b] = (next[i][b] - p.mix[i][b]) * width;
            expand(p.mix[i], mix[i]);
            expand(steps, step[i]);
        }
        for (i32 n = from + 1; n <= to; ++n) {
            for (u32 i = 0; i < 4; ++i)
                for (u32 k = 0; k < kHybridRow; k += 8)
                    store8(mix[i] + k, load8(mix[i] + k) + load8(step[i] + k));
            // Each output's real and imaginary parts, with hybrid synthesis: the hybrid bands of QMF bands 0..2
            // summed back, the others as they are, into the channel's QMF row.
            for (u32 side = 0; side < 2; ++side) {
                const float* const direct = mix[side];
                const float* const diffuse = mix[2 + side];
                for (u32 part = 0; part < 2; ++part) {
                    const float* const from_s = part ? p.s_im[14 + n] : p.s_re[14 + n];
                    const float* const from_d = part ? p.d_im[n] : p.d_re[n];
                    float* const x = part ? s.channel[side].x_im[n] : s.channel[side].x_re[n];
                    const auto mixed = [&](u32 k) noexcept {
                        return load8(direct + k) * load8(from_s + k) + load8(diffuse + k) * load8(from_d + k);
                    };
                    const F8 h = mixed(0), g = mixed(8);
                    x[0] = h[0] + h[1] + h[2] + h[3] + h[4] + h[5];
                    x[1] = h[6] + h[7];
                    x[2] = g[0] + g[1];
                    for (u32 j = 0; j < 8; ++j)
                        store8(x + chunk(j), mixed(7 + chunk(j)));
                }
            }
        }
        copy_bytes(p.mix, next, sizeof(p.mix));
    }
    copy_bytes(p.iid, f.iid[f.envelopes - 1], sizeof(p.iid));
    copy_bytes(p.icc, f.icc[f.envelopes - 1], sizeof(p.icc));
    // The filter memories move on by a frame.
    copy_bytes(p.s_re, p.s_re[kSlots], 14 * sizeof(p.s_re[0]));
    copy_bytes(p.s_im, p.s_im[kSlots], 14 * sizeof(p.s_im[0]));
    for (u32 m = 0; m < 3; ++m) {
        copy_bytes(p.allpass_re[m], p.allpass_re[m][kSlots], 5 * sizeof(p.allpass_re[m][0]));
        copy_bytes(p.allpass_im[m], p.allpass_im[m][kSlots], 5 * sizeof(p.allpass_im[m][0]));
    }
}

} // namespace maicord::aac
