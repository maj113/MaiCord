#include "maicord/app/voice/preferences.hpp"
#include "maicord/app/account/account_profile.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/media/video/stream_quality.hpp"

namespace maicord {
namespace {
constexpr u8 kMagic[8]{'M', 'A', 'I', 'V', 'O', 'I', 'C', 'E'};
constexpr u32 kHeaderBytes = 40, kChecksumOffset = 32, kUserBytes = 11;
// v4 ends with the connection sounds switch (0 or 1) and their volume, after the user table. On a touch screen bits 1
// and 2 of the switch's byte are Echo Cancellation off and Automatic Gain Control off.
#if defined(MAICORD_TOUCH_SHELL)
constexpr u8 kEchoOff = 2, kGainOff = 4;
#endif
constexpr u32 kSoundBytes = 2;
constexpr u8 kAutomatic = 1, kProcessing = 2, kSelfMute = 4, kSelfDeaf = 8, kSoundboardMuted = 16, kStreamMuted = 32,
             kStreamHidePreview = 64, kStreamUnlocked = 128;
// Byte 27: the stream preset in bits 0-1, the resolution's index in kStreamResolutions in bits 2-4 and the frame
// rate's index in kStreamFrameRates in bits 5-6.
template <class T, usize N> u32 index_of(const T (&values)[N], T value) noexcept {
    for (u32 i = 0; i < N; ++i)
        if (values[i] == value) return i;
    return N;
}

u32 id_length(const wchar_t* id) noexcept {
    u32 length = 0;
    while (length + 1 < kVoiceDeviceIdCharacters && id[length]) ++length;
    return length;
}
u64 checksum(const ConstSlice<u8>& record) noexcept {
    u64 hash = hash64_bytes(kHash64Seed, record.data, kChecksumOffset);
    return hash64_bytes(hash, record.data + kHeaderBytes, record.count - kHeaderBytes);
}
bool user_path(wchar_t* path, bool create) noexcept {
    return data_path(path, kAccountProfileMaximumPathCharacters, L"voice.bin", create).ok();
}
}

VoicePreferences voice_preferences_defaults() noexcept {
    VoicePreferences preferences{};
    preferences.audio = voice_audio_settings_defaults();
    preferences.soundboard_volume = 100;
    preferences.connection_sounds = true;
    preferences.connection_sound_volume = 100;
    preferences.stream_preset = 1;
    preferences.stream_fps = 30;
    preferences.stream_resolution = 720;
    return preferences;
}

bool voice_preferences_valid(const VoicePreferences& p) noexcept {
    const auto& a = p.audio;
    if (a.input_gain_percent > 200 || a.output_gain_percent > 200 ||
        a.push_to_talk_release_ms > kVoiceMaximumPushToTalkReleaseMs ||
        static_cast<u8>(a.mode) > static_cast<u8>(VoiceInputMode::push_to_talk) || a.sensitivity > kVoiceLevelMaximum ||
        p.user_count > kVoicePreferenceUsers || p.soundboard_volume > 100 || p.connection_sound_volume > 100 ||
        p.stream_preset < 1 || p.stream_preset > 3 || index_of(kStreamResolutions, p.stream_resolution) == 5 ||
        index_of(kStreamFrameRates, p.stream_fps) == 3 ||
        a.input_device[kVoiceDeviceIdCharacters - 1] ||
        a.output_device[kVoiceDeviceIdCharacters - 1])
        return false;
    for (u32 i = 0; i < p.user_count; ++i)
        if (!p.users[i].user_id || p.users[i].gain_percent > 200) return false;
    return true;
}

VoiceUserVolume voice_preferences_user(const VoicePreferences& p, u64 user_id) noexcept {
    for (u32 i = 0; i < p.user_count; ++i)
        if (p.users[i].user_id == user_id) return p.users[i];
    return {user_id, 100, false};
}

bool voice_preferences_set_user(VoicePreferences* p, u64 user_id, u32 gain_percent, bool muted) noexcept {
    if (!user_id || gain_percent > 200) return false;
    u32 index = 0;
    while (index < p->user_count && p->users[index].user_id != user_id) ++index;
    if (index < p->user_count) {
        // Keep the table ordered by last change: remove, then append.
        for (u32 i = index + 1; i < p->user_count; ++i) p->users[i - 1] = p->users[i];
        --p->user_count;
    }
    if (gain_percent == 100 && !muted) return true;
    if (p->user_count == kVoicePreferenceUsers) {
        for (u32 i = 1; i < p->user_count; ++i) p->users[i - 1] = p->users[i];
        --p->user_count;
    }
    p->users[p->user_count++] = {user_id, static_cast<u16>(gain_percent), muted};
    return true;
}

u32 voice_preferences_encode(const VoicePreferences& p, Slice<u8> output) noexcept {
    if (!voice_preferences_valid(p)) return 0;
    const auto& a = p.audio;
    const u32 input = id_length(a.input_device), speaker = id_length(a.output_device);
    const u32 bytes = kHeaderBytes + (input + speaker) * 2 + 2 + p.user_count * kUserBytes + kSoundBytes;
    // The callers' record holds kVoicePreferencesMaximumBytes, the most a valid p encodes to.
    clear_bytes(output.data, bytes);
    u8* r = output.data;
    copy_bytes(r, kMagic, 8);
    byte_store_le32(r + 8, kVoicePreferencesVersion);
    byte_store_le32(r + 12, bytes);
    byte_store_le16(r + 16, a.input_gain_percent);
    byte_store_le16(r + 18, a.output_gain_percent);
    byte_store_le16(r + 20, a.push_to_talk_release_ms);
    r[22] = static_cast<u8>(a.mode);
    r[23] = a.sensitivity;
    r[24] = a.push_to_talk_key;
    r[25] = static_cast<u8>((a.auto_sensitivity ? kAutomatic : 0) | (a.voice_processing ? kProcessing : 0) |
                            (p.self_mute ? kSelfMute : 0) | (p.self_deaf ? kSelfDeaf : 0) |
                            (p.soundboard_muted ? kSoundboardMuted : 0) | (p.stream_muted ? kStreamMuted : 0) |
                            (p.stream_hide_preview ? kStreamHidePreview : 0) |
                            (p.stream_unlocked ? kStreamUnlocked : 0));
    r[26] = p.soundboard_volume;
    r[27] = static_cast<u8>(p.stream_preset | (index_of(kStreamResolutions, p.stream_resolution) << 2) |
                            (index_of(kStreamFrameRates, p.stream_fps) << 5));
    byte_store_le16(r + 28, static_cast<u16>(input));
    byte_store_le16(r + 30, static_cast<u16>(speaker));
    u32 at = kHeaderBytes;
    for (u32 i = 0; i < input; ++i, at += 2) byte_store_le16(r + at, static_cast<u16>(a.input_device[i]));
    for (u32 i = 0; i < speaker; ++i, at += 2)
        byte_store_le16(r + at, static_cast<u16>(a.output_device[i]));
    byte_store_le16(r + at, static_cast<u16>(p.user_count));
    at += 2;
    for (u32 i = 0; i < p.user_count; ++i, at += kUserBytes) {
        byte_store_le64(r + at, p.users[i].user_id);
        byte_store_le16(r + at + 8, p.users[i].gain_percent);
        r[at + 10] = p.users[i].muted ? 1 : 0;
    }
#if defined(MAICORD_TOUCH_SHELL)
    r[at] = static_cast<u8>((p.connection_sounds ? 1 : 0) | (a.echo_cancellation ? 0 : kEchoOff) |
                            (a.gain_control ? 0 : kGainOff));
#else
    r[at] = p.connection_sounds ? 1 : 0;
#endif
    r[at + 1] = p.connection_sound_volume;
    byte_store_le64(r + kChecksumOffset, checksum({r, bytes}));
    return bytes;
}

bool voice_preferences_decode(ConstSlice<u8> record, VoicePreferences* preferences) noexcept {
    const u8* r = record.data;
    if (record.count < kHeaderBytes + 2 || !bytes_equal(r, kMagic, 8)) return false;
    if (byte_load_le32(r + 8) != kVoicePreferencesVersion || byte_load_le32(r + 12) != record.count ||
        byte_load_le64(r + kChecksumOffset) != checksum(record) || r[26] > 100 || (r[27] & 0x80))
        return false;
    const u32 input = byte_load_le16(r + 28), speaker = byte_load_le16(r + 30);
    if (input >= kVoiceDeviceIdCharacters || speaker >= kVoiceDeviceIdCharacters ||
        kHeaderBytes + (input + speaker) * 2 + 2 > record.count)
        return false;
    VoicePreferences decoded = voice_preferences_defaults();
    auto& a = decoded.audio;
    a.input_gain_percent = byte_load_le16(r + 16);
    a.output_gain_percent = byte_load_le16(r + 18);
    a.push_to_talk_release_ms = byte_load_le16(r + 20);
#if defined(__ANDROID__)
    // Android has no Push to Talk (settings_binding_unavailable): a saved one talks on voice activity.
    a.mode = VoiceInputMode::voice_activity;
#else
    a.mode = static_cast<VoiceInputMode>(r[22]);
#endif
    a.sensitivity = r[23];
    a.push_to_talk_key = r[24];
    a.auto_sensitivity = (r[25] & kAutomatic) != 0;
    a.voice_processing = (r[25] & kProcessing) != 0;
    decoded.self_mute = (r[25] & kSelfMute) != 0;
    decoded.self_deaf = (r[25] & kSelfDeaf) != 0;
    decoded.soundboard_muted = (r[25] & kSoundboardMuted) != 0;
    decoded.soundboard_volume = r[26];
    const u32 resolution = (r[27] >> 2) & 7, fps = (r[27] >> 5) & 3;
    if (resolution >= 5 || fps >= 3) return false;
    decoded.stream_preset = static_cast<u8>(r[27] & 3);
    decoded.stream_resolution = kStreamResolutions[resolution];
    decoded.stream_fps = kStreamFrameRates[fps];
    decoded.stream_muted = (r[25] & kStreamMuted) != 0;
    decoded.stream_hide_preview = (r[25] & kStreamHidePreview) != 0;
    decoded.stream_unlocked = (r[25] & kStreamUnlocked) != 0;
    u32 at = kHeaderBytes;
    for (u32 i = 0; i < input; ++i, at += 2)
        a.input_device[i] = static_cast<wchar_t>(byte_load_le16(r + at));
    for (u32 i = 0; i < speaker; ++i, at += 2)
        a.output_device[i] = static_cast<wchar_t>(byte_load_le16(r + at));
    decoded.user_count = byte_load_le16(r + at);
    at += 2;
    if (decoded.user_count > kVoicePreferenceUsers || at + decoded.user_count * kUserBytes + kSoundBytes != record.count)
        return false;
    for (u32 i = 0; i < decoded.user_count; ++i, at += kUserBytes) {
        if (r[at + 10] > 1) return false;
        decoded.users[i] = {byte_load_le64(r + at), byte_load_le16(r + at + 8), r[at + 10] != 0};
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (r[at] & ~(1 | kEchoOff | kGainOff)) return false;
    decoded.connection_sounds = (r[at] & 1) != 0;
    a.echo_cancellation = !(r[at] & kEchoOff);
    a.gain_control = !(r[at] & kGainOff);
#else
    if (r[at] > 1) return false;
    decoded.connection_sounds = r[at] != 0;
#endif
    decoded.connection_sound_volume = r[at + 1];
    if (!voice_preferences_valid(decoded)) return false;
    *preferences = decoded;
    return true;
}

bool voice_preferences_load(VoicePreferences* preferences) noexcept {
    wchar_t path[kAccountProfileMaximumPathCharacters];
    static u8 record[kVoicePreferencesMaximumBytes];
    if (!user_path(path, false)) return false;
    const FileReadResult read = file_persistence_read_file(path, {record, sizeof(record)});
    return read.ok() && voice_preferences_decode({record, read.bytes}, preferences);
}

bool voice_preferences_save(const VoicePreferences& preferences) noexcept {
    wchar_t path[kAccountProfileMaximumPathCharacters];
    static u8 record[kVoicePreferencesMaximumBytes];
    if (!user_path(path, true)) return false;
    const u32 bytes = voice_preferences_encode(preferences, {record, sizeof(record)});
    const u32 length = wide_length(path, kAccountProfileMaximumPathCharacters);
    return bytes && length && file_persistence_write_atomic(path, length, {record, bytes}).ok();
}
}
