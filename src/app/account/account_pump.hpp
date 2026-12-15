#pragma once

#include "maicord/core/utf.hpp"

namespace maicord::app_detail {

bool application_pump_account() noexcept;
// may_reuse_scan: the turn has no cause of its own for a media scan (frame_reuses_media_scan).
bool application_pump_visible_static_media(bool* repaint, bool may_reuse_scan) noexcept;
// Deadline of the pending coalesced presence repaint, or zero.
u64 application_presence_next_wake() noexcept;
// Non-blocking composer notice while skipped gateway events may have left
// account state stale (empty when healthy).
Utf8View application_account_sync_notice() noexcept;

}
