#pragma once

#include "maicord/core/time.hpp"
#include "maicord/os/thread.hpp"

namespace maicord {

// Polls the predicate every 5 ms for up to the given milliseconds; false when it never held.
template <typename Predicate> bool test_wait_until(Predicate predicate, u32 milliseconds) noexcept {
    const u64 end = clock_monotonic_milliseconds() + milliseconds;
    while (!predicate()) {
        if (clock_monotonic_milliseconds() >= end) return false;
        thread_sleep(5);
    }
    return true;
}

} // namespace maicord
