#include "maicord/app/voice/preferences.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
// Writes a record's version, size and checksum as a writer of that version would have.
void reseal(u8* record, u32 bytes, u32 version) noexcept {
    byte_store_le32(record + 8, version);
    byte_store_le32(record + 12, bytes);
    u64 hash = hash64_bytes(kHash64Seed, record, 32);
    hash = hash64_bytes(hash, record + 40, bytes - 40);
    byte_store_le64(record + 32, hash);
}

void test_record(Check check) noexcept {
    static VoicePreferences original, decoded;
    static u8 record[kVoicePreferencesMaximumBytes];
    original = voice_preferences_defaults();
    const wchar_t mic[] = L"{0.0.1.00000000}.{a1b2c3d4-0000-4000-8000-000000000001}";
    copy_bytes(original.audio.input_device, mic, sizeof(mic));
    original.audio.mode = VoiceInputMode::push_to_talk;
    original.audio.push_to_talk_key = 0x56;
    original.audio.push_to_talk_release_ms = 120;
    original.audio.sensitivity = 37;
    original.audio.auto_sensitivity = false;
    original.audio.input_gain_percent = 150;
    original.self_mute = true;
    voice_preferences_set_user(&original, 1111, 175, false);
    voice_preferences_set_user(&original, 2222, 100, true);
    voice_preferences_set_user(&original, 3333, 100, false); // Default: not stored.
    const u32 bytes = voice_preferences_encode(original, {record, sizeof(record)});
    decoded = voice_preferences_defaults();
    const bool round = bytes && voice_preferences_decode({record, bytes}, &decoded) &&
                       bytes_equal(&decoded.audio, &original.audio, sizeof(VoiceAudioSettings)) &&
                       decoded.self_mute && !decoded.self_deaf && decoded.user_count == 2 &&
                       voice_preferences_user(decoded, 1111).gain_percent == 175 &&
                       voice_preferences_user(decoded, 2222).muted &&
                       voice_preferences_user(decoded, 3333).gain_percent == 100;
    check(round, "Voice preferences: devices, input mode, self state and per-user volume survive a round trip");
    {
        static VoicePreferences board, back;
        static u8 board_record[kVoicePreferencesMaximumBytes];
        board = voice_preferences_defaults();
        board.soundboard_volume = 35;
        board.soundboard_muted = true;
        const u32 n = voice_preferences_encode(board, {board_record, sizeof(board_record)});
        back = voice_preferences_defaults();
        const bool kept = n && voice_preferences_decode({board_record, n}, &back) && back.soundboard_volume == 35 &&
                          back.soundboard_muted && voice_preferences_defaults().soundboard_volume == 100;
        board.soundboard_volume = 101;
        check(kept && !voice_preferences_valid(board),
              "Voice preferences: the soundboard volume and mute survive a round trip");
    }
    {
        // The Go Live stream settings.
        static VoicePreferences stream, back;
        static u8 stream_record[kVoicePreferencesMaximumBytes];
        stream = voice_preferences_defaults();
        const bool defaults = stream.stream_preset == 1 && stream.stream_resolution == 720 && stream.stream_fps == 30 &&
                              !stream.stream_muted && !stream.stream_hide_preview && !stream.stream_unlocked;
        stream.stream_preset = 3;
        stream.stream_resolution = 0;
        stream.stream_fps = 60;
        stream.stream_muted = true;
        stream.stream_hide_preview = true;
        stream.stream_unlocked = true;
        const u32 n = voice_preferences_encode(stream, {stream_record, sizeof(stream_record)});
        back = voice_preferences_defaults();
        const bool kept = n && voice_preferences_decode({stream_record, n}, &back) && back.stream_preset == 3 &&
                          back.stream_resolution == 0 && back.stream_fps == 60 && back.stream_muted &&
                          back.stream_hide_preview && back.stream_unlocked;
        check(defaults && kept, "Voice preferences: the Go Live stream settings survive a round trip");
        stream.stream_fps = 5;
        const bool five = !voice_preferences_valid(stream);
        stream.stream_fps = 30;
        stream.stream_resolution = 900;
        const bool odd = !voice_preferences_valid(stream);
        stream.stream_resolution = 720;
        stream.stream_preset = 4;
        check(five && odd && !voice_preferences_valid(stream),
              "Voice preferences: stream settings outside the offered presets, resolutions and frame rates are refused");
    }
    {
        // The connection sounds switch and volume.
        static VoicePreferences sounds, back;
        static u8 sounds_record[kVoicePreferencesMaximumBytes];
        sounds = voice_preferences_defaults();
        const bool defaults = sounds.connection_sounds && sounds.connection_sound_volume == 100;
        sounds.connection_sounds = false;
        sounds.connection_sound_volume = 35;
        const u32 n = voice_preferences_encode(sounds, {sounds_record, sizeof(sounds_record)});
        back = voice_preferences_defaults();
        const bool kept = n && voice_preferences_decode({sounds_record, n}, &back) && !back.connection_sounds &&
                          back.connection_sound_volume == 35;
        check(defaults && kept, "Voice preferences: the connection sounds switch and volume survive a round trip");
        sounds_record[n - 2] = 8;
        reseal(sounds_record, n, kVoicePreferencesVersion);
        const bool bad_switch = !voice_preferences_decode({sounds_record, n}, &back);
        sounds_record[n - 2] = 1;
        sounds_record[n - 1] = 101;
        reseal(sounds_record, n, kVoicePreferencesVersion);
        const bool bad_volume = !voice_preferences_decode({sounds_record, n}, &back);
        sounds.connection_sound_volume = 101;
        check(bad_switch && bad_volume && !voice_preferences_valid(sounds) && !back.connection_sounds &&
                  back.connection_sound_volume == 35,
              "Voice preferences: an unknown bit in the connection sound byte or a volume above 100 % is refused");
        sounds.connection_sound_volume = 35;
        // Only the current version loads: an older record (v3 had no connection sound bytes) is refused.
        const u32 v3 = voice_preferences_encode(sounds, {sounds_record, sizeof(sounds_record)}) - 2;
        reseal(sounds_record, v3, 3);
        check(!voice_preferences_decode({sounds_record, v3}, &back), "Voice preferences: an older record is refused");
    }
#if defined(MAICORD_TOUCH_SHELL)
    {
        // Echo Cancellation and Automatic Gain Control: on by default and in a record written before them.
        static VoicePreferences effects, back;
        static u8 effects_record[kVoicePreferencesMaximumBytes];
        effects = voice_preferences_defaults();
        const bool defaults = effects.audio.echo_cancellation && effects.audio.gain_control;
        effects.connection_sounds = false;
        const u32 n = voice_preferences_encode(effects, {effects_record, sizeof(effects_record)});
        back = voice_preferences_defaults();
        back.audio.echo_cancellation = back.audio.gain_control = false;
        const bool old = n && effects_record[n - 2] == 0 && voice_preferences_decode({effects_record, n}, &back) &&
                         back.audio.echo_cancellation && back.audio.gain_control && !back.connection_sounds;
        effects.audio.echo_cancellation = false;
        const u32 echo = voice_preferences_encode(effects, {effects_record, sizeof(effects_record)});
        const bool echo_off = echo && voice_preferences_decode({effects_record, echo}, &back) &&
                              !back.audio.echo_cancellation && back.audio.gain_control && !back.connection_sounds;
        effects.audio.echo_cancellation = true;
        effects.audio.gain_control = false;
        effects.connection_sounds = true;
        const u32 gain = voice_preferences_encode(effects, {effects_record, sizeof(effects_record)});
        const bool gain_off = gain && voice_preferences_decode({effects_record, gain}, &back) &&
                              back.audio.echo_cancellation && !back.audio.gain_control && back.connection_sounds;
        check(defaults && old && echo_off && gain_off,
              "Voice preferences: Echo Cancellation and Automatic Gain Control survive a round trip, on by default");
    }
#endif
    record[bytes - 1] ^= 1;
    decoded.audio.sensitivity = 99;
    const bool rejected = !voice_preferences_decode({record, bytes}, &decoded) && decoded.audio.sensitivity == 99 &&
                          !voice_preferences_decode({record, bytes - 1}, &decoded);
    check(rejected, "Voice preferences: corrupted or truncated records are refused without changing the output");

    static VoicePreferences full;
    full = voice_preferences_defaults();
    for (u64 user = 1; user <= kVoicePreferenceUsers + 1; ++user)
        voice_preferences_set_user(&full, user, 50, false);
    voice_preferences_set_user(&full, 2, 60, false); // Touch: moves to newest.
    check(full.user_count == kVoicePreferenceUsers && voice_preferences_user(full, 1).gain_percent == 100 &&
              full.users[full.user_count - 1].user_id == 2 && !voice_preferences_set_user(&full, 7, 201, false),
          "Voice preferences: a full user table evicts the least recently changed user");
}

#if defined(MAICORD_TOUCH_SHELL)
// Discord mobile's Noise Suppression and Voice Processing switches on the system's voice effects.
void test_effects(Check check) noexcept {
    constexpr u8 all = voice_effect_noise | voice_effect_echo | voice_effect_gain;
    VoiceAudioSettings a = voice_audio_settings_defaults();
    const bool defaults = voice_effects_on(a, all) == all && voice_effects_input(a, all);
    a.voice_processing = false;
    const bool noise_off = voice_effects_on(a, all) == (voice_effect_echo | voice_effect_gain) &&
                           voice_effects_input(a, all);
    a.echo_cancellation = a.gain_control = false;
    const bool all_off = !voice_effects_on(a, all) && !voice_effects_input(a, all);
    check(defaults && noise_off && all_off,
          "Voice effects: each switch turns its own effect, and the input is raw only with all three off");
    a = voice_audio_settings_defaults();
    a.echo_cancellation = false;
    const bool missing = voice_effects_on(a, voice_effect_noise | voice_effect_gain) == all - voice_effect_echo &&
                         voice_effects_controlled(voice_effect_noise) == voice_effect_noise;
    // Without a noise suppression effect the switches control nothing: Noise Suppression is the input as a whole.
    const bool whole = !voice_effects_controlled(voice_effect_echo | voice_effect_gain) &&
                       !voice_effects_on(a, voice_effect_echo | voice_effect_gain) &&
                       voice_effects_input(a, voice_effect_echo | voice_effect_gain) && voice_effects_input(a, 0);
    a.voice_processing = false;
    a.echo_cancellation = true;
    check(missing && whole && !voice_effects_input(a, 0) && !voice_effects_input(a, voice_effect_echo),
          "Voice effects: a device without noise suppression has one switch, the voice communication input");
}
#endif
} // namespace
void test_voice_preferences(Check check) noexcept {
    test_record(check);
#if defined(MAICORD_TOUCH_SHELL)
    test_effects(check);
#endif
}
} // namespace maicord
