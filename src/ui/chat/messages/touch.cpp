#include "maicord/ui/chat/messages/touch.hpp"
#include "maicord/ui/text/emoji_catalog.hpp"

namespace maicord {
namespace {

void settle(UiSpring* spring, UiSpringSpec spec, float target, float velocity, u64 now_us) noexcept {
    ui_spring_set(spring, spring->value, velocity, now_us);
    ui_spring_animate(spring, spec, target, .5f, now_us);
}
// Discord's sheet animator rests within .4 DIPs of its target once slower than 2 DIP/s (ui_spring_animate's
// precision: no faster than 2 DIP/s, touch_sheet_step snaps within .4 DIPs).
constexpr float kRestOffset = .4f, kRestPrecision = 2.f / (.75f * 62.5f);
// Moves the sheet toward `target`: on its spring from `velocity`, or over kUiTouchSheetReducedUs with reduced motion.
void settle(UiTouchSheet* sheet, float target, float velocity, u64 now_us) noexcept {
    sheet->from = sheet->offset.value;
    sheet->eased_us = sheet->reduced && target != sheet->offset.value ? now_us : 0;
    ui_spring_set(&sheet->offset, sheet->offset.value, velocity, now_us);
    ui_spring_animate(&sheet->offset, kUiTouchSheetSpring, target, kRestPrecision, now_us);
}
// The share of an eased move done after `elapsed` of `duration`: a quadratic ease in and out (reduced motion), or
// Android's AccelerateDecelerateInterpolator (a back cancel).
float eased(u64 elapsed, u64 duration, bool cosine) noexcept {
    const float t = elapsed < duration ? static_cast<float>(elapsed) / static_cast<float>(duration) : 1.f;
    if (!cosine) return t < .5f ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
    return ui_accelerate_decelerate(t);
}

} // namespace

void touch_sheet_open(UiTouchSheet* sheet, float height, float screen, u64 now_us, float rest) noexcept {
    const float half = screen > 0 ? maximum(0.f, height - screen * rest) : 0.f;
    *sheet = {{}, height, half, false, false, true, height, false, 0, 0, 0, 0, 0};
    ui_spring_set(&sheet->offset, height, 0, now_us);
    sheet->offset.target = half;
}

void touch_sheet_reduce(UiTouchSheet* sheet, u64 now_us) noexcept {
    sheet->reduced = true;
    if (!sheet->opening) settle(sheet, sheet->offset.target, 0, now_us);
}

void touch_sheet_drag(UiTouchSheet* sheet, float dy, u64 now_us) noexcept {
    sheet->held = true;
    sheet->closing = false;
    sheet->eased_us = 0;
    ui_spring_set(&sheet->offset, minimum(sheet->height, maximum(0.f, sheet->offset.value + dy)), 0, now_us);
}

bool touch_sheet_release(UiTouchSheet* sheet, float vy, u64 now_us) noexcept {
    const float o = sheet->offset.value, s = sheet->half, h = sheet->height, m = kUiTouchSheetMinimumFling;
    const bool hide = o + .1f * vy > s + (h - s) * .5f || (vy > 8 * m && o >= s);
    const float target = hide                           ? h
                         : s <= 0                       ? 0.f
                         : vy > 4 * m || vy < -4 * m    ? (vy < 0 ? 0.f : s)
                         : o < s * .5f                  ? 0.f
                                                        : s;
    sheet->held = false;
    sheet->closing = hide;
    // Half the release velocity seeds the spring; none when it points away from the target.
    settle(sheet, target, (target - o) * vy > 0 ? vy * .5f : 0.f, now_us);
    return hide;
}

void touch_sheet_close(UiTouchSheet* sheet, u64 now_us) noexcept {
    // A committed back slides the sheet out as it shrank.
    sheet->held = false;
    sheet->closing = true;
    sheet->back_us = 0;
    settle(sheet, sheet->height, sheet->offset.velocity, now_us);
}

void touch_sheet_resize(UiTouchSheet* sheet, float height, u64 now_us) noexcept {
    if (sheet->height == height) return;
    const bool hidden = sheet->offset.target == sheet->height;
    sheet->height = height;
    sheet->half = minimum(sheet->half, height);
    if (sheet->opening) ui_spring_set(&sheet->offset, height, 0, now_us);
    else if (sheet->closing && !sheet->held && hidden)
        settle(sheet, height, sheet->offset.velocity, now_us);
}

UiTouchSheet touch_sheet_ghost(const UiTouchSheet& sheet, u64 now_us) noexcept {
    UiTouchSheet ghost = sheet;
    ghost.opening = false;
    ghost.back = 0;
    touch_sheet_close(&ghost, now_us);
    return ghost;
}

void touch_sheet_back_progress(UiTouchSheet* sheet, float progress, u64) noexcept {
    if (!sheet->held && !sheet->closing) sheet->back = minimum(1.f, maximum(0.f, progress));
}

void touch_sheet_back_cancel(UiTouchSheet* sheet, u64 now_us) noexcept {
    sheet->back_from = sheet->back;
    sheet->back_us = sheet->back > 0 ? now_us : 0;
}

float touch_sheet_scrim(const UiTouchSheet& sheet) noexcept {
    const float travel = sheet.height - sheet.half;
    return travel > 0 ? minimum(1.f, maximum(0.f, (sheet.height - sheet.offset.value) / travel)) : 0.f;
}

bool touch_sheet_step(UiTouchSheet* sheet, u64 now_us) noexcept {
    if (sheet->held) return false;
    if (sheet->opening) {
        // The first frame shows the sheet hidden; it moves from that frame's time on.
        sheet->opening = false;
        settle(sheet, sheet->offset.target, 0, now_us);
        return true;
    }
    // A back cancel: the progress returns to 0 on Android's default interpolator; its last step still shows. The
    // system's back and the frames come on different clocks: a frame timed before a move's start is its start.
    bool moving = sheet->back_us != 0;
    if (sheet->back_us) {
        const u64 elapsed = now_us > sheet->back_us ? now_us - sheet->back_us : 0;
        sheet->back = sheet->back_from * (1 - eased(elapsed, kUiTouchSheetBackCancelUs, true));
        if (elapsed >= kUiTouchSheetBackCancelUs) sheet->back_us = 0, sheet->back = 0;
    }
    if (sheet->eased_us) {
        const u64 elapsed = now_us > sheet->eased_us ? now_us - sheet->eased_us : 0;
        const float target = sheet->offset.target;
        const bool easing = elapsed < kUiTouchSheetReducedUs;
        ui_spring_set(&sheet->offset,
                      sheet->from + (target - sheet->from) * eased(elapsed, kUiTouchSheetReducedUs, false), 0,
                      now_us);
        sheet->offset.target = target;
        sheet->offset.active = easing;
        moving = moving || easing;
        if (!easing) sheet->eased_us = 0;
    } else {
        bool spring = ui_spring_step(&sheet->offset, now_us);
        if (spring && sheet->offset.value - sheet->offset.target < kRestOffset &&
            sheet->offset.target - sheet->offset.value < kRestOffset && sheet->offset.velocity < 2 &&
            sheet->offset.velocity > -2) {
            ui_spring_set(&sheet->offset, sheet->offset.target, 0, now_us);
            spring = false;
        }
        moving = moving || spring;
    }
    const bool moved = sheet->offset.value != sheet->stepped;
    sheet->stepped = sheet->offset.value;
    return moving || moved;
}

UiTouchPopoutSheet touch_popout_sheet(const UiRect& card, const UiRect& viewport) noexcept {
    const float height = minimum(ui_rect_height(card) + kUiTouchSheetContentTop + kUiTouchSheetPadding,
                                 ui_touch_sheet_cap(viewport)),
                width = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth),
                middle = (viewport.left + viewport.right) * .5f, top = viewport.bottom - height,
                left = maximum(middle - width * .5f, middle - ui_rect_width(card) * .5f);
    return {{middle - width * .5f, top, middle + width * .5f, viewport.bottom}, left - card.left,
            top + kUiTouchSheetContentTop - card.top};
}

void touch_swipe_start(UiSwipeReply* swipe, u64 message_id, float dx, u64 now_us) noexcept {
    *swipe = {{}, 0, message_id, true};
    touch_swipe_move(swipe, dx, now_us);
}

bool touch_swipe_move(UiSwipeReply* swipe, float dx, u64 now_us) noexcept {
    const bool armed = touch_swipe_armed(*swipe);
    swipe->travel = maximum(0.f, swipe->travel - dx);
    const float past = maximum(0.f, swipe->travel - kUiSwipeReplyThreshold);
    ui_spring_set(&swipe->offset, -(swipe->travel - past) - past / 3, 0, now_us);
    return armed != touch_swipe_armed(*swipe);
}

u64 touch_swipe_release(UiSwipeReply* swipe, float vx, u64 now_us) noexcept {
    const u64 reply = swipe->held && touch_swipe_armed(*swipe) ? swipe->message_id : 0;
    swipe->held = false;
    swipe->travel = 0;
    settle(&swipe->offset, kUiSpringSpatial, 0, vx, now_us);
    return reply;
}

bool touch_swipe_step(UiSwipeReply* swipe, u64 now_us) noexcept {
    return !swipe->held && ui_spring_step(&swipe->offset, now_us);
}

UiTouchMessageAction touch_message_action(const UiGestureEvent& event, u64 message_id, bool on_reaction,
                                          bool swipe_reply, bool double_tap_react) noexcept {
    if (!message_id) return UiTouchMessageAction::none;
    if (event.kind == UiGestureKind::pan_start)
        return swipe_reply && event.axis == UiGestureAxis::horizontal && event.dx < 0
                   ? UiTouchMessageAction::swipe_reply
                   : UiTouchMessageAction::none;
    if (event.kind == UiGestureKind::tap && event.count >= 2 && !on_reaction && double_tap_react)
        return UiTouchMessageAction::react;
    return event.kind == UiGestureKind::long_press && on_reaction ? UiTouchMessageAction::reactions
                                                                  : UiTouchMessageAction::none;
}

bool touch_panel_guard(UiTouchPanelGuard* guard, UiGestureEvent* event, bool in_panel) noexcept {
    if (event->kind != UiGestureKind::tap) return !in_panel;
    if (!in_panel && guard->panel_tap && event->count >= 2) event->count = 1;
    guard->panel_tap = in_panel;
    return !in_panel;
}

UiTouchReactionEmoji touch_double_tap_emoji(u64 id, Utf8View name, bool animated) noexcept {
    if (id && name.bytes) return {id, name, animated};
    // Discord stores a Unicode emoji's name; a glyph (a byte past ASCII) passes through.
    if (const Utf8View glyph = name.bytes && static_cast<u8>(name.data[0]) < 0x80 ? emoji_shortcode_glyph(name) : name;
        glyph.bytes)
        return {0, glyph, false};
    return {0, utf8_literal("\xE2\x9D\xA4\xEF\xB8\x8F"), false};
}

} // namespace maicord
