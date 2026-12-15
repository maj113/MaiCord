#pragma once
#include "maicord/ui/widgets/button_keyboard.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/media/containers/track_info.hpp"
namespace maicord {
struct PaintStream;
struct Theme;
struct UiResolvedThemeStyles;

struct UiTextOutput;
// Toolbar/gallery button indices.
enum UiImageViewerButton : u32 {
    ui_image_viewer_zoom_out,
    ui_image_viewer_zoom_in,
    ui_image_viewer_fit,
    ui_image_viewer_close,
    ui_image_viewer_save,
    ui_image_viewer_open_original,
    ui_image_viewer_copy,
    ui_image_viewer_fullscreen,
    ui_image_viewer_previous,
    ui_image_viewer_next,
    // Page mode only: the header's Jump to message and the unavailable state's Retry.
    ui_image_viewer_jump,
    ui_image_viewer_retry,
    // Message viewer only (never on a page): turns the item into a page in a new title bar tab.
    ui_image_viewer_new_tab,
#if defined(MAICORD_TOUCH_SHELL)
    // Touch presentation only: the top bar's More (its menu), the message strip's React and the top bar's star.
    ui_image_viewer_more,
    ui_image_viewer_react,
    ui_image_viewer_star,
#endif
    ui_image_viewer_button_count
};
// Optional actions; each hidden action is unfocusable and paints nothing.
enum UiImageViewerAction : u8 {
    ui_image_viewer_action_open = 1u << 1,
    ui_image_viewer_action_copy = 1u << 2,
    ui_image_viewer_action_tab = 1u << 3,
};
enum class UiImageViewerMedia : u8 { ready, loading, failed };
enum class UiImageViewerPageKind : u8 { image, video, audio };
// A content-area page (media tab): the strings are borrowed from the page and outlive the viewer's use of them.
struct UiImageViewerPage {
    Utf8View title, source;
    UiIcon glyph;
    UiImageViewerPageKind kind;
    // Jump to message shows disabled ("Message unavailable") without it; a playlist reserves the queue column.
    bool can_jump, queue;
};
// Page regions: the header band; the player (the picture with the hosted player over its foot, or the stage the
// audio card centres in); a playlist's queue beside it, or under it on a narrow page. A full screen page is all
// player.
struct UiImageViewerPageLayout {
    UiRect header, player, queue;
};
// A playlist page's queue, borrowed from the host: a list scrolled `scroll` DIPs from its first row. `rows` hold the
// tracks from `first + 1` on, as many as ui_image_viewer_queue_rows (the rows in view and one either side): title,
// the line under it (artist or channel), duration and thumbnail (zero key without one). The one-based current track
// is highlighted with an equaliser over its thumbnail, `hovered` takes the hover fill; the heading shows the
// position ("6 of 24"). Every row looks the same but for those two, so a track change repaints only the old and the
// new current rows.
inline constexpr u32 kUiImageViewerQueueRows = 32;
inline constexpr float kUiImageViewerQueueRow = 56;
struct UiImageViewerQueueRow {
    Utf8View title, detail, duration;
    MediaAssetKey thumb;
};
struct UiImageViewerQueue {
    UiImageViewerQueueRow rows[kUiImageViewerQueueRows];
    Utf8View position;
    float scroll;
    u16 count, first, current, hovered;
};
// Zoom bounds relative to fit, and one wheel notch (120 units).
inline constexpr float kUiImageViewerMaximumZoom = 16, kUiImageViewerWheelStep = 1.25f;
#if defined(MAICORD_TOUCH_SHELL)
// The touch presentation's message strip (Discord mobile's): the author's avatar (`author_id`, which the renderer
// draws over its placeholder), the name, the server tag and the time on one line, the text under them in one or two
// lines, then the React pill. The strings are borrowed from the host, which measures the name and the tag
// (`name_width`, `tag_width`, DIPs in bold and in bold subtext) and the text's lines (0 without text).
struct UiImageViewerMessage {
    u64 author_id;
    Utf8View name, tag, time, text;
    float name_width, tag_width;
    u8 text_lines;
};
// More's menu, top to bottom.
enum UiImageViewerMenuRow : u8 {
    ui_image_viewer_menu_save,
    ui_image_viewer_menu_forward,
    ui_image_viewer_menu_share,
    ui_image_viewer_menu_open,
    ui_image_viewer_menu_jump,
    ui_image_viewer_menu_count
};
// The top bar's star, left of More.
enum class UiImageViewerStar : u8 { none, off, on };
#endif
// Reusable media surface: a modal viewer, or a page (ui_image_viewer_set_page). Image ownership and decoding
// remain external.
struct UiImageViewer {
    UiWidgetManager widgets;
    UiWidget widget_storage[ui_image_viewer_button_count + 1];
    UiLayoutNode layout_storage[ui_image_viewer_button_count + 1];
    UiWidgetHandle buttons[ui_image_viewer_button_count];
    UiButtonKeyboard keyboard;
    UiWidgetReference owner;
    // `image` is the settled layout; `display` follows the open/close motion
    // from `origin` (the inline preview) and is what media/video paint into.
    UiRect viewport, body, image, display, origin;
    UiSize pixels;
    UiPoint pan, pointer;
    // zoom is relative to fit; fit is DIPs per source pixel when fitted.
    float zoom, reveal, fit, dpi_scale;
    // Opacity of the toolbar, chevrons and labels; idle video playback hides them.
    float chrome;
    u32 revision;
    u8 focus, item, item_count, actions, spinner_phase;
    UiImageViewerMedia media;
    bool active, dragging, keyboard_focus, can_save, video, fullscreen;
    // Page mode: not modal, theme colours, a header band in place of the scrim's toolbar row.
    bool page;
    // A video or audio page whose player has not started: its stage shows a play button.
    bool idle;
    UiImageViewerPage page_info;
    // A playlist page's queue (host-owned; the host bumps `revision` when it changes), null without one.
    const UiImageViewerQueue* queue;
    // Borrowed apply-time bank (null: the default metrics). An audio page sizes its card from it.
    const UiResolvedThemeStyles* theme_styles;
    u32 theme_geometry_revision;
    bool copied; // Copy image confirmation: the action shows a check briefly.
    char counter[16], caption[160];
    u32 counter_bytes, caption_bytes;
#if defined(MAICORD_TOUCH_SHELL)
    // Touch presentation (a phone's full-screen viewer, ui_image_viewer_set_touch): the picture on black above the
    // message strip, under a top bar of Close and More clear of the system bars (`safe`). `shift` moves what is shown
    // (a drag to dismiss, a page to the next item), `backdrop` dims the black as a drag to dismiss goes on, and `bar`
    // fades the top bar, the strip and the labels (a tap on the picture hides them). `menu` is More's menu, open, with
    // the rows of `menu_rows` (bits of UiImageViewerMenuRow).
    UiInsets safe;
    UiPoint shift;
    float backdrop, bar;
    UiImageViewerMessage message;
    u8 menu_rows;
    bool touch, strip, menu, star_pending;
    UiImageViewerStar star;
#endif
};
// At fit (zoom 1): a fitted image has nothing to pan.
constexpr bool ui_image_viewer_fitted(const UiImageViewer& viewer) noexcept {
    return viewer.zoom - 1 < 1e-3f && 1 - viewer.zoom < 1e-3f;
}
#if defined(MAICORD_TOUCH_SHELL)
// Turns an open viewer into the touch presentation, or follows new insets of the system bars.
void ui_image_viewer_set_touch(UiImageViewer* viewer, const UiInsets& safe) noexcept;
// Poses the touch presentation for this frame: the shift of what is shown, and the backdrop's and the bar's opacity.
void ui_image_viewer_set_touch_pose(UiImageViewer* viewer, UiPoint shift, float backdrop, float bar) noexcept;
// The message strip under the picture (null: none, the picture takes the whole screen), copied with its borrowed
// strings.
void ui_image_viewer_set_touch_message(UiImageViewer* viewer, const UiImageViewerMessage* message) noexcept;
// More's rows (bits of UiImageViewerMenuRow; none hides More) and whether its menu is open.
void ui_image_viewer_set_menu(UiImageViewer* viewer, u8 rows, bool open) noexcept;
// The top bar's star for the shown item (Discord's GIF favourite): none hides it, on is the saved GIF's filled star,
// and a change in flight (`pending`) dims it.
void ui_image_viewer_set_star(UiImageViewer* viewer, UiImageViewerStar star, bool pending) noexcept;
// The width of the strip's text column (the host measures the text's lines in it).
float ui_image_viewer_strip_text_width(const UiImageViewer& viewer) noexcept;
// The strip and its avatar, and a row of the open menu (empty without one).
UiRect ui_image_viewer_strip(const UiImageViewer& viewer) noexcept;
UiRect ui_image_viewer_strip_avatar(const UiImageViewer& viewer) noexcept;
UiRect ui_image_viewer_menu_row(const UiImageViewer& viewer, u32 row) noexcept;
// The open menu's labels, over the overlay (the menu's panel): the renderer emits them after the viewer's other text.
bool ui_image_viewer_menu_text_output(const UiImageViewer& viewer, const Theme& theme, UiTextOutput* text) noexcept;
#endif
bool ui_image_viewer_open(UiImageViewer* viewer, const UiRect& viewport, UiSize pixels) noexcept;
// For an active viewer (and from ui_image_viewer_open, once it added the buttons).
bool ui_image_viewer_layout(UiImageViewer* viewer, const UiRect& viewport) noexcept;
// Device pixels per DIP; actual size and 1:1 pixel snapping follow it.
bool ui_image_viewer_set_dpi(UiImageViewer* viewer, u32 dpi) noexcept;
void ui_image_viewer_set_save_available(UiImageViewer* viewer, bool available) noexcept;
// Optional actions (bits of UiImageViewerAction); Save keeps its own setter.
void ui_image_viewer_set_actions(UiImageViewer* viewer, u8 actions) noexcept;
// Gallery position: resets zoom/pan for the new item; videos have no zoom.
bool ui_image_viewer_set_item(UiImageViewer* viewer, UiSize pixels, u32 item, u32 count, bool video) noexcept;
// Footer caption (alt text or file name); truncated, never owned by the caller.
void ui_image_viewer_set_caption(UiImageViewer* viewer, Utf8View caption) noexcept;
void ui_image_viewer_set_media(UiImageViewer* viewer, UiImageViewerMedia media) noexcept;
void ui_image_viewer_set_chrome(UiImageViewer* viewer, float opacity) noexcept;
void ui_image_viewer_set_fullscreen(UiImageViewer* viewer, bool fullscreen) noexcept;
// Open/close progress in [0, 1]; scales the scrim and interpolates `display`.
void ui_image_viewer_set_reveal(UiImageViewer* viewer, float reveal, const UiRect& origin) noexcept;
// Turns an open viewer into a page (single item, no gallery); its header shows `page`. Full screen makes the page all
// player: no header, toolbar or queue.
bool ui_image_viewer_set_page(UiImageViewer* viewer, const UiImageViewerPage& page) noexcept;
UiImageViewerPageLayout ui_image_viewer_page_layout(const UiImageViewer& viewer) noexcept;
// Binds the active theme's bank. A page lays out again when the bank's geometry changed.
void ui_image_viewer_bind_theme_styles(UiImageViewer* viewer, const UiResolvedThemeStyles* styles) noexcept;
// The queue's scrolled list (the column under its heading; empty without one), the rows the host fills (those in view
// and one either side), and the one-based track of the row at `point` (0 off the rows).
UiRect ui_image_viewer_queue_body(const UiImageViewer& viewer) noexcept;
u32 ui_image_viewer_queue_rows(const UiImageViewer& viewer) noexcept;
u16 ui_image_viewer_queue_hit(const UiImageViewer& viewer, UiPoint point) noexcept;
// Where the queue's rows[n] is (it may lie outside the list's view), and its thumbnail square.
UiRect ui_image_viewer_queue_row(const UiImageViewer& viewer, u32 n) noexcept;
UiRect ui_image_viewer_queue_thumb(const UiImageViewer& viewer, u32 n) noexcept;
// Re-applies a zoom (relative to fit) and pan kept from an earlier visit; both are clamped as the viewer's own.
void ui_image_viewer_set_view(UiImageViewer* viewer, float zoom, UiPoint pan) noexcept;
void ui_image_viewer_zoom(UiImageViewer* viewer, float factor, UiPoint anchor) noexcept;
// Wheel delta in WHEEL_DELTA units: one notch zooms by kUiImageViewerWheelStep,
// smaller (precision touchpad) deltas by the matching fraction of it.
void ui_image_viewer_wheel(UiImageViewer* viewer, i32 delta, UiPoint anchor) noexcept;
// Zoom at which one source pixel covers one device pixel.
float ui_image_viewer_actual_zoom(const UiImageViewer& viewer) noexcept;
// Double-click: fit toggles to actual size when that is larger (else twice
// fit), anchored at the pointer; any other zoom returns to fit.
void ui_image_viewer_toggle_zoom(UiImageViewer* viewer, UiPoint anchor) noexcept;
void ui_image_viewer_pan(UiImageViewer* viewer, UiPoint delta) noexcept;
// The pointer steps that the media viewer and a media page share. The host captures the pointer after `zoomed`,
// `button` (press) or `pan`, and adds one to the revision after `changed`.
enum class UiImageViewerPointer : u8 { press, double_press, move, release };
struct UiImageViewerPointerStep {
    bool zoomed;  // A double click on the picture: the zoom toggled and a pan started.
    bool button;  // A header button took the press or the release.
    bool pan;     // A press on the picture started a pan.
    bool changed; // The release changed a button's look.
    i32 activate; // A release on the pressed button: its index. Else -1.
};
// over_image: the point is on the picture (press and double_press).
UiImageViewerPointerStep ui_image_viewer_pointer(UiImageViewer* viewer, UiImageViewerPointer step, UiPoint point,
                                                 bool over_image) noexcept;
UiRect ui_image_viewer_button(const UiImageViewer& viewer, u32 index) noexcept;
// Tooltip text: the action and its shortcut.
Utf8View ui_image_viewer_tooltip(const UiImageViewer& viewer, u32 index) noexcept;
// What a provider page plays, for the end of its source line: "YouTube · H.264 1080p60 4.2 Mbps · AAC 130 kbps".
// A picture that is not 16:9 shows both sides: "1080×1920 60 fps". The channel count shows when it is not 2.
// Writes at most kUiImageViewerQualityBytes to `out`; returns the bytes written (0 without a pick).
inline constexpr u32 kUiImageViewerQualityBytes = 96;
u32 ui_image_viewer_quality_text(const MediaPlaybackQuality& quality, char* out) noexcept;
bool ui_image_viewer_spinner_visible(const UiImageViewer& viewer) noexcept;
// Media fades with the reveal only when there is no inline preview to travel to.
float ui_image_viewer_media_opacity(const UiImageViewer& viewer) noexcept;
// Gallery neighbour of item in direction, wrapping at both ends.
constexpr u32 ui_image_viewer_step(u32 item, u32 count, i32 direction) noexcept {
    return count ? static_cast<u32>((static_cast<i64>(item % count) + count + direction % static_cast<i32>(count)) %
                                    count)
                 : 0;
}

// Keyboard commands; the host applies them and owns platform side effects.
enum class UiImageViewerCommand : u8 {
    none,
    dismiss,
    exit_fullscreen,
    toggle_fullscreen,
    previous,
    next,
    zoom_in,
    zoom_out,
    fit,
    actual_size,
    pan_left,
    pan_right,
    pan_up,
    pan_down,
    save,
    copy,
    focus_next,
    focus_previous,
    activate,
    video, // the hosted player handles the key (Space, M, digits, arrows)
};
struct UiImageViewerKeyModifiers {
    bool control, shift, alt;
};
// The command of a key (a portable key code, platform/window/key.hpp).
UiImageViewerCommand ui_image_viewer_key_command(const UiImageViewer& viewer, u32 code,
                                                 UiImageViewerKeyModifiers modifiers) noexcept;
// Applies a geometry command (zoom, fit, actual size, pan) and Tab's focus_next and focus_previous (over the buttons,
// a video's too); others return false.
bool ui_image_viewer_apply(UiImageViewer* viewer, UiImageViewerCommand command) noexcept;

// Scrim and toolbar, painted below the media quad.
bool ui_image_viewer_paint(const UiImageViewer& viewer, const Theme& theme, PaintStream* paint) noexcept;
// Gallery chevrons and the loading/error state, painted above the media quad.
bool ui_image_viewer_paint_overlay(const UiImageViewer& viewer, const Theme& theme, PaintStream* paint) noexcept;
bool ui_image_viewer_text_output(const UiImageViewer& v, const Theme& theme, UiTextOutput* text) noexcept;
} // namespace maicord
