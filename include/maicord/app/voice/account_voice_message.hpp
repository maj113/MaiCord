#pragma once
#include "maicord/app/voice/voice_message.hpp"
#include "maicord/media/containers/ogg_opus.hpp"
#include "maicord/media/audio/opus_decoder.hpp"
#include "maicord/platform/audio/voice_audio_capture.hpp"
#include "maicord/platform/audio/voice_audio_output.hpp"

#include "maicord/core/win32_records.hpp"

namespace maicord {
// Preview decode state, committed only while a finished recording exists.
struct VoiceMessagePreview {
    OggOpusDemuxer demux;
    OpusDecoder decoder;
    i16 decoded[kOpusDecoderMaximumFrames];
    u32 decoded_frames, decoded_offset;
};
// Account-module owner of one recording at a time: capture, encode, preview.
// The capture thread feeds the recorder under the lock; finish stops (joins)
// the capture before closing the stream, so the finished stream is immutable
// and the preview renders it on the output thread.
struct AccountVoiceMessage {
    SrwLock lock;
    VoiceAudioCapture capture; // Shared-mode WASAPI on the selected input (a test links a synthetic source).
    VoiceAudioOutput preview;
    VoiceMessageRecorder recorder;
    VoiceMessageState state;
    VoiceMessageFailure failure;
    u32 native_error;
    u32 serial;
    bool capture_running;
    bool capturing;
    // Latest voice settings: input device, processing and gains.
    wchar_t input_device[kVoiceDeviceIdCharacters];
    wchar_t output_device[kVoiceDeviceIdCharacters];
    u16 input_gain_percent, output_gain_percent;
    bool processing;
    // Preview decode, on the output thread under the lock.
    VoiceMessagePreview* preview_state;
    u64 played_frames; // Audible frames rendered since the preview started.
    bool playing;
};
// Zeroed storage.
void account_voice_message_initialize(AccountVoiceMessage*) noexcept;
void account_voice_message_configure(AccountVoiceMessage*, const VoiceAudioSettings&) noexcept;
// Applies the operation (if any) and fills status. False rejects the command.
bool account_voice_message_command(AccountVoiceMessage*, const VoiceMessageCommand*, VoiceMessageStatus*) noexcept;
void account_voice_message_release(AccountVoiceMessage*) noexcept;
// The preview render callback (48 kHz stereo PCM16), exposed for tests.
void account_voice_message_render(void* context, Slice<i16> pcm, u64 now_us) noexcept;
} // namespace maicord
