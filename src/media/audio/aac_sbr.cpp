// Spectral band replication (ISO/IEC 14496-3 4.6.18), in the high-quality form: a complex 32-band QMF analysis of
// the core's output, the high band generated from the low band by patches and inverse filtering, its envelope, noise
// floor and sinusoids adjusted to the transmitted values, and a complex 64-band QMF synthesis at twice the core's rate.
// The data of a frame is parsed into Sbr::frame and applied after the whole frame parsed (aac.cpp); the parse reads
// the previous frame's values but writes none of them.
//
// Both QMF banks run on the decoder's 64-point DCT-IV (aac.cpp). The analysis of 64 windowed samples u(n) is
// X(k) = sum 2 u(n) exp(i pi / 64 (k + 1/2)(2 n - 1/2)), k < 32: with w(0) = u(0), w(2 j - 1) = u(j) and
// w(2 j) = -u(64 - j), the DCT-IV y of w gives Re X(k) = 2 y(k) and Im X(k) = -2 y(63 - k). The synthesis
// v(n) = 1/64 sum Re{X(k) exp(i pi / 128 (k + 1/2)(2 n - 255))}, n < 128, is (S(n) - C(n)) / 64 and v(127 - n) =
// (C(n) + S(n)) / 64, n < 64, with C the DCT-IV of Re X and S(n) = (-1)^n times the DCT-IV of Im X reversed.
#include "aac_internal.hpp"

namespace maicord::aac {
namespace {

#include "aac_sbr_tables.inc"

enum FrameClass : u8 { kFixFix = 0, kFixVar = 1, kVarFix = 2, kVarVar = 3 };
enum Code : u32 {
    kTimeEnvelope15,
    kFrequencyEnvelope15,
    kTimeBalance15,
    kFrequencyBalance15,
    kTimeEnvelope30,
    kFrequencyEnvelope30,
    kTimeBalance30,
    kFrequencyBalance30,
    kTimeNoise,
    kTimeNoiseBalance,
};
constexpr u16 kCodeStart[10] = {0, 121, 242, 291, 340, 403, 466, 491, 516, 579};
constexpr u8 kCodeOffset[10] = {60, 60, 24, 24, 31, 31, 12, 12, 31, 12};

i32 decode(const Sbr& s, Code code, Bits& b) noexcept {
    return prefix_decode(s.codes + kCodeStart[code], kSbrCodeSizes[code], b) - kCodeOffset[code];
}

} // namespace

// The setup code (the math, the band tables) runs once per stream or header, and the bitstream readers once per frame:
// they take the smallest code.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
// log2 and 2^x in double precision, for the band and mixing tables.
double log2_of(double x) noexcept {
    const u64 bits = __builtin_bit_cast(u64, x);
    const i32 exponent = static_cast<i32>((bits >> 52) & 2047) - 1023;
    const double m = __builtin_bit_cast(double, (bits & 0x000fffffffffffffull) | 0x3ff0000000000000ull);
    // ln m = 2 atanh((m - 1) / (m + 1)), the series in s^2 (s at most 1/3).
    const double s = (m - 1) / (m + 1), s2 = s * s;
    double term = s, sum = 0;
    for (u32 k = 1; k < 60; k += 2, term *= s2)
        sum += term / k;
    return exponent + 2 * sum / 0.69314718055994530942;
}
double exp2_of(double x) noexcept {
    const double whole = static_cast<double>(static_cast<i64>(x < 0 ? x - 1 : x));
    const double f = (x - whole) * 0.69314718055994530942;
    double term = 1, sum = 1;
    for (u32 k = 1; k < 30; ++k) {
        term *= f / k;
        sum += term;
    }
    return sum * __builtin_bit_cast(double, static_cast<u64>(static_cast<i64>(whole) + 1023) << 52);
}

namespace {

// INT(x + 0.5) of the standard, for positive x.
i32 round_of(double x) noexcept {
    return static_cast<i32>(x + 0.5);
}

// ---- Frequency band tables (4.6.18.3) ------------------------------------------------------------------------------

// Insertion sort: at most 48 values.
template <typename T> void sort_ascending(T* v, u32 count) noexcept {
    for (u32 i = 1; i < count; ++i)
        for (u32 j = i; j > 0 && v[j - 1] > v[j]; --j) {
            const T swap = v[j];
            v[j] = v[j - 1];
            v[j - 1] = swap;
        }
}

// The widths of `count` bands from `start` to `stop`, logarithmically spaced, ascending.
void make_bands(i32* widths, u32 start, u32 stop, u32 count) noexcept {
    const double ratio = log2_of(static_cast<double>(stop) / start);
    i32 previous = static_cast<i32>(start);
    for (u32 k = 1; k <= count; ++k) {
        const i32 present = k == count ? static_cast<i32>(stop) : round_of(start * exp2_of(ratio * k / count));
        widths[k - 1] = present - previous;
        previous = present;
    }
    sort_ascending(widths, count);
}

bool in_list(const u8* list, u32 count, u32 value) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (list[i] == value)
            return true;
    return false;
}

// The master table, the derived tables, the patches and the limiter table of header `h` at output rate `rate`;
// false when the header breaks the standard's limits.
bool build_tables(const SbrHeader& h, u32 rate, SbrTables& t) noexcept {
    const u32 row = rate == 16000 ? 0 : rate == 22050 ? 1 : rate == 24000 ? 2 : rate == 32000 ? 3 : 4;
    const u32 temp = rate < 32000 ? 3000 : 4000;
    const u32 start_min = ((temp << 7) + (rate >> 1)) / rate, stop_min = ((temp << 8) + (rate >> 1)) / rate;
    const i32 k0 = static_cast<i32>(start_min) + kSbrStartOffsets[row][h.start_freq];
    i32 k2;
    if (h.stop_freq < 14) {
        i32 widths[13];
        make_bands(widths, stop_min, 64, 13);
        k2 = static_cast<i32>(stop_min);
        for (u32 k = 0; k < h.stop_freq; ++k)
            k2 += widths[k];
    } else {
        k2 = (h.stop_freq == 14 ? 2 : 3) * k0;
    }
    k2 = minimum(k2, 64);
    if (k0 < 1 || k2 - k0 > (rate <= 32000 ? 48 : rate == 44100 ? 35 : 32) || k2 <= k0)
        return false;
    u8 master[kHighBands + 1];
    i32 count;
    if (!h.freq_scale) {
        const i32 dk = h.alter_scale + 1;
        count = ((k2 - k0 + (dk & 2)) >> dk) << 1;
        if (count <= 0 || h.xover_band >= count)
            return false;
        i32 widths[kHighBands + 1];
        for (i32 k = 1; k <= count; ++k)
            widths[k] = dk;
        const i32 rest = k2 - k0 - count * dk;
        if (rest < 0) {
            --widths[1];
            widths[2] -= rest < -1;
        } else if (rest) {
            ++widths[count];
        }
        master[0] = static_cast<u8>(k0);
        for (i32 k = 1; k <= count; ++k)
            master[k] = static_cast<u8>(master[k - 1] + widths[k]);
    } else {
        const u32 half_bands = 7 - h.freq_scale;
        const bool two_regions = 49 * k2 > 110 * k0;
        const i32 k1 = two_regions ? 2 * k0 : k2;
        const i32 count0 = round_of(half_bands * log2_of(static_cast<double>(k1) / k0)) * 2;
        if (count0 <= 0 || count0 > static_cast<i32>(kHighBands))
            return false;
        i32 widths0[kHighBands];
        make_bands(widths0, static_cast<u32>(k0), static_cast<u32>(k1), static_cast<u32>(count0));
        if (widths0[0] <= 0)
            return false;
        count = count0;
        master[0] = static_cast<u8>(k0);
        for (i32 k = 0; k < count0; ++k)
            master[k + 1] = static_cast<u8>(master[k] + widths0[k]);
        if (two_regions) {
            const double warp = h.alter_scale ? 1.0 / 1.3 : 1.0;
            const i32 count1 = round_of(half_bands * warp * log2_of(static_cast<double>(k2) / k1)) * 2;
            if (count1 <= 0 || count0 + count1 > static_cast<i32>(kHighBands))
                return false;
            i32 widths1[kHighBands];
            make_bands(widths1, static_cast<u32>(k1), static_cast<u32>(k2), static_cast<u32>(count1));
            if (widths1[0] < widths0[count0 - 1]) {
                const i32 change =
                    minimum(widths0[count0 - 1] - widths1[0], (widths1[count1 - 1] - widths1[0]) >> 1);
                widths1[0] += change;
                widths1[count1 - 1] -= change;
                sort_ascending(widths1, static_cast<u32>(count1));
            }
            if (widths1[0] <= 0)
                return false;
            for (i32 k = 0; k < count1; ++k)
                master[count0 + k + 1] = static_cast<u8>(master[count0 + k] + widths1[k]);
            count += count1;
        }
        if (h.xover_band >= count)
            return false;
    }
    // The derived tables.
    t.k0 = static_cast<u8>(k0);
    t.n_high = static_cast<u8>(count - h.xover_band);
    t.n_low = static_cast<u8>((t.n_high + 1) >> 1);
    for (u32 k = 0; k <= t.n_high; ++k)
        t.high[k] = master[h.xover_band + k];
    t.kx = t.high[0];
    t.m = static_cast<u8>(t.high[t.n_high] - t.kx);
    if (t.kx + t.m > 64 || t.kx > 32 || t.m > kHighBands)
        return false;
    const u32 odd = t.n_high & 1;
    t.low[0] = t.high[0];
    for (u32 k = 1; k <= t.n_low; ++k)
        t.low[k] = t.high[2 * k - odd];
    const i32 noises = maximum(1, round_of(h.noise_bands * log2_of(static_cast<double>(k2) / t.kx)));
    if (noises > 5)
        return false;
    t.n_noise = static_cast<u8>(noises);
    t.noise[0] = t.low[0];
    for (u32 k = 1, at = 0; k <= t.n_noise; ++k) {
        at += (t.n_low - at) / (t.n_noise + 1 - k);
        t.noise[k] = t.low[at];
    }
    // The patches (Figure 4.46).
    const u32 goal = ((1000u << 11) + (rate >> 1)) / rate;
    u32 k = 0, msb = t.k0, usb = t.kx, last_k = ~0u, last_msb = ~0u, sb = 0;
    if (goal < static_cast<u32>(t.kx + t.m))
        while (master[k] < goal)
            ++k;
    else
        k = static_cast<u32>(count);
    t.patches = 0;
    do {
        if (k == last_k && msb == last_msb)
            return false;
        last_k = k;
        last_msb = msb;
        // From k down, the first border whose patch fits below the source's top.
        u32 odd_start = 0;
        for (i32 i = static_cast<i32>(k); i >= 0; --i) {
            sb = master[i];
            odd_start = (sb + t.k0) & 1;
            if (sb <= t.k0 - 1 + msb - odd_start)
                break;
        }
        if (t.patches > 5)
            return false;
        const u32 bands = sb > usb ? sb - usb : 0;
        if (bands + odd_start > t.k0)
            return false;
        t.patch_bands[t.patches] = static_cast<u8>(bands);
        t.patch_start[t.patches] = static_cast<u8>(t.k0 - odd_start - bands);
        if (bands) {
            usb = sb;
            msb = sb;
            ++t.patches;
        } else {
            msb = t.kx;
        }
        if (master[k] - sb < 3)
            k = static_cast<u32>(count);
    } while (sb != static_cast<u32>(t.kx + t.m));
    if (t.patches > 1 && t.patch_bands[t.patches - 1] < 3)
        --t.patches;
    if (!t.patches) // six stay: the standard's limit is five, the Coding Technologies check streams use six
        return false;
    // The limiter bands (4.6.18.3.6): the low table and the patch borders, merged where they are closer than the
    // octave fraction, keeping patch borders.
    if (h.limiter_bands) {
        static constexpr float kFraction[3] = {1.32715174233856803909f, 1.18509277094158210129f,
                                               1.11987160404675912501f};
        u8 borders[7];
        borders[0] = t.kx;
        for (u32 p = 1; p <= t.patches; ++p)
            borders[p] = static_cast<u8>(borders[p - 1] + t.patch_bands[p - 1]);
        u32 n = t.n_low + 1;
        for (u32 i = 0; i < n; ++i)
            t.limit[i] = t.low[i];
        for (u32 p = 1; p < t.patches; ++p)
            t.limit[n++] = borders[p];
        sort_ascending(t.limit, n);
        u32 count_limit = n - 1, out = 0, in = 1;
        const float fraction = kFraction[h.limiter_bands - 1];
        while (out < count_limit) {
            if (t.limit[in] >= t.limit[out] * fraction) {
                t.limit[++out] = t.limit[in++];
            } else if (t.limit[in] == t.limit[out] || !in_list(borders, t.patches + 1, t.limit[in])) {
                ++in;
                --count_limit;
            } else if (!in_list(borders, t.patches + 1, t.limit[out])) {
                t.limit[out] = t.limit[in++];
                --count_limit;
            } else {
                t.limit[++out] = t.limit[in++];
            }
        }
        t.n_limit = static_cast<u8>(count_limit);
    } else {
        t.limit[0] = t.low[0];
        t.limit[1] = t.low[t.n_low];
        t.n_limit = 1;
    }
    return true;
}

// ---- The bitstream (4.4.2.8) ---------------------------------------------------------------------------------------

void read_header(Bits& b, SbrHeader& h) noexcept {
    h.amp_res = static_cast<u8>(b.get(1));
    h.start_freq = static_cast<u8>(b.get(4));
    h.stop_freq = static_cast<u8>(b.get(4));
    h.xover_band = static_cast<u8>(b.get(3));
    b.get(2);
    const bool extra1 = b.get(1), extra2 = b.get(1);
    h.freq_scale = static_cast<u8>(extra1 ? b.get(2) : 2);
    h.alter_scale = static_cast<u8>(extra1 ? b.get(1) : 1);
    h.noise_bands = static_cast<u8>(extra1 ? b.get(2) : 2);
    h.limiter_bands = static_cast<u8>(extra2 ? b.get(2) : 2);
    h.limiter_gains = static_cast<u8>(extra2 ? b.get(2) : 2);
    h.interpol_freq = static_cast<u8>(extra2 ? b.get(1) : 1);
    h.smoothing_mode = static_cast<u8>(extra2 ? b.get(1) : 1);
}

AacError read_grid(Bits& b, SbrFrame& f, u8 amp_res) noexcept {
    static constexpr u8 kPointerBits[6] = {0, 1, 2, 2, 3, 3};
    f.amp_res = amp_res;
    f.frame_class = static_cast<u8>(b.get(2));
    u32 envelopes, pointer = 0;
    u8* t = f.borders;
    switch (f.frame_class) {
    case kFixFix: {
        envelopes = 1u << b.get(2);
        if (envelopes > 4)
            return AacError::invalid_stream;
        if (envelopes == 1)
            f.amp_res = 0;
        const u32 step = (16 + (envelopes >> 1)) / envelopes;
        t[0] = 0;
        for (u32 e = 1; e < envelopes; ++e)
            t[e] = static_cast<u8>(t[e - 1] + step);
        t[envelopes] = 16;
        const u8 resolution = static_cast<u8>(b.get(1));
        for (u32 e = 0; e < envelopes; ++e)
            f.resolution[e] = resolution;
        break;
    }
    case kFixVar: {
        const u32 end = 16 + b.get(2), relative = b.get(2);
        envelopes = relative + 1;
        t[0] = 0;
        t[envelopes] = static_cast<u8>(end);
        for (u32 e = relative; e > 0; --e)
            t[e] = static_cast<u8>(t[e + 1] - 2 * b.get(2) - 2);
        pointer = b.get(kPointerBits[envelopes]);
        for (u32 e = 0; e < envelopes; ++e)
            f.resolution[envelopes - 1 - e] = static_cast<u8>(b.get(1));
        break;
    }
    case kVarFix: {
        t[0] = static_cast<u8>(b.get(2));
        const u32 relative = b.get(2);
        envelopes = relative + 1;
        for (u32 e = 0; e < relative; ++e)
            t[e + 1] = static_cast<u8>(t[e] + 2 * b.get(2) + 2);
        t[envelopes] = 16;
        pointer = b.get(kPointerBits[envelopes]);
        for (u32 e = 0; e < envelopes; ++e)
            f.resolution[e] = static_cast<u8>(b.get(1));
        break;
    }
    default: {
        t[0] = static_cast<u8>(b.get(2));
        const u32 end = 16 + b.get(2), lead = b.get(2), trail = b.get(2);
        envelopes = lead + trail + 1;
        if (envelopes > kMaximumEnvelopes)
            return AacError::invalid_stream;
        for (u32 e = 0; e < lead; ++e)
            t[e + 1] = static_cast<u8>(t[e] + 2 * b.get(2) + 2);
        t[envelopes] = static_cast<u8>(end);
        for (u32 e = envelopes - 1; e > lead; --e)
            t[e] = static_cast<u8>(t[e + 1] - 2 * b.get(2) - 2);
        pointer = b.get(kPointerBits[envelopes]);
        for (u32 e = 0; e < envelopes; ++e)
            f.resolution[e] = static_cast<u8>(b.get(1));
        break;
    }
    }
    if (pointer > envelopes + 1)
        return AacError::invalid_stream;
    for (u32 e = 0; e < envelopes; ++e)
        if (t[e] >= t[e + 1] || t[e + 1] > 19)
            return AacError::invalid_stream;
    f.envelopes = static_cast<u8>(envelopes);
    f.noises = static_cast<u8>(envelopes > 1 ? 2 : 1);
    f.noise_borders[0] = t[0];
    f.noise_borders[f.noises] = t[envelopes];
    if (f.noises > 1) {
        u32 middle;
        if (f.frame_class == kFixFix)
            middle = envelopes >> 1;
        else if (f.frame_class & 1)
            middle = envelopes - maximum<u32>(pointer > 0 ? pointer - 1 : 0, 1);
        else
            middle = pointer == 0 ? 1 : pointer == 1 ? envelopes - 1 : pointer - 1;
        f.noise_borders[1] = t[middle];
    }
    f.transient = 0;
    if ((f.frame_class & 1) && pointer)
        f.transient = static_cast<u8>(envelopes + 2 - pointer);
    else if (f.frame_class == kVarFix && pointer > 1)
        f.transient = static_cast<u8>(pointer);
    return AacError::none;
}

void read_flags(Bits& b, u8* flags, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i)
        flags[i] = static_cast<u8>(b.get(1));
}

AacError read_envelope(const Sbr& s, const SbrTables& t, Bits& b, SbrFrame& f, const SbrChannel& c,
                       bool balance) noexcept {
    const i32 delta = balance ? 2 : 1;
    const u32 bits = f.amp_res ? 6 - balance : 7 - balance;
    const Code time = f.amp_res ? (balance ? kTimeBalance30 : kTimeEnvelope30) : balance ? kTimeBalance15 : kTimeEnvelope15;
    const Code frequency = static_cast<Code>(time + 1);
    const u32 odd = t.n_high & 1;
    for (u32 e = 0; e < f.envelopes; ++e) {
        const u32 resolution = f.resolution[e], bands = resolution ? t.n_high : t.n_low;
        u8* value = f.envelope[e];
        if (f.time_delta[e]) {
            const u32 previous = e ? f.resolution[e - 1] : c.resolution;
            const u8* before = e ? f.envelope[e - 1] : c.envelope;
            for (u32 j = 0; j < bands; ++j) {
                const u32 k = resolution == previous ? j : resolution ? (j + odd) >> 1 : j ? 2 * j - odd : 0;
                const i32 v = before[k] + delta * decode(s, time, b);
                if (v < 0 || v > 127)
                    return AacError::invalid_stream;
                value[j] = static_cast<u8>(v);
            }
        } else {
            i32 v = delta * static_cast<i32>(b.get(bits));
            value[0] = static_cast<u8>(v);
            for (u32 j = 1; j < bands; ++j) {
                v += delta * decode(s, frequency, b);
                if (v < 0 || v > 127)
                    return AacError::invalid_stream;
                value[j] = static_cast<u8>(v);
            }
        }
    }
    return b.error() ? AacError::truncated : AacError::none;
}

AacError read_noise(const Sbr& s, const SbrTables& t, Bits& b, SbrFrame& f, const SbrChannel& c,
                    bool balance) noexcept {
    const i32 delta = balance ? 2 : 1;
    const Code time = balance ? kTimeNoiseBalance : kTimeNoise;
    const Code frequency = balance ? kFrequencyBalance30 : kFrequencyEnvelope30;
    for (u32 e = 0; e < f.noises; ++e) {
        u8* value = f.noise[e];
        const u8* before = e ? f.noise[e - 1] : c.noise;
        i32 v = 0;
        for (u32 j = 0; j < t.n_noise; ++j) {
            if (f.noise_time_delta[e])
                v = before[j] + delta * decode(s, time, b);
            else
                v = j ? v + delta * decode(s, frequency, b) : delta * static_cast<i32>(b.get(5));
            if (v < 0 || v > 30)
                return AacError::invalid_stream;
            value[j] = static_cast<u8>(v);
        }
    }
    return b.error() ? AacError::truncated : AacError::none;
}

AacError read_data(Sbr& s, const SbrTables& t, Bits& b, u32 channels, u8 amp_res) noexcept {
    SbrFrame* f = s.frame;
    const SbrChannel* c = s.channel;
    if (b.get(1))
        b.get(channels == 1 ? 4 : 8); // bs_reserved
    s.coupling = channels == 2 && b.get(1);
    AacError error = read_grid(b, f[0], amp_res);
    if (error != AacError::none)
        return error;
    if (channels == 2) {
        if (s.coupling)
            f[1] = f[0];
        else if ((error = read_grid(b, f[1], amp_res)) != AacError::none)
            return error;
    }
    for (u32 ch = 0; ch < channels; ++ch) {
        read_flags(b, f[ch].time_delta, f[ch].envelopes);
        read_flags(b, f[ch].noise_time_delta, f[ch].noises);
    }
    for (u32 ch = 0; ch < channels; ++ch)
        for (u32 i = 0; i < t.n_noise; ++i)
            f[ch].invf[i] = s.coupling && ch ? f[0].invf[i] : static_cast<u8>(b.get(2));
    if (s.coupling) {
        if ((error = read_envelope(s, t, b, f[0], c[0], false)) != AacError::none ||
            (error = read_noise(s, t, b, f[0], c[0], false)) != AacError::none ||
            (error = read_envelope(s, t, b, f[1], c[1], true)) != AacError::none ||
            (error = read_noise(s, t, b, f[1], c[1], true)) != AacError::none)
            return error;
    } else {
        for (u32 ch = 0; ch < channels; ++ch)
            if ((error = read_envelope(s, t, b, f[ch], c[ch], false)) != AacError::none)
                return error;
        for (u32 ch = 0; ch < channels; ++ch)
            if ((error = read_noise(s, t, b, f[ch], c[ch], false)) != AacError::none)
                return error;
    }
    for (u32 ch = 0; ch < channels; ++ch) {
        f[ch].harmonic_flag = static_cast<u8>(b.get(1));
        if (f[ch].harmonic_flag)
            read_flags(b, f[ch].harmonic, t.n_high);
    }
    s.ps_frame.present = false;
    if (b.get(1)) { // bs_extended_data
        u32 size = b.get(4);
        if (size == 15)
            size += b.get(8);
        u32 left = size * 8;
        const u32 end = b.position() + left;
        while (left > 7 && !b.error()) {
            const u32 id = b.get(2);
            left -= 2;
            if (id != 2 || channels != 1)
                break;
            const u32 at = b.position();
            if ((error = ps_parse(s, b, left)) != AacError::none)
                return error;
            left -= b.position() - at;
        }
        if (b.position() > end)
            return AacError::invalid_stream;
        b.seek(end);
    }
    return b.error() ? AacError::truncated : AacError::none;
}

} // namespace

AacError sbr_parse(Sbr& s, Bits& b, u32 bits, bool crc, u32 channels) noexcept {
    const u32 end = b.position() + bits;
    if (end > b.total())
        return AacError::truncated;
    s.present = false;
    s.header_present = false;
    if (crc)
        b.get(10);
    if (b.get(1)) {
        SbrHeader h;
        read_header(b, h);
        if (b.error())
            return AacError::truncated;
        s.header_present = true;
        s.staged_header = h;
        s.staged_reset = !s.started || h.start_freq != s.header.start_freq || h.stop_freq != s.header.stop_freq ||
                         h.xover_band != s.header.xover_band || h.freq_scale != s.header.freq_scale ||
                         h.alter_scale != s.header.alter_scale || h.noise_bands != s.header.noise_bands;
        if (s.staged_reset || h.limiter_bands != s.header.limiter_bands) {
            if (!build_tables(h, s.rate, s.staged_tables))
                return AacError::invalid_stream;
        } else {
            s.staged_tables = s.tables;
        }
    }
    if (s.started || s.header_present) {
        const AacError error = read_data(s, s.header_present ? s.staged_tables : s.tables, b, channels,
                                         s.header_present ? s.staged_header.amp_res : s.header.amp_res);
        if (error != AacError::none)
            return error;
        if (b.position() > end)
            return AacError::invalid_stream;
        s.present = true;
    }
    b.seek(end);
    return AacError::none;
}

void sbr_initialize(Sbr& s, u32 rate) noexcept {
    s.rate = rate;
    // The analysis window c(2 n) and the synthesis window c(n), with the banks' scales: the core's output is in units
    // of 1/32768 and the analysis doubles; the synthesis divides by 64.
    float prototype[640];
    for (u32 n = 0; n <= 320; ++n)
        prototype[n] = kQmfPrototype[n];
    for (u32 n = 321; n < 640; ++n)
        prototype[n] = (n == 384 || n == 512 ? -1.0f : 1.0f) * kQmfPrototype[640 - n];
    for (u32 n = 0; n < 320; ++n)
        s.analysis_window[n] = prototype[2 * n] * 65536.0f;
    for (u32 n = 0; n < 640; ++n)
        s.synthesis_window[n] = prototype[n] * (1.0f / (64.0f * 32768.0f));
    // The noise, with its start again after its end: a slot reads up to kHighBands values in a row from any index.
    for (u32 i = 0; i < 512 + kHighBands; ++i) {
        s.noise_re[i] = kSbrNoise[2 * (i & 511)] * (1.0f / 32767.0f);
        s.noise_im[i] = kSbrNoise[2 * (i & 511) + 1] * (1.0f / 32767.0f);
    }
    // The prefix codes: each codeword's first 20 bits follow the previous one's by 2^(20 - its length).
    u32* code = s.codes;
    const u8* runs = kSbrPsCodes;
    for (u32 table = 0, entry = 0, more = 0; table < 16; ++table) {
        u32 start = 0;
        for (u32 i = 0; i < (table < 10 ? kSbrCodeSizes[table] : kPsCodeSizes[table - 10]); ++i) {
            if (more)
                --more, ++entry;
            else
                more = runs[0] >> 4, entry = (runs[0] & 15u) << 8 | runs[1], runs += 2;
            *code++ = start << 12 | entry;
            start += 1u << (20 - (entry >> 7));
        }
    }
    ps_initialize(s.ps);
    sbr_reset(s);
}

void sbr_reset(Sbr& s) noexcept {
    s.started = false;
    s.kx_previous = 32;
    s.m_previous = 0;
    for (SbrChannel& c : s.channel) {
        clear_bytes(&c, sizeof(c));
        c.end = 16;
        c.transient = 1; // l_A of the previous frame equal to its envelope count (0): envelope 0 starts as transient
    }
    clear_bytes(s.ps_frame.iid, sizeof(s.ps_frame.iid));
    Ps& p = s.ps;
    p.started = false;
    p.enable_iid = p.enable_icc = 0;
    clear_bytes(p.iid, sizeof(p.iid));
    clear_bytes(p.icc, sizeof(p.icc));
    clear_bytes(p.peak, sizeof(p.peak));
    clear_bytes(p.power, sizeof(p.power));
    clear_bytes(p.peak_difference, sizeof(p.peak_difference));
    clear_bytes(p.history_re, sizeof(p.history_re));
    clear_bytes(p.history_im, sizeof(p.history_im));
    clear_bytes(p.s_re, sizeof(p.s_re));
    clear_bytes(p.s_im, sizeof(p.s_im));
    clear_bytes(p.allpass_re, sizeof(p.allpass_re));
    clear_bytes(p.allpass_im, sizeof(p.allpass_im));
    // The identity mix: left and right equal to the mono signal (iid 0, icc 1).
    for (u32 b = 0; b < kPsBands; ++b)
        for (u32 i = 0; i < 4; ++i)
            p.mix[i][b] = p.matrices[7][0][i];
}
#pragma clang attribute pop

// ---- Signal processing ---------------------------------------------------------------------------------------------

namespace {

// 32 slots of the core's 1024 samples into X_low rows 8..39 (4.6.18.4.1).
void analysis(Aac& d, Sbr& s, SbrChannel& c, const float* pcm) noexcept {
    copy_bytes(c.low_re, c.low_re[32], 8 * sizeof(c.low_re[0]));
    copy_bytes(c.low_im, c.low_im[32], 8 * sizeof(c.low_im[0]));
    copy_bytes(c.input + 288, pcm, kLines * sizeof(float));
    float* const u = s.work[0];
    float* const w = s.work[1];
    float* const y = s.work[2];
    for (u32 l = 0; l < kSlots; ++l) {
        const float* x = c.input + 32 * l + 319; // x(n) of the standard is x[-n]
        for (u32 n = 0; n < 64; n += 8) {
            F8 sum = splat8(0.0f);
            for (u32 i = 0; i < 5; ++i)
                sum += reverse8(load8(x - 64 * i - n - 7)) * load8(s.analysis_window + 64 * i + n);
            store8(u + n, sum);
        }
        w[0] = u[0];
        for (u32 j = 1; j < 32; ++j) {
            w[2 * j - 1] = u[j];
            w[2 * j] = -u[64 - j];
        }
        w[63] = u[32];
        dct4(d.transform, w, y, 64);
        for (u32 k = 0; k < 32; ++k) {
            c.low_re[8 + l][k] = y[k];
            c.low_im[8 + l][k] = -y[63 - k];
        }
    }
    copy_bytes(c.input, c.input + kLines, 288 * sizeof(float));
}

// 32 slots of X into 2048 samples (4.6.18.4.2).
void synthesis(Aac& d, Sbr& s, SbrChannel& c, float* out) noexcept {
    float* const reversed = s.work[0];
    float* const cosine = s.work[1];
    float* const sine = s.work[2];
    float* const v = c.synthesis;
    for (u32 l = 0; l < kSlots; ++l) {
        float* const at = v + 4096 - 128 * (l + 1);
        for (u32 k = 0; k < 64; k += 8)
            store8(reversed + k, reverse8(load8(c.x_im[l] + 56 - k)));
        dct4(d.transform, c.x_re[l], cosine, 64);
        dct4(d.transform, reversed, sine, 64);
        for (u32 n = 0; n < 64; n += 8) {
            const F8 cs = load8(cosine + n);
            const F8 sn = load8(sine + n) * F8{1, -1, 1, -1, 1, -1, 1, -1};
            store8(at + n, sn - cs);
            store8(at + 120 - n, reverse8(cs + sn));
        }
        for (u32 n = 0; n < 64; n += 8) {
            F8 sum = splat8(0.0f);
            for (u32 i = 0; i < 5; ++i) {
                sum += load8(at + 256 * i + n) * load8(s.synthesis_window + 128 * i + n);
                sum += load8(at + 256 * i + 192 + n) * load8(s.synthesis_window + 128 * i + 64 + n);
            }
            store8(out + 64 * l + n, sum);
        }
    }
    copy_bytes(v + 4096, v, 1152 * sizeof(float));
}

// The envelope and noise floor values as energies (4.6.18.3.5), per band of their tables, into s.levels and
// s.floors.
__attribute__((minsize)) void dequantize(Sbr& s, u32 channels) noexcept {
    const SbrTables& t = s.tables;
    for (u32 ch = 0; ch < channels; ++ch) {
        const SbrFrame& f = s.frame[ch];
        for (u32 e = 0; e < f.envelopes; ++e) {
            const u32 bands = f.resolution[e] ? t.n_high : t.n_low;
            for (u32 j = 0; j < bands; ++j) {
                float value;
                if (s.coupling) {
                    const i32 level = s.frame[0].envelope[e][j], pan = (f.amp_res ? 12 : 24) - s.frame[1].envelope[e][j];
                    const float a = power_quarters(f.amp_res ? 4 * (level + 7) : 2 * level + 28);
                    const float r = power_quarters(f.amp_res ? 4 * pan : 2 * pan);
                    value = ch ? a / (1.0f + r) * r : a / (1.0f + r);
                } else {
                    value = power_quarters(f.amp_res ? 4 * (f.envelope[e][j] + 6) : 2 * f.envelope[e][j] + 24);
                }
                s.levels[ch][e][j] = value;
            }
        }
        for (u32 e = 0; e < f.noises; ++e)
            for (u32 j = 0; j < t.n_noise; ++j) {
                float value;
                if (s.coupling) {
                    const float a = power_quarters(4 * (7 - s.frame[0].noise[e][j]));
                    const float r = power_quarters(4 * (12 - s.frame[1].noise[e][j]));
                    value = ch ? a / (1.0f + r) * r : a / (1.0f + r);
                } else {
                    value = power_quarters(4 * (6 - f.noise[e][j]));
                }
                s.floors[ch][e][j] = value;
            }
    }
}

// Mapping, sinusoids and limited gains per envelope (4.6.18.7.2, 4.6.18.7.4, 4.6.18.7.5), from the dequantized values
// and `current`, the energy of each envelope's generated high band. A few hundred values a frame: the smallest code.
__declspec(noinline) __attribute__((minsize)) void envelope_gains(Sbr& s, SbrChannel& c, const SbrFrame& f,
                                                                  const float (*energies)[kHighBands],
                                                                  const float (*noises)[5],
                                                                  const float (*current)[kHighBands]) noexcept {
    const SbrTables& t = s.tables;
    const u32 kx = t.kx;
    static constexpr float kLimiterGain[4] = {0.70795f, 1.0f, 1.41254f, 10000000000.0f};
    const i32 transient = static_cast<i32>(f.transient) - 1; // l_A, -1 for none
    const i32 previous_transient = c.transient && c.transient - 1 == c.envelopes ? 0 : -1;
    u8 sines[kMaximumEnvelopes + 1][kHighBands];
    copy_bytes(sines[0], c.sines, sizeof(c.sines));
    for (u32 e = 0; e < f.envelopes; ++e) {
        const u8* table = f.resolution[e] ? t.high : t.low;
        const u32 bands = f.resolution[e] ? t.n_high : t.n_low;
        float* const energy = s.energy[e];
        float* const noise = s.noise[e];
        u8 sine_band[kHighBands];
        for (u32 i = 0; i < bands; ++i)
            for (u32 q = table[i]; q < table[i + 1]; ++q)
                energy[q - kx] = energies[e][i];
        const u32 floor = f.noises > 1 && f.borders[e] >= f.noise_borders[1];
        for (u32 i = 0; i < t.n_noise; ++i)
            for (u32 q = t.noise[i]; q < t.noise[i + 1]; ++q)
                noise[q - kx] = noises[floor][i];
        clear_bytes(sines[e + 1], kHighBands);
        if (f.harmonic_flag)
            for (u32 i = 0; i < t.n_high; ++i) {
                const u32 middle = ((t.high[i] + t.high[i + 1]) >> 1) - kx;
                sines[e + 1][middle] =
                    f.harmonic[i] && (static_cast<i32>(e) >= transient || sines[0][middle] == 1) ? 1 : 0;
            }
        for (u32 i = 0; i < bands; ++i) {
            u8 present = 0;
            for (u32 q = table[i]; q < table[i + 1]; ++q)
                present |= sines[e + 1][q - kx];
            for (u32 q = table[i]; q < table[i + 1]; ++q)
                sine_band[q - kx] = present;
        }
        const bool delta = !(static_cast<i32>(e) == transient || static_cast<i32>(e) == previous_transient);
        const float* const now = current[e];
        float* const gain = s.gains[e][0];
        float* const noise_gain = s.gains[e][1];
        float* const sine_gain = s.sine_gain[e];
        for (u32 band = 0; band < t.n_limit; ++band) {
            const u32 low = t.limit[band] - kx, high = t.limit[band + 1] - kx;
            float sum_original = 0, sum_current = 0;
            for (u32 q = low; q < high; ++q) {
                const float temp = energy[q] / (1.0f + noise[q]);
                noise_gain[q] = root(temp * noise[q]);
                sine_gain[q] = root(temp * sines[e + 1][q]);
                gain[q] = sine_band[q] ? root(energy[q] * noise[q] / ((1.0f + now[q]) * (1.0f + noise[q])))
                                       : root(energy[q] / ((1.0f + now[q]) * (1.0f + noise[q] * delta)));
                gain[q] += 1.17549435e-38f;
                sum_original += energy[q];
                sum_current += now[q];
            }
            constexpr float kEpsilon = 1.1920929e-7f;
            float limit = kLimiterGain[s.header.limiter_gains] *
                          root((kEpsilon + sum_original) / (kEpsilon + sum_current));
            limit = minimum(100000.0f, limit);
            float sum_adjusted = 0;
            for (u32 q = low; q < high; ++q) {
                noise_gain[q] = minimum(noise_gain[q], noise_gain[q] * limit / gain[q]);
                gain[q] = minimum(gain[q], limit);
                sum_adjusted += now[q] * gain[q] * gain[q] + sine_gain[q] * sine_gain[q] +
                                (delta && !sine_gain[q]) * noise_gain[q] * noise_gain[q];
            }
            const float boost =
                minimum(1.584893192f, root((kEpsilon + sum_original) / (kEpsilon + sum_adjusted)));
            for (u32 q = low; q < high; ++q) {
                gain[q] *= boost;
                noise_gain[q] *= boost;
                sine_gain[q] *= boost;
            }
        }
    }
    copy_bytes(c.sines, sines[f.envelopes], sizeof(c.sines));
}

// The HF generator and adjuster of one channel (4.6.18.6, 4.6.18.7): the high band of the frame's envelopes into
// c.high rows 2 t_E(0) .. 2 t_E(L_E) - 1, band kx at column 8. `energies` and `noises` are the dequantized values per
// table band. Every loop over bands runs whole vectors of a constant count: all 32 low bands, all kHighBands high
// ones. The bands past the header's k0 and M hold values nobody reads.
void high_band(Sbr& s, SbrChannel& c, const SbrFrame& f, const float (*energies)[kHighBands],
               const float (*noises)[5]) noexcept {
    const SbrTables& t = s.tables;
    const SbrHeader& h = s.header;
    const u32 kx = t.kx, m = t.m, first = 2 * f.borders[0], last = 2 * f.borders[f.envelopes];
    const F8 zero = splat8(0.0f);
    // Inverse filtering: the covariance method's second-order predictor of each low band (4.6.18.6.2), eight bands
    // at a time: the sums over the slots, then the coefficients, with selects where the standard has conditions.
    for (u32 p = 0; p < 32; p += 8) {
        const auto re = [&](u32 n) noexcept { return load8(c.low_re[n] + p); };
        const auto im = [&](u32 n) noexcept { return load8(c.low_im[n] + p); };
        F8 sum0 = zero, sum1_re = zero, sum1_im = zero, sum2_re = zero, sum2_im = zero;
        for (u32 n = 1; n < 38; ++n) {
            sum0 += re(n) * re(n) + im(n) * im(n);
            sum1_re += re(n) * re(n + 1) + im(n) * im(n + 1);
            sum1_im += re(n) * im(n + 1) - im(n) * re(n + 1);
            sum2_re += re(n) * re(n + 2) + im(n) * im(n + 2);
            sum2_im += re(n) * im(n + 2) - im(n) * re(n + 2);
        }
        const F8 phi22 = sum0 + re(0) * re(0) + im(0) * im(0);
        const F8 phi11 = sum0 + re(38) * re(38) + im(38) * im(38);
        const F8 phi12_re = sum1_re + re(0) * re(1) + im(0) * im(1);
        const F8 phi12_im = sum1_im + re(0) * im(1) - im(0) * re(1);
        const F8 phi01_re = sum1_re + re(38) * re(39) + im(38) * im(39);
        const F8 phi01_im = sum1_im + re(38) * im(39) - im(38) * re(39);
        const F8 phi02_re = sum2_re + re(0) * re(2) + im(0) * im(2);
        const F8 phi02_im = sum2_im + re(0) * im(2) - im(0) * re(2);
        const F8 det = phi22 * phi11 - (phi12_re * phi12_re + phi12_im * phi12_im) / splat8(1.000001f);
        F8 a1_re = det != zero ? (phi01_re * phi12_re - phi01_im * phi12_im - phi02_re * phi11) / det : zero;
        F8 a1_im = det != zero ? (phi01_re * phi12_im + phi01_im * phi12_re - phi02_im * phi11) / det : zero;
        F8 a0_re = phi11 != zero ? -(phi01_re + a1_re * phi12_re + a1_im * phi12_im) / phi11 : zero;
        F8 a0_im = phi11 != zero ? -(phi01_im + a1_im * phi12_re - a1_re * phi12_im) / phi11 : zero;
        const auto unstable =
            (a1_re * a1_re + a1_im * a1_im >= splat8(16.0f)) | (a0_re * a0_re + a0_im * a0_im >= splat8(16.0f));
        store8(s.alpha[0] + p, unstable ? zero : a0_re);
        store8(s.alpha[1] + p, unstable ? zero : a0_im);
        store8(s.alpha[2] + p, unstable ? zero : a1_re);
        store8(s.alpha[3] + p, unstable ? zero : a1_im);
    }
    // Chirp factors (4.6.18.6.2), then the factor of each high band: that of its noise band.
    static constexpr float kChirp[4] = {0.0f, 0.75f, 0.9f, 0.98f};
    for (u32 i = 0; i < t.n_noise; ++i) {
        float next = f.invf[i] + c.invf[i] == 1 ? 0.6f : kChirp[f.invf[i]];
        next = next < c.chirp[i] ? 0.75f * next + 0.25f * c.chirp[i] : 0.90625f * next + 0.09375f * c.chirp[i];
        c.chirp[i] = next < 0.015625f ? 0.0f : next;
        c.invf[i] = f.invf[i];
    }
    float chirp[kHighBands + 8];
    for (u32 q = 0, g = 0; q < kHighBands + 8; ++q) {
        while (g + 1 < t.n_noise && kx + q >= t.noise[g + 1])
            ++g;
        chirp[q] = c.chirp[g];
    }
    // The patches (4.6.18.6.3): each a run of low bands copied up, filtered by the chirped predictor of its band.
    // Eight bands down the slots at a time: the last step of a patch may write up to 7 bands past it, which the next
    // patch or the zeros below overwrite, or the slack of the row takes.
    u32 q = 0;
    for (u32 j = 0; j < t.patches; ++j) {
        const u32 bands = t.patch_bands[j];
        for (u32 x = 0; x < bands; x += 8, q += 8) {
            const u32 p = t.patch_start[j] + x;
            const F8 bw = load8(chirp + q);
            const F8 c0_re = load8(s.alpha[0] + p) * bw, c0_im = load8(s.alpha[1] + p) * bw;
            const F8 c1_re = load8(s.alpha[2] + p) * bw * bw, c1_im = load8(s.alpha[3] + p) * bw * bw;
            for (u32 i = first; i < last; ++i) {
                const F8 b2_re = load8(c.low_re[i] + p), b2_im = load8(c.low_im[i] + p);
                const F8 b1_re = load8(c.low_re[i + 1] + p), b1_im = load8(c.low_im[i + 1] + p);
                store8(c.high_re[i] + 8 + q,
                       b2_re * c1_re - b2_im * c1_im + b1_re * c0_re - b1_im * c0_im + load8(c.low_re[i + 2] + p));
                store8(c.high_im[i] + 8 + q,
                       b2_im * c1_re + b2_re * c1_im + b1_im * c0_re + b1_re * c0_im + load8(c.low_im[i + 2] + p));
            }
        }
        q += bands - ((bands + 7) & ~7u); // back to the patch's end
    }
    for (; q < m; q += 8)
        for (u32 i = first; i < last; ++i) {
            store8(c.high_re[i] + 8 + q, zero);
            store8(c.high_im[i] + 8 + q, zero);
        }
    // The energy of each envelope's generated high band (4.6.18.7.3), then its gains.
    float current[kMaximumEnvelopes][kHighBands];
    for (u32 e = 0; e < f.envelopes; ++e) {
        const u32 from = 2 * f.borders[e], to = 2 * f.borders[e + 1];
        const float scale = h.interpol_freq ? 0.5f / (f.borders[e + 1] - f.borders[e]) : 1.0f;
        for (u32 column = 0; column < kHighBands; column += 8) {
            F8 sum_re = zero, sum_im = zero;
            for (u32 i = from; i < to; ++i) {
                sum_re += load8(c.high_re[i] + 8 + column) * load8(c.high_re[i] + 8 + column);
                sum_im += load8(c.high_im[i] + 8 + column) * load8(c.high_im[i] + 8 + column);
            }
            store8(current[e] + column, (sum_re + sum_im) * splat8(scale));
        }
        if (!h.interpol_freq) { // the mean over each band of the envelope's table
            const u8* table = f.resolution[e] ? t.high : t.low;
            const u32 bands = f.resolution[e] ? t.n_high : t.n_low;
            for (u32 i = 0; i < bands; ++i) {
                float sum = 0;
                for (u32 k = table[i]; k < table[i + 1]; ++k)
                    sum += current[e][k - kx];
                sum /= static_cast<float>((to - from) * (table[i + 1] - table[i]));
                for (u32 k = table[i]; k < table[i + 1]; ++k)
                    current[e][k - kx] = sum;
            }
        }
    }
    envelope_gains(s, c, f, energies, noises, current);
    const u32 transient = f.transient - 1u; // l_A, no envelope for none
    const u32 previous_transient = c.transient && c.transient - 1 == c.envelopes ? 0 : ~0u;
    // Assembly (4.6.18.7.6): the gains smoothed over 4 slots unless bs_smoothing_mode, noise or a sinusoid added.
    // Each slot has its envelope's gains and noise levels; the 4 slots before the frame have the last frame's.
    static constexpr float kSmooth[6] = {0.33333333333333f, 0.30150283239582f, 0.21816949906249f,
                                         0.11516383427084f, 0.03183050093751f, 1.0f}; // the last: no smoothing
    const float (*rows[4 + 38])[kHighBands];
    for (u32 j = 0; j < 4; ++j)
        rows[j] = s.reset ? s.gains[0] : c.gains[j];
    for (u32 e = 0, i = first; i < last; ++i) {
        e += i == 2u * f.borders[e + 1];
        const float (**const row)[kHighBands] = rows + 4 + i - first;
        *row = s.gains[e];
        const bool steady = e != transient && e != previous_transient;
        const u32 taps = !h.smoothing_mode && steady ? 5 : 1;
        const float* const weights = taps == 5 ? kSmooth : kSmooth + 5;
        // The sinusoid's phase: 1, i, -1, -i by slot, the imaginary ones alternating in sign by band.
        const u32 sine_index = (c.sine_index + i - first) & 3;
        const F8 real_sign = splat8(sine_index == 0 ? 1.0f : sine_index == 2 ? -1.0f : 0.0f);
        const float imaginary = sine_index == 1 ? 1.0f : sine_index == 3 ? -1.0f : 0.0f;
        const F8 imaginary_sign = splat8((kx & 1) != 0 ? -imaginary : imaginary) * F8{1, -1, 1, -1, 1, -1, 1, -1};
        const u32 noise = (c.noise_index + (i - first) * m + 1) & 511;
        // An addend that changes nothing, where the slot has no noise: x + -0 is x, also for a zero of either sign.
        const F8 none = splat8(-0.0f);
        for (u32 column = 0; column < kHighBands; column += 8) {
            F8 gain = zero, level = zero;
            for (u32 j = 0; j < taps; ++j) {
                gain += load8(row[-static_cast<i32>(j)][0] + column) * splat8(weights[j]);
                level += load8(row[-static_cast<i32>(j)][1] + column) * splat8(weights[j]);
            }
            const F8 sine = load8(s.sine_gain[e] + column);
            const F8 noise_re = steady ? level * load8(s.noise_re + noise + column) : none;
            const F8 noise_im = steady ? level * load8(s.noise_im + noise + column) : none;
            float* const y_re = c.high_re[i] + 8 + column;
            float* const y_im = c.high_im[i] + 8 + column;
            store8(y_re, load8(y_re) * gain + (sine != zero ? sine * real_sign : noise_re));
            store8(y_im, load8(y_im) * gain + (sine != zero ? sine * imaginary_sign : noise_im));
        }
    }
    for (u32 j = 0; j < 4; ++j)
        copy_bytes(c.gains[j], rows[last - first + j], sizeof(c.gains[j]));
    c.noise_index = (c.noise_index + (last - first) * m) & 511;
    c.sine_index = (c.sine_index + last - first) & 3;
}

} // namespace

// The stages' calls and the rows of X in whole vectors: compiled for size.
__attribute__((minsize)) void sbr_apply(Aac& d, float (*out)[2 * kLines]) noexcept {
    Sbr& s = d.sbr_state;
    const u32 channels = d.core_channels;
    s.reset = false;
    if (s.present && s.header_present) {
        s.header = s.staged_header;
        s.tables = s.staged_tables;
        s.reset = s.staged_reset;
        s.started = true;
        if (s.reset)
            for (SbrChannel& c : s.channel)
                c.noise_index = 0;
    }
    const bool active = s.started && s.present;
    const u32 kx = active ? s.tables.kx : 32, m = active ? s.tables.m : 0;
    if (active)
        dequantize(s, channels);
    for (u32 ch = 0; ch < channels; ++ch) {
        SbrChannel& c = s.channel[ch];
        analysis(d, s, c, d.pcm[ch]);
        // Rows 32..37 of the previous frame's high band are rows 0..5; high_band() writes the frame's rows. Then X per
        // row: the low band, X_low delayed by 2 slots, below `split`; the high band up to `top`; zeros above. A row of
        // the previous frame's last envelope has that frame's bands. As masks of the band index: whole vectors.
        copy_bytes(c.high_re, c.high_re[32], 6 * sizeof(c.high_re[0]));
        copy_bytes(c.high_im, c.high_im[32], 6 * sizeof(c.high_im[0]));
        const u32 carried = 2 * c.end > 32 ? 2 * c.end - 32 : 0;
        u32 first = 0, last = 0;
        if (active) {
            const SbrFrame& f = s.frame[ch];
            high_band(s, c, f, s.levels[ch], s.floors[ch]);
            first = 2 * f.borders[0], last = 2 * f.borders[f.envelopes];
            c.end = f.borders[f.envelopes];
            c.envelopes = f.envelopes;
            c.transient = f.transient;
            c.resolution = f.resolution[f.envelopes - 1];
            copy_bytes(c.envelope, f.envelope[f.envelopes - 1], sizeof(c.envelope));
            copy_bytes(c.noise, f.noise[f.noises - 1], sizeof(c.noise));
        } else {
            c.end = 16;
        }
        typedef u32 Mask __attribute__((__vector_size__(32), __aligned__(4), __may_alias__));
        for (u32 row = 0; row < 38; ++row) {
            const bool generated = row >= first && row < last, old = !generated && row < carried;
            const u32 from = old ? s.kx_previous : kx;
            const F8 split = splat8(static_cast<float>(from));
            const F8 top = splat8(static_cast<float>(from + (old ? s.m_previous : generated ? m : 0)));
            for (u32 part = 0; part < 2; ++part) {
                float* const x = part ? c.x_im[row] : c.x_re[row];
                const float* const low = part ? c.low_im[row + 2] : c.low_re[row + 2];
                const float* const high = part ? c.high_im[row] : c.high_re[row];
                F8 band = F8{0, 1, 2, 3, 4, 5, 6, 7};
                u32 k = 0;
                do { // the test at the end: one branch a step in a function compiled for size
                    // X_low has 32 bands: its rows end at half of the row of X (split is 32 at most). The high band's
                    // row has band `from` at column 8; a vector with none of its bands reads any 8 floats of it.
                    const u32 column = minimum(maximum(k + 8, from) - from, kHighBands + 8);
                    const Mask below = *reinterpret_cast<const Mask*>(low + (k & 24)) & static_cast<Mask>(band < split);
                    const Mask above = *reinterpret_cast<const Mask*>(high + column) &
                                       static_cast<Mask>((band >= split) & (band < top));
                    store8(x + k, static_cast<F8>(below | above));
                    band += splat8(8.0f);
                } while ((k += 8) < kBands);
            }
        }
    }
    s.kx_previous = static_cast<u8>(kx);
    s.m_previous = static_cast<u8>(m);
    const bool stereo_from_mono = d.channels == 2 && channels == 1;
    const bool stereo = stereo_from_mono && active && (s.ps.started || s.ps_frame.present);
    if (stereo)
        ps_apply(s, kx + m);
    const u32 outputs = stereo_from_mono && !stereo ? 1 : d.channels;
    for (u32 ch = 0; ch < outputs; ++ch)
        synthesis(d, s, s.channel[ch], out[ch]);
    if (outputs < d.channels)
        copy_bytes(out[1], out[0], sizeof(out[0]));
}

} // namespace maicord::aac
