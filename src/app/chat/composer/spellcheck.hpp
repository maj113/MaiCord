#pragma once
#include "maicord/core/base.hpp"

namespace maicord::app_detail {
// Frame-loop driver for composer misspelling marks (Settings > Chat >
// Spellcheck). COM runs only here and from the context menu, never from
// WM_CHAR. Release before COM teardown at shutdown.
#if defined(__ANDROID__)
// Android has no spell checker of its own (the keyboard checks spelling), so the composer shows no marks.
inline void application_composer_spellcheck_tick(u64) noexcept {}
inline void application_composer_spellcheck_release() noexcept {}
#else
void application_composer_spellcheck_tick(u64 now_ms) noexcept;
void application_composer_spellcheck_release() noexcept;
#endif
}
