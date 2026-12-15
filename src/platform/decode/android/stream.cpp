#include "../gpu_stream_decoder_backend.hpp"

#include "codec.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/media/video/av1.hpp"

// The live stream decoder on Android: the queue and decode thread of ../gpu_stream_decoder.cpp over one backend, an
// AMediaCodec session (codec.hpp) in low-latency mode. The decoder parses and reorders the stream itself; a picture it
// outputs is shown from its slot, whose plane is the picture's hardware buffer. Loss freezes the last picture and waits
// for a keyframe, as on the other systems, and three failures in a row give the stream up as unsupported.

namespace maicord {
namespace {

// How long a unit's picture is waited for: well beyond what a decoder keeping pace with 30 frames a second needs (1080p
// on the emulator: 23 ms on average, 68 ms at worst), so that a loaded system does not pass for a decoder that holds
// pictures back. A wait that ends empty teaches the stream that the decoder holds one more picture back (B pictures).
// The first picture after a start or a flush is waited for longer: it can take longer than kPictureWaitMs (MediaTek's
// decoders: about 100 ms), and a delay learned from it would hold every later picture back by one unit.
constexpr u32 kPictureWaitMs = 100, kFirstPictureWaitMs = 500;
constexpr u8 kDelayLimit = 16;
constexpr u8 kFailureLimit = 3;
// The size a decoder is configured with before it reads the stream's own (decoders adapt from the bitstream).
constexpr u32 kNominalWidth = 1280, kNominalHeight = 720;

CodecSession* session(const GpuStream& stream) noexcept {
    return static_cast<CodecSession*>(stream.session);
}

// Where a stream can start: an H.264 IDR picture, an HEVC IRAP picture, an AV1 sequence header.
bool unit_is_keyframe(GpuStreamCodec codec, ConstSlice<u8> bytes) noexcept {
    if (codec == GpuStreamCodec::av1) {
        u32 offset = 0;
        Av1Obu obu;
        while (offset < bytes.count && av1_next_obu(bytes, &offset, &obu) == Av1Status::ok)
            if (obu.type == kAv1ObuSequenceHeader) return true;
        return false;
    }
    H264AnnexBCursor cursor{bytes, 0};
    for (;;) {
        const H264Nal nal = h264_annexb_next(&cursor);
        if (nal.error == H264Error::end) return false;
        // The H.264 cursor finds HEVC's NAL units too; their two-byte header is read here.
        if (!nal.bytes.count || (codec == GpuStreamCodec::h264 && nal.error != H264Error::none)) continue;
        const u8 type = codec == GpuStreamCodec::h264 ? nal.bytes.data[0] & 31u : (nal.bytes.data[0] >> 1) & 63u;
        if (codec == GpuStreamCodec::h264 ? type == 5 : type >= 16 && type <= 21) return true;
    }
}

void release_slots(GpuStream* stream) noexcept {
    for (u32 i = 0; i < stream->surfaces.count; ++i) {
        gpu_release(stream->surfaces.slot[i].chroma_view);
        gpu_release(stream->surfaces.slot[i].luma_view);
        gpu_release(stream->surfaces.slot[i].luma_texture);
    }
    reset_value(&stream->surfaces);
    reset_value(&stream->frame);
    stream->presented = 255;
    stream->coded_width = stream->coded_height = 0;
}

void lose(GpuStream* stream) noexcept {
    auto& state = stream->codec;
    state.waiting = true;
    state.queued = state.shown = 0;
    if (session(*stream)) codec_session_flush(session(*stream));
}

void codec_release(GpuStream* stream) noexcept {
    codec_session_destroy(session(*stream));
    stream->session = nullptr;
    release_slots(stream);
}

// The decoder failed a unit or a picture: the stream waits for a keyframe, or is given up after a few in a row.
void fail(GpuStream* stream) noexcept {
    saturating_increment(stream->stats.gpu_failures);
    if (++stream->hardware_failures >= kFailureLimit) {
        stream->codec.unsupported = true;
        codec_release(stream);
        return;
    }
    lose(stream);
    stream_request_keyframe(stream, false);
}

// Shows a picture from its slot: the stream's handles on the slot's plane change when the buffer behind it does.
void show(GpuStream* stream, const CodecPicture& picture, u32 rtp_timestamp, bool keyframe) noexcept {
    const CodecPlanes planes = codec_session_planes(*session(*stream), picture.slot);
    StreamSurface& slot = stream->surfaces.slot[picture.slot];
    if (slot.luma_texture != planes.texture) {
        gpu_release(slot.chroma_view);
        gpu_release(slot.luma_view);
        gpu_release(slot.luma_texture);
        gpu_retain(planes.texture);
        gpu_retain(planes.view);
        gpu_retain(planes.view);
        slot.luma_texture = planes.texture;
        slot.luma_view = slot.chroma_view = planes.view;
    }
    stream->surfaces.count = kCodecSlots;
    stream->coded_width = picture.crop_x + picture.width;
    stream->coded_height = picture.crop_y + picture.height;
    // The matrix is the decoder's: the driver converts with the colour space it gave the buffer.
    stream_set_format(stream, picture.crop_x, picture.crop_y, picture.width, picture.height, 2, false,
                      picture.sar_width, picture.sar_height);
    ++stream->codec.decoded;
    stream->hardware_failures = 0;
    stream->last_request_ms = 0; // The stream is healthy.
    stream_present(stream, picture.slot, rtp_timestamp, keyframe);
}

// Shows what the decoder has output, waiting for the pictures it owes beyond those it holds back.
void show_pictures(GpuStream* stream, u32 rtp_timestamp, bool keyframe) noexcept {
    auto& state = stream->codec;
    while (session(*stream)) {
        const bool owed = state.queued - state.shown > state.delay;
        CodecPicture picture;
        const u32 wait = !owed ? 0 : state.shown ? kPictureWaitMs : kFirstPictureWaitMs;
        const CodecOutput output = codec_session_picture(session(*stream), stream_held(*stream), wait, &picture);
        if (output == CodecOutput::picture) {
            ++state.shown;
            const u32 timestamp = static_cast<u32>(picture.timestamp_us);
            show(stream, picture, timestamp, keyframe && timestamp == rtp_timestamp);
            continue;
        }
        if (output == CodecOutput::none) {
            if (owed && state.delay < kDelayLimit) ++state.delay;
            return;
        }
        fail(stream);
        return;
    }
}

void codec_drain(GpuStream* stream) noexcept {
    if (session(*stream)) show_pictures(stream, 0, false);
}

void codec_decode(GpuStream* stream, ConstSlice<u8> bytes, u32 rtp_timestamp, bool intact,
                  bool resynchronize) noexcept {
    auto& state = stream->codec;
    if (resynchronize) lose(stream);
    if (state.unsupported) return;
    if (!intact) {
        ++state.damaged;
        lose(stream);
        stream_request_keyframe(stream, false);
        return;
    }
    const bool keyframe = unit_is_keyframe(stream->options.codec, bytes);
    if (state.waiting) {
        if (!keyframe) {
            stream_request_keyframe(stream, false);
            return;
        }
        state.waiting = false;
    }
    if (!stream->session) {
        stream->session =
            codec_session_create(stream->device, stream->options.codec, kNominalWidth, kNominalHeight, true);
        if (!stream->session) {
            state.unsupported = true;
            return;
        }
        state.delay = 0;
    }
    u32 capacity = 0;
    u8* input = codec_session_input(session(*stream), &capacity, kPictureWaitMs);
    if (!input || capacity < bytes.count) {
        fail(stream);
        return;
    }
    copy_bytes(input, bytes.data, bytes.count);
    if (!codec_session_queue(session(*stream), bytes.count, rtp_timestamp)) {
        fail(stream);
        return;
    }
    ++state.queued;
    stream->stats.uploaded_bytes += bytes.count;
    show_pictures(stream, rtp_timestamp, keyframe);
}

void codec_stats(const GpuStream& stream, GpuStreamDecoderStats* stats) noexcept {
    stats->decoded = stream.codec.decoded;
    stats->damaged = stream.codec.damaged;
    stats->unsupported = stream.codec.unsupported;
}

constexpr StreamBackend kCodecStreamBackend{true, lose, codec_decode, codec_drain, codec_release, codec_stats};

} // namespace

u32 gpu_stream_decoder_codecs(GpuDevice* device) noexcept { return device ? codec_probe() : 0; }

const StreamBackend* stream_backend(GpuDevice*, GpuStreamCodec codec) noexcept {
    return codec_probe() & gpu_stream_codec_bit(codec) ? &kCodecStreamBackend : nullptr;
}

} // namespace maicord
