#pragma once
#include "maicord/app/gateway/voice_control.hpp"
#include "maicord/app/voice/connection.hpp"
#include "maicord/app/voice/playback.hpp"
#include "maicord/app/voice/transmit.hpp"
#include "maicord/app/voice/video_sink.hpp"
#include "maicord/app/voice/audio_settings.hpp"
#include "maicord/platform/audio/voice_audio_output.hpp"
#if defined(MAICORD_CAMERA_SEND)
#include "maicord/app/voice/camera_send.hpp"
#endif

namespace maicord {
inline constexpr u32 kVoiceReceiveDatagramBytes = 2048;
enum class VoiceReceiveResult : u8 {
    queued,
    ignored, // RTCP, non-Opus payload, non-audio source or no playback.
    lost,    // DAVE not ready/rejected or jitter refusal: the gap is concealed.
    invalid,
    video // Handed to the video sink (RTP core; DAVE runs per assembled frame).
};
// Worker-owned receive path: transport plaintext -> RTP payload -> DAVE ->
// per-SSRC jitter buffer; an audio thread renders the mix to WASAPI. The UDP
// buffers are lent to the connection's media transport until it drains, so
// this object must live as long as the connection.
struct VoiceReceive {
    VoicePlayback playback;
    VoiceVideoSink video; // Camera/screen sources; frames go to video.frames.
    VoiceAudioOutput output;
    VoiceConnection* connection;
    u64 media_revision, speaking_deadline_ms;
    wchar_t output_device[kVoiceDeviceIdCharacters];
    // One datagram slice per concurrently posted read (video keyframe bursts).
    u8 receive_buffer[kVoiceUdpMediaReceiveSlots * kVoiceReceiveDatagramBytes];
    u8 send_buffer[kVoiceReceiveDatagramBytes];
    u8 dave_output[kVoiceReceiveDatagramBytes];
#if defined(MAICORD_CAMERA_SEND)
    // The call's camera stream on this connection (null on a watched stream's): the drive runs it, its RTCP and
    // deadline come through here.
    CameraSend* camera;
#endif
};
// DAVE opens an audio payload through voice_connection_dave_decrypt (connection's session).
VoiceReceiveResult voice_receive_packet(VoiceReceive* receive, const VoiceReceivedPacket& packet,
                                        ConstSlice<u8> plaintext, u64 now_us) noexcept;
// After voice_connection_drive: attaches the media transport once Session
// Description keys are current, runs audio output while the call lives and
// applies self/server deafen. The output opens when the media attaches, or with
// output_on_audio (a watched stream) at the first audio packet, so a stream
// without audio has no output.
void voice_receive_drive(VoiceReceive* receive, VoiceConnection* connection, const GatewayVoiceControl& voice,
                         u64 now_ms, bool output_on_audio) noexcept;
// Joins the audio thread and frees playback memory. Transport buffers stay
// owned by this object.
void voice_receive_stop(VoiceReceive* receive) noexcept;
// Sorted speaking users; also schedules the wake-up when the set next changes.
u32 voice_receive_speaking(VoiceReceive* receive, Slice<u64> users, u64 now_ms) noexcept;
u64 voice_receive_deadline(const VoiceReceive& receive) noexcept;
// Output endpoint and volume; a changed endpoint reopens running output.
void voice_receive_configure(VoiceReceive* receive, const VoiceAudioSettings& settings) noexcept;
}
