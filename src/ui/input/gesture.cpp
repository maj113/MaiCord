#include "maicord/ui/input/gesture.hpp"

namespace maicord {
namespace {
enum State : u8 { idle, pending, held, moved, panning, pinch_wait, pinching };
// VelocityTracker: the least-squares horizon, and the gap after which a pointer counts as having stopped.
constexpr u64 kHorizonUs = 100'000, kStoppedUs = 40'000;
constexpr u32 kSamples = sizeof(UiGesture::samples) / sizeof(UiGesture::Sample);

// The centroid of the contacts down and their span (ScaleGestureDetector: twice the mean distance from the centroid
// along each axis, combined).
void measure(const UiGesture& g, float* x, float* y, float* span) noexcept {
    const float n = g.count;
    float sx = 0, sy = 0, dx = 0, dy = 0;
    for (u32 i = 0; i < g.count; ++i) {
        sx += g.pointers[i].x;
        sy += g.pointers[i].y;
    }
    *x = sx / n;
    *y = sy / n;
    for (u32 i = 0; i < g.count; ++i) {
        dx += absolute_value(g.pointers[i].x - *x);
        dy += absolute_value(g.pointers[i].y - *y);
    }
    dx *= 2 / n;
    dy *= 2 / n;
    *span = __builtin_elementwise_sqrt(dx * dx + dy * dy);
}

// A contact went down or up: the centroid and span jump, the movement measured from them does not.
void rebase(UiGesture* g) noexcept {
    const float x = g->x, y = g->y;
    measure(*g, &g->x, &g->y, &g->span);
    g->start_x += g->x - x;
    g->start_y += g->y - y;
    g->start_span = g->span;
}

const UiGesture::Sample& newest(const UiGesture& g) noexcept {
    return g.samples[(g.sample_head + g.sample_count - 1) % kSamples];
}

// Appends the centroid's path moved by dx, dy at time_us as VelocityTracker's addMovement does: a sample at the same
// time replaces the last, a gap over 40 ms starts afresh, samples older than 100 ms drop out.
void track(UiGesture* g, float dx, float dy, u64 time_us) noexcept {
    UiGesture::Sample sample{0, 0, time_us};
    if (g->sample_count) {
        const UiGesture::Sample& last = newest(*g);
        sample.x = last.x + dx;
        sample.y = last.y + dy;
        if (last.time_us == time_us) --g->sample_count;
        else if (time_us > last.time_us + kStoppedUs) g->sample_count = 0;
    }
    if (g->sample_count == kSamples) {
        g->sample_head = static_cast<u8>((g->sample_head + 1) % kSamples);
        --g->sample_count;
    }
    g->samples[(g->sample_head + g->sample_count++) % kSamples] = sample;
    while (g->sample_count > 1 && time_us - g->samples[g->sample_head].time_us > kHorizonUs) {
        g->sample_head = static_cast<u8>((g->sample_head + 1) % kSamples);
        --g->sample_count;
    }
}

// VelocityTracker's LSQ2 (LeastSquaresVelocityTrackerStrategy::solveUnweightedLeastSquaresDeg2; a line through two
// samples), in float as there; 0 when the pointer stopped 40 ms before it went up. Clamped to the maximum fling
// velocity.
void velocity(const UiGesture& g, u64 up_us, float* vx, float* vy) noexcept {
    const u32 n = g.sample_count;
    if (n < 2 || up_us > newest(g).time_us + kStoppedUs) return;
    const UiGesture::Sample& last = newest(g);
    float sxi = 0, sxi2 = 0, sxi3 = 0, sxi4 = 0, syi[2]{}, sxiyi[2]{}, sxi2yi[2]{}, v[2]{};
    for (u32 i = 0; i < n; ++i) {
        const UiGesture::Sample& s = g.samples[(g.sample_head + i) % kSamples];
        const float xi = -static_cast<float>(last.time_us - s.time_us) * 1e-6f, xi2 = xi * xi, yi[2]{s.x, s.y};
        sxi += xi;
        sxi2 += xi2;
        sxi3 += xi2 * xi;
        sxi4 += xi2 * xi2;
        for (u32 a = 0; a < 2; ++a) {
            syi[a] += yi[a];
            sxiyi[a] += xi * yi[a];
            sxi2yi[a] += xi2 * yi[a];
        }
    }
    const UiGesture::Sample& first = g.samples[g.sample_head];
    const float count = static_cast<float>(n), sxx = sxi2 - sxi * sxi / count, sxx2 = sxi3 - sxi * sxi2 / count,
                sx2x2 = sxi4 - sxi2 * sxi2 / count, denominator = sxx * sx2x2 - sxx2 * sxx2;
    for (u32 a = 0; a < 2; ++a) {
        if (n == 2) v[a] = (a ? last.y - first.y : last.x - first.x) / (-sxi);
        else if (denominator != 0)
            v[a] = ((sxiyi[a] - sxi * syi[a] / count) * sx2x2 - (sxi2yi[a] - sxi2 * syi[a] / count) * sxx2) /
                   denominator;
    }
    *vx = clamp_value(v[0], -kUiMaximumFlingVelocity, kUiMaximumFlingVelocity);
    *vy = clamp_value(v[1], -kUiMaximumFlingVelocity, kUiMaximumFlingVelocity);
}

UiGestureEvent event(UiGestureKind kind, const UiGesture& g) noexcept {
    return {kind, g.axis, 0, g.x, g.y, 0, 0, 1, 0, 0};
}

float past(float distance, float slop) noexcept { return distance < 0 ? distance + slop : distance - slop; }
} // namespace

UiGestureEvent ui_gesture_touch(UiGesture* g, const UiTouch& touch) noexcept {
    if (touch.phase == UiTouchPhase::cancel) return ui_gesture_cancel(g);
    u32 index = 0;
    while (index < g->count && g->pointers[index].id != touch.id) ++index;
    if (touch.phase == UiTouchPhase::down) {
        if (index < g->count || g->count == kUiGesturePointers) return {};
        g->pointers[g->count++] = {touch.x, touch.y, touch.id};
        rebase(g);
        if (g->count == 1) {
            // GestureDetector's double tap: this down 40-300 ms after the last tap's up, within 100 DIPs of its down.
            const float tx = touch.x - g->tap_x, ty = touch.y - g->tap_y;
            const u64 gap = touch.time_us - g->tap_up_us;
            const float slop = kUiDoubleTapSlop * kUiDoubleTapSlop;
            if (gap < kUiDoubleTapMinimumUs || gap > kUiDoubleTapTimeoutUs || tx * tx + ty * ty > slop)
                g->tap_count = 0;
            g->state = pending;
            g->axis = UiGestureAxis::none;
            g->pressed = false;
            g->down_us = touch.time_us;
            g->start_x = touch.x;
            g->start_y = touch.y;
            g->sample_count = 0;
            track(g, 0, 0, touch.time_us);
        } else if (g->state < panning) {
            g->state = pinch_wait;
            g->start_x = g->x;
            g->start_y = g->y;
        }
        return {};
    }
    if (index == g->count) return {};
    if (touch.phase == UiTouchPhase::up) {
        g->pointers[index] = g->pointers[--g->count];
        if (g->count) {
            rebase(g);
            return {};
        }
        UiGestureEvent e = event(UiGestureKind::release, *g);
        e.x = touch.x;
        e.y = touch.y;
        // The up itself can land past the slop when the moves before it never came (a quick swipe's events
        // coalesced): that is no tap on what lies under the finger.
        const float ux = touch.x - g->start_x, uy = touch.y - g->start_y;
        const bool still = ux * ux + uy * uy <= kUiTouchSlop * kUiTouchSlop;
        if (g->state == pending && touch.time_us - g->down_us >= kUiLongPressTimeoutUs) {
            e.kind = UiGestureKind::long_press;  // up before its timeout was serviced
        } else if (g->state == pending && still) {
            e.kind = UiGestureKind::tap;
            e.count = ++g->tap_count;
            g->tap_x = g->start_x;
            g->tap_y = g->start_y;
            g->tap_up_us = touch.time_us;
        } else if (g->state == panning || g->state == pinching) {
            e.kind = g->state == panning ? UiGestureKind::pan_end : UiGestureKind::pinch_end;
            velocity(*g, touch.time_us, &e.vx, &e.vy);
        }
        if (e.kind != UiGestureKind::tap) g->tap_count = 0;
        g->state = idle;
        return e;
    }
    g->pointers[index].x = touch.x;
    g->pointers[index].y = touch.y;
    const float last_x = g->x, last_y = g->y, last_span = g->span;
    measure(*g, &g->x, &g->y, &g->span);
    UiGestureEvent e = event(g->state == panning ? UiGestureKind::pan : UiGestureKind::pinch, *g);
    e.dx = g->x - last_x;
    e.dy = g->y - last_y;
    if (last_span > 0 && g->span > 0) e.scale = g->span / last_span;
    track(g, e.dx, e.dy, touch.time_us);
    const float tx = g->x - g->start_x, ty = g->y - g->start_y;
    const bool beyond = tx * tx + ty * ty > kUiTouchSlop * kUiTouchSlop;
    if (g->state == pending || g->state == held) {
        if (!beyond) return {};
        g->state = moved;
    }
    if (g->state == moved) {
        // A vertical pan locks past the touch slop, a horizontal one only past the host's horizontal slop (a pager's
        // by default).
        const float ax = absolute_value(tx), ay = absolute_value(ty);
        const float horizontal = g->horizontal_slop > 0 ? g->horizontal_slop : kUiPagingTouchSlop;
        if (ay > kUiTouchSlop && ay >= ax) {
            g->axis = UiGestureAxis::vertical;
            e.dx = tx;
            e.dy = past(ty, kUiTouchSlop);
        } else if (ax > horizontal && ax > ay) {
            g->axis = UiGestureAxis::horizontal;
            e.dx = past(tx, horizontal);
            e.dy = ty;
        } else {
            return {};
        }
        g->state = panning;
        e.kind = UiGestureKind::pan_start;
        e.axis = g->axis;
        return e;
    }
    if (g->state == pinch_wait) {
        // ScaleGestureDetector's span slop is twice the touch slop.
        if (!beyond && absolute_value(g->span - g->start_span) <= kUiPagingTouchSlop) return {};
        g->state = pinching;
        e.kind = UiGestureKind::pinch_start;
        e.dx = tx;
        e.dy = ty;
        e.scale = g->start_span > 0 && g->span > 0 ? g->span / g->start_span : 1;
    }
    return e;
}

u64 ui_gesture_deadline_us(const UiGesture& g) noexcept {
    return g.state != pending ? 0 : g.down_us + (g.pressed ? kUiLongPressTimeoutUs : kUiTapTimeoutUs);
}

UiGestureEvent ui_gesture_tick(UiGesture* g, u64 now_us) noexcept {
    const u64 due = ui_gesture_deadline_us(*g);
    if (!due || now_us < due) return {};
    if (!g->pressed) {
        g->pressed = true;
        return event(UiGestureKind::press, *g);
    }
    g->state = held;
    return event(UiGestureKind::long_press, *g);
}

UiGestureEvent ui_gesture_cancel(UiGesture* g) noexcept {
    const bool active = g->count != 0;
    g->count = 0;
    g->state = idle;
    g->tap_count = 0;
    return active ? event(UiGestureKind::cancel, *g) : UiGestureEvent{};
}

} // namespace maicord
