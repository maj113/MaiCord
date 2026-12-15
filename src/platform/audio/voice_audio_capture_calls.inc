// voice_audio_capture_stop, _running and _status, the same over WASAPI, PulseAudio and AAudio: included inside
// namespace maicord by voice_audio_capture.cpp, pulse/ and android/voice_audio_capture.cpp, after the Runtime and
// free_runtime they use.

void voice_audio_capture_stop(VoiceAudioCapture* capture) noexcept {
    if (!capture->runtime) return;
    auto* r = static_cast<Runtime*>(capture->runtime);
    // AAudio's thread reads a flag at each period instead of polling the event; the other runtimes have none.
    [](auto& runtime) noexcept {
        if constexpr (requires { runtime.stopping; }) write_release(&runtime.stopping, 1);
    }(*r);
    event_set(r->stop);
    // A stalled or wedged audio service or driver must not free memory the thread may still use.
    if (!thread_wait(r->thread, 5000)) return;
    free_runtime(r);
    capture->runtime = nullptr;
}

bool voice_audio_capture_running(const VoiceAudioCapture& capture) noexcept {
    return capture.runtime != nullptr;
}

VoiceAudioCaptureStatus voice_audio_capture_status(const VoiceAudioCapture& capture) noexcept {
    VoiceAudioCaptureStatus status{};
    if (const auto* r = static_cast<const Runtime*>(capture.runtime)) {
        status.state = static_cast<VoiceCaptureState>(ReadAcquire(&r->state));
        status.native_error = static_cast<u32>(ReadAcquire(&r->native_error));
    }
    return status;
}
