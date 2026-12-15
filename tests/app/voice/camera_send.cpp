// The call's camera stream (src/app/voice/camera_send.cpp) against a fake camera and a fake connection: the request
// metadata Discord sees (Select Protocol's encode offer, Video op 12 while the camera sends and its clearing after,
// as Userdoccers' "Sending Video" describes them), the units sealed and sent as RTP on the camera's SSRC with the video
// orientation extension, the keyframe answers (the first unit, a PLI) and the encoder following the bandwidth estimate.
#include "maicord/app/voice/camera_send.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"

namespace maicord {
using Check = void (*)(bool, const char*) noexcept;
namespace {

struct Fake {
    u32 encodable, width, height, encoders, encoder_stops, keyframes, bitrate;
    bool on;
    u8 quarters;
    GpuStreamCodec codec;
    GpuStreamEncoderSettings settings;
    CameraSend* send;
    u32 announces, seals, packets;
    VoiceVideoSendStream announced;
    u8 packet[1600];
    u32 packet_bytes;
    bool marker_seen;
} g;

u32 encodable(void*) noexcept { return g.encodable; }
bool extent(void*, u32* width, u32* height) noexcept {
    *width = g.width;
    *height = g.height;
    return g.on;
}
bool encoder(void*, CameraSend* send, GpuStreamCodec codec, const GpuStreamEncoderSettings& settings) noexcept {
    ++g.encoders;
    g.send = send;
    g.codec = codec;
    g.settings = settings;
    return true;
}
void encoder_stop(void*) noexcept { ++g.encoder_stops; }
void bitrate(void*, u32 bits) noexcept { g.bitrate = bits; }
void keyframe(void*) noexcept { ++g.keyframes; }
u8 orientation(void*) noexcept { return g.quarters; }
void bind(void*, void (*)(void*) noexcept, void*) noexcept {}
const CameraProducer kFake{encodable, extent, encoder, encoder_stop, bitrate, keyframe, orientation, bind};

// A session without end-to-end encryption seals nothing: the unit as is.
DaveSealResult seal(void*, DaveVideoCodec, ConstSlice<u8> unit, Slice<u8>, Slice<u8> output) noexcept {
    ++g.seals;
    copy_bytes(output.data, unit.data, unit.count);
    return {unit.count, DaveSealError::none};
}
VoiceSocketSend announce(void*, const VoiceVideoSendStream& stream) noexcept {
    ++g.announces;
    g.announced = stream;
    return VoiceSocketSend::accepted;
}
VoiceUdpMediaSend send(void*, ConstSlice<u8> packet) noexcept {
    ++g.packets;
    // The camera's video packets only (RTCP sender reports have payload types 200-204).
    if ((packet.data[1] & 0x7F) == 103) {
        copy_bytes(g.packet, packet.data, packet.count);
        g.packet_bytes = packet.count;
        g.marker_seen = g.marker_seen || (packet.data[1] & 0x80);
    }
    return VoiceUdpMediaSend::accepted;
}

CameraSendLink link(u64 revision, bool sealable = true) noexcept {
    return {nullptr, revision, 11, 12, 13, VoiceVideoCodec::h264, 103, 0, sealable, seal, announce, send};
}

// One H.264 unit: an IDR slice (or a P slice) behind a 4-byte start code.
void unit(CameraSend* send, bool key, u32 timestamp) noexcept {
    u8 data[64]{0, 0, 0, 1, static_cast<u8>(key ? 0x65 : 0x41)};
    for (u32 i = 5; i < sizeof(data); ++i) data[i] = static_cast<u8>(i);
    camera_send_unit(send, {{data, sizeof(data)}, 0, timestamp, 1280, 720, GpuStreamCodec::h264, key});
}

bool same(const VoiceVideoSendStream& a, const VoiceVideoSendStream& b) noexcept {
    return a.ssrc == b.ssrc && a.rtx_ssrc == b.rtx_ssrc && a.max_bitrate == b.max_bitrate && a.max_width == b.max_width &&
           a.max_height == b.max_height && a.max_framerate == b.max_framerate && a.quality == b.quality &&
           a.active == b.active;
}

} // namespace

void test_camera_send(Check check) noexcept {
    static CameraSend camera{};
    g = {};
    check(!camera_send_offer(camera), "camera: no producers, no encode offer");
    camera.producer = &kFake;
    g.encodable = gpu_stream_codec_bit(GpuStreamCodec::h264) | gpu_stream_codec_bit(GpuStreamCodec::h265);
    check(camera_send_offer(camera) ==
              (voice_video_codec_bit(VoiceVideoCodec::h264) | voice_video_codec_bit(VoiceVideoCodec::h265)),
          "camera: Select Protocol offers the codecs the device encodes");

    u64 now = clock_monotonic_milliseconds();
    camera_send_drive(&camera, link(1), now);
    check(!g.announces && !g.encoders && !g.packets, "camera: off, the call announces and sends nothing");

    g.on = true;
    g.width = 1280;
    g.height = 720;
    g.quarters = 1;
    camera_send_drive(&camera, link(0), now);
    check(!g.announces && !g.encoders, "camera: on, nothing before the call's media is current");
    camera_send_drive(&camera, link(1), now);
    const VoiceVideoSendStream active{12, 13, 3'500'000, 1280, 720, 30, 100, true};
    check(g.announces == 1 && same(g.announced, active),
          "camera: op 12 announces the camera stream (Ready's SSRCs, 720p30 at 3.5 Mb/s at most) active");
    u8 json[512];
    const auto written = voice_gateway_write_video({11, g.announced}, {json, sizeof(json)});
    constexpr char kExpected[] =
        R"({"op":12,"d":{"audio_ssrc":11,"video_ssrc":12,"rtx_ssrc":13,"streams":[{"type":"video","rid":"100","ssrc":12,"active":true,"quality":100,"rtx_ssrc":13,"max_bitrate":3500000,"max_framerate":30,"max_resolution":{"type":"fixed","width":1280,"height":720}}]}})";
    check(written.ok() && written.bytes == sizeof(kExpected) - 1 && bytes_equal(json, kExpected, written.bytes),
          "camera: op 12's JSON is Userdoccers' Video payload with the camera's limits");
    check(g.encoders == 1 && g.send == &camera && g.codec == GpuStreamCodec::h264 && g.settings.width == 1280 &&
              g.settings.height == 720 && g.settings.max_fps == 30 && g.settings.bitrate == 600'000,
          "camera: the encoder starts for the negotiated codec at the camera's extent, 30 fps, the estimate's start");
    camera_send_drive(&camera, link(1), now);
    check(g.announces == 1 && g.encoders == 1, "camera: an unchanged stream is announced once, one encoder");

    unit(&camera, false, 9000);
    camera_send_drive(&camera, link(1), now);
    check(!g.seals && g.packets == 0, "camera: a delta unit before the first keyframe is not sent");
    unit(&camera, true, 12000);
    camera_send_drive(&camera, link(1), now);
    check(g.seals == 1 && g.packet_bytes > 16 && g.marker_seen, "camera: the keyframe is sealed and sent");
    const u8* p = g.packet;
    check((p[0] & 0x10) && (p[1] & 0x7F) == 103 && p[8] == 0 && p[9] == 0 && p[10] == 0 && p[11] == 12,
          "camera: its RTP packets carry the payload type and SSRC Ready and Select Protocol gave");
    check(p[12] == 0xBE && p[13] == 0xDE && p[15] == 3 && p[16] == (5 << 4 | 1) && p[19] == (6 << 4 | 2) &&
              p[23] == (4 << 4) && p[24] == 1,
          "camera: transport sequence (5), playout delay (6) and the video orientation (4: one quarter turn)");
    // The queue holds kCameraSendUnits units: the next one is dropped, and the queued deltas after the gap are not sent.
    const u32 seals = g.seals;
    for (u32 i = 0; i <= kCameraSendUnits; ++i) unit(&camera, false, 15000 + i * 3000);
    for (u32 i = 0; i <= kCameraSendUnits; ++i) camera_send_drive(&camera, link(1), now);
    check(g.seals == seals, "camera: after a unit the full queue dropped, no delta goes out before a keyframe");
    unit(&camera, true, 45000);
    camera_send_drive(&camera, link(1), now);
    check(g.seals == seals + 1, "camera: the queue wraps and the next keyframe is sent");

    const u32 asked = g.keyframes;
    // A PLI from the server for the camera's SSRC.
    const u8 pli[]{0x81, 206, 0, 2, 0, 0, 0, 1, 0, 0, 0, 12};
    camera_send_rtcp(&camera, {pli, sizeof(pli)}, clock_now_microseconds());
    camera_send_drive(&camera, link(1), now + 1000);
    check(g.keyframes == asked + 1, "camera: a PLI asks the encoder for a keyframe");

    camera_send_drive(&camera, link(1, false), now + 1000);
    camera_send_drive(&camera, link(1, true), now + 2000);
    check(g.keyframes == asked + 2, "camera: once DAVE can seal again, the encoder is asked for a keyframe");

    g.width = 720;
    g.height = 1280;
    camera_send_drive(&camera, link(1), now + 2000);
    check(g.encoders == 2 && g.settings.width == 720 && g.announced.max_width == 720,
          "camera: another extent (a switch) makes the encoder again and announces it");

    g.on = false;
    camera_send_drive(&camera, link(1), now + 3000);
    check(g.encoder_stops >= 2 && !g.announced.ssrc && !g.announced.rtx_ssrc,
          "camera: turned off, the encoder stops and op 12 clears the stream (video_ssrc 0, no streams)");
    const auto cleared = voice_gateway_write_video({11, g.announced}, {json, sizeof(json)});
    constexpr char kCleared[] = R"({"op":12,"d":{"audio_ssrc":11,"video_ssrc":0,"rtx_ssrc":0,"streams":[]}})";
    check(cleared.ok() && cleared.bytes == sizeof(kCleared) - 1 && bytes_equal(json, kCleared, cleared.bytes),
          "camera: the clearing op 12 is Userdoccers' zero video SSRC state");
    camera_send_stop(&camera);
}

} // namespace maicord
