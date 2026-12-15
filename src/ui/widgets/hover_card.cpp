#include "maicord/ui/widgets/hover_card.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"

namespace maicord {
namespace {
UiMotionScope scope(const UiHoverCard& card, const UiHoverCardMotion& motion) noexcept {
    return {motion.owner, card.entrance_generation};
}
} // namespace

bool ui_hover_card_initialize(UiHoverCard& card, const Utf8View& name) noexcept {
    return card.owner.manager == &card.widgets ||
           ui_widget_manager_initialize_fill_root(&card.widgets, {card.widget_storage, 1}, {card.layout_storage, 1},
                                                  name, ui_layout_node_visible | ui_layout_node_allow_overlap,
                                                  &card.owner);
}

void ui_hover_card_close(UiHoverCard* card) noexcept {
    if (!card->active) return;
    card->active = card->hovered = card->pressed = false;
    card->identity = 0;
    ++card->entrance_generation;
    ++card->revision;
}

void ui_hover_card_restart(UiHoverCard* card, const UiHoverCardMotion& motion, u64 now_ms,
                           bool reduced_motion) noexcept {
    card->hovered = card->pressed = false;
    ++card->entrance_generation;
    ui_motion_transition_reset(&card->entrance, scope(*card, motion), reduced_motion ? 1.f : 0.f);
    ui_motion_transition_tick(&card->entrance, scope(*card, motion), 1, now_ms, motion.style, reduced_motion);
}

void ui_hover_card_publish(UiHoverCard* card, u64 content_hash) noexcept {
    if (!card->active || content_hash != card->content_hash) {
        card->content_hash = content_hash;
        ++card->revision;
    }
    card->active = true;
}

bool ui_hover_card_advance(UiHoverCard* card, const UiHoverCardMotion& motion, u64 now_ms,
                           bool reduced_motion) noexcept {
    if (!card->active || (!card->entrance.active && card->entrance.value >= 1)) return false;
    if (!ui_motion_transition_tick(&card->entrance, scope(*card, motion), 1, now_ms, motion.style, reduced_motion))
        return false;
    card->progress = card->entrance.value;
    return true;
}

u64 ui_hover_card_next_wake(const UiHoverCard& card, const UiHoverCardMotion& motion,
                            bool reduced_motion) noexcept {
    return card.active
               ? ui_motion_transition_next_wake(card.entrance, scope(card, motion), reduced_motion)
               : 0;
}

bool ui_hover_card_contains(const UiHoverCard& card, float x, float y) noexcept {
    return card.active && (ui_rect_contains(card.settled, x, y) || ui_rect_contains(card.panel, x, y));
}

bool ui_hover_card_set_hovered(UiHoverCard* card, bool hovered) noexcept {
    if (hovered == card->hovered) return false;
    card->hovered = hovered;
    ++card->revision;
    return true;
}

bool ui_hover_card_set_pressed(UiHoverCard* card, bool pressed) noexcept {
    if (card->pressed == pressed) return false;
    card->pressed = pressed;
    ++card->revision;
    return true;
}

bool ui_hover_card_paint_surface(PaintStream* paint, const UiHoverCard& card, const Theme& theme,
                                 float radius) noexcept {
    const float a = clamp_unit(card.progress);
    const Color fill = ui_theme_color_alpha(theme.tokens.background.floating, a);
    const Color border = ui_theme_color_alpha(theme.tokens.border.subtle, a);
    return ui_surface_paint(paint, card.panel, theme, UiElevation::popover, radius, &fill, &border);
}

Color ui_hover_card_button_color(const UiHoverCard& card, const Theme& theme) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch sheets' primary button takes the theme's accent (the gradient's on a gradient theme).
    Color button = theme.tokens.emphasis.fill;
#else
    Color button = theme.tokens.accent.brand;
#endif
    const float shade = card.pressed && card.hovered ? .8f : card.hovered ? .9f : 1.f;
    button.red *= shade;
    button.green *= shade;
    button.blue *= shade;
    return button;
}

} // namespace maicord
