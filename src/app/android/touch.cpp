// Touches on Android: the window's touch events become UiTouch samples in DIPs and microseconds for the gesture
// recognizer (ui/input/gesture.hpp), and each gesture it completes goes to the focused text field's touch interaction
// (touch_text.cpp) and then to the touch shell (shell/touch_shell.hpp), which dispatches taps as clicks and long presses
// as context menus. Keys edit the focused field as the client's own edits (adapter.cpp). Every other event goes on to
// the shell's event chain. The recognizer's timeouts (press, long press) and the caret handle's are a deadline the
// activity's looper wakes for (entry.cpp).
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "../shell/window_runtime.hpp"
#include "android.hpp"
#include "in_app_notice.hpp"
#include "maicord/core/time.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/input/gesture.hpp"

namespace maicord::app_detail {
namespace {

UiGesture g_gesture;

u64 now_us() noexcept { return static_cast<u64>(clock_now()) / 1000; }

void hand_on(const UiGestureEvent& gesture) noexcept {
    const u64 now = now_us();
    // Only a tap on a field brings back a keyboard the user hid: a tap on the messages leaves it down (Discord's app).
    if (gesture.kind == UiGestureKind::tap && application_android_touch_text_field_at(gesture.x, gesture.y))
        application_android_tapped();
    if (gesture.kind == UiGestureKind::tap || gesture.kind == UiGestureKind::long_press)
        application_android_end_composition();
    if (gesture.kind == UiGestureKind::none ||
        application_in_app_notice_gesture(gesture, g_gesture.start_x, g_gesture.start_y, now) ||
        application_android_touch_text_gesture(gesture, now))
        return;
    // A tap's click may open another view (the details' search button pushes the search page, its field under the
    // finger): only a tap whose click kept the view is a tap in the field there now (its caret handle).
    const UiTouchTapView view = application_touch_shell_tap_view();
    application_touch_shell_gesture(gesture, now);
    if (gesture.kind == UiGestureKind::tap && touch_stack_tap_view_kept(view, application_touch_shell_tap_view()))
        application_android_touch_text_tapped(gesture.x, gesture.y, now);
}

}

void application_android_window_event(const WindowEvent& event, WindowEventResult* result) noexcept {
    if (event.type >= EventType::touch_down) {
        // The DIPs of the layout: the renderer's DPI, the Zoom setting's included.
        const float scale = 96.0f / static_cast<float>(g_app.renderer.dpi ? g_app.renderer.dpi : 96);
        constexpr UiTouchPhase kPhases[] = {UiTouchPhase::down, UiTouchPhase::move, UiTouchPhase::up,
                                            UiTouchPhase::cancel};
        const UiTouch touch{event.touch.x * scale, event.touch.y * scale, static_cast<u64>(event.touch.time_ns) / 1000,
                            event.touch.id,
                            kPhases[static_cast<u8>(event.type) - static_cast<u8>(EventType::touch_down)]};
        // The media viewer pages at a pager's slop; the pages of the stack take Discord's panel swipe.
        if (touch.phase == UiTouchPhase::down)
            g_gesture.horizontal_slop = g_app.image_viewer.scene.active ? kUiPagingTouchSlop : kUiPanelTouchSlop;
        hand_on(ui_gesture_touch(&g_gesture, touch));
        result->handled = true;
        return;
    }
    // The window lost the input to another (a system dialog, the notification shade): the gesture ends there.
    if (event.type == EventType::focus_changed && !event.focus.gained)
        hand_on(ui_gesture_cancel(&g_gesture));
    const bool key = event.type == EventType::key_down || event.type == EventType::character;
    if (key) application_android_end_composition();
    application_window_event(event, result);
    if (key) application_android_keyed();
}

u64 application_android_gesture_deadline_us() noexcept {
    const u64 gesture = ui_gesture_deadline_us(g_gesture), caret = application_android_touch_text_deadline_us();
    return !gesture || (caret && caret < gesture) ? caret : gesture;
}

void application_android_gesture_tick(u64 now) noexcept { hand_on(ui_gesture_tick(&g_gesture, now)); }

void application_android_gesture(const UiGestureEvent& gesture) noexcept { hand_on(gesture); }

}
