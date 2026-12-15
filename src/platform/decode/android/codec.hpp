#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"

namespace maicord {

// Android's video decoders: AMediaCodec, chosen per codec at run time. A session is the platform's first decoder for
// the codec's type (the device's hardware decoder where it has one, else the platform's software one) rendering into
// an image reader. A picture is an image whose hardware buffer the renderer samples as an external texture
// (gpu_video_plane_import_hardware_buffer): the CPU copies the bitstream into the codec's input buffer and never a
// picture, and the picture stays in the buffer the decoder wrote until its slot is reused. One thread (a stream's
// decode thread, a movie's worker) drives a session; nothing here allocates per picture.

// Pictures a session keeps: the newest shown, one a reader holds and the one arriving.
inline constexpr u32 kCodecSlots = 3;

struct CodecPicture {
    u8 slot;
    i64 timestamp_us;                  // of the unit that carried the picture (codec_session_queue)
    u32 crop_x, crop_y, width, height; // the visible area of the buffer
    u16 sar_width, sar_height;         // the stream's sample aspect, 0 when it gave none
};
struct CodecPlanes {
    GpuTexture* texture; // the picture's plane: the frame's texture, its luma and its chroma view
    GpuSrv* view;
};
enum class CodecOutput : u8 { picture, none, ended, failed };

// The gpu_stream_codec_bit set of the codecs this device decodes, and in bits 8-10 the ones only a software decoder
// decodes (video_decode_codecs_word). The first call creates one decoder of each type; the answer is kept.
u32 codec_probe() noexcept;

struct CodecSession;
// Null when the device has no decoder for the codec or it refuses the configuration. `live`: real-time decoding (low
// latency); width and height are the stream's when known, else a nominal size the decoder adapts from.
CodecSession* codec_session_create(GpuDevice* device, GpuStreamCodec codec, u32 width, u32 height, bool live) noexcept;
void codec_session_destroy(CodecSession* session) noexcept;
// The input buffer for the next unit and its capacity; null when the codec has none free within wait_ms.
u8* codec_session_input(CodecSession* session, u32* capacity, u32 wait_ms) noexcept;
// Queues the input buffer with `bytes` of a unit, or with the end of the stream; false when the codec failed.
bool codec_session_queue(CodecSession* session, u32 bytes, i64 timestamp_us, bool end = false) noexcept;
// The next picture the decoder outputs, waiting up to wait_ms; it goes into a slot outside `held` (a bit set).
CodecOutput codec_session_picture(CodecSession* session, u32 held, u32 wait_ms, CodecPicture* picture) noexcept;
CodecPlanes codec_session_planes(const CodecSession& session, u8 slot) noexcept;
// Forgets the units queued and the pictures not output yet (a seek, a loss, the end of a movie); the slots stay.
bool codec_session_flush(CodecSession* session) noexcept;

} // namespace maicord
