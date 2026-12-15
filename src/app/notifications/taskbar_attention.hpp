#pragma once
#include "maicord/core/base.hpp"

#include "maicord/core/win32_types.hpp"

namespace maicord::app_detail {
#if defined(__ANDROID__)
// Android has no taskbar and no launcher count of its own (the launcher's dot comes from the posted notifications): the
// badge is not counted and nothing flashes.
inline void application_taskbar_attention_tick(u64) noexcept {}
inline void application_taskbar_attention_notify() noexcept {}
inline void application_taskbar_attention_release() noexcept {}
#else
// Main-loop tick: projects mentions/unread into the taskbar overlay badge and
// flashes the button for notifications admitted while unfocused.
void application_taskbar_attention_tick(u64 now_ms) noexcept;
// A message notification passed policy; flashes on the next tick if unfocused.
void application_taskbar_attention_notify() noexcept;
#if defined(_WIN32)
// Returns true for TaskbarButtonCreated.
bool application_taskbar_attention_window_message(UINT message) noexcept;
#endif
void application_taskbar_attention_release() noexcept;
// Last counted mentions (plus friend requests) and unread state; the tray reuses them.
void application_taskbar_attention_counts(u32* mentions, bool* unread) noexcept;
#endif
}
