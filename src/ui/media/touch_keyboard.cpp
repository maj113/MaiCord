#include "maicord/ui/media/touch_keyboard.hpp"
#include "maicord/ui/chat/messages/touch.hpp"
#include "maicord/ui/shell/touch_stack.hpp"
#include "maicord/ui/theme/touch_table.hpp"

namespace maicord {
namespace {

void settle(UiTouchKeyboard* keyboard, float target, float velocity, u64 now_us) noexcept {
    keyboard->held = false;
    keyboard->closing = target == 0;
    ui_spring_set(&keyboard->height, keyboard->height.value, velocity, now_us);
    ui_spring_animate(&keyboard->height, kUiSpringSpatialFast, target, .5f, now_us);
}

} // namespace

void touch_keyboard_open(UiTouchKeyboard* keyboard, float rest, float full, bool instant, u64 now_us) noexcept {
    *keyboard = {{}, rest, maximum(rest, full), false, false, -1};
    ui_spring_set(&keyboard->height, instant ? rest : 0.f, 0, now_us);
    if (!instant) settle(keyboard, rest, 0, now_us);
}

void touch_keyboard_drag(UiTouchKeyboard* keyboard, float dy, u64 now_us) noexcept {
    keyboard->held = true;
    keyboard->closing = false;
    ui_spring_set(&keyboard->height, minimum(keyboard->full, maximum(0.f, keyboard->height.value - dy)), 0, now_us);
}

bool touch_keyboard_release(UiTouchKeyboard* keyboard, float vy, u64 now_us) noexcept {
    const float y = keyboard->height.value, rest = keyboard->rest, full = keyboard->full;
    const float target = vy < -kUiTouchSheetFling ? (y < rest - .5f ? rest : full)
                         : vy > kUiTouchSheetFling ? (y > rest + .5f ? rest : 0.f)
                         : y < rest * (1 - kUiSheetDismissFraction) ? 0.f
                         : y > (rest + full) * .5f                  ? full
                                                                    : rest;
    settle(keyboard, target, -vy, now_us);
    return keyboard->closing;
}

void touch_keyboard_settle(UiTouchKeyboard* keyboard, float height, u64 now_us) noexcept {
    settle(keyboard, height, keyboard->height.velocity, now_us);
}

bool touch_keyboard_step(UiTouchKeyboard* keyboard, u64 now_us) noexcept {
    if (keyboard->held) return false;
    const bool moving = ui_spring_step(&keyboard->height, now_us), moved = keyboard->height.value != keyboard->stepped;
    keyboard->stepped = keyboard->height.value;
    return moving || moved;
}

UiTouchKeyboardPose touch_keyboard_pose(const UiTouchKeyboard& keyboard, bool follow) noexcept {
    const float height = keyboard.height.value, rest = keyboard.rest, full = keyboard.full;
    // Above its rest (and on its way up from there) the panel keeps one layout at its full height and shows by its
    // shift, laid out at its rest again only once it is back there: a drag lays out nothing per frame. A following
    // panel lays out at its height there instead.
    const bool rising = !keyboard.held && keyboard.height.active && keyboard.height.target > rest + .5f;
    const float layout = follow ? maximum(height, rest) : height > rest + .5f || rising ? full : rest;
    const float travel = full - rest;
    return {layout, layout - height, minimum(height, rest),
            travel > 0 ? kUiTouchStackScrim * minimum(1.f, maximum(0.f, (height - rest) / travel)) : 0.f};
}

} // namespace maicord
