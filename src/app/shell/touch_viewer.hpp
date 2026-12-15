#pragma once

#include "maicord/ui/input/gesture.hpp"

namespace maicord {

// The media viewer on a touch screen (src/app/android/touch_viewer.cpp; ui/media/touch_viewer.hpp holds its motion and
// rules): an open viewer takes the touch presentation, which is full screen on black with a top bar of Close, Share and
// Save, and every gesture while it shows. A pinch or a double tap zooms, a drag pages between the message's items or
// closes the viewer, and Share offers the item's link to the system's share sheet.

// A gesture before the shell's routes: true while a viewer shows (it takes them all).
bool application_touch_viewer_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
// Poses the viewer for the frame's presentation time. True while it moves.
bool application_touch_viewer_frame(u64 present_us) noexcept;
// Back closes a shown viewer from where it is (true), else back is the shell's. Predictive back's progress moves the
// picture down as a drag to close does; a cancel springs it back.
bool application_touch_viewer_back(u64 now_us) noexcept;
void application_touch_viewer_back_progress(float progress, u64 now_us) noexcept;
void application_touch_viewer_back_cancel(u64 now_us) noexcept;

}
