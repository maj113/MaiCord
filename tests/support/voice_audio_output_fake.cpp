#include "voice_audio_output_fake.hpp"

namespace maicord {

u32 g_voice_audio_output_starts;

bool voice_audio_output_start_device(VoiceAudioOutput* output, const wchar_t*, VoiceAudioRender, void*) noexcept {
    if (output->runtime) return false;
    static u8 running;
    output->runtime = &running;
    ++g_voice_audio_output_starts;
    return true;
}

void voice_audio_output_stop(VoiceAudioOutput* output) noexcept { output->runtime = nullptr; }

bool voice_audio_output_running(const VoiceAudioOutput& output) noexcept { return output.runtime != nullptr; }

} // namespace maicord
