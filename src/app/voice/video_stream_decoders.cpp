#include "maicord/app/voice/video_stream_decoders.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/app/voice/log.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"
#if !defined(_WIN32)
#include "maicord/platform/decode/video_capability.hpp"
#endif
#include "maicord/protocol/voice/video_signaling.hpp"
#include "maicord/gpu/api.hpp"
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

namespace maicord {
namespace {

void retain_frame(const GpuVideoFrame& frame) noexcept {
    if (frame.texture) gpu_retain(frame.texture);
    if (frame.luma) gpu_retain(frame.luma);
    if (frame.chroma) gpu_retain(frame.chroma);
}

void release_frame(GpuVideoFrame& frame) noexcept {
    gpu_release(frame.chroma);
    gpu_release(frame.luma);
    gpu_release(frame.texture);
}

VideoStreamDecoders::Stream* find(VideoStreamDecoders* decoders, u32 ssrc) noexcept {
    for (auto& stream : decoders->streams)
        if (stream.decoder && stream.ssrc == ssrc) return &stream;
    return nullptr;
}

// The undecodable SSRCs: read under the lock, changed under the exclusive lock.
bool undecodable(const VideoStreamDecoders& decoders, u32 ssrc) noexcept {
    for (const u32 entry : decoders.undecodable)
        if (entry == ssrc) return true;
    return false;
}
void mark_undecodable(VideoStreamDecoders* decoders, u32 ssrc) noexcept {
    if (undecodable(*decoders, ssrc)) return;
    for (auto& entry : decoders->undecodable)
        if (!entry) {
            entry = ssrc;
            return;
        }
}
void clear_undecodable(VideoStreamDecoders* decoders, u32 ssrc) noexcept {
    for (auto& entry : decoders->undecodable)
        if (entry == ssrc) entry = 0;
}

// Worker: nothing here decodes the stream. Logged once for its decoder, or once for an SSRC without a decoder for
// its codec.
void give_up(VideoStreamDecoders* decoders, u32 ssrc, VoiceVideoCodec codec, bool decoder) noexcept {
    AcquireSRWLockExclusive(decoders->lock.native());
    auto* stream = decoder ? find(decoders, ssrc) : nullptr;
    const bool first = stream ? !stream->gave_up : !undecodable(*decoders, ssrc);
    if (stream) stream->gave_up = true;
    mark_undecodable(decoders, ssrc);
    // Only hardware decodes H.265. After its decoder gives up, the next connection offers only the other codecs, so
    // senders pick one that plays here. A new device (video_stream_decoders_set_device) probes again. Every writer of
    // `decodable` holds the exclusive lock, and its readers only load it: a release store is enough.
    if (stream && codec == VoiceVideoCodec::h265)
        write_release(&decoders->decodable,
                      read_acquire(&decoders->decodable) & ~static_cast<LONG>(voice_video_codec_bit(codec)));
    ReleaseSRWLockExclusive(decoders->lock.native());
    if (first)
        voice_log(VoiceLogLevel::warning, "video_decode_unsupported", "codec", static_cast<u64>(codec), "decoder",
                  decoder);
}

void request(VideoStreamDecoders* decoders, u32 ssrc) noexcept {
    AcquireSRWLockShared(decoders->lock.native());
    const VideoKeyframeRequester requester = decoders->keyframes;
    if (requester.request_keyframe) requester.request_keyframe(requester.context, ssrc);
    ReleaseSRWLockShared(decoders->lock.native());
}

// Decode thread: publish the newest picture of this SSRC.
void on_frame(void* context, u32 ssrc, const GpuStreamFrame& frame) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    if (!frame.gpu || !frame.gpu->texture) return;
    AcquireSRWLockExclusive(decoders->lock.native());
    auto* stream = find(decoders, ssrc);
    if (stream) {
        retain_frame(*frame.gpu);
        release_frame(stream->latest);
        // The turn of the picture's unit (video orientation) on top of the decoder's own, and the layout extent turns
        // with it.
        if (stream->turning && static_cast<i32>(frame.rtp_timestamp - stream->turn_from) >= 0) {
            stream->turn = stream->next_turn;
            stream->turning = false;
        }
        const bool turned = (stream->turn & 1u) != 0;
        stream->latest = *frame.gpu;
        stream->latest.rotation = static_cast<u8>((frame.gpu->rotation + stream->turn) & 3u);
        stream->rtp_timestamp = frame.rtp_timestamp;
        stream->display_width = turned ? frame.display_height : frame.display_width;
        stream->display_height = turned ? frame.display_width : frame.display_height;
        stream->keyframe = frame.keyframe;
        ++stream->sequence;
        clear_undecodable(decoders, ssrc);
    }
    ReleaseSRWLockExclusive(decoders->lock.native());
    if (stream && decoders->frame_event) event_set(decoders->frame_event);
}

void on_keyframe(void* context, u32 ssrc) noexcept {
    request(static_cast<VideoStreamDecoders*>(context), ssrc);
}

// Removes a stream under the lock; the decoder is destroyed afterwards because
// joining its thread while holding the lock could deadlock with on_frame.
GpuStreamDecoder* detach(VideoStreamDecoders::Stream* stream) noexcept {
    GpuStreamDecoder* decoder = stream->decoder;
    const auto s = gpu_stream_decoder_stats(decoder);
    const VoiceLogField fields[]{{"codec", static_cast<u64>(stream->codec)},
                                 {"received", s.received},
                                 {"decoded", s.decoded},
                                 {"presented", s.presented},
                                 {"damaged", s.damaged},
                                 {"gaps", s.gaps},
                                 {"requests", s.keyframe_requests},
                                 {"reinits", s.reinitializations},
                                 {"gpu_failures", s.gpu_failures},
                                 {"unsupported", s.unsupported},
                                 {"width", s.coded_width},
                                 {"height", s.coded_height},
                                 {"surfaces", s.surfaces},
                                 {"upload_kib", s.uploaded_bytes >> 10}};
    voice_log_fields(s.gpu_failures || s.unsupported ? VoiceLogLevel::warning : VoiceLogLevel::info,
                     "video_decoder_summary", {fields, sizeof(fields) / sizeof(fields[0])});
    release_frame(stream->latest);
    reset_value(stream);
    return decoder;
}

inline bool decodable_codec(const VideoStreamDecoders& decoders, VoiceVideoCodec codec, GpuStreamCodec* output) noexcept {
    const u32 bits = static_cast<u32>(read_acquire(&decoders.decodable));
    if (!(bits & voice_video_codec_bit(codec))) return false;
    *output = codec == VoiceVideoCodec::av1    ? GpuStreamCodec::av1
              : codec == VoiceVideoCodec::h265 ? GpuStreamCodec::h265
                                               : GpuStreamCodec::h264;
    return true;
}

bool push_frame(void* context, u32 ssrc, VoiceVideoCodec codec, ConstSlice<u8> frame, u32 rtp_timestamp,
                bool keyframe, bool intact, u8 rotation) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    if (!ssrc || !frame.count) return false;
    AcquireSRWLockShared(decoders->lock.native());
    auto* stream = find(decoders, ssrc);
    const bool current = stream && stream->codec == codec;
    if (current && rotation != stream->pushed_turn) {
        // Only the worker pushes: the decode thread reads these under the exclusive lock.
        stream->pushed_turn = stream->next_turn = rotation;
        stream->turn_from = rtp_timestamp;
        stream->turning = true;
    }
    // push copies into the decoder queue; the worker is the only creator and
    // destroyer, so the decoder outlives this shared section.
    const bool pushed = current && gpu_stream_decoder_push(stream->decoder, frame, rtp_timestamp, intact);
    // The decode thread publishes `unsupported` only when no software tier took the stream over.
    const bool gave_up = current && !stream->gave_up && gpu_stream_decoder_unsupported(stream->decoder);
    const bool marked = undecodable(*decoders, ssrc);
    GpuDevice* device = decoders->device;
    if (!current && device) gpu_retain(device);
    ReleaseSRWLockShared(decoders->lock.native());
    if (current) {
        if (gave_up) give_up(decoders, ssrc, codec, true);
        return pushed;
    }
    GpuStreamCodec decoder_codec{};
    const bool supported = device && decodable_codec(*decoders, codec, &decoder_codec);
    const bool no_decoder = device && !supported;
    if (!supported || !keyframe) {
        // Decoding can only begin (or change codec) at a keyframe: ask for one
        // now and then at most every kGpuStreamKeyframeIntervalMs while waiting.
        if (device) gpu_release(device);
        if (no_decoder && !marked) give_up(decoders, ssrc, codec, false);
        if (!supported) return false;
        const u64 now = clock_monotonic_milliseconds();
        u32 slot = 0;
        for (u32 i = 0; i < kVideoStreamDecoderStreams; ++i) {
            if (decoders->waiting_ssrc[i] == ssrc) { slot = i; break; }
            if (decoders->waiting_ms[i] < decoders->waiting_ms[slot]) slot = i;
        }
        if (decoders->waiting_ssrc[slot] == ssrc && now - decoders->waiting_ms[slot] < kGpuStreamKeyframeIntervalMs)
            return false;
        decoders->waiting_ssrc[slot] = ssrc;
        decoders->waiting_ms[slot] = now ? now : 1;
        request(decoders, ssrc);
        return false;
    }
    for (u32 i = 0; i < kVideoStreamDecoderStreams; ++i)
        if (decoders->waiting_ssrc[i] == ssrc) { decoders->waiting_ssrc[i] = 0; decoders->waiting_ms[i] = 0; }
    GpuStreamDecoder* decoder =
        gpu_stream_decoder_create({device, ssrc, {decoders, on_frame, on_keyframe}, decoder_codec});
    gpu_release(device); // The decoder keeps its own reference.
    if (!decoder) return false;
    GpuStreamDecoder* replaced = nullptr;
    AcquireSRWLockExclusive(decoders->lock.native());
    VideoStreamDecoders::Stream* slot = find(decoders, ssrc);
    if (slot) replaced = detach(slot);
    for (auto& candidate : decoders->streams)
        if (!slot && !candidate.decoder) slot = &candidate;
    if (slot) {
        slot->decoder = decoder;
        slot->ssrc = ssrc;
        slot->codec = codec;
        slot->pushed_turn = slot->turn = rotation;
    }
    ReleaseSRWLockExclusive(decoders->lock.native());
    gpu_stream_decoder_destroy(replaced);
    if (!slot) {
        gpu_stream_decoder_destroy(decoder);
        return false;
    }
    return gpu_stream_decoder_push(decoder, frame, rtp_timestamp);
}

void end_stream(void* context, u32 ssrc) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    AcquireSRWLockExclusive(decoders->lock.native());
    auto* stream = find(decoders, ssrc);
    GpuStreamDecoder* decoder = stream ? detach(stream) : nullptr;
    clear_undecodable(decoders, ssrc);
    ReleaseSRWLockExclusive(decoders->lock.native());
    gpu_stream_decoder_destroy(decoder);
}

u32 decodable(void* context) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    return static_cast<u32>(read_acquire(&decoders->decodable));
}

bool decoded(void* context, u32 ssrc) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    AcquireSRWLockShared(decoders->lock.native());
    const auto* stream = find(decoders, ssrc);
    const bool any = stream && stream->sequence;
    ReleaseSRWLockShared(decoders->lock.native());
    return any;
}

void stalled(void* context, u32 ssrc) noexcept {
    auto* decoders = static_cast<VideoStreamDecoders*>(context);
    AcquireSRWLockExclusive(decoders->lock.native());
    mark_undecodable(decoders, ssrc);
    ReleaseSRWLockExclusive(decoders->lock.native());
}

}

void video_stream_decoders_initialize(VideoStreamDecoders* decoders) noexcept {
    reset_value(decoders);
    decoders->frame_event = event_create(false, false);
}

void video_stream_decoders_set_device(VideoStreamDecoders* decoders, GpuDevice* device) noexcept {
    const u32 codecs = device ? gpu_stream_decoder_codecs(device) : 0;
    u32 bits = 0;
    if (codecs & gpu_stream_codec_bit(GpuStreamCodec::h264)) bits |= voice_video_codec_bit(VoiceVideoCodec::h264);
    if (codecs & gpu_stream_codec_bit(GpuStreamCodec::h265)) bits |= voice_video_codec_bit(VoiceVideoCodec::h265);
    if (codecs & gpu_stream_codec_bit(GpuStreamCodec::av1)) bits |= voice_video_codec_bit(VoiceVideoCodec::av1);
#if !defined(_WIN32)
    // Linux: bits 8-10 of the codecs word mark the codecs only a software decoder handles; they are offered last.
    const u32 software_only = gpu_stream_codecs_software_only(codecs);
    if (software_only & gpu_stream_codec_bit(GpuStreamCodec::h264)) bits |= voice_video_software_bit(VoiceVideoCodec::h264);
    if (software_only & gpu_stream_codec_bit(GpuStreamCodec::av1)) bits |= voice_video_software_bit(VoiceVideoCodec::av1);
#endif
    if (device) gpu_retain(device);
    AcquireSRWLockExclusive(decoders->lock.native());
    GpuDevice* previous = decoders->device;
    decoders->device = device;
    write_release(&decoders->decodable, static_cast<LONG>(bits));
    ReleaseSRWLockExclusive(decoders->lock.native());
    if (previous) gpu_release(previous);
}

void video_stream_decoders_set_requester(VideoStreamDecoders* decoders, VideoKeyframeRequester requester) noexcept {
    if (!decoders) return;
    AcquireSRWLockExclusive(decoders->lock.native());
    decoders->keyframes = requester;
    ReleaseSRWLockExclusive(decoders->lock.native());
}

VideoFrameSink video_stream_decoders_sink(VideoStreamDecoders* decoders) noexcept {
    return {decoders, push_frame, end_stream, decodable, decoded, stalled};
}

bool video_stream_decoders_frame(VideoStreamDecoders* decoders, u32 ssrc, VideoStreamFrame* output) noexcept {
    if (!ssrc) return false;
    bool found = false;
    AcquireSRWLockShared(decoders->lock.native());
    const bool failed = undecodable(*decoders, ssrc);
    if (const auto* stream = find(decoders, ssrc); stream && stream->latest.texture) {
        // Under the lock that orders on_frame: the decoder sees this hold
        // before it can pick a slice for its next picture.
        gpu_stream_decoder_hold(stream->decoder, stream->latest.subresource);
        retain_frame(stream->latest);
        *output = {stream->latest, ssrc, stream->rtp_timestamp, stream->sequence, stream->display_width,
                   stream->display_height, stream->keyframe, false, {}};
        found = true;
    }
    ReleaseSRWLockShared(decoders->lock.native());
    if (!found) {
        reset_value(output);
        output->undecodable = failed;
    }
    return found;
}

void video_stream_decoders_release(VideoStreamDecoders* decoders) noexcept {
    GpuStreamDecoder* detached[kVideoStreamDecoderStreams]{};
    AcquireSRWLockExclusive(decoders->lock.native());
    for (u32 i = 0; i < kVideoStreamDecoderStreams; ++i)
        if (decoders->streams[i].decoder) detached[i] = detach(&decoders->streams[i]);
    reset_value(&decoders->keyframes);
    GpuDevice* device = decoders->device;
    decoders->device = nullptr;
    write_release(&decoders->decodable, 0);
    clear_bytes(decoders->undecodable, static_cast<u32>(sizeof(decoders->undecodable)));
    ReleaseSRWLockExclusive(decoders->lock.native());
    for (auto* decoder : detached) gpu_stream_decoder_destroy(decoder);
    if (device) gpu_release(device);
    // Every decode thread has joined: nothing signals the event any more.
    if (decoders->frame_event) waitable_close(decoders->frame_event);
    decoders->frame_event = nullptr;
}

}
#pragma clang attribute pop
