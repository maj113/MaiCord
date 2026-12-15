#pragma once

// Where a producer of pictures and the encoder meet (Android). No picture passes through the client: a MediaProjection
// virtual display (screen_capture.hpp) or a camera session (camera_capture.hpp) draws straight into the encoder's input
// window, which AMediaCodec reads (zero copies; the system scales and converts on the way). The owner of both keeps one
// target (zero-initialized) and hands it to each: the encoder publishes its window and extent (capture_target_set) as
// it makes or remakes its codec, and the producer attached at the time is pointed at it. Other systems keep the type
// (shared camera code names it) but have no producer that uses it.

#include "maicord/core/base.hpp"
#include "maicord/core/win32_kernel.hpp"

struct ANativeWindow;

namespace maicord {

// Points the producer at `window` (null: at nothing), at the extent it is to draw. Runs under the target's lock.
using CaptureRetarget = void (*)(void* producer, ANativeWindow* window, u32 width, u32 height) noexcept;

struct CaptureTarget {
    SRWLOCK lock;
    ANativeWindow* window; // the encoder's input window; null while it has none
    u32 width, height;     // the encoded extent
    void* producer;        // the attached producer, null for none
    CaptureRetarget retarget;
};

// Any thread (the encoder's). Returns once the producer no longer draws into the window published before.
inline void capture_target_set(CaptureTarget* target, ANativeWindow* window, u32 width, u32 height) noexcept {
    AcquireSRWLockExclusive(&target->lock);
    target->window = window;
    target->width = width;
    target->height = height;
    if (target->producer) target->retarget(target->producer, window, width, height);
    ReleaseSRWLockExclusive(&target->lock);
}

// The encoder's side when its window goes: the producer stops drawing into it, unless a newer encoder's window (made
// before this one went) replaced it.
inline void capture_target_withdraw(CaptureTarget* target, ANativeWindow* window) noexcept {
    AcquireSRWLockExclusive(&target->lock);
    if (window && target->window == window) {
        target->window = nullptr;
        target->width = target->height = 0;
        if (target->producer) target->retarget(target->producer, nullptr, 0, 0);
    }
    ReleaseSRWLockExclusive(&target->lock);
}

// The producer's side: from attach (pointed at the current window at once) until detach returns, `retarget` runs for
// each change, under the lock; the producer's own work that must not race a change (making its virtual display or
// camera session) takes the same lock.
inline void capture_target_attach(CaptureTarget* target, void* producer, CaptureRetarget retarget) noexcept {
    AcquireSRWLockExclusive(&target->lock);
    target->producer = producer;
    target->retarget = retarget;
    retarget(producer, target->window, target->width, target->height);
    ReleaseSRWLockExclusive(&target->lock);
}
inline void capture_target_detach(CaptureTarget* target) noexcept {
    AcquireSRWLockExclusive(&target->lock);
    target->producer = nullptr;
    ReleaseSRWLockExclusive(&target->lock);
}

} // namespace maicord
