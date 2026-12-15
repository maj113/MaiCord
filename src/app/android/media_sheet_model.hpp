#pragma once

#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"

namespace maicord::app_detail {

// unknown: never asked (the sheet asks at its first open); full: READ_MEDIA_IMAGES and READ_MEDIA_VIDEO; partial:
// Android 14's READ_MEDIA_VISUAL_USER_SELECTED alone (the photos the user chose); denied: asked and refused.
enum class MediaSheetAccess : u8 { unknown, full, partial, denied };

constexpr MediaSheetAccess media_sheet_access(bool images, bool videos, bool selected, bool asked) noexcept {
    return images && videos ? MediaSheetAccess::full
           : selected       ? MediaSheetAccess::partial
           : asked          ? MediaSheetAccess::denied
                            : MediaSheetAccess::unknown;
}

// The floating bar's buttons, in order (Discord's: Photos, Poll, Thread, Apps, Files): Photos opens the system Photo
// Picker (every photo and video), Poll where the conversation takes one, Files the documents picker. MaiCord starts a
// thread from a message only and has no app commands page, so Thread and Apps are not there.
enum class MediaSheetAction : u8 { photos, poll, files };
inline constexpr u32 kMediaSheetActionCapacity = 3;

inline u32 media_sheet_actions(bool poll, MediaSheetAction (&out)[kMediaSheetActionCapacity]) noexcept {
    u32 count = 0;
    out[count++] = MediaSheetAction::photos;
    if (poll) out[count++] = MediaSheetAction::poll;
    out[count++] = MediaSheetAction::files;
    return count;
}

// The line over the grid that says why it holds what it holds; empty with full access. A tap on it asks again where
// that can change it: never asked (allow) or a selection (manage it).
inline Utf8View media_sheet_notice(MediaSheetAccess access) noexcept {
    return access == MediaSheetAccess::unknown ? utf8_literal("Allow access to show your recent photos and videos here.")
           : access == MediaSheetAccess::partial
               ? utf8_literal("MaiCord can see only the photos and videos you selected. Tap to change them.")
           : access == MediaSheetAccess::denied
               ? utf8_literal("Photo access is off. Tap Photos to pick photos and videos.")
               : Utf8View{};
}
constexpr bool media_sheet_notice_asks(MediaSheetAccess access) noexcept {
    return access == MediaSheetAccess::unknown || access == MediaSheetAccess::partial;
}

// The photos the sheet picked, in the order of the taps, by MediaStore _id (Discord's selection): a tap checks a photo
// at once and a second tap takes it off, whatever its file turns into (a converted photo or a transcoded video has
// another name and size). The picker prepares one photo at a time, so the others wait their turn. `draft`: the
// attachment the picker made of the photo (0 until then); `preparing`: the photo the picker prepares now.
inline constexpr u32 kMediaSheetPickCapacity = 10;
struct MediaSheetPick {
    u64 photo, draft;
    bool video, preparing;
};
struct MediaSheetPicks {
    MediaSheetPick items[kMediaSheetPickCapacity];
    u32 count;
};

// The place (from 1) of `photo` among the picks, else 0: its badge.
inline u32 media_sheet_pick_find(const MediaSheetPicks& picks, u64 photo) noexcept {
    for (u32 i = 0; i < picks.count; ++i)
        if (picks.items[i].photo == photo) return i + 1;
    return 0;
}

inline void media_sheet_pick_remove(MediaSheetPicks* picks, u32 index) noexcept {
    if (index >= picks->count) return;
    for (u32 i = index + 1; i < picks->count; ++i) picks->items[i - 1] = picks->items[i];
    picks->items[--picks->count] = {};
}

// Adds `photo` to wait for the picker; false when the picks are full.
inline bool media_sheet_pick_add(MediaSheetPicks* picks, u64 photo, bool video) noexcept {
    if (picks->count == kMediaSheetPickCapacity) return false;
    picks->items[picks->count++] = {photo, 0, video, false};
    return true;
}

// The picks that wait for the picker (no attachment yet; the one it prepares among them).
inline u32 media_sheet_pick_waiting(const MediaSheetPicks& picks) noexcept {
    u32 waiting = 0;
    for (u32 i = 0; i < picks.count; ++i) waiting += picks.items[i].draft == 0;
    return waiting;
}

// The pick the picker prepares next: the first that waits while it prepares none; else picks.count.
inline u32 media_sheet_pick_next(const MediaSheetPicks& picks) noexcept {
    u32 next = picks.count;
    for (u32 i = 0; i < picks.count; ++i) {
        if (picks.items[i].preparing) return picks.count;
        if (!picks.items[i].draft && next == picks.count) next = i;
    }
    return next;
}

// The picker is done with the pick it prepared: its attachment (the first of `drafts`) or, when it made none (refused
// or cancelled), the pick goes.
inline void media_sheet_pick_prepared(MediaSheetPicks* picks, ConstSlice<u64> drafts) noexcept {
    for (u32 i = 0; i < picks->count; ++i) {
        if (!picks->items[i].preparing) continue;
        if (drafts.count) {
            picks->items[i].draft = drafts[0];
            picks->items[i].preparing = false;
        } else {
            media_sheet_pick_remove(picks, i);
        }
        return;
    }
}

// Drops the picks whose attachment is not among `drafts` (the conversation's) any more: removed, or sent. True when
// one went.
inline bool media_sheet_pick_prune(MediaSheetPicks* picks, ConstSlice<u64> drafts) noexcept {
    bool pruned = false;
    for (u32 i = 0; i < picks->count;) {
        bool live = !picks->items[i].draft;
        for (u32 d = 0; !live && d < drafts.count; ++d) live = drafts[d] == picks->items[i].draft;
        if (live) {
            ++i;
            continue;
        }
        media_sheet_pick_remove(picks, i);
        pruned = true;
    }
    return pruned;
}

// The thumbnail loads off the main thread: four worker slots (loadThumbnail waits on MediaStore's provider more than
// it computes), each loading one photo (by MediaStore _id; 0: free) and marked cancelling once asked to stop (it stays
// busy until its worker gives it back). A frame uploads at most two thumbnails to the atlas (about 0.6 MB each at a
// phone's 384 pixels), and the loads reach two rows of four past the shown ones, where the scroll goes.
inline constexpr u32 kMediaSheetLoadSlots = 4, kMediaSheetUploadsPerFrame = 2, kMediaSheetPrefetch = 8;
struct MediaSheetLoads {
    u64 photo[kMediaSheetLoadSlots];
    bool cancelling[kMediaSheetLoadSlots];
};
struct MediaSheetLoadPlan {
    u64 start[kMediaSheetLoadSlots]; // the photo a free slot starts (0: none)
    bool cancel[kMediaSheetLoadSlots];
};

// What to do for `shown`, the shown photos without a thumbnail, top first (then the prefetched ones): cancel the loads
// of photos no longer listed, and start the first listed photos no slot loads in the free slots.
inline MediaSheetLoadPlan media_sheet_load_plan(const MediaSheetLoads& loads, ConstSlice<u64> shown) noexcept {
    MediaSheetLoadPlan plan{};
    const auto listed = [&](u64 photo) noexcept {
        for (u32 i = 0; i < shown.count; ++i)
            if (shown[i] == photo) return true;
        return false;
    };
    const auto busy = [&](u64 photo) noexcept {
        for (u32 s = 0; s < kMediaSheetLoadSlots; ++s)
            if (loads.photo[s] == photo || plan.start[s] == photo) return true;
        return false;
    };
    u32 next = 0;
    for (u32 s = 0; s < kMediaSheetLoadSlots; ++s) {
        if (loads.photo[s]) {
            plan.cancel[s] = !loads.cancelling[s] && !listed(loads.photo[s]);
            continue;
        }
        while (next < shown.count && busy(shown[next])) ++next;
        if (next < shown.count) plan.start[s] = shown[next++];
    }
    return plan;
}

// A thumbnail's side in pixels for a tile `tile_pixels` wide: rounded up to 256, 384 or 512 (the largest for anything
// bigger), so MediaStore's thumbnail cache and the preview atlas see few sizes.
inline u32 media_sheet_thumbnail_side(float tile_pixels) noexcept {
    return tile_pixels <= 256 ? 256 : tile_pixels <= 384 ? 384 : 512;
}

}
