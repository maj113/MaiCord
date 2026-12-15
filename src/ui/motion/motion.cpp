#include "maicord/ui/motion/motion.hpp"

namespace maicord {
namespace {
double scale_by_power_of_two(double value, i64 exponent) noexcept {
    return value * __builtin_bit_cast(double, static_cast<u64>(exponent + 1023) << 52);
}

i64 nearest(double x) noexcept { return static_cast<i64>(x < 0 ? x - .5 : x + .5); }

// 1/n! for n <= 17: the Taylor coefficients of e^x, cos and sin, so that the series below take no division.
struct Reciprocals {
    double factorial[18];
};
constexpr Reciprocals make_reciprocals() noexcept {
    Reciprocals table{};
    double product = 1;
    for (u32 n = 0; n < 18; ++n) {
        if (n) product *= n;
        table.factorial[n] = 1 / product;
    }
    return table;
}
constexpr Reciprocals kReciprocal = make_reciprocals();

// e^x as 2^k e^r, |r| <= ln 2 / 2, with r's Taylor series to r^13 (relative error below 1e-15).
double exp_of(double x) noexcept {
    x = clamp_value(x, -700., 700.);
    const i64 k = nearest(x * 1.4426950408889634);
    const double r = x - static_cast<double>(k) * .6931471803691238 - static_cast<double>(k) * 1.9082149292705877e-10;
    double sum = kReciprocal.factorial[13];
    for (u32 n = 13; n--;) sum = sum * r + kReciprocal.factorial[n];
    return scale_by_power_of_two(sum, k);
}

// ln x for x > 0 as e ln 2 + 2 atanh((m - 1) / (m + 1)), m in [sqrt .5, sqrt 2) (error below 1e-13).
double log_of(double x) noexcept {
    const u64 bits = __builtin_bit_cast(u64, x);
    i64 e = static_cast<i64>(bits >> 52) - 1023;
    double m = __builtin_bit_cast(double, (bits & 0xfffffffffffffull) | 0x3ff0000000000000ull);
    if (m > 1.4142135623730951) {
        m *= .5;
        ++e;
    }
    const double s = (m - 1) / (m + 1), s2 = s * s;
    double sum = 0;
    for (u32 n = 17; n > 1; n -= 2) sum = (sum + 1. / n) * s2;
    return static_cast<double>(e) * .6931471805599453 + 2 * s * (1 + sum);
}

// cos and sin of x: reduced by pi/2 to |r| <= pi/4, Taylor series to r^16 (error below 1e-14).
void cos_sin(double x, double* cosine, double* sine) noexcept {
    const i64 k = nearest(x * .6366197723675814);
    const double r = x - static_cast<double>(k) * 1.5707963267341256 - static_cast<double>(k) * 6.077100506506192e-11;
    const double r2 = r * r;
    double c = kReciprocal.factorial[16], s = kReciprocal.factorial[17];
    for (u32 n = 16; n; n -= 2) {
        c = kReciprocal.factorial[n - 2] - c * r2;
        s = kReciprocal.factorial[n - 1] - s * r2;
    }
    s *= r;
    const double table[4][2]{{c, s}, {-s, c}, {-c, -s}, {s, -c}};
    *cosine = table[k & 3][0];
    *sine = table[k & 3][1];
}

// Advances a spring of mass 1 (damping ratio <= 1, natural frequency omega) by t seconds: x is the displacement from
// the rest position, v its velocity.
void spring_advance(double zeta, double omega, double t, double* x, double* v) noexcept {
    const double x0 = *x, v0 = *v, decay = exp_of(-zeta * omega * t);
    if (zeta >= 1) {
        const double b = v0 + omega * x0;
        *x = decay * (x0 + b * t);
        *v = decay * (v0 - omega * t * b);
        return;
    }
    const double damped = omega * __builtin_elementwise_sqrt(1 - zeta * zeta), b = (v0 + zeta * omega * x0) / damped;
    double c, s;
    cos_sin(damped * t, &c, &s);
    *x = decay * (x0 * c + b * s);
    *v = -zeta * omega * *x + decay * damped * (b * c - x0 * s);
}

bool spring_settle(UiSpring* spring) noexcept {
    const float threshold = spring->precision * .75f;
    if (absolute_value(spring->value - spring->target) < threshold &&
        absolute_value(spring->velocity) < threshold * 62.5f) {
        spring->value = spring->target;
        spring->velocity = 0;
        spring->active = false;
    }
    return spring->active;
}

// OverScroller's spline: the fraction of the distance travelled at each hundredth of the duration, found by bisection
// in float exactly as SplineOverScroller's static initialiser finds it.
struct SplineTable {
    float position[101];
};
constexpr SplineTable make_spline() noexcept {
    constexpr float kInflexion = .35f, kStart = .5f, kP1 = kStart * kInflexion, kP2 = 1 - (1 - kInflexion);
    SplineTable table{};
    float low = 0;
    for (u32 i = 0; i < 100; ++i) {
        const float alpha = static_cast<float>(i) / 100;
        float high = 1, x = 0, coefficient = 0;
        for (;;) {
            x = low + (high - low) / 2;
            coefficient = 3 * x * (1 - x);
            const float tx = coefficient * ((1 - x) * kP1 + x * kP2) + x * x * x;
            if (absolute_value(static_cast<double>(tx) - alpha) < 1e-5) break;
            (tx > alpha ? high : low) = x;
        }
        table.position[i] = coefficient * ((1 - x) * kStart + x) + x * x * x;
    }
    table.position[100] = 1;
    return table;
}
constexpr SplineTable kSpline = make_spline();

// SplineOverScroller's constants in DIPs (ppi 160): DECELERATION_RATE = ln .78 / ln .9 in float, the physical
// coefficient g * 39.37 in/m * 160 * .84 in float, ViewConfiguration's scroll friction .015.
constexpr double kDecelerationRate = 2.358201742172241, kPhysical = 51890.19921875 * static_cast<double>(.015f);

// EdgeEffect's recede spring and the stretch's intensities.
constexpr double kStretchFrequency = 24.657, kStretchDamping = .98;
} // namespace

void ui_spring_set(UiSpring* spring, float value, float velocity, u64 now_us) noexcept {
    spring->value = value;
    spring->velocity = velocity;
    spring->time_us = now_us;
    spring->active = false;
}

void ui_spring_animate(UiSpring* spring, UiSpringSpec spec, float target, float precision, u64 now_us) noexcept {
    ui_spring_step(spring, now_us);
    if (spring->time_us < now_us) spring->time_us = now_us;
    spring->spec = spec;
    spring->target = target;
    spring->precision = precision;
    spring->active = true;
    spring_settle(spring);
}

bool ui_spring_step(UiSpring* spring, u64 now_us) noexcept {
    if (!spring->active || now_us <= spring->time_us) return spring->active;
    double x = spring->value - spring->target, v = spring->velocity;
    spring_advance(spring->spec.damping_ratio, __builtin_elementwise_sqrt(static_cast<double>(spring->spec.stiffness)),
                   static_cast<double>(now_us - spring->time_us) * 1e-6, &x, &v);
    spring->value = static_cast<float>(spring->target + x);
    spring->velocity = static_cast<float>(v);
    spring->time_us = now_us;
    return spring_settle(spring);
}

namespace {
// y at x of the cubic Bézier from (0, 0) to (1, 1) through (x1, y1) and (x2, y2). Newton's method on x(t), as
// Chromium's CubicBezier::SolveCurveX, from t = sqrt x: four steps solve the curves below to 3e-7 in y, as 24 halvings
// did. The ends are exact.
float bezier(float x1, float y1, float x2, float y2, float x) noexcept {
    if (x <= 0 || x >= 1) return x;
    const float cx = 3 * x1, bx = 3 * x2 - 6 * x1, ax = 1 - cx - bx;
    float t = __builtin_elementwise_sqrt(x);
    for (u32 i = 0; i < 4; ++i) t -= (((ax * t + bx) * t + cx) * t - x) / ((3 * ax * t + 2 * bx) * t + cx);
    const float cy = 3 * y1, by = 3 * y2 - 6 * y1, ay = 1 - cy - by;
    return ((ay * t + by) * t + cy) * t;
}

float tween_curve(UiTweenCurve curve, float t) noexcept {
    const float u = 1 - t;
    return curve == UiTweenCurve::quint_out               ? 1 - u * u * u * u * u
           : curve == UiTweenCurve::decelerate            ? bezier(0, 0, .2f, 1, t)
           : curve == UiTweenCurve::fast_out_slow_in      ? bezier(.4f, 0, .2f, 1, t)
           : curve == UiTweenCurve::accelerate_decelerate ? ui_accelerate_decelerate(t)
           : curve == UiTweenCurve::emphasized_decelerate ? bezier(.05f, .7f, .1f, 1, t)
                                                          : t;
}
} // namespace

float ui_tween_sample(UiTweenCurve curve, float t) noexcept {
    return tween_curve(curve, minimum(1.f, maximum(0.f, t)));
}

void ui_tween_start(UiTween* tween, float to, u32 duration_us, UiTweenCurve curve) noexcept {
    *tween = {tween->value, tween->value, to, duration_us, 0, 0, curve, true};
}

void ui_tween_set(UiTween* tween, float value) noexcept {
    *tween = {value, value, value, 0, 0, 0, UiTweenCurve::linear, false};
}

bool ui_tween_step(UiTween* tween, u64 now_us, u32 frame_us) noexcept {
    if (!tween->active) return false;
    // The first step starts the clock one frame back; later ones advance by the frame's time, at most the stall cap.
    const u64 step = tween->time_us ? (now_us > tween->time_us ? now_us - tween->time_us : 0) : frame_us;
    tween->elapsed_us = static_cast<u32>(
        minimum<u64>(tween->duration_us, tween->elapsed_us + minimum<u64>(step, kUiTweenStallUs)));
    tween->time_us = now_us;
    const float t = tween->duration_us ? static_cast<float>(tween->elapsed_us) / tween->duration_us : 1.f;
    tween->value = tween->from + (tween->to - tween->from) * tween_curve(tween->curve, t);
    tween->active = tween->elapsed_us < tween->duration_us;
    return tween->active;
}

void ui_fling_start(UiFling* fling, float velocity, u64 now_us) noexcept {
    *fling = {velocity, 0, 0, now_us};
    if (velocity == 0) return;
    // SplineOverScroller.getSplineDeceleration, getSplineFlingDistance and getSplineFlingDuration.
    const double l = log_of(static_cast<double>(.35f) * absolute_value(static_cast<double>(velocity)) / kPhysical);
    const double distance = kPhysical * exp_of(kDecelerationRate / (kDecelerationRate - 1) * l);
    fling->distance = static_cast<float>(velocity < 0 ? -distance : distance);
    fling->duration_us = static_cast<u32>(1e6 * exp_of(l / (kDecelerationRate - 1)));
}

bool ui_fling_sample(const UiFling& fling, u64 now_us, float* offset, float* velocity) noexcept {
    const u64 elapsed = now_us > fling.start_us ? now_us - fling.start_us : 0;
    if (elapsed >= fling.duration_us) {
        *offset = fling.distance;
        *velocity = 0;
        return false;
    }
    const float t = static_cast<float>(elapsed) / static_cast<float>(fling.duration_us);
    const u32 index = static_cast<u32>(t * 100);
    const float slope = (kSpline.position[index + 1] - kSpline.position[index]) * 100;
    *offset = (kSpline.position[index] + (t - static_cast<float>(index) / 100) * slope) * fling.distance;
    *velocity = slope * fling.distance * 1e6f / static_cast<float>(fling.duration_us);
    return true;
}

float ui_stretch_pull(UiStretch* stretch, float delta, float extent) noexcept {
    if (extent <= 0) return 0;
    const float to = clamp_value(stretch->distance + delta / extent, 0.f, 1.f);
    const float pulled = to - stretch->distance;
    if (pulled == 0 && stretch->distance == 0) return 0;
    *stretch = {to, 0, extent, stretch->time_us, false};
    return pulled * extent;
}

void ui_stretch_release(UiStretch* stretch, u64 now_us) noexcept {
    if (stretch->receding || stretch->distance == 0) return;
    stretch->receding = true;
    stretch->velocity = 0;
    stretch->time_us = now_us;
}

void ui_stretch_absorb(UiStretch* stretch, float speed, float extent, u64 now_us) noexcept {
    if (extent > 0) *stretch = {stretch->distance, speed * 13, extent, now_us, true};
}

bool ui_stretch_step(UiStretch* stretch, u64 now_us) noexcept {
    // EdgeEffect.updateSpring: at least 1 ms per step; near the edge and moving toward it the stretch lands linearly at
    // 200 per second rather than creeping in on the spring; it stops at 0 rather than stretching the other way.
    if (!stretch->receding || now_us < stretch->time_us + 1'000) return stretch->receding;
    const double t = static_cast<double>(now_us - stretch->time_us) * 1e-6;
    stretch->time_us = now_us;
    double x = static_cast<double>(stretch->distance) * stretch->extent, v = stretch->velocity;
    if (v < 0 && v >= -200 && x < 8) {
        x -= 200 * t;
        v = -200;
    } else {
        spring_advance(kStretchDamping, kStretchFrequency, t, &x, &v);
    }
    stretch->distance = static_cast<float>(clamp_value(x / stretch->extent, 0., 1.));
    stretch->velocity = x > stretch->extent ? 0 : static_cast<float>(v);
    if (x <= 0 || (absolute_value(v) < .01 && x < .001)) *stretch = {};
    return stretch->receding;
}

float ui_stretch_scale(const UiStretch& stretch) noexcept {
    // EdgeEffect.dampStretchVector, which HWUI's stretch shader applies as a scale of 1 + vector at the edge.
    const double d = stretch.distance;
    return static_cast<float>(1 + .016 * d + .016 * (1 - exp_of(-d * (2.718281828459045 / .33))));
}

} // namespace maicord
