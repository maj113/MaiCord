#pragma once

#include "maicord/platform/window/event.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/sys/android/jni.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/text/edit_menu.hpp"

namespace maicord::app_detail {

// The window's sink (touch.cpp): touches become gestures for the touch shell, the rest goes to application_window_event.
void application_android_window_event(const WindowEvent& event, WindowEventResult* result) noexcept;
// When the gesture recognizer's press or long-press timeout falls due, in CLOCK_MONOTONIC microseconds (0 for none),
// and its firing at `now_us`: the looper wakes for it (entry.cpp).
u64 application_android_gesture_deadline_us() noexcept;
void application_android_gesture_tick(u64 now_us) noexcept;
// A gesture as the finger's would be handed on (the field's touch interaction, then the touch shell): the screen
// reader's double tap is a tap at its node, its double tap and hold a long press (accessibility.cpp).
void application_android_gesture(const UiGestureEvent& gesture) noexcept;

// The accessibility server (accessibility.cpp): its natives and AccessibilityManager's listeners for each new activity
// (in onCreate), the listeners of an activity removed when it goes (also after the next one came); each loop turn
// publishes a snapshot the throttle deferred, and the looper waits at most until it is due (milliseconds; ~0 for none).
void application_android_accessibility_start(JNIEnv* env, jclass activity) noexcept;
void application_android_accessibility_stop(jobject activity) noexcept;
void application_android_accessibility_turn() noexcept;
u32 application_android_accessibility_wait_ms() noexcept;

// The device's font size and removed animations (system_settings.cpp, system_settings.hpp): read and their natives
// registered for each new activity (in onCreate, before the client starts); the font size again at each configuration
// change, the animations at each start. Each loop turn, before it draws, publishes a new font size once the renderer is
// ready and reads the animations again after a binder thread told of a new animator scale.
void application_android_system_settings_start(JNIEnv* env, jclass activity) noexcept;
void application_android_system_settings_configuration() noexcept;
void application_android_system_settings_motion() noexcept;
void application_android_system_settings_turn() noexcept;

// The swaps the GPU surface has made (platform_window.cpp): the activity glue waits for the next one inside
// onNativeWindowRedrawNeeded.
u32 application_android_presents() noexcept;
// Poses the touch shell's motion at the last vsync's time, as each vsync callback does: for a frame drawn
// on an input before the next callback.
void application_android_frame_pose() noexcept;

// The adapter (adapter.cpp): registers the natives of the input connection, back, the insets and the permission answer
// on the activity's class (in onCreate); each loop turn tells the input method and the back dispatcher what changed; a
// tap on a field brings back the soft keyboard of a focused field (touch.cpp).
void application_android_adapter_start(JNIEnv* env, jclass activity) noexcept;
void application_android_adapter_turn() noexcept;
void application_android_tapped() noexcept;
// Autofill on the sign-in page (autofill.cpp): registers its native on the activity's class (in onCreate); each loop
// turn tells the activity's AutofillManager of the focused field, its new text and the end of the page.
void application_android_autofill_start(JNIEnv* env, jclass activity) noexcept;
void application_android_autofill_turn() noexcept;
// The keyboard's composition ends and keeps its text: before a key the client applies (the keyboard's sendKeyEvent, a
// hardware key, the action key) and before a tap or a long press, which a composition would refuse (the caret stays,
// Send waits).
void application_android_end_composition() noexcept;
// After a key the client applied: the input connection has the field's text, so the input method is told of the
// selection only and a held key's repeats go on (no restart).
void application_android_keyed() noexcept;
// A key's press and release, as the window's: Back's Escape, the keyboard's action key and the password's Backspace.
void application_android_press(Key key) noexcept;
// A left-button pointer event at a DIP point as the window's, at its pixel: the touch shell's clicks, context menus and
// drags (a slider, a colour picker), and a text field's taps. pointer_down and pointer_move hold the button: a move
// is sent only while a finger drags.
void application_android_pointer(EventType type, float x, float y, u8 flags = 0) noexcept;
// The focused field lets the focus go and the keyboard hides; it comes back only when the user taps a field. The
// adapter calls it when the field's page leaves or a sheet covers it.
void application_android_text_leave() noexcept;
// The window lost or gained the focus (onWindowFocusChanged): away (another app, the notification shade), the focused
// field keeps its focus and the input connection, and when the window comes back its keyboard comes back with it if it
// was up when the window went, as in Discord's app. The window's own state keeps the keyboard down otherwise
// (SOFT_INPUT_STATE_ALWAYS_HIDDEN, MainActivity).
void application_android_window_focus(bool focused) noexcept;
// Hides the soft keyboard over the focused field, which keeps the focus and the input connection (false), or shows it
// again (true): an emoji keyboard takes its place. While it is hidden so, neither a tap nor new text in that field
// shows it; another field ends the hold (no field keeps it for that field's return, ime_hold_focus), and so does
// release, which leaves the keyboard down until a tap. A hold taken while no field has the focus holds the next field
// that takes it.
void application_android_soft_input(bool show) noexcept;
void application_android_soft_input_release() noexcept;
// The keyboard's height in DIPs (the bottom inset with it shown, the navigation bar included) as last laid out: 0
// before it first shows, and kept after it hides.
float application_android_keyboard_height() noexcept;
// Whether the field that holds the text input (or held it last, while no field does) lies on the touch shell's pages
// (a field of the composer's text input: the message, the friends', the messages' and the expression keyboard's
// search), whose pane the keyboard lifts; not a dialog's, a form's or the sign-in page's.
bool application_android_page_field() noexcept;

// Shares and links from other apps (share.cpp): the route of MainActivity.onOpen's other intents (set in onCreate),
// the quick switcher's pick for a waiting share, each loop turn, and the links MaiCord opens (Discord's in the app, the
// rest in a Custom Tab).
void application_android_share_start() noexcept;
void application_android_share_picked(u64 channel_id, bool person) noexcept;
void application_android_share_turn() noexcept;
bool application_android_open_link(const wchar_t* url, u32 units) noexcept;
// Offers a text (an invite's link) to the apps that take a share: ACTION_SEND in the system's chooser
// (touch_viewer.cpp's share path).
void application_android_share_text(Utf8View text) noexcept;
// Removes the pictures the last process shared (<cache>/maicord/share/, touch_viewer.cpp): their receivers had that
// process's life to read them. Once, after the first frame.
void application_android_share_files_clear() noexcept;

// A text field's touch interaction (touch_text.cpp): a tap ends the keyboard's composition, so that the caret goes
// where the finger is, and shows the caret's handle; a long press or a double tap in the field selects the word with
// its two handles and the edit toolbar; a finger drags a handle. Before the touch shell's routes, a gesture the field
// takes (true); after the shell's click, the caret handle of a tap in the field.
bool application_android_touch_text_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
void application_android_touch_text_tapped(float x, float y, u64 now_us) noexcept;
// Whether a DIP point lies on the field that holds the text input, or on the composer's edit (which a click focuses).
bool application_android_touch_text_field_at(float x, float y) noexcept;
// After each loop turn: the handles and the toolbar follow the field's layout, on the renderer. The caret handle's
// hiding is a deadline (0 for none) the looper wakes for.
void application_android_touch_text_turn(u64 now_us) noexcept;
u64 application_android_touch_text_deadline_us() noexcept;
// Cut, Copy, Paste or Select all on the field that holds the text input (the toolbar's buttons, the keyboard's
// performContextMenuAction); false when it does not apply.
bool application_android_text_command(TextEditCommand command) noexcept;

}
