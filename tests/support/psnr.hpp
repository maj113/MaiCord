#pragma once

// Peak signal to noise ratio, the one measure for output that is only seen or heard (AGENTS.md): pixels of blends,
// blurs, gradients, transitions, antialiasing and shader math, and lossy decoders. A test holds such output to a floor
// in dB against its reference, not to a bit-exact pin. PSNR = 10 log10(peak^2 / mean square error); 8-bit samples
// that are all one level off reach 48.1 dB.
#include "maicord/core/base.hpp"

namespace maicord {

// What psnr_db reports for an exact match.
inline constexpr double kPsnrExactDb = 999;

// ln(x) for a normal x > 0 without a C library: the exponent from the bits, the mantissa (scaled into
// [sqrt(2) / 2, sqrt(2)]) by its series 2 atanh((m - 1) / (m + 1)).
inline double natural_log(double x) noexcept {
    u64 bits = __builtin_bit_cast(u64, x);
    i32 exponent = static_cast<i32>((bits >> 52) & 0x7ff) - 1023;
    bits = (bits & 0x000fffffffffffffull) | 0x3ff0000000000000ull;
    double m = __builtin_bit_cast(double, bits);
    if (m > 1.4142135623730951)
        m *= 0.5, ++exponent;
    const double y = (m - 1) / (m + 1), y2 = y * y;
    double term = y, sum = 0;
    for (i32 k = 1; k < 30; k += 2)
        sum += term / k, term *= y2;
    return exponent * 0.6931471805599453 + 2 * sum;
}

// The sum of the squared differences of `count` 8-bit samples.
inline u64 squared_error(const u8* actual, const u8* reference, usize count) noexcept {
    u64 sum = 0;
    for (usize i = 0; i < count; ++i) {
        const i32 d = static_cast<i32>(actual[i]) - static_cast<i32>(reference[i]);
        sum += static_cast<u64>(d * d);
    }
    return sum;
}

// 10 log10(ratio) for a normal ratio > 0.
inline double decibels(double ratio) noexcept {
    return 4.342944819032518 * natural_log(ratio); // 10 / ln(10)
}

// The PSNR in dB of `squared_error` summed over `samples` samples whose full scale is `peak`.
inline double psnr_db(double squared_error, double samples, double peak = 255) noexcept {
    return squared_error > 0 ? decibels(peak * peak * samples / squared_error) : kPsnrExactDb;
}

// The PSNR in dB of `count` 8-bit samples against their reference.
inline double psnr_db(const u8* actual, const u8* reference, usize count) noexcept {
    return psnr_db(static_cast<double>(squared_error(actual, reference, count)), static_cast<double>(count));
}

} // namespace maicord
