#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/sys/linux/process.hpp"

namespace maicord {

// Reports whether one of the command-line arguments after the program name is exactly name.
inline bool test_has_argument(const char* name) noexcept {
    const ProcessStartup& startup = process_startup();
    for (int i = 1; i < startup.argc; ++i)
        if (c_string_equal(startup.argv[i], name)) return true;
    return false;
}

} // namespace maicord
