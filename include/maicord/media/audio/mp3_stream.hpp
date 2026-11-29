#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/media/audio/mp3_decoder.h"

namespace maicord {
inline constexpr u32 kMp3MaximumFrames = 1152;
inline constexpr u32 kMp3DecoderStateAlignment = 16;
inline constexpr u32 kMp3DefaultSeekPoints = 256;
enum class Mp3Error : u8 {
    none,
    invalid_input,
    malformed,
    unsupported,
    truncated,
    cancelled,
    end_of_stream,
    need_preroll,
};
using Mp3Cancelled = bool (*)(void*) noexcept;
struct Mp3Stream {
    ConstSlice<u8> encoded;
    u64 raw_frames, total_frames, cursor_frame, discard_before;
    u32 sample_rate, audio_begin, audio_end, cursor_offset, frame_count;
    u32 delay_frames, padding_frames;
    u16 frames_per_packet;
    u8 channels, mpeg_version;
    bool gapless, ready;
};
struct Mp3SeekPoint {
    u64 first_frame, main_data_bytes;
    u32 offset, frame_index;
};
struct Mp3SeekIndex {
    Slice<Mp3SeekPoint> points;
    u32 point_count;
};
struct Mp3Packet {
    Mp3Frame frame; // The header and side information of bytes, parsed once for the decoder.
    ConstSlice<u8> bytes;
    u64 decoded_first_frame;
    u32 duration_frames, trim_front_frames, trim_back_frames;
    Mp3Error error;
    bool ok() const noexcept {
        return error == Mp3Error::none;
    }
};
struct Mp3Decoder {
    void* state;
};
struct Mp3DecodeResult {
    Mp3Error error;
    u32 frames;
    bool ok() const noexcept {
        return error == Mp3Error::none;
    }
};

// Borrowed Layer-III stream of at most 64MiB. Header scan counts actual PCM
// frames; VBR tags are checked metadata, never used for proportional-byte seeking.
// No allocation, decoder, device or whole-file PCM. Failure preserves output.
Mp3Error mp3_stream_initialize(Mp3Stream*, ConstSlice<u8>, Mp3Cancelled = nullptr,
                               void* = nullptr) noexcept;
// Points of a stream that mp3_stream_initialize accepted, into bank (2 to 4096 points).
Mp3Error mp3_stream_build_index(const Mp3Stream&, Mp3SeekIndex*, Slice<Mp3SeekPoint>,
                                Mp3Cancelled = nullptr, void* = nullptr) noexcept;
// The next packet of a stream that mp3_stream_initialize accepted, or end_of_stream
// (its only error). A packet's duration is the stream's frames_per_packet (576 or
// 1152), its first frame counts from the stream's start and its trims lie inside it.
Mp3Packet mp3_stream_next(Mp3Stream*) noexcept;
// Relative audible frame target. Caller resets decoder and decodes/discards all
// preroll packets; checkpoints cover 511B reservoir before two DSP frames.
// Null index uses the stream start, keeping seeks exact without an allocation;
// else the index is the stream's own (mp3_stream_build_index).
Mp3Error mp3_stream_seek(Mp3Stream*, u64 target_frame, const Mp3SeekIndex* = nullptr,
                         Mp3Cancelled = nullptr, void* = nullptr) noexcept;
u32 mp3_decoder_storage_bytes() noexcept;
// storage holds mp3_decoder_storage_bytes() for the decoder's life.
void mp3_decoder_initialize(Mp3Decoder*, void* storage) noexcept;
void mp3_decoder_reset(Mp3Decoder*) noexcept;
// Decode one packet of mp3_stream_next of the stream the caller decodes into
// interleaved float PCM with room for its frames: all of its duration_frames, or
// need_preroll (the reservoir lacks its main data; pcm untouched). need_preroll is
// allowed only when caller discards the whole packet; never fabricate silence for
// a missing reservoir or corrupt side info.
Mp3DecodeResult mp3_decoder_decode(Mp3Decoder*, const Mp3Packet&, float* pcm) noexcept;
} // namespace maicord
