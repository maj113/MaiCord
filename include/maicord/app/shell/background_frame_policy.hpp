#pragma once

namespace maicord {
struct BackgroundFrameWork {
    bool background_requested;
    bool previous_damage;
    bool account_work;
    bool dispatched_messages;
    bool media_animation_due;
    bool video_due;
    bool smooth_scrolling;
    bool other_visual_due;
    bool media_scan_pending;
};
constexpr bool background_frame_reuses_static_media(BackgroundFrameWork work) noexcept {
    return work.background_requested && !work.previous_damage && !work.account_work &&
           !work.dispatched_messages && !work.media_animation_due && !work.video_due &&
           !work.smooth_scrolling && !work.other_visual_due && !work.media_scan_pending;
}
// A scroll, a video wake, an effect or a pending scan changes what a media scan sees by itself. Any other turn (an
// animation tick, a media completion, an account event, an input) may reuse the last complete scan when the pump's
// inputs equal those of that scan: every scene and store the scan reads is in them.
constexpr bool frame_reuses_media_scan(BackgroundFrameWork work) noexcept {
    return !work.video_due && !work.smooth_scrolling && !work.other_visual_due && !work.media_scan_pending;
}
}
