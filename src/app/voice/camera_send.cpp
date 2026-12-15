#include "maicord/app/voice/camera_send.hpp"

#if defined(MAICORD_CAMERA_SEND)
#include "maicord/app/voice/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/platform/crypto/random.hpp"

namespace maicord {
namespace {

constexpr u32 kStageBytes = kCameraSendUnitBytes + kCameraSendUnitBytes / 4 + 4;
constexpr u32 kFps = kCameraSendQuality.fps;

constexpr StreamBitrate bounds() noexcept { return stream_quality_bitrate(kCameraSendQuality); }

bool gpu_codec(VoiceVideoCodec codec, GpuStreamCodec* output) noexcept {
    switch (codec) {
    case VoiceVideoCodec::h264: *output = GpuStreamCodec::h264; return true;
    case VoiceVideoCodec::h265: *output = GpuStreamCodec::h265; return true;
    case VoiceVideoCodec::av1: *output = GpuStreamCodec::av1; return true;
    default: return false;
    }
}

bool same(const VoiceVideoSendStream& a, const VoiceVideoSendStream& b) noexcept {
    return a.ssrc == b.ssrc && a.rtx_ssrc == b.rtx_ssrc && a.active == b.active && a.max_bitrate == b.max_bitrate &&
           a.max_width == b.max_width && a.max_height == b.max_height && a.max_framerate == b.max_framerate;
}

// Video (op 12) once the socket takes it.
void announce(CameraSend& s, const CameraSendLink& link, const VoiceVideoSendStream& stream) noexcept {
    if (!same(stream, s.announced) && link.announce(link.context, stream) == VoiceSocketSend::accepted)
        s.announced = stream;
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
// Sending stops: the encoder, the sender and the queued units go (the buffers stay for the next start). The encoder
// thread has joined, so the queue is the worker's alone here.
void halt(CameraSend& s) noexcept {
    if (s.encoding) s.producer->encoder_stop(s.producer_context);
    s.encoding = false;
    go_live_sender_stop(&s.sender);
    s.revision = 0;
    s.pump_due_ms = 0;
    s.write = 0;
    s.read = 0;
    s.dropped = 0;
}

// A new media attachment (or the first): a sender for Ready's SSRCs; the encoder starts again for its codec.
bool attach(CameraSend& s, const CameraSendLink& link, u64 now_us) noexcept {
    halt(s);
    if (!s.ring) {
        // No encoder thread runs after halt: the one the worker makes next starts after this store.
        auto* block = static_cast<u8*>(pages_allocate(u64{kCameraSendUnits} * kCameraSendUnitBytes + kStageBytes));
        if (!block) return false;
        s.seal = block + u64{kCameraSendUnits} * kCameraSendUnitBytes;
        s.ring = block;
    }
    const GoLiveSendStreams streams{link.audio_ssrc, link.video_ssrc, link.rtx_ssrc, link.payload_type,
                                    static_cast<u8>(link.payload_type + 1), RtpVideoPacketCodec::h264};
    if (!secure_random_u32(&s.timestamp_offset).ok() || !go_live_sender_start(&s.sender, streams, bounds(), now_us))
        return false;
    s.revision = link.revision;
    s.keyframes = {};
    s.awaiting_keyframe = true;
    s.bitrate_applied = bounds().start;
    return true;
}

// The encoder for the codec to send at the camera's extent, made again when either changes (never while a frame of
// the old one is on the wire).
bool ensure_encoder(CameraSend& s, const CameraSendLink& link, u32 width, u32 height) noexcept {
    GpuStreamCodec codec{};
    if (!gpu_codec(link.codec, &codec) ||
        !(s.producer->encodable(s.producer_context) & gpu_stream_codec_bit(codec)))
        return false;
    if (s.encoding && codec == s.codec && width == s.width && height == s.height) return true;
    if (s.sender.frame_active) return true;
    if (s.encoding) s.producer->encoder_stop(s.producer_context);
    s.encoding = s.producer->encoder(s.producer_context, &s, codec,
                                     {width, height, kFps, s.sender.bandwidth.target});
    if (!s.encoding) return false;
    s.codec = codec;
    s.width = width;
    s.height = height;
    s.sender.streams.codec = static_cast<RtpVideoPacketCodec>(codec);
    s.bitrate_applied = s.sender.bandwidth.target;
    s.awaiting_keyframe = true;
    voice_log(VoiceLogLevel::info, "camera_encoder", "codec", static_cast<u64>(link.codec), "payload_type",
              link.payload_type);
    return true;
}
#pragma clang attribute pop

// The queued units, sealed and handed to the sender while it has room: none before DAVE can seal, in another codec,
// or (after a gap) until a keyframe.
void drain(CameraSend& s, const CameraSendLink& link, u64 now_ms) noexcept {
    for (;;) {
        const Slice<u8> output = go_live_sender_frame_buffer(&s.sender);
        if (!output.data) return;
        // `write` first: a drop the encoder thread made before it queued a unit seen here is seen too.
        const u32 read = static_cast<u32>(s.read);
        const bool any = read != static_cast<u32>(read_acquire(&s.write));
        if (read_acquire(&s.dropped) && InterlockedExchange(&s.dropped, 0))
            s.awaiting_keyframe = s.keyframes.wanted = true;
        if (!any) return;
        const u32 index = read % kCameraSendUnits;
        const CameraSendSlot slot = s.slots[index];
        if (slot.keyframe) s.keyframes.pending = false;
        bool send = s.sealable && slot.codec == s.codec;
        if (send && s.awaiting_keyframe && !slot.keyframe) {
            send = false;
            s.keyframes.wanted = true;
        }
        if (send) {
            const auto sealed = link.seal(link.context, static_cast<DaveVideoCodec>(slot.codec),
                                          {s.ring + u64{index} * kCameraSendUnitBytes, slot.bytes},
                                          {s.seal, kStageBytes}, output);
            if (sealed.ok() &&
                go_live_sender_frame(&s.sender, sealed.bytes, slot.rtp_timestamp + s.timestamp_offset, slot.keyframe)) {
                if (slot.keyframe) {
                    s.awaiting_keyframe = false;
                    s.last_keyframe_ms = now_ms;
                }
            } else {
                s.awaiting_keyframe = s.keyframes.wanted = true;
            }
        }
        write_release(&s.read, static_cast<LONG>(read + 1));
    }
}

}

u32 camera_send_offer(const CameraSend& send) noexcept {
    const u32 encodable = send.producer ? send.producer->encodable(send.producer_context) : 0;
    constexpr struct {
        GpuStreamCodec gpu;
        VoiceVideoCodec voice;
    } kCodecs[]{{GpuStreamCodec::h264, VoiceVideoCodec::h264},
                {GpuStreamCodec::h265, VoiceVideoCodec::h265},
                {GpuStreamCodec::av1, VoiceVideoCodec::av1}};
    u32 bits = 0;
    for (const auto& codec : kCodecs)
        if (encodable & gpu_stream_codec_bit(codec.gpu)) bits |= voice_video_codec_bit(codec.voice);
    return bits;
}

void camera_send_unit(CameraSend* s, const GpuStreamAccessUnit& unit) noexcept {
    const u32 bytes = static_cast<u32>(unit.data.count);
    // The one producer: only this thread writes `write` and the free slot it names, which the worker reads only after
    // the release store of `write` passes it, and frees only by its release store of `read`.
    const u32 write = static_cast<u32>(s->write);
    if (s->ring && write - static_cast<u32>(read_acquire(&s->read)) < kCameraSendUnits && bytes &&
        bytes <= kCameraSendUnitBytes) {
        const u32 index = write % kCameraSendUnits;
        copy_bytes(s->ring + u64{index} * kCameraSendUnitBytes, unit.data.data, bytes);
        s->slots[index] = {bytes, unit.rtp_timestamp, unit.codec, unit.keyframe};
        write_release(&s->write, static_cast<LONG>(write + 1));
    } else {
        write_release(&s->dropped, 1);
    }
    if (s->wake) s->wake(s->wake_context);
}

void camera_send_drive(CameraSend* send, const CameraSendLink& link, u64 now_ms) noexcept {
    auto& s = *send;
    u32 width = 0, height = 0;
    const bool camera = s.producer && s.producer->extent(s.producer_context, &width, &height);
    if (!camera || !link.revision || !link.video_ssrc || !link.payload_type) {
        if (s.sender.history || s.encoding) halt(s);
        // A stream announced active is cleared; a new connection starts without one.
        if (link.revision && s.announced.ssrc) announce(s, link, {});
        else if (!link.revision) s.announced = {};
        return;
    }
    const u64 now_us = clock_now_microseconds();
    if (s.revision != link.revision && !attach(s, link, now_us)) return;
    if (!ensure_encoder(s, link, width, height)) {
        halt(s);
        return;
    }
    announce(s, link,
             {link.video_ssrc, link.rtx_ssrc, bounds().maximum, static_cast<u16>(width), static_cast<u16>(height),
              static_cast<u8>(kFps), 100, true});
    go_live_sender_orient(&s.sender, s.producer->orientation(s.producer_context));
    if (link.sealable && !s.sealable)
        s.awaiting_keyframe = s.keyframes.wanted = true; // Viewers decrypt from here on.
    s.sealable = link.sealable;
    drain(s, link, now_ms);
    if (go_live_sender_take_keyframe(&s.sender)) s.keyframes.wanted = true;
    if (link.keyframe_interval_ms && s.last_keyframe_ms && now_ms - s.last_keyframe_ms >= link.keyframe_interval_ms)
        s.keyframes.wanted = true;
    if (s.awaiting_keyframe && now_ms - s.keyframes.requested_ms >= kGoLiveKeyframeIntervalMs)
        s.keyframes.wanted = true;
    if (go_live_keyframe_due(&s.keyframes, now_ms)) s.producer->keyframe(s.producer_context);
    const u32 target = s.sender.bandwidth.target;
    if (target > s.bitrate_applied + s.bitrate_applied / 20 || target + s.bitrate_applied / 20 < s.bitrate_applied) {
        s.producer->bitrate(s.producer_context, target);
        s.bitrate_applied = target;
    }
    const u64 next_us = go_live_sender_pump(&s.sender, {link.context, link.send}, now_us);
    s.pump_due_ms = next_us ? now_ms + (next_us > now_us ? (next_us - now_us + 999) / 1000 : 0) : 0;
}

void camera_send_rtcp(CameraSend* send, ConstSlice<u8> compound, u64 now_us) noexcept {
    if (send->sender.history) go_live_sender_rtcp(&send->sender, compound, now_us);
}

u64 camera_send_deadline(const CameraSend& send) noexcept { return send.pump_due_ms; }

void camera_send_stop(CameraSend* send) noexcept {
    halt(*send);
    send->announced = {};
    u8* ring = send->ring; // halt joined the encoder thread
    send->ring = nullptr;
    if (ring) pages_release(ring);
    send->seal = nullptr;
}

}
#endif
