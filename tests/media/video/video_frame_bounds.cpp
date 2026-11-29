#include "maicord/media/video/gpu_video_frame.hpp"

namespace maicord {
void test_video_frame_bounds(void (*check)(bool, const char*) noexcept) noexcept {
    struct Case {
        u32 width, height, crop_x, crop_y, source_width, source_height;
        bool valid;
        const char* name;
    };
    constexpr Case cases[]{
        {2048, 2048, 0, 0, 2080, 2080, true, "video_frame_legacy_coded_budget"},
        {2560, 1350, 0, 0, 2560, 1360, true, "video_frame_wide_recording_crop"},
        {2560, 1350, 0, 0, 2560, 1408, true, "video_frame_wide_driver_padded_surface"},
        {2560, 1350, 0, 10, 2560, 1360, true, "video_frame_wide_exact_crop_edge"},
        {2560, 1350, 0, 12, 2560, 1360, false, "video_frame_crop_outside_source"},
        {2560, 1350, 0, 1, 2560, 1360, false, "video_frame_odd_chroma_crop"},
        {4096, 1024, 0, 0, 4096, 1024, true, "video_frame_wide_same_visible_budget"},
        {3840, 2160, 0, 0, 3840, 2176, true, "video_frame_uhd_stream"},
        {4096, 2160, 0, 0, 4096, 2176, true, "video_frame_dci_4k_stream"},
        {4096, 2305, 0, 0, 4096, 2320, false, "video_frame_visible_budget_preserved"},
        {2048, 2048, 0, 0, 4096, 2400, false, "video_frame_coded_budget_preserved"},
        {4096, 4096, 0, 0, 4096, 4096, false, "video_frame_square_4096_rejected"},
        {2048, 2048, ~u32{0}, 0, 2080, 2080, false, "video_frame_crop_overflow_rejected"},
        {0, 0, 0, 0, 2560, 1352, false, "video_frame_zero_extent_rejected"},
    };
    GpuVideoFrame frame{};
    for (const Case& c : cases) {
        frame.width = c.width;
        frame.height = c.height;
        frame.crop_x = c.crop_x;
        frame.crop_y = c.crop_y;
        check(gpu_video_frame_geometry_valid(frame, c.source_width, c.source_height) == c.valid, c.name);
    }
    frame = {};
    // A portrait camera recording: landscape-coded 1920x1080 turned a quarter.
    frame.width = 1920;
    frame.height = 1080;
    const u32 step = gpu_video_frame_reduction(frame.width, frame.height, kGpuVideoPosterExtent);
    check(gpu_video_frame_output_width(frame, 1) == 1920 && gpu_video_frame_output_height(frame, step) == 216,
          "video_frame_upright_output_extent");
    for (u8 rotation = 0; rotation < 4; ++rotation) {
        frame.rotation = rotation;
        const bool turned = (rotation & 1) != 0;
        check(gpu_video_frame_transposed(frame) == turned &&
                  gpu_video_frame_output_width(frame, 1) == (turned ? 1080u : 1920u) &&
                  gpu_video_frame_output_height(frame, 1) == (turned ? 1920u : 1080u) &&
                  gpu_video_frame_output_width(frame, step) == (turned ? 216u : 384u) &&
                  gpu_video_frame_geometry_valid(frame, 1920, 1088),
              "video_frame_rotated_output_extent");
    }
    // A reserved matrix (255, written by some screen recorders) plays like an
    // unspecified one instead of failing the video.
    check(video_matrix_bt709(1, 480) && !video_matrix_bt709(5, 1080) && !video_matrix_bt709(6, 1080) &&
              video_matrix_bt709(2, 720) && !video_matrix_bt709(2, 719) && video_matrix_bt709(255, 1380) &&
              !video_matrix_bt709(255, 480) && video_matrix_bt709(9, 2160),
          "video_frame_matrix_signalled_or_guessed_from_height");
}
} // namespace maicord
