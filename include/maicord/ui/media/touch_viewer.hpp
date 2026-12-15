#pragma once
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/media/image_viewer.hpp"
#include "maicord/ui/motion/motion.hpp"

namespace maicord {

// The touch media viewer (Discord mobile's full-screen viewer, on a viewer in the touch presentation): what a finger
// does to it, and the motion the host steps at each frame's presentation time (nothing is laid out while it moves).
// - A pinch zooms the picture about the fingers and moves it with them; a double tap zooms in at the tap, or back to fit.
// - A zoomed picture pans under one finger.
// - A fitted picture (and every video) follows a vertical drag, and the black behind it fades. A release past a fifth
//   of the screen's height, or a fling faster than 1000 DIP/s, closes the viewer; otherwise it springs back.
// - A horizontal drag pages between the items of the message: a release past a third of the screen's width, or a
//   fling faster than 1000 DIP/s, shows the neighbour, which slides in from that side. Past the first or the last item
//   the picture follows the finger a third of the way and springs back.
// - A tap on Close or on the strip's React activates it, a tap on More opens its menu, and a tap on a playing video
//   goes to its player. Any other tap hides or shows the top bar and the strip.
// - An open menu takes every gesture: a tap on a row picks it and closes the menu, any other tap closes it.
inline constexpr float kUiTouchViewerDismissFraction = .2f, kUiTouchViewerPageFraction = 1.f / 3,
                       kUiTouchViewerFlingVelocity = 1000;
struct UiTouchViewer {
    UiSpring x, y; // the shift of what is shown, DIPs
    UiSpring bar;  // the top bar's opacity
    UiGestureAxis drag; // the axis a fitted picture follows, none while no finger drags it
    bool panning, closing; // a finger pans the zoomed picture; a release closed the viewer
    // Predictive back holds the picture (touch_viewer_back_progress until its cancel): the back swipe's own finger, which
    // the window still gets, neither drags, pages nor springs it back.
    bool backing;
};
enum class UiTouchViewerActionKind : u8 { none, button, menu, click, page, close };
struct UiTouchViewerAction {
    UiTouchViewerActionKind kind;
    i32 value; // button: its index; menu: its row (UiImageViewerMenuRow); page: -1 the previous item, 1 the next
    float x, y; // click: where
};
// A viewer that has just opened: nothing shifted, the bar shown.
void touch_viewer_open(UiTouchViewer*, u64 now_us) noexcept;
// A gesture on the viewer: it zooms, pans or toggles the bar itself, and returns what the host does.
UiTouchViewerAction touch_viewer_gesture(UiTouchViewer*, UiImageViewer*, const UiGestureEvent&, u64 now_us) noexcept;
// The host showed the neighbour of a `page` action: it slides in from that side. Direction 0 (the host could not show
// it) springs back.
void touch_viewer_paged(UiTouchViewer*, const UiImageViewer&, i32 direction, u64 now_us) noexcept;
// Advances the springs and poses the viewer (ui_image_viewer_set_touch_pose); true while something moves.
bool touch_viewer_step(UiTouchViewer*, UiImageViewer*, u64 now_us) noexcept;
// Predictive back (OnBackAnimationCallback): the system's progress in [0, 1] moves the picture down as a drag to close
// does, up to the release threshold, and fades the black. A cancel springs it back; the invoke (touch_viewer_back)
// closes the viewer from where the progress left it.
void touch_viewer_back_progress(UiTouchViewer*, const UiImageViewer&, float progress, u64 now_us) noexcept;
void touch_viewer_back_cancel(UiTouchViewer*, u64 now_us) noexcept;
void touch_viewer_back(UiTouchViewer*) noexcept;

} // namespace maicord
