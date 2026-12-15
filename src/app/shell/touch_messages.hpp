#pragma once

#include "maicord/ui/input/gesture.hpp"

namespace maicord {

// The touch interaction of the message list and of the bottom sheets (src/app/android/touch_messages.cpp, on the
// touch shell's host; ui/chat/messages/touch.hpp holds its motion and rules):
// - sheets: a context menu or the account menus opened as a sheet, and the expression pickers (bottom sheets on a
//   phone), slide in from below; a finger drags them between their detents and down to close them, a tap above one
//   slides it out, and a tap on a menu's row (a reaction tile among them) acts at once while the sheet's picture
//   slides out under what the row opened. A long press that opens one plays the long-press haptic.
// - messages: a leftward swipe on a message replies to it, a double tap reacts with the default reaction (the "Double
//   tap to react to messages" setting), and a long press on a reaction shows who reacted.
// - the message sheet's Select text: the long-pressed word is selected and a Copy sheet offered; in that mode a long
//   press on text selects its word and the finger's drag after it extends the selection.

// A gesture before the shell's routes take it: true when it was one of the above. A tap or a pan on a sheet held below
// its laid-out place (the half detent) comes back moved onto that place, for the shell's routes.
bool application_touch_messages_gesture(UiGestureEvent* event, u64 now_us) noexcept;
// Steps the sheet and a swiped row to the frame's presentation time and poses them on the renderer; slides a sheet
// that has just opened in. True while either moves.
bool application_touch_messages_frame(u64 present_us) noexcept;
// Whether a sheet shows, and back: it slides out (true), else back is the shell's.
bool application_touch_messages_sheet() noexcept;
bool application_touch_messages_back(u64 now_us) noexcept;
// Predictive back while a sheet shows (true): its progress scales the sheet down and slides it a little (Material's
// bottom sheet), and a cancel springs it back; else the shell's.
bool application_touch_messages_back_progress(float progress, u64 now_us) noexcept;
bool application_touch_messages_back_cancel(u64 now_us) noexcept;
// The long-press haptic, for what else a long press opens (the server rail's card).
void application_touch_messages_long_press_haptic() noexcept;

}
