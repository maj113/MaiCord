#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

// The log of the tests that read it, linked in place of src/core/log.cpp: each line goes to g_log_capture as
// "[component] message\n" without its time stamp and level; nothing reaches maicord.log. A full buffer drops the rest.
struct LogCapture {
    char text[8192];
    u32 bytes;
};
inline LogCapture g_log_capture;

} // namespace maicord
