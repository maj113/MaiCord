#pragma once

#include "maicord/app/voice/video_stream_decoders.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/decode/gpu_stream_decoder.hpp"

// What the DXVA stream decoder tests share.
namespace maicord::gpu_stream_test {

// The decode thread works through the pushed units: the published statistics once `ready` holds, or after `polls`
// 5 ms polls. The polls wait on a high-resolution timer: Sleep(5) sleeps a whole 15.6 ms timer tick.
template <typename Ready>
GpuStreamDecoderStats settle(GpuStreamDecoder* decoder, Ready ready, u32 polls = 400) noexcept {
    const Waitable timer = timer_create_waitable(false, true);
    GpuStreamDecoderStats stats = gpu_stream_decoder_stats(decoder);
    for (u32 wait = 0; wait < polls && !ready(stats); ++wait) {
        timer_arm(timer, 5, 0);
        wait_one(timer, INFINITE);
        stats = gpu_stream_decoder_stats(decoder);
    }
    waitable_close(timer);
    return stats;
}

inline void release_frame(VideoStreamFrame* frame) noexcept {
    com_release(frame->gpu.chroma);
    com_release(frame->gpu.luma);
    com_release(frame->gpu.texture);
}

} // namespace maicord::gpu_stream_test
