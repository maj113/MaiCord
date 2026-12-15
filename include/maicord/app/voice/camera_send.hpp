#pragma once

// The call's camera video on the main voice connection. Compiled with MAICORD_CAMERA_SEND (Android and the tests): a
// desktop camera later is the switch and a source (platform/capture/camera_capture.hpp).
//
// As Userdoccers' "Sending Video" (docs.discord.food/topics/voice-connections#sending-video): Identify offers the camera
// stream ({"type":"video","rid":"100","quality":100}, connection.cpp), Ready assigns its SSRC and RTX SSRC, and Video
// (op 12) announces it active while the camera sends and clears it (video_ssrc 0, no streams) after. Select Protocol
// offers the codecs the device encodes (encode true) beside the decodable ones, and Session Description names the one
// to send. Each access unit is sealed by the call's DAVE session and sent through the Go Live sender (RTP
// packetization, pacing at the bandwidth estimate, RTX on NACK, sender reports) on the main connection's transport, with
// the video orientation extension (4) on every packet: pictures keep the camera sensor's orientation.

#if defined(MAICORD_CAMERA_SEND)
#include "maicord/app/voice/go_live_send.hpp"
#include "maicord/core/win32_records.hpp"
#include "maicord/platform/encode/gpu_stream_encoder.hpp"
#include "maicord/protocol/voice/dave_codec.hpp"
#include "maicord/protocol/voice/video_signaling.hpp"
#include "maicord/app/voice/dave/frame_crypto.hpp"
#include "maicord/app/voice/socket.hpp"
#include "maicord/app/voice/udp_media.hpp"

namespace maicord {

struct CameraSend;

// The camera and its encoder, which the worker drives (src/app/voice/camera_devices.cpp; tests define fakes). Every
// call takes the producers' context (CameraSend::producer_context). A table, so that the voice path links nothing of
// the camera's platform code.
struct CameraProducer {
    // The codecs the device encodes (gpu_stream_codec_bit set); 0 without a camera.
    u32 (*encodable)(void* context) noexcept;
    // The camera's extent while it runs (the user turned it on and it draws); false otherwise.
    bool (*extent)(void* context, u32* width, u32* height) noexcept;
    // A (new) encoder of `codec` drawing the camera's pictures; its units go to camera_send_unit(send, ...).
    bool (*encoder)(void* context, CameraSend* send, GpuStreamCodec codec,
                    const GpuStreamEncoderSettings& settings) noexcept;
    void (*encoder_stop)(void* context) noexcept;
    void (*bitrate)(void* context, u32 bits_per_second) noexcept;
    void (*keyframe)(void* context) noexcept;
    // The clockwise quarter turns that make the camera's pictures upright now.
    u8 (*orientation)(void* context) noexcept;
    // The worker's wake, for when the camera starts drawing or ends.
    void (*bind)(void* context, void (*wake)(void* wake_context) noexcept, void* wake_context) noexcept;
};

// What the call's connection gives the camera's sender (src/app/voice/receive.cpp fills it from the VoiceConnection).
struct CameraSendLink {
    void* context;
    u64 revision; // the media attachment's (Ready's revision); 0 while the call's media is not current
    u32 audio_ssrc, video_ssrc, rtx_ssrc; // Ready's; video 0: the server assigned no camera stream
    VoiceVideoCodec codec;                // to send (Session Description, Session Update)
    u8 payload_type;                      // of `codec` in Select Protocol's offer (RTX the next)
    u32 keyframe_interval_ms;             // Session Description's; 0 for none
    bool sealable;                        // the DAVE session can seal (a call is end-to-end encrypted)
    DaveSealResult (*seal)(void* context, DaveVideoCodec codec, ConstSlice<u8> unit, Slice<u8> prepared,
                           Slice<u8> output) noexcept;
    // Video (op 12); busy while the socket has output in flight.
    VoiceSocketSend (*announce)(void* context, const VoiceVideoSendStream& stream) noexcept;
    VoiceUdpMediaSend (*send)(void* context, ConstSlice<u8> packet) noexcept;
};

// Units waiting for the worker: fixed slots, each as large as a 720p keyframe gets at the estimate's ceiling.
inline constexpr u32 kCameraSendUnits = 8;
inline constexpr u32 kCameraSendUnitBytes = 256u << 10;
// 720p30, Discord's mobile camera: its op 12 limits and the bandwidth estimate's bounds.
inline constexpr StreamQuality kCameraSendQuality{720, 30};

struct CameraSendSlot {
    u32 bytes, rtp_timestamp;
    GpuStreamCodec codec;
    bool keyframe;
};
// Zero-initialize. The worker sets `producer` and its context (null: no camera) and `wake` (its own, for the encoder
// thread's units).
struct CameraSend {
    const CameraProducer* producer;
    void* producer_context;
    void (*wake)(void* context) noexcept;
    void* wake_context;
    // Encoder thread to worker, one producer and one consumer: the units in [read, write), slot i's bytes at
    // ring + i * kCameraSendUnitBytes. The encoder thread writes `write` and sets `dropped`; the worker writes `read`
    // and clears `dropped`. `ring` and the reset of the sequences change only while no encoder thread runs.
    u8* ring;
    CameraSendSlot slots[kCameraSendUnits];
    volatile LONG write, read, dropped;
    GoLiveSender sender;
    GoLiveKeyframePacer keyframes;
    VoiceVideoSendStream announced; // op 12 as the server last accepted it (ssrc 0: none or cleared)
    u64 revision, last_keyframe_ms, pump_due_ms;
    u8* seal;
    u32 bitrate_applied, timestamp_offset, width, height;
    GpuStreamCodec codec;
    bool encoding, awaiting_keyframe, sealable;
};

// The voice_video_codec_bit set of the codecs the camera can send (0 without producers or a camera): the call's Select
// Protocol offers them with encode true.
u32 camera_send_offer(const CameraSend& send) noexcept;
// The encoder thread: one unit, kept until the worker sends it (a full queue drops it and asks for a keyframe).
void camera_send_unit(CameraSend* send, const GpuStreamAccessUnit& unit) noexcept;
// The worker, every drive of the call: starts, runs and stops the camera's stream as the camera and the connection
// allow. Returns nothing; camera_send_deadline is when it wants the next drive.
void camera_send_drive(CameraSend* send, const CameraSendLink& link, u64 now_ms) noexcept;
// The worker: RTCP of the call (NACK, PLI/FIR, REMB, transport feedback for the camera's SSRC).
void camera_send_rtcp(CameraSend* send, ConstSlice<u8> compound, u64 now_us) noexcept;
u64 camera_send_deadline(const CameraSend& send) noexcept;
// The call ended: encoder, sender and buffers go (the server forgets the stream with the call).
void camera_send_stop(CameraSend* send) noexcept;

}
#endif
