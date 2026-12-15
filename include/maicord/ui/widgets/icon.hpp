#pragma once
#include "maicord/ui/core/paint.hpp"
namespace maicord {
enum class UiIcon : u8 {
#define MAICORD_ICON(name, source) name,
#include "maicord/ui/widgets/icon_ids.inc"
// The touch shell's own icons follow (in its pack only: src/ui/widgets/icon_pack.cpp).
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/widgets/icon_ids_touch.inc"
#endif
#undef MAICORD_ICON
    count,
};
static_assert(static_cast<u32>(UiIcon::count) < 255);

// Paint-quad encoding resolved by the renderer's icon atlas. The quad carries
// the nominal DIP box; the renderer snaps it to whole pixels and writes the
// atlas origin into reserved_x/y and the pixel scale into radius. The border's
// alpha turns the icon about its centre by that many radians (clockwise; zero
// for the ordinary pixel-snapped icon, which the shader reads 1:1).
inline constexpr float kPaintIconMode = -9.0f;
inline constexpr float kUiQuarterTurn = 1.5707963f;
struct UiIconQuadData {
    u32 icon;
    bool solid;
    float weight;
};
constexpr bool ui_icon_quad(const PaintQuad& quad) noexcept { return quad.border_width == kPaintIconMode; }
constexpr UiIconQuadData ui_icon_quad_data(const PaintQuad& quad) noexcept {
    return {static_cast<u32>(quad.border.red), quad.border.green != 0, quad.border.blue};
}

enum class UiIconRole : u8 { normal, muted, accent, danger, success, warning, on_accent, count };
struct UiIconStyle {
    Color ink;
    Color fill;   // Alpha zero draws the outline only; otherwise a solid underlay.
    float weight; // Stroke multiplier; zero selects the theme icon weight.
};
// Lucide-derived and original icons compiled into the MIPK pack.
bool ui_icon_paint(PaintStream* paint, UiIcon icon, const UiRect& bounds, const Color& color) noexcept;
bool ui_icon_paint_styled(PaintStream* paint, UiIcon icon, const UiRect& bounds, const UiIconStyle& style) noexcept;
// The outline icon turned about its centre by `radians` (clockwise): a transition's in-between frames (the
// category chevron); settled states paint the matching icon unturned.
bool ui_icon_paint_turned(PaintStream* paint, UiIcon icon, const UiRect& bounds, const Color& color,
                          float radians) noexcept;
Color ui_icon_role_color(const Theme& theme, UiIconRole role) noexcept;
// The glyph of a Discord channel type; the text channel's for any other type.
UiIcon ui_channel_icon(u8 type) noexcept;
float ui_icon_theme_weight(const Theme& theme) noexcept;
// Largest standard extent (16, 20 or 24 DIP) that fits a control slot.
float ui_icon_button_extent(float slot) noexcept;
// Optical stroke in pixels, quantized to quarter pixels: 1.5 DIP up to 20 DIP,
// 2 DIP at 24 DIP, growing slowly for larger artwork.
float ui_icon_stroke_pixels(float extent_dip, float pixel_scale, float weight) noexcept;
} // namespace maicord
