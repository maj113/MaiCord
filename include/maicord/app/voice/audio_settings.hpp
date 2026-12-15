#pragma once
#include "maicord/core/base.hpp"

namespace maicord {
// Local audio settings for voice calls. Crosses the account module ABI as
// plain data; the client persists them (voice_preferences) and the worker
// applies the latest copy. Levels use one scale: 0..100 = -100..0 dBFS.
inline constexpr u32 kVoiceDeviceIdCharacters = 128; // MMDevice endpoint ID; empty selects the default.
inline constexpr u32 kVoiceLevelMaximum = 100;
inline constexpr u8 kVoiceDefaultSensitivity = 50; // -50 dBFS.
inline constexpr u16 kVoiceDefaultPushToTalkReleaseMs = 20, kVoiceMaximumPushToTalkReleaseMs = 2000;
enum class VoiceInputMode : u8 { voice_activity, push_to_talk };
struct VoiceAudioSettings {
    wchar_t input_device[kVoiceDeviceIdCharacters];
    wchar_t output_device[kVoiceDeviceIdCharacters];
    u16 input_gain_percent, output_gain_percent; // 0..200.
    u16 push_to_talk_release_ms;
    VoiceInputMode mode;
    u8 sensitivity;          // Voice activity threshold on the level scale.
    u8 push_to_talk_key;     // Win32 virtual-key code; zero is unbound.
    bool auto_sensitivity;   // Track the noise floor instead of the fixed threshold.
    bool voice_processing;   // Windows communications effects (echo, noise, gain).
    bool monitor;            // Keep the microphone open for the settings level meter.
#if defined(MAICORD_TOUCH_SHELL)
    // Discord mobile's Voice Processing switches. On a touch screen voice_processing is its Noise Suppression switch
    // (voice_effects_on).
    bool echo_cancellation, gain_control;
    u8 reserved[2];
#else
    u8 reserved[4];
#endif
};
static_assert(sizeof(VoiceAudioSettings) == 528);
// Endpoint IDs are equal up to the first NUL or the buffer end.
inline bool voice_device_id_equal(const wchar_t* a, const wchar_t* b) noexcept {
    u32 i = 0;
    while (i < kVoiceDeviceIdCharacters && a[i] == b[i] && a[i]) ++i;
    return i == kVoiceDeviceIdCharacters || a[i] == b[i];
}
constexpr VoiceAudioSettings voice_audio_settings_defaults() noexcept {
    VoiceAudioSettings settings{};
    settings.input_gain_percent = settings.output_gain_percent = 100;
    settings.push_to_talk_release_ms = kVoiceDefaultPushToTalkReleaseMs;
    settings.sensitivity = kVoiceDefaultSensitivity;
    settings.auto_sensitivity = true;
    settings.voice_processing = true;
#if defined(MAICORD_TOUCH_SHELL)
    settings.echo_cancellation = settings.gain_control = true;
#endif
    return settings;
}
#if defined(MAICORD_TOUCH_SHELL)
// The system's voice effects on Android (android.media.audiofx), as bits.
enum VoiceEffect : u8 { voice_effect_noise = 1, voice_effect_echo = 2, voice_effect_gain = 4 };
// The effects that the switches control on a device that has the `available` effects. Echo cancellation and gain
// control have a switch only when the device also has noise suppression as an effect. Otherwise the one switch is
// the voice communication input as a whole, which is all of its effects.
constexpr u8 voice_effects_controlled(u8 available) noexcept {
    return available & voice_effect_noise ? static_cast<u8>(available & 7) : 0;
}
constexpr u8 voice_effects_on(const VoiceAudioSettings& settings, u8 available) noexcept {
    return static_cast<u8>(voice_effects_controlled(available) &
                           ((settings.voice_processing ? voice_effect_noise : 0) |
                            (settings.echo_cancellation ? voice_effect_echo : 0) |
                            (settings.gain_control ? voice_effect_gain : 0)));
}
// Whether the capture takes the voice communication input: with controlled effects when one of them is on, without
// them when the Noise Suppression switch is on. The voice recognition input has no processing.
constexpr bool voice_effects_input(const VoiceAudioSettings& settings, u8 available) noexcept {
    return voice_effects_controlled(available) ? voice_effects_on(settings, available) != 0 : settings.voice_processing;
}
#endif
enum class VoiceCaptureState : u8 {
    stopped,
    opening,
    capturing,
    waiting // No usable microphone; retried periodically and on endpoint changes.
};
struct VoiceAudioStatus {
    VoiceCaptureState capture;
    u8 level;      // Latest 20 ms input level after gain.
    u8 threshold;  // Voice activity threshold in use (follows the noise floor when automatic).
    bool transmitting;
    u8 reserved;
    u16 round_trip_ms; // Voice gateway heartbeat round trip; zero until measured.
    u32 native_error;
    u64 sent_packets;
};
static_assert(sizeof(VoiceAudioStatus) == 24);
}
