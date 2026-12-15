#pragma once

#include "maicord/core/base.hpp"

namespace maicord::app_detail {

// The time a frame poses its motion at, nanoseconds of CLOCK_MONOTONIC (Choreographer's clock, and the touch input's):
// the last vsync callback's while it is the current frame's (at most one 60 Hz period old), else now. A frame that
// input asks for outside a callback (a tap that opens a sheet or pushes a page) after the app was idle starts its
// motion at the tap, not at a vsync seconds old, which the next callback would step over to the motion's end.
inline constexpr i64 kAndroidFramePeriodNs = 16'666'667;
inline i64 android_pose_ns(i64 vsync_ns, i64 now_ns) noexcept {
    return now_ns - vsync_ns > kAndroidFramePeriodNs ? now_ns : vsync_ns;
}

}
