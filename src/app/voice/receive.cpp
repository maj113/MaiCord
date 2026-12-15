#include "maicord/app/voice/receive.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/deadline.hpp"

namespace maicord {
namespace {
bool transport_receive(void* context, ConstSlice<u8> bytes, const VoiceReceivedPacket& packet) noexcept {
    // Undecodable or unauthorized media is a loss, never a transport failure.
    voice_receive_packet(static_cast<VoiceReceive*>(context), packet, bytes, voice_playback_now_us());
    return true;
}
void render(void* context, Slice<i16> pcm, u64 now_us) noexcept {
    voice_playback_render(static_cast<VoicePlayback*>(context), pcm, now_us);
}
bool media_attachable(const VoiceConnection& connection) noexcept {
    return connection.media.has_description && connection.identify_submitted &&
           connection.socket.phase == VoiceSocketPhase::open && connection.ready_revision &&
           connection.ready_revision == connection.udp_revision && connection.udp.phase == VoiceUdpPhase::ready &&
           voice_udp_media_drained(connection.media_io);
}
#if defined(MAICORD_CAMERA_SEND)
DaveSealResult camera_seal(void* context, DaveVideoCodec codec, ConstSlice<u8> unit, Slice<u8> prepared,
                           Slice<u8> output) noexcept {
    return dave_session_encrypt_video(&static_cast<VoiceConnection*>(context)->dave_session, codec, unit, prepared,
                                      output);
}
VoiceSocketSend camera_announce(void* context, const VoiceVideoSendStream& stream) noexcept {
    return voice_connection_video(static_cast<VoiceConnection*>(context), stream, clock_monotonic_milliseconds());
}
VoiceUdpMediaSend camera_packet(void* context, ConstSlice<u8> packet) noexcept {
    auto* connection = static_cast<VoiceConnection*>(context);
    return voice_connection_media_send(connection, connection->ready_revision, packet);
}
void drive_camera(VoiceReceive* receive, VoiceConnection* connection, bool current, u64 now_ms) noexcept {
    const auto& media = connection->media;
    camera_send_drive(receive->camera,
                      {connection, current ? connection->ready_revision : 0, media.ssrc, media.video_ssrc,
                       media.video_rtx_ssrc, media.video_codec,
                       voice_connection_video_payload_type(*connection, media.video_codec), media.keyframe_interval_ms,
                       dave_session_can_encrypt(connection->dave_session) && !connection->dave_recovering, camera_seal,
                       camera_announce, camera_packet},
                      now_ms);
}
#endif
}

VoiceReceiveResult voice_receive_packet(VoiceReceive* receive, const VoiceReceivedPacket& packet,
                                        ConstSlice<u8> plaintext, u64 now_us) noexcept {
    // receive_media passes only opened packets, and an RTP one with its current source and member.
    const auto& layout = packet.transport.layout;
    if (layout.kind == MediaPacketKind::rtcp) {
        voice_video_sink_rtcp(&receive->video, plaintext, now_us);
#if defined(MAICORD_CAMERA_SEND)
        if (receive->camera) camera_send_rtcp(receive->camera, plaintext, clock_now_microseconds());
#endif
        return VoiceReceiveResult::ignored;
    }
    // Video RTP is assembled before DAVE; the frame stage decrypts it.
    if (voice_video_source(packet.source))
        return voice_video_sink_packet(&receive->video, packet, plaintext, now_us)
                   ? VoiceReceiveResult::video
                   : VoiceReceiveResult::ignored;
    if (layout.type != kVoiceOpusPayloadType || packet.source.kind != VoiceSourceKind::audio ||
        !receive->playback.streams)
        return VoiceReceiveResult::ignored;
    // rtpsize: the clear header covers fixed header, CSRCs and the extension preamble; extension elements were
    // encrypted and precede the Opus payload. media_packet_payload kept the payload inside plaintext.
    if (!layout.payload_bytes) return VoiceReceiveResult::invalid;
    const ConstSlice<u8> frame{plaintext.data + layout.payload_offset, layout.payload_bytes};
    // DAVE epochs are timed on the worker's GetTickCount64 clock.
    const auto opened = voice_connection_dave_decrypt(receive->connection, packet, frame,
                                                      {receive->dave_output, sizeof(receive->dave_output)},
                                                      clock_monotonic_milliseconds());
    // DAVE writes at most the output it was given; playback refuses an empty frame.
    if (!opened.ok() ||
        !voice_playback_push(&receive->playback, layout.ssrc, packet.member.user_id, packet.member.speaking,
                             layout.sequence, layout.timestamp, {receive->dave_output, opened.bytes}, now_us))
        return VoiceReceiveResult::lost;
    return VoiceReceiveResult::queued;
}

void voice_receive_drive(VoiceReceive* receive, VoiceConnection* connection, const GatewayVoiceControl& voice,
                         u64 now_ms, bool output_on_audio) noexcept {
    receive->connection = connection;
    if (media_attachable(*connection) &&
        (receive->playback.streams || voice_playback_initialize(&receive->playback))) {
        // A new Ready/Description may renumber SSRCs; drop old streams.
        voice_playback_clear(&receive->playback);
        voice_video_sink_stop(&receive->video);
        if (voice_connection_media_start(connection, {receive->receive_buffer, sizeof(receive->receive_buffer)},
                                         {receive->send_buffer, sizeof(receive->send_buffer)}, transport_receive,
                                         receive, kVoiceUdpMediaReceiveSlots)) {
            receive->media_revision = connection->ready_revision;
            if (!output_on_audio && !voice_audio_output_running(receive->output))
                voice_audio_output_start_device(&receive->output, receive->output_device, render,
                                                &receive->playback);
        }
    }
    // The call lives until the connection drains without a pending reconnect.
    if (receive->media_revision && voice_connection_drained(*connection) && !connection->reconnect_pending) {
        voice_receive_stop(receive);
        return;
    }
    // Playback commits a stream with the first audio packet it is given.
    if (output_on_audio && receive->playback.stream_count && !voice_audio_output_running(receive->output))
        voice_audio_output_start_device(&receive->output, receive->output_device, render, &receive->playback);
    voice_playback_set_deafened(&receive->playback,
                                voice.desired.self_deaf || (voice.setup.flags & gateway_voice_deaf));
    voice_video_sink_drive(&receive->video, connection,
                           receive->media_revision && receive->media_revision == connection->ready_revision, now_ms,
                           voice_playback_now_us());
#if defined(MAICORD_CAMERA_SEND)
    if (receive->camera)
        drive_camera(receive, connection,
                     receive->media_revision && receive->media_revision == connection->ready_revision, now_ms);
#endif
}

void voice_receive_stop(VoiceReceive* receive) noexcept {
    voice_audio_output_stop(&receive->output);
#if defined(MAICORD_CAMERA_SEND)
    if (receive->camera) camera_send_stop(receive->camera);
#endif
    voice_playback_release(&receive->playback);
    voice_video_sink_stop(&receive->video);
    receive->video.unwanted_count = 0;
    receive->media_revision = 0;
    receive->speaking_deadline_ms = 0;
}

u32 voice_receive_speaking(VoiceReceive* receive, Slice<u64> users, u64 now_ms) noexcept {
    const u64 now_us = voice_playback_now_us();
    u64 next_us = 0;
    const u32 count = voice_playback_speaking(&receive->playback, now_us, users, &next_us);
    receive->speaking_deadline_ms = next_us > now_us ? now_ms + (next_us - now_us + 999) / 1000 : 0;
    return count;
}

u64 voice_receive_deadline(const VoiceReceive& receive) noexcept {
#if defined(MAICORD_CAMERA_SEND)
    if (receive.camera)
        return earliest_deadline(earliest_deadline(receive.speaking_deadline_ms, voice_video_sink_deadline(receive.video)),
                                 camera_send_deadline(*receive.camera));
#endif
    return earliest_deadline(receive.speaking_deadline_ms, voice_video_sink_deadline(receive.video));
}

void voice_receive_configure(VoiceReceive* receive, const VoiceAudioSettings& settings) noexcept {
    voice_playback_set_master(&receive->playback, settings.output_gain_percent);
    if (voice_device_id_equal(settings.output_device, receive->output_device)) return;
    copy_bytes(receive->output_device, settings.output_device, sizeof(receive->output_device));
    receive->output_device[kVoiceDeviceIdCharacters - 1] = 0;
    if (voice_audio_output_running(receive->output)) {
        voice_audio_output_stop(&receive->output);
        voice_audio_output_start_device(&receive->output, receive->output_device, render, &receive->playback);
    }
}
}
