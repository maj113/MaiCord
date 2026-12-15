#pragma once

#include "maicord/ui/shell/touch_stack.hpp"

namespace maicord {

struct UiSettingsScene;

// The touch shell's host (Android; src/app/android/touch_shell.cpp). The window layer (src/app/android) owns the
// touches, the gesture recognizer and its deadline, the frame clock, the back callbacks and the insets, and hands
// each on here; this side owns everything after a gesture event.
// The pane spaces synchronize_shell_layout lays out on touch (kUiTouchShell), for a screen `width` DIPs wide
// (touch_stack_resize).
void application_touch_shell_layout(float width, UiTouchShellLayout* layout) noexcept;
// The viewport the settings scene lays out in, and its settings pages (ui_settings_scene_set_stack): on a compact
// screen while the stack shows the settings pages, the list and the section in the stack's pane spaces; else the modal
// (beside each other from the medium width class on) in `viewport`. The scene is a touch screen's
// (UiSettingsScene::touch). Settings and the surfaces of more than one page (a server's or a channel's settings) lay
// out so.
UiRect application_touch_shell_settings(UiSettingsScene* scene, const UiRect& viewport) noexcept;
// The same for a settings surface of one page (a dialog): while the stack shows the settings pages, the page lies in
// the pane space of `pane`, by default (root) the one in front; else `viewport`.
UiRect application_touch_shell_settings_page(UiSettingsScene* scene, const UiRect& viewport,
                                             UiTouchPage pane = UiTouchPage::root) noexcept;
// The pane a dialog that pushes pages of its own as a section lays its page out in now (touch_stack_dialog_pane).
UiTouchPage application_touch_shell_dialog_pane() noexcept;
// Settings, or a settings surface the stack shows as its settings pages, opening away from the stack: the stack pushes
// the settings page now (touch_stack_open_settings), before the surface's first layout and frame. True when the push
// brings the surface in: it plays no entrance of its own.
bool application_touch_shell_settings_opening() noexcept;
// A settings section opening as such (the profile editor): the stack pushes the section page now
// (touch_stack_open_section), over the settings list it brings to rest at once from a shell page. True when the push
// brings the section in.
bool application_touch_shell_section_opening() noexcept;
// The stack took its settings page away (back popped it): a settings surface closing now leaves with no exit of its
// own, which would show it again over the page under.
bool application_touch_shell_settings_hidden() noexcept;
// A recognized gesture: the tabs, back and members buttons and horizontal swipes move the stack; a tap reaches the
// ordinary routes as a click and a long press as a context menu (a bottom sheet), both dispatched here.
void application_touch_shell_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
// Steps the stack to the frame's expected presentation time and poses the renderer's stack groups; lays the shell out
// again when the stack's pane spaces changed, and opens or closes what its pages show (the inbox, Settings). True
// while it moves: the window layer requests the next frame.
bool application_touch_shell_frame(u64 present_us) noexcept;
// The next tick of the voice session timers on the channel list (Discord's: each whole second), a monotonic
// millisecond; zero while none shows. The frame then writes the new times (application_touch_shell_frame).
u64 application_touch_shell_voice_timer_wake() noexcept;
// At rest at once on the page under the chat, with no transition (a collapsing call morphs into its tile over it).
void application_touch_shell_leave_chat() noexcept;
// Back (OnBackInvokedCallback): closes the sheet, pops a page or returns to Servers.
void application_touch_shell_back(u64 now_us) noexcept;
// Whether back has something to do: a sheet is open, a page is pushed or a transition moves. The adapter registers its
// back callback only while it is true.
bool application_touch_shell_can_go_back() noexcept;
// Predictive back (OnBackAnimationCallback): the system's progress in [0, 1] holds the top page's pop; a cancel springs
// it back. The invoke is application_touch_shell_back.
void application_touch_shell_back_progress(float progress, u64 now_us) noexcept;
void application_touch_shell_back_cancel(u64 now_us) noexcept;
// The system bars' and cutout's insets and the soft keyboard's bottom inset (0 while it is hidden) in DIPs: the pages
// keep clear of the bars; the keyboard lifts only the pages, and only while a field on them holds the text input
// (application_android_page_field): Home beside them and the pages under a dialog's field stay on the bars. Left and
// right change the pages' width (a rebuild); top, bottom and the keyboard only move them, so the keyboard's animation
// may call this every frame.
void application_touch_shell_insets(float left, float top, float right, float bottom, float keyboard) noexcept;
// The pages laid out again with the system's last insets (the expression keyboard moved the composer's lift, or the
// text input went to a field of another place).
void application_touch_shell_relayout() noexcept;
// The bars' insets now, the bottom raised to the keyboard and the expression keyboard (the call page keeps its header
// and bar clear of the system bars; a dialog, a toast and the forum's composer page keep clear of the keyboard).
UiInsets application_touch_shell_safe_area() noexcept;
// A tap at a DIP point as the window's pointer events there (a tap on a video in the media viewer goes to its player).
void application_touch_shell_click(float x, float y) noexcept;
// Whether the chat is on screen: while the stack shows it (touch_stack_shows). The chat's media plays only then.
bool application_touch_shell_chat_shown() noexcept;
// Whether the channel details page is on screen (its Members tab lists the members in the chat's place).
bool application_touch_shell_details_shown() noexcept;
// The page the stack rests on, and a start that rests on a saved one (the screen an account image keeps).
UiTouchPage application_touch_shell_page() noexcept;
// The page the stack rests on, or the one a moving transition heads for (touch_stack_focus_page).
UiTouchPage application_touch_shell_focus_page() noexcept;
// Whether a page that rises over the shell's pages (You, Settings and a section of them) rests on top: it covers what
// floats over those pages (the floating call tile).
bool application_touch_shell_covered() noexcept;
// The view a tap lands on (touch_stack_tap_view: the page at rest and whether an overlay shows), before and after its
// click: a field takes the tap only when the click kept the view (touch_stack_tap_view_kept).
UiTouchTapView application_touch_shell_tap_view() noexcept;
void application_touch_shell_open(UiTouchPage page) noexcept;
// Pushes the search page (touch_search.hpp) over the page the stack rests on; false while it moves or shows search.
bool application_touch_shell_open_search(u64 now_us) noexcept;
// Pops the search page with its own back arrow, in one tap: the page ends its search as the stack leaves it.
void application_touch_shell_close_search(u64 now_us) noexcept;
// The search page's conversation opened (every DM's page lists them as its field types): the page leaves at once and
// the chat comes up with that conversation.
void application_touch_shell_search_open_chat(u64 now_us) noexcept;
// Brings the chat page up with the spring (the call page shows over its content column): a push from Home, or it
// replaces Notifications, You or Settings.
void application_touch_shell_open_chat(u64 now_us) noexcept;
// The chat page up for the thread list in its place (application_thread_browser_open, done first): pushed from Home,
// back returns to Home with it.
void application_touch_shell_open_threads(u64 now_us) noexcept;
// Once a turn (the adapter): whether a text field holds the text input now. True when the focused field must let the
// focus go (touch_text_focus_leaves): its page left the front or a finger drags the pages, or a sheet without a field
// covers it.
bool application_touch_shell_text_leaves(bool held) noexcept;

}
