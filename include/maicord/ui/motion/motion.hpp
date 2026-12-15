#pragma once
#include "maicord/core/base.hpp"

namespace maicord {

// Motion of the touch shell: springs, flings and the overscroll stretch. Each is a small value that the frame loop
// steps with the frame's expected presentation time in microseconds, only while it moves; nothing allocates or keeps
// a timer. Distances are DIPs (one DIP is one Android dp) and velocities DIPs per second, unless a spring animates
// another unit (its precision names the unit).

// A spring of mass 1. Material 3's standard motion scheme (androidx.compose.material3.tokens.StandardMotionTokens):
// spatial springs move things, effects springs fade and tint.
struct UiSpringSpec {
    float damping_ratio, stiffness;
};
inline constexpr UiSpringSpec kUiSpringSpatial{.9f, 700}, kUiSpringSpatialFast{.9f, 1400};
inline constexpr UiSpringSpec kUiSpringEffects{1, 1600};

// value and velocity (units per second) at time_us. Zero-initialised it rests at 0.
struct UiSpring {
    float value, velocity, target, precision;
    UiSpringSpec spec;
    u64 time_us;
    bool active;
};
static_assert(sizeof(UiSpring) == 40);

// Puts the value where a finger or another driver holds it, moving at velocity: the spring stops, and a later
// ui_spring_animate starts with that velocity. Reduced motion sets the target with velocity 0.
void ui_spring_set(UiSpring*, float value, float velocity, u64 now_us) noexcept;
// Springs toward target from the current value and velocity: a running spring keeps its momentum. precision is the
// smallest visible change of the value (.5 for a DIP position, 1/256 for an opacity); the spring settles on the
// target once it is within .75 precision of it and slower than 62.5 times that per second (Android's SpringForce).
void ui_spring_animate(UiSpring*, UiSpringSpec, float target, float precision, u64 now_us) noexcept;
// Advances to now_us (an earlier time changes nothing); false once at rest on the target.
bool ui_spring_step(UiSpring*, u64 now_us) noexcept;

// A timed transition (Discord's navigator, PhoenixRE.md §6): the value runs to `to` over a duration along a curve. Its
// clock starts on its first step, back-dated by one frame period, so that first frame already moves; a stalled frame
// advances it by at most kUiTweenStallUs.
enum class UiTweenCurve : u8 {
    linear,
    quint_out,             // 1 - (1 - t)^5
    decelerate,            // cubic-bezier(0, 0, .2, 1)
    fast_out_slow_in,      // cubic-bezier(.4, 0, .2, 1)
    accelerate_decelerate, // Android's AccelerateDecelerateInterpolator (ui_accelerate_decelerate)
    emphasized_decelerate, // Material 3's emphasized decelerate: cubic-bezier(.05, .7, .1, 1)
};
// The curve's value at progress t in [0, 1].
float ui_tween_sample(UiTweenCurve, float t) noexcept;
// Android's AccelerateDecelerateInterpolator, (1 - cos(pi t)) / 2 at t in [0, 1], as 1/2 + s P(s^2) at s = t - 1/2: P
// is a degree-3 minimax fit of sin(pi s) / 2s (error below 4.4e-7) with P(1/4) exactly 1 in float, so 0 and 1 give
// exactly 0 and 1.
constexpr float ui_accelerate_decelerate(float t) noexcept {
    const float s = t - .5f, s2 = s * s;
    return .5f + s * (((-.276645631f * s2 + 1.27069366f) * s2 - 2.58354425f) * s2 + 1.57079029f);
}
inline constexpr u32 kUiTweenStallUs = 64'000;
struct UiTween {
    float value, from, to;
    u32 duration_us, elapsed_us;
    u64 time_us; // the last step's time; 0 until the first step
    UiTweenCurve curve;
    bool active;
};
// Starts toward `to` from the current value (a zero duration lands there on the next step).
void ui_tween_start(UiTween*, float to, u32 duration_us, UiTweenCurve) noexcept;
// Puts the value where a finger holds it: the tween stops.
void ui_tween_set(UiTween*, float value) noexcept;
// Advances to now_us; frame_us is the display's frame period (the first step's back-dating). False once at `to`.
bool ui_tween_step(UiTween*, u64 now_us, u32 frame_us) noexcept;
// Android's scroll fling (OverScroller's spline at ViewConfiguration's scroll friction .015): the release velocity
// fixes a distance and a duration, travelled along the spline. The caller adds the offset to the origin, clamps it to
// the content and, at an end, hands the fling's velocity to the stretch (ui_stretch_absorb).
struct UiFling {
    float velocity, distance;  // the release velocity; the signed distance it travels
    u32 duration_us;
    u64 start_us;
};
void ui_fling_start(UiFling*, float velocity, u64 now_us) noexcept;
// The offset from the origin and the velocity at now_us; false once the fling has ended (offset == distance).
bool ui_fling_sample(const UiFling&, u64 now_us, float* offset, float* velocity) noexcept;

// Android 12's stretch overscroll (EdgeEffect's stretch) at one edge of a scroll viewport: a pull past the end
// stretches the content instead of moving it, and a release or a fling's impact springs it back to 0.
struct UiStretch {
    float distance, velocity;  // the pull as a fraction [0, 1] of the extent; the recede spring's velocity, DIP/s
    float extent;              // the viewport's length along the scroll axis, DIPs
    u64 time_us;
    bool receding;
};
// Pulls by delta DIPs (positive away from the edge, negative back toward it) on a viewport extent DIPs long; returns
// the DIPs it consumed, which the scroll does not apply (a pull back consumes only the stretch it releases).
float ui_stretch_pull(UiStretch*, float delta, float extent) noexcept;
// The finger let go: the stretch recedes from now_us.
void ui_stretch_release(UiStretch*, u64 now_us) noexcept;
// A fling reached the edge at speed DIP/s (positive): the content stretches and recedes.
void ui_stretch_absorb(UiStretch*, float speed, float extent, u64 now_us) noexcept;
// Advances the recede spring to now_us; false once the stretch is 0 or held by a finger.
bool ui_stretch_step(UiStretch*, u64 now_us) noexcept;
// The content's scale along the scroll axis about the stretched edge (1 at rest, at most 1.032).
float ui_stretch_scale(const UiStretch&) noexcept;

} // namespace maicord
