#pragma once

#include "test_wait.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"

namespace maicord {

// Pushes a unit to a stream decoder at the pace of its decode thread: while half of its queue
// (kGpuStreamQueueFrames) holds units without a presented picture, it waits (two seconds at most), so the queue never
// drops units as it does for a decoder that falls behind.
inline bool test_stream_push(GpuStreamDecoder* decoder, ConstSlice<u8> unit, u32 rtp_timestamp) noexcept {
    test_wait_until(
        [&]() noexcept {
            const GpuStreamDecoderStats stats = gpu_stream_decoder_stats(decoder);
            return stats.received - stats.presented < kGpuStreamQueueFrames / 2;
        },
        2000);
    return gpu_stream_decoder_push(decoder, unit, rtp_timestamp);
}

// Waits (two seconds at most) until the decode thread has presented `pictures` pictures and published their
// statistics: their sink callbacks have returned.
inline bool test_stream_presented(GpuStreamDecoder* decoder, u32 pictures) noexcept {
    return test_wait_until([&]() noexcept { return gpu_stream_decoder_stats(decoder).presented >= pictures; }, 2000);
}

// The newest picture of a stream decoder with its own references, for GPU work on the test thread: the sink callbacks
// run on the decode thread, and a GL context belongs to one thread.
struct TestStreamPicture {
    GpuVideoFrame frame;
    u32 rtp_timestamp;
    volatile LONG sequence;
};

inline void test_stream_picture_release(TestStreamPicture* picture) noexcept {
    if (!picture->frame.texture) return;
    gpu_release(picture->frame.chroma);
    gpu_release(picture->frame.luma);
    gpu_release(picture->frame.texture);
}

// The sink side: keeps `frame` in place of the previous picture.
inline void test_stream_picture_take(TestStreamPicture* picture, const GpuStreamFrame& frame) noexcept {
    test_stream_picture_release(picture);
    picture->frame = *frame.gpu;
    gpu_retain(picture->frame.texture);
    gpu_retain(picture->frame.luma);
    gpu_retain(picture->frame.chroma);
    picture->rtp_timestamp = frame.rtp_timestamp;
    InterlockedIncrement(&picture->sequence);
}

// Pushes a unit and waits (two seconds at most) for a newer picture, then holds its slot; true when one came. The
// decode thread then waits for the next unit, so `picture` stays as it is.
inline bool test_stream_push_picture(GpuStreamDecoder* decoder, TestStreamPicture* picture, ConstSlice<u8> unit,
                                     u32 rtp_timestamp) noexcept {
    const LONG seen = InterlockedCompareExchange(&picture->sequence, 0, 0);
    gpu_stream_decoder_push(decoder, unit, rtp_timestamp);
    if (!test_wait_until([&]() noexcept { return InterlockedCompareExchange(&picture->sequence, 0, 0) != seen; }, 2000))
        return false;
    gpu_stream_decoder_hold(decoder, picture->frame.subresource);
    return true;
}

} // namespace maicord
