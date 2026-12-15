#pragma once

// A section of the system trace (Perfetto, systrace) around a phase of a frame on Android: what a recorded trace shows
// of MaiCord's main thread (input, layout, text, paint, effect, submit). ATrace_isEnabled reads a flag the recording
// sets, so a section costs one call while nothing records. On other systems a section is empty and compiles away; the
// type is [[maybe_unused]] so a section there is no unused variable.

#if defined(__ANDROID__)
#include "maicord/sys/android/window.hpp"
#endif

namespace maicord {

struct [[maybe_unused]] SystemTraceSection {
#if defined(__ANDROID__)
    explicit SystemTraceSection(const char* name) noexcept : open(ATrace_isEnabled()) {
        if (open) ATrace_beginSection(name);
    }
    ~SystemTraceSection() { end(); }
    // Ends the section before the scope does (a phase that hands over to the next one mid-function).
    void end() noexcept {
        if (open) {
            open = false;
            ATrace_endSection();
        }
    }
    bool open;
#else
    explicit constexpr SystemTraceSection(const char*) noexcept {}
    constexpr void end() noexcept {}
#endif
    SystemTraceSection(const SystemTraceSection&) = delete;
    SystemTraceSection& operator=(const SystemTraceSection&) = delete;
};

} // namespace maicord
