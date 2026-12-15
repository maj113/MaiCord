#pragma once

#include "maicord/platform/audio/media_audio.hpp"
#include "maicord/platform/audio/notification_audio.hpp"

namespace maicord::audio_detail {

inline MediaAudioResult fail(MediaAudioError error, u32 native = 0) noexcept { return {error, native}; }
inline NotificationAudioResult fail(NotificationAudioError error, u32 native = 0) noexcept {
    return {error, native};
}
inline void add(u64& counter, u32 n = 1) noexcept {
    counter = counter > ~u64{0} - n ? ~u64{0} : counter + n;
}
// The render event of a runtime that has one (PulseAudio's), created and closed with its command and stop events;
// null for a runtime without one (AAudio's).
template <typename Runtime> auto* render_event(Runtime& r) noexcept {
    if constexpr (requires { r.render; })
        return &r.render;
    else return static_cast<decltype(&r.command)>(nullptr);
}

} // namespace maicord::audio_detail
