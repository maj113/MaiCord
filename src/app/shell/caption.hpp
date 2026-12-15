#pragma once

#include "maicord/core/base.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/platform/window/frame.hpp"
#include "maicord/ui/shell/caption_bar.hpp"

namespace maicord {
struct UiAccessTree;
}

namespace maicord::app_detail {

// The caption controller of the main window: the bar the app draws over the rows above the content (the frame of a
// window whose client area extends over the system caption). It knows the bar's hover, press and tooltip, its
// layout and its commands, and answers the frame questions of the platform: where a pixel lies (a hit_test event, or
// the Windows frame glue through application_caption_hit and the calls below). The renderer's content starts
// g_app.renderer.caption_height pixels below the client origin. Every offset is zero until
// application_caption_enable, so other windows and test fixtures keep client coordinates.

// A bar item as an accessibility node's item: the part, and for a tab, "+" or "..." the hit's kind and index.
constexpr u64 application_caption_tab_item(UiTabHit hit) noexcept {
    return static_cast<u64>(UiCaptionPart::tab) | static_cast<u64>(hit.kind) << 8 | static_cast<u64>(hit.index) << 16;
}
#if defined(__ANDROID__)
// Android's window is full screen and never shows the bar (src/app/android/platform_window.cpp): the controller is not
// built. The bar has no rows and takes no event, and every pixel is client.
inline void application_caption_enable() noexcept {}
inline bool application_caption_event(const WindowEvent&) noexcept { return false; }
inline u32 application_caption_pixels(u32) noexcept { return 0; }
inline void application_caption_synchronize() noexcept {}
inline void application_caption_set_hidden(bool) noexcept {}
inline bool application_caption_access(u64) noexcept { return false; }
inline void application_caption_describe_tabs(UiAccessTree*, u32, u8) noexcept {}
inline UiCaptionBarState application_caption_state() noexcept { return {}; }
inline u64 application_caption_tooltip_wake() noexcept { return 0; }
inline bool application_caption_spinner() noexcept { return false; }
inline UiCaptionBarLayout application_caption_layout() noexcept { return {}; }
inline FrameHit application_caption_hit(float, float) noexcept { return FrameHit::client; }
#else
// Before the window exists: the creation-time frame messages already apply it.
void application_caption_enable() noexcept;
// Every window event, first: pointer input over the bar's own items (update badge, Settings, the window buttons the
// platform does not draw as frame), the scale, size and window state changes the bar follows. True when the bar took
// the event.
bool application_caption_event(const WindowEvent& event) noexcept;
// The bar's height at a DPI, zero without a shown bar.
u32 application_caption_pixels(u32 dpi) noexcept;
bool application_caption_hidden() noexcept;
// Per frame: follows theme and DPI changes of the height and publishes the
// caption state and title to the renderer.
void application_caption_synchronize() noexcept;
// Fullscreen hides the caption; leaving it restores it.
void application_caption_set_hidden(bool hidden) noexcept;
// Performs what an accessibility node of the bar was asked to: its command, or the tab strip's action.
bool application_caption_access(u64 item) noexcept;
// Adds the channel tabs under the bar's accessibility node `parent`: a tab list (each tab named by its label, selected
// when active, with a "Close tab" button), then the "+" and "..." buttons. `surface` keys the nodes.
void application_caption_describe_tabs(UiAccessTree* tree, u32 parent, u8 surface) noexcept;
// The bar state; the hovered part's tooltip shows once its delay passed.
UiCaptionBarState application_caption_state() noexcept;
// When the hovered part's tooltip is due, zero when none is pending.
u64 application_caption_tooltip_wake() noexcept;
// The shown bar draws the connection indicator's spinner (its phase comes from the shared spinner clock).
bool application_caption_spinner() noexcept;
// Caption buttons in content DIPs (negative rows), for accessibility.
UiCaptionBarLayout application_caption_layout() noexcept;

// The frame questions a platform asks (client pixels): where a pixel lies, and the frame state it reports.
FrameHit application_caption_hit(float x, float y) noexcept;
void application_caption_maximized(bool maximized) noexcept;
void application_caption_active(bool active) noexcept;
// A window button the platform tracks as frame (Windows' maximize button): the pointer over a part (FrameHit::client:
// none), gone from the frame, a part pressed, a part released (true when that ended a press of the bar's).
void application_caption_hover(FrameHit part) noexcept;
void application_caption_leave() noexcept;
void application_caption_press(FrameHit part) noexcept;
bool application_caption_release(FrameHit part) noexcept;
// The bar in client pixels, for a platform that tells the system where the buttons are; false without a bar.
bool application_caption_bar_rects(FrameBarRects* rectangles) noexcept;
#endif

}
