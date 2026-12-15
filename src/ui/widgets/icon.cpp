#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/theme/styles.hpp"
namespace maicord {
namespace {
bool push_icon_quad(PaintStream* paint, UiIcon icon, const UiRect& box, const Color& color, bool solid,
                    float weight, float radians = 0) noexcept {
    const u32 before = paint->count;
    if (!paint_stream_push(paint, box, color)) return false;
    if (paint->count != before) {
        auto& quad = paint->quads[before];
        quad.border = {static_cast<float>(static_cast<u32>(icon)), solid ? 1.f : 0.f, weight, radians};
        quad.radius = 0;
        quad.border_width = kPaintIconMode;
        quad.reserved_x = -1;
        quad.reserved_y = -1;
    }
    return true;
}
} // namespace

bool ui_icon_paint_styled(PaintStream* paint, UiIcon icon, const UiRect& bounds, const UiIconStyle& style) noexcept {
    if (!paint || icon >= UiIcon::count || !ui_rect_has_area(bounds) || !(style.weight >= 0 && style.weight <= 4))
        return false;
    const UiRect box = ui_rect_centered_square(bounds);
    return (style.fill.alpha <= 0 || push_icon_quad(paint, icon, box, style.fill, true, style.weight)) &&
           push_icon_quad(paint, icon, box, style.ink, false, style.weight);
}

bool ui_icon_paint_turned(PaintStream* paint, UiIcon icon, const UiRect& bounds, const Color& color,
                          float radians) noexcept {
    if (!paint || icon >= UiIcon::count || !ui_rect_has_area(bounds) || !(radians == radians)) return false;
    return push_icon_quad(paint, icon, ui_rect_centered_square(bounds), color, false, 0, radians);
}

// A plain icon is its ink quad alone: the styled path with no fill and weight 0 adds only checks.
bool ui_icon_paint(PaintStream* paint, UiIcon icon, const UiRect& bounds, const Color& color) noexcept {
    return ui_icon_paint_turned(paint, icon, bounds, color, 0);
}

UiIcon ui_channel_icon(u8 type) noexcept {
    switch (type) {
    case 2: return UiIcon::speaker;
    case 3: return UiIcon::members;
    case 5: return UiIcon::megaphone;
    case 10:
    case 11:
    case 12: return UiIcon::thread;
    case 13: return UiIcon::podcast;
    case 15: return UiIcon::message_text;
    case 16: return UiIcon::image;
    default: return UiIcon::channel;
    }
}

Color ui_icon_role_color(const Theme& theme, UiIconRole role) noexcept {
    const u32 index = static_cast<u32>(role);
    if (index >= static_cast<u32>(UiIconRole::count)) return theme.text_primary;
    if (theme.styles && theme.styles->icons.colors[index])
        return color_from_rgba(theme.styles->icons.colors[index]);
    switch (role) {
    case UiIconRole::muted: return theme.text_secondary;
    case UiIconRole::accent: return theme.tokens.emphasis.outline;
    case UiIconRole::danger: return ui_foreground_color(theme, theme.notification);
    case UiIconRole::success: return ui_foreground_color(theme, theme.tokens.accent.success);
    case UiIconRole::warning: return ui_foreground_color(theme, theme.tokens.accent.warning);
    case UiIconRole::on_accent: return ui_surface_foreground(theme, theme.tokens.emphasis.fill);
    default: return theme.text_primary;
    }
}

float ui_icon_theme_weight(const Theme& theme) noexcept {
    const float weight = theme.styles ? theme.styles->icons.weight : 1.f;
    return weight >= .5f && weight <= 2.f ? weight : 1.f;
}

float ui_icon_button_extent(float slot) noexcept { return slot >= 32 ? 24.f : slot >= 26 ? 20.f : 16.f; }

float ui_icon_stroke_pixels(float extent_dip, float pixel_scale, float weight) noexcept {
    const float dip = extent_dip <= 20 ? 1.5f
                      : extent_dip <= 24 ? 1.5f + (extent_dip - 20) * .125f
                                         : minimum(3.f, 2.f + (extent_dip - 24) * .05f);
    const float pixels = dip * pixel_scale * (weight > 0 ? weight : 1.f);
    return maximum(1.f, static_cast<float>(static_cast<i32>(pixels * 4 + .5f)) * .25f);
}
} // namespace maicord
