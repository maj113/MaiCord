// Text to speech on Android: not yet. android.speech.tts.TextToSpeech reports that it is ready through an
// OnInitListener, a Java interface that only the Java adapter can implement. Until then speech_speak returns false and
// the caller logs speech_unavailable, as on a Linux desktop without speech-dispatcher.
#include "maicord/platform/audio/speech.hpp"

namespace maicord {

bool speech_speak(Speech* speech, Utf8View, i32) noexcept {
    speech->attempted = true;
    return false;
}

void speech_release(Speech* speech) noexcept {
    speech->voice = nullptr;
    speech->attempted = false;
}

} // namespace maicord
