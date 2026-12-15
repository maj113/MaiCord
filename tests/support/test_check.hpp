#pragma once

#include "test_output.hpp"

namespace maicord {

// The failures of a test executable that checks through check(); test_exit(g_failures, ...) reports them.
inline u32 g_failures;

inline void check(bool condition, const char* label) noexcept { test_check(&g_failures, condition, label); }

} // namespace maicord
