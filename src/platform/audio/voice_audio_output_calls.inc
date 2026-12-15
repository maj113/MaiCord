// voice_audio_output_stop and voice_audio_output_running, the same over WASAPI, PulseAudio and AAudio: included inside
// namespace maicord by voice_audio_output.cpp, pulse/ and android/voice_audio_output.cpp, after the Runtime and
// free_runtime they use.

void voice_audio_output_stop(VoiceAudioOutput* output) noexcept {
    if (!output->runtime) return;
    auto* r = static_cast<Runtime*>(output->runtime);
    // AAudio's thread reads a flag at each period instead of polling the event; the other runtimes have none.
    [](auto& runtime) noexcept {
        if constexpr (requires { runtime.stopping; }) write_release(&runtime.stopping, 1);
    }(*r);
    event_set(r->stop);
    // A stalled or wedged audio service or driver must not free memory the thread may still use.
    if (!thread_wait(r->thread, 5000)) return;
    free_runtime(r);
    output->runtime = nullptr;
}

bool voice_audio_output_running(const VoiceAudioOutput& output) noexcept {
    return output.runtime != nullptr;
}
