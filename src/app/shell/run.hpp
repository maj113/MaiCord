#pragma once

#include "maicord/os/wait.hpp"

namespace maicord {

// The application: window, renderer, loop and shutdown. Returns the process exit code.
int application_run() noexcept;

#if defined(__ANDROID__)
// Android runs the same loop one turn at a time on the main thread's looper (src/app/android), which must return to
// the framework between turns. application_start is application_run up to its loop: 0, or the exit code of a failed
// start. Each turn ends with the next wait prepared: the looper wakes when one of application_wait's waitables is
// ready or its timeout passed, and runs application_turn, which reads them without sleeping. False ends the loop;
// application_stop then stops what application_run stops after its loop and returns the exit code.
struct ApplicationWait {
    const Waitable* handles;
    u32 count;
    u32 timeout_ms;
};
int application_start() noexcept;
ApplicationWait application_wait() noexcept;
bool application_turn() noexcept;
int application_stop() noexcept;
#endif

}
