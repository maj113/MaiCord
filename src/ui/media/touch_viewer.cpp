#include "maicord/ui/media/touch_viewer.hpp"

namespace maicord {
namespace {

void settle(UiSpring* spring, UiSpringSpec spec, float target, float velocity, float precision, u64 now_us) noexcept {
    ui_spring_set(spring, spring->value, velocity, now_us);
    ui_spring_animate(spring, spec, target, precision, now_us);
}

void toggle_bar(UiTouchViewer* t, u64 now_us) noexcept {
    settle(&t->bar, kUiSpringEffects, t->bar.target > .5f ? 0.f : 1.f, 0, 1.f / 256, now_us);
}

// The shown button of the top bar under a point, or -1 (none while the bar is hidden).
i32 button_at(const UiTouchViewer& t, const UiImageViewer& v, float x, float y) noexcept {
    for (u32 i = 0; t.bar.target > .5f && i < ui_image_viewer_button_count; ++i)
        if (ui_rect_contains(ui_image_viewer_button(v, i), x, y)) return static_cast<i32>(i);
    return -1;
}

// A release that goes past `fraction` of `extent` or flings that way faster than the threshold.
bool past(float offset, float velocity, float extent, float fraction) noexcept {
    return (offset < 0 ? -offset : offset) > extent * fraction ||
           (offset < 0 ? velocity < -kUiTouchViewerFlingVelocity : offset > 0 && velocity > kUiTouchViewerFlingVelocity);
}

// Whether an item lies on the side a picture shifted by x pages to: the next one left of rest, the previous one right.
bool neighbour(const UiImageViewer& v, float x) noexcept {
    return x < 0 ? v.item + 1u < v.item_count : x > 0 && v.item > 0;
}

void spring_back(UiTouchViewer* t, float vx, float vy, u64 now_us) noexcept {
    t->drag = UiGestureAxis::none;
    t->panning = false;
    settle(&t->x, kUiSpringSpatial, 0, vx, .5f, now_us);
    settle(&t->y, kUiSpringSpatial, 0, vy, .5f, now_us);
}

} // namespace

void touch_viewer_open(UiTouchViewer* t, u64 now_us) noexcept {
    *t = {};
    ui_spring_set(&t->bar, 1, 0, now_us);
    t->bar.target = 1;
}

UiTouchViewerAction touch_viewer_gesture(UiTouchViewer* t, UiImageViewer* v, const UiGestureEvent& e,
                                         u64 now_us) noexcept {
    UiTouchViewerAction action{};
    // An open menu takes every gesture; only a tap does something (below).
    if (t->closing || t->backing || !v->active || (v->menu && e.kind != UiGestureKind::tap)) return action;
    const float width = ui_rect_width(v->viewport), height = ui_rect_height(v->viewport);
    switch (e.kind) {
    case UiGestureKind::tap: {
        if (v->menu) {
            for (u32 row = 0; row < ui_image_viewer_menu_count; ++row)
                if (e.count == 1 && ui_rect_contains(ui_image_viewer_menu_row(*v, row), e.x, e.y))
                    action = {UiTouchViewerActionKind::menu, static_cast<i32>(row), e.x, e.y};
            ui_image_viewer_set_menu(v, v->menu_rows, false);
            break;
        }
        const i32 button = button_at(*t, *v, e.x, e.y);
        if (button == ui_image_viewer_more) {
            if (e.count == 1) ui_image_viewer_set_menu(v, v->menu_rows, true);
        } else if (button >= 0) {
            if (e.count == 1) action = {UiTouchViewerActionKind::button, button, e.x, e.y};
        } else if (v->video && ui_rect_contains(v->display, e.x, e.y)) {
            action = {UiTouchViewerActionKind::click, 0, e.x, e.y};
        } else if (t->bar.target <= .5f || !ui_rect_contains(ui_image_viewer_strip(*v), e.x, e.y)) {
            // The first tap toggled the bar: a double tap zooms and leaves the bar as it was. A shown strip takes its
            // taps.
            toggle_bar(t, now_us);
            if (e.count == 2) ui_image_viewer_toggle_zoom(v, {e.x, e.y});
        }
        break;
    }
    case UiGestureKind::pinch_start:
    case UiGestureKind::pinch:
        if (v->video) break;
        if (t->drag != UiGestureAxis::none) spring_back(t, 0, 0, now_us);
        ui_image_viewer_zoom(v, e.scale, {e.x, e.y});
        ui_image_viewer_pan(v, {e.dx, e.dy});
        break;
    case UiGestureKind::pan_start:
        if (!v->video && !ui_image_viewer_fitted(*v)) {
            t->panning = true;
            ui_image_viewer_pan(v, {e.dx, e.dy});
            break;
        }
        t->drag = e.axis;
        [[fallthrough]];
    case UiGestureKind::pan:
        if (t->panning) {
            ui_image_viewer_pan(v, {e.dx, e.dy});
        } else if (t->drag == UiGestureAxis::vertical) {
            ui_spring_set(&t->y, t->y.value + e.dy, 0, now_us);
        } else if (t->drag == UiGestureAxis::horizontal) {
            // Toward no neighbour (past the first or the last item) the picture follows a third of the way.
            const float x = t->x.value + e.dx;
            ui_spring_set(&t->x, t->x.value + (neighbour(*v, x) ? e.dx : e.dx / 3), 0, now_us);
        }
        break;
    case UiGestureKind::pan_end:
        if (t->drag == UiGestureAxis::vertical && past(t->y.value, e.vy, height, kUiTouchViewerDismissFraction)) {
            // The picture stays where the finger left it while the viewer closes from there.
            t->drag = UiGestureAxis::none;
            t->closing = true;
            action.kind = UiTouchViewerActionKind::close;
        } else if (t->drag == UiGestureAxis::horizontal && neighbour(*v, t->x.value) &&
                   past(t->x.value, e.vx, width, kUiTouchViewerPageFraction)) {
            t->drag = UiGestureAxis::none;
            action = {UiTouchViewerActionKind::page, t->x.value < 0 ? 1 : -1, e.x, e.y};
        } else {
            spring_back(t, t->drag == UiGestureAxis::horizontal ? e.vx : 0,
                        t->drag == UiGestureAxis::vertical ? e.vy : 0, now_us);
        }
        t->panning = false;
        break;
    case UiGestureKind::release:
    case UiGestureKind::cancel:
        spring_back(t, 0, 0, now_us);
        break;
    default: break;
    }
    return action;
}

void touch_viewer_paged(UiTouchViewer* t, const UiImageViewer& v, i32 direction, u64 now_us) noexcept {
    // The neighbour starts a screen's width away on the side the finger came from, where the finger left it.
    ui_spring_set(&t->x, t->x.value + static_cast<float>(direction) * ui_rect_width(v.viewport), t->x.velocity,
                  now_us);
    settle(&t->x, kUiSpringSpatial, 0, t->x.velocity, .5f, now_us);
}

bool touch_viewer_step(UiTouchViewer* t, UiImageViewer* v, u64 now_us) noexcept {
    const bool bar = ui_spring_step(&t->bar, now_us);
    const bool x = t->drag == UiGestureAxis::none && ui_spring_step(&t->x, now_us);
    const bool y = t->drag == UiGestureAxis::none && !t->closing && ui_spring_step(&t->y, now_us);
    const float distance = t->y.value < 0 ? -t->y.value : t->y.value, half = ui_rect_height(v->viewport) * .5f;
    ui_image_viewer_set_touch_pose(v, {t->x.value, t->y.value}, half > 0 ? 1 - minimum(1.f, distance / half) : 1,
                                   t->bar.value);
    return bar || x || y;
}

void touch_viewer_back_progress(UiTouchViewer* t, const UiImageViewer& v, float progress, u64 now_us) noexcept {
    if (t->closing) return;
    t->backing = true;
    t->drag = UiGestureAxis::none;
    t->panning = false;
    const float held = maximum(0.f, minimum(1.f, progress)) * ui_rect_height(v.viewport) * kUiTouchViewerDismissFraction;
    ui_spring_set(&t->y, held, 0, now_us);
}

void touch_viewer_back_cancel(UiTouchViewer* t, u64 now_us) noexcept {
    t->backing = false;
    if (!t->closing) spring_back(t, 0, 0, now_us);
}

void touch_viewer_back(UiTouchViewer* t) noexcept {
    t->drag = UiGestureAxis::none;
    t->panning = false;
    t->closing = true;
}

} // namespace maicord
