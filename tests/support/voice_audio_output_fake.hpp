#pragma once

#include "maicord/platform/audio/voice_audio_output.hpp"

namespace maicord {

// tests/support/voice_audio_output_fake.cpp takes the place of the system's voice output
// (src/platform/audio/voice_audio_output.cpp): no device, no thread; it counts the starts.
extern u32 g_voice_audio_output_starts;

} // namespace maicord
