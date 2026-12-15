#pragma once
#include "maicord/app/voice/video_frame_sink.hpp"
#include "maicord/media/video/gpu_video_frame.hpp"

#include "maicord/core/win32_records.hpp"

namespace maicord {

struct GpuStreamDecoder;

// Decoder side of VideoFrameSink: one DXVA stream decoder (with its own decode
// thread) per remote video SSRC, created on the stream's first keyframe in a
// codec the device decodes, replaced when the stream's codec changes, and
// destroyed by end_stream or release. Each stream keeps its newest picture: a
// slice of the decoder's own surface array (zero-copy), which the decoder
// never overwrites while it is the newest or the slice last handed out by
// video_stream_decoders_frame.
inline constexpr u32 kVideoStreamDecoderStreams = 16;

// Crosses the account-module ABI. Each non-null texture or plane view carries
// one reference owned by the caller. Enqueue the read before asking for this
// stream's next frame, then release all references.
struct VideoStreamFrame {
    GpuVideoFrame gpu;
    u32 ssrc, rtp_timestamp;
    u32 sequence; // Pictures presented on this stream; changes when the content does.
    u16 display_width, display_height; // Aspect-corrected layout extent.
    bool keyframe;
    // Set only when the call returns no picture: the decoders cannot play this SSRC. A decoder gave it up (no software
    // tier took it over), no decoder handles its codec, or the transport reported a stall. A picture clears it.
    bool undecodable;
    u8 reserved[6];
};
static_assert(sizeof(VideoStreamFrame) == 72);

struct VideoStreamDecoders {
    struct Stream {
        GpuStreamDecoder* decoder;
        GpuVideoFrame latest; // Owns each non-null texture and plane view.
        u32 ssrc, rtp_timestamp, sequence;
        u16 display_width, display_height;
        VoiceVideoCodec codec;
        bool keyframe;
        bool gave_up; // Its decoder reported the stream unsupported (logged once: video_decode_unsupported).
        // The units' turns (VideoFrameSink rotation) matched to the pictures by RTP timestamp: a new turn applies from
        // the picture of the unit that brought it. The worker's push writes pushed_turn, next_turn and turn_from
        // (shared lock); the decode thread's picture reads them and sets turn (exclusive lock).
        u32 turn_from;
        u8 pushed_turn, next_turn, turn;
        bool turning;
    };
    SrwLock lock;
    GpuDevice* device; // Referenced; null until the renderer provides one.
    VideoKeyframeRequester keyframes;
    // voice_video_codec_bit set of the device's hardware decoders, without H.265 after an H.265 decoder gave up.
    volatile LONG decodable;
    // Auto-reset event set after any stream publishes a new picture, so the UI
    // waits for pictures instead of polling. Null if creation failed.
    HANDLE frame_event;
    Stream streams[kVideoStreamDecoderStreams];
    // Worker-only: SSRCs waiting for their first keyframe, for request throttling.
    u32 waiting_ssrc[kVideoStreamDecoderStreams];
    u64 waiting_ms[kVideoStreamDecoderStreams];
    // SSRCs reported undecodable (VideoStreamFrame::undecodable), zero for a free entry. Under the lock.
    u32 undecodable[kVideoStreamDecoderStreams];
};

// Creates frame_event; release closes it.
void video_stream_decoders_initialize(VideoStreamDecoders* decoders) noexcept;
// Any thread. The renderer's multithread-protected device; probes its decoders.
// Streams created later decode on it (existing streams keep theirs until they end).
void video_stream_decoders_set_device(VideoStreamDecoders* decoders, GpuDevice* device) noexcept;
// Any thread. Decode threads forward keyframe requests here; {} disables.
void video_stream_decoders_set_requester(VideoStreamDecoders* decoders, VideoKeyframeRequester requester) noexcept;
// push_frame, end_stream and stalled run on the voice worker. decodable and decoded run on any thread.
VideoFrameSink video_stream_decoders_sink(VideoStreamDecoders* decoders) noexcept;
// Any thread (UI). False when the SSRC has no decoded picture yet: then output->undecodable tells whether the
// decoders gave up on it. The returned slice stays intact until this stream's next call.
bool video_stream_decoders_frame(VideoStreamDecoders* decoders, u32 ssrc, VideoStreamFrame* output) noexcept;
// Joins every decode thread and releases all GPU references.
void video_stream_decoders_release(VideoStreamDecoders* decoders) noexcept;

}
