#include "maicord/ui/account/login_presentation.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/widgets/icon.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {

float pixel_truncated(float value) noexcept { return static_cast<float>(static_cast<i32>(value)); }

bool push_rounded_truncated(PaintStream* stream, const UiRect& rectangle, const Color& color) noexcept {
    return paint_stream_push_rounded(stream, pixel_truncated(rectangle.left),
                                     pixel_truncated(rectangle.top), pixel_truncated(rectangle.right),
                                     pixel_truncated(rectangle.bottom), color, 4.0f);
}

bool push_border_truncated(PaintStream* stream, const Theme& theme, const UiRect& rectangle,
                           const Color& fill, const Color& border, float radius,
                           float border_width) noexcept {
    return ui_background_paint_surface(stream,
                                       {pixel_truncated(rectangle.left), pixel_truncated(rectangle.top),
                                        pixel_truncated(rectangle.right),
                                        pixel_truncated(rectangle.bottom)},
                                       theme, fill, border, radius, border_width, .72f,
                                       UiBackgroundSurfaceMode::gradient);
}

// Text fields paint like the client's other edit fields: a palette border
// at rest, the semantic focus ring when focused.
bool push_field_truncated(PaintStream* stream, const Theme& theme, const UiRect& rectangle,
                          bool focused) noexcept {
    return ui_background_paint_surface(stream,
                                       {pixel_truncated(rectangle.left), pixel_truncated(rectangle.top),
                                        pixel_truncated(rectangle.right), pixel_truncated(rectangle.bottom)},
                                       theme, theme.base_lowest,
                                       focused ? theme.tokens.border.focus : theme.tokens.border.strong,
                                       theme.scale.radius_sm, 1.0f,
                                       1.0f, UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                       focused ? UiBackgroundBorderTone::semantic : UiBackgroundBorderTone::palette);
}

UiRect inside_field(const UiRect& field, const UiRect& r) noexcept {
    return {maximum(field.left + 2.0f, r.left), maximum(field.top + 2.0f, r.top),
            minimum(field.right - 2.0f, r.right), minimum(field.bottom - 2.0f, r.bottom)};
}

#if defined(MAICORD_TOUCH_SHELL)
// A phone's list of methods: a card of table rows (touch_table.hpp), a divider over each row but the first from the
// label's start, and at each row's end the touch radio, the chosen method's filled. A new choice crossfades its radio in
// while the one it left fades out (ui_touch_radio_paint), as the settings pages' option rows do.
bool push_method_list(PaintStream* stream, const LoginScene& scene, const Theme& theme) noexcept {
    const UiRect list = login_scene_rectangle(scene, LoginElement::auxiliary);
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    if (!paint_stream_push_rounded(stream, list, colors.card, kUiTouchCardRadius)) return false;
    UiSettingsTokens tokens; // the radio's colours
    ui_settings_fill_tokens(theme, &tokens);
    bool first = true;
    for (const LoginMfaPresentationMethod& method : kLoginMfaPresentationMethods) {
        const UiRect row = login_scene_rectangle(scene, method.element);
        if ((scene.mfa_capabilities & method.capability) == 0 || !ui_rect_has_area(row)) continue;
        const float chosen = method.capability == scene.mfa_choice        ? scene.mfa_choice_motion
                             : method.capability == scene.mfa_choice_from ? 1.0f - scene.mfa_choice_motion
                                                                          : 0.0f;
        const float inset = ui_touch_row_inset(ui_rect_height(row), kUiTouchRadio), middle = (row.top + row.bottom) * .5f;
        const UiRect radio{row.right - inset - kUiTouchRadio, middle - kUiTouchRadio * .5f, row.right - inset,
                           middle + kUiTouchRadio * .5f};
        if ((!first && !paint_stream_push(stream, row.left + kUiTouchCardMargin, row.top, row.right,
                                          row.top + kUiTouchRowDivider, colors.divider)) ||
            !ui_touch_radio_paint(stream, tokens, radio, chosen) ||
            (scene.focus_visible && scene.focus == method.control &&
             !paint_stream_push_rounded_border(stream, row, {}, theme.tokens.border.focus, kUiTouchCardRadius, 2.0f)))
            return false;
        first = false;
    }
    return true;
}
#endif

} // namespace

bool login_presentation_build(const LoginScene& scene, const LoginPresentationInput& input,
                              const Theme& theme, float viewport_width, float viewport_height, u32 dpi,
                              PaintStream* stream) noexcept {
    if (dpi == 0 || !ui_extent_valid(viewport_width) || !ui_extent_valid(viewport_height) ||
        viewport_width <= 0.0f || viewport_height <= 0.0f || scene.widgets.count == 0)
        return false;

    if (!paint_stream_reset(stream, viewport_width, viewport_height)) return false;
    if (!paint_stream_push(stream, 0, 0, viewport_width, viewport_height, theme.base_lowest)) return false;
    if (ui_background_active(theme)) {
        stream->quads[0].border_width = -3;
        if (!paint_stream_push(stream, 0, 0, viewport_width, viewport_height,
                               ui_background_canvas_color(theme, theme.base_lowest)))
            return false;
    }
    if (scene.restoring_session) return true;
    const UiRect card = login_scene_rectangle(scene, LoginElement::card);
    const UiRect login_field = login_scene_rectangle(scene, LoginElement::login_field);
    const UiRect password_field = login_scene_rectangle(scene, LoginElement::password_field);
    const UiRect submit = login_scene_rectangle(scene, LoginElement::submit);
    const UiRect qr = login_scene_rectangle(scene, LoginElement::qr);
#if defined(MAICORD_TOUCH_SHELL)
    // The form scrolls under the edge of its card's content: what it paints after the card is cut there (the field
    // borders lie inside the form; the 2 DIP at each side keep a pixel-snapped border whole).
    const UiRect form_clip = login_scene_content_rectangle(scene, LoginElement::card);
#endif
    if (!push_border_truncated(stream, theme, card, theme.surface, {}, scene.full_viewport ? 0.0f : 8.0f,
                               0) ||
#if defined(MAICORD_TOUCH_SHELL)
        !paint_stream_push_clip(stream, form_clip.left - 2.0f, form_clip.top, form_clip.right + 2.0f,
                                form_clip.bottom) ||
#endif
        (!scene.phone_mode && !scene.browser_mode && login_scene_mfa_screen(scene) == LoginMfaScreen::none &&
         !push_field_truncated(stream, theme, login_field,
                               scene.focus_visible && scene.focus == LoginControl::login)) ||
        (!scene.credential_fields_hidden &&
         !push_field_truncated(stream, theme, password_field,
                               scene.focus_visible && scene.focus == LoginControl::password))) {
        return false;
    }

    const UiRect reveal = login_password_reveal_rectangle(scene);
    if (ui_rect_has_area(reveal)) {
        const float extent = ui_icon_button_extent(ui_rect_height(reveal));
        const float x = pixel_truncated((reveal.left + reveal.right - extent) * 0.5f);
        const float y = pixel_truncated((reveal.top + reveal.bottom - extent) * 0.5f);
        if (!ui_icon_paint(stream, scene.password_revealed ? UiIcon::eye_off : UiIcon::eye,
                           {x, y, x + extent, y + extent}, theme.text_secondary))
            return false;
    }

    if (scene.phone_mode) {
        for (u32 i = 0; i < kLoginPhoneCodeDigits; ++i) {
            const auto cell = login_phone_cell_rectangle(password_field, i);
            const bool focused = scene.focus_visible && scene.focus == LoginControl::phone_code &&
                                 input.edit_caret.left >= cell.left && input.edit_caret.left <= cell.right;
            if (!push_field_truncated(stream, theme, cell, focused)) return false;
        }
        if (scene.focus_visible && scene.focus == LoginControl::phone_resend &&
            !push_border_truncated(stream, theme, login_scene_rectangle(scene, LoginElement::mfa_sms),
                                   theme.base_low, theme.tokens.border.focus, 4.0f, 1.0f))
            return false;
    }

    if (input.edit_active) {
        const UiRect field = scene.focus == LoginControl::login ? login_field : password_field;
        for (u32 index = 0; index < input.edit_composition.count; ++index) {
            const LoginCompositionGeometry& decoration = input.edit_composition[index];
            if ((decoration.span.color_flags & text_composition_color_background) == 0) continue;
            const UiRect clipped = inside_field(field, decoration.rectangle);
            if (ui_rect_has_area(clipped) &&
                !paint_stream_push(stream, pixel_truncated(clipped.left), pixel_truncated(clipped.top),
                                   pixel_truncated(clipped.right + 0.999f),
                                   pixel_truncated(clipped.bottom + 0.999f),
                                   color_from_rgb24(decoration.span.background_rgb)))
                return false;
        }
        Color selection_color = theme.accent;
        selection_color.alpha = 0.35f;
        for (u32 index = 0; index < input.edit_selections.count; ++index) {
            const UiRect& selection = input.edit_selections[index];
            const UiRect clipped = inside_field(field, selection);
            if (ui_rect_has_area(clipped)) {
                if (!paint_stream_push(stream, pixel_truncated(clipped.left), pixel_truncated(clipped.top),
                                       pixel_truncated(clipped.right + 0.999f),
                                       pixel_truncated(clipped.bottom + 0.999f), selection_color))
                    return false;
            }
        }
        for (u32 index = 0; index < input.edit_composition.count; ++index) {
            const LoginCompositionGeometry& decoration = input.edit_composition[index];
            const UiRect clipped = inside_field(field, decoration.rectangle);
            if (ui_rect_has_area(clipped) &&
                !text_composition_paint_line(stream, clipped, decoration.span, theme.accent))
                return false;
        }
        if (input.caret_visible) {
            const float left =
                minimum(maximum(input.edit_caret.left, field.left + 2.0f), field.right - 3.0f);
            const float top = maximum(field.top + 4.0f, input.edit_caret.top);
            const float bottom = minimum(field.bottom - 4.0f, input.edit_caret.bottom);
            if (bottom > top && !paint_stream_push(stream, pixel_truncated(left), pixel_truncated(top),
                                                   pixel_truncated(left) + 1.0f,
                                                   pixel_truncated(bottom + 0.999f), theme.text_primary))
                return false;
        }
    }

    // A phone's method screen has no toggles (its SMS button sends the code again, drawn as a link); its list has a
    // radio row per method.
    const LoginMfaScreen mfa_screen = login_scene_mfa_screen(scene);
#if defined(MAICORD_TOUCH_SHELL)
    if (mfa_screen == LoginMfaScreen::list && !push_method_list(stream, scene, theme)) return false;
#endif
    for (u32 index = 0; index < kLoginMfaPresentationMethodCount && mfa_screen == LoginMfaScreen::none; ++index) {
        const LoginMfaPresentationMethod& method = kLoginMfaPresentationMethods[index];
        const UiRect box = login_scene_rectangle(scene, method.element);
        if ((scene.mfa_capabilities & method.capability) == 0 || !ui_rect_has_area(box)) continue;
        const bool selected = scene.selected_mfa_capability == method.capability;
        const bool focused = scene.focus_visible && scene.focus == method.control;
        if (!push_border_truncated(stream, theme, box, selected ? theme.interactive : theme.base_lowest,
                                   focused || selected ? theme.tokens.emphasis.outline : theme.interactive, 4.0f, 1.0f))
            return false;
    }
    if ((scene.back_only || scene.phone_mode || scene.reset_mode || scene.recovery_mode) &&
        scene.focus_visible && scene.focus == LoginControl::back &&
        !push_border_truncated(stream, theme, login_scene_rectangle(scene, LoginElement::forgot_password),
                               theme.base_low, theme.tokens.border.focus, 4.0f, 1.0f))
        return false;
    if (scene.browser_available && scene.focus_visible && scene.focus == LoginControl::browser_sign_in &&
        !push_border_truncated(stream, theme, login_scene_rectangle(scene, LoginElement::browser_sign_in),
                               theme.base_low, theme.tokens.border.focus, 4.0f, 1.0f))
        return false;
    if (ui_rect_has_area(submit) &&
        !push_rounded_truncated(stream, submit,
                                scene.submit_disabled ? theme.interactive : theme.tokens.emphasis.fill))
        return false;

#if defined(MAICORD_TOUCH_SHELL)
    if (!paint_stream_pop_clip(stream)) return false;
#endif
    if (!scene.qr_visible) return true;
    if (!push_rounded_truncated(stream, qr, theme.text_primary)) return false;
    if (!input.qr_code) {
        // Keep the QR surface white while a first or replacement challenge is
        // pending: a dark placeholder reads as disabled and flashes between
        // automatic refreshes.
        return true;
    }

    // As the official client: the white surface's 8 DIP padding is the quiet
    // zone and the symbol fills the rest, in whole device pixels per module.
    return qr_code_paint(stream, qr, qr_code_modules(*input.qr_code), static_cast<float>(dpi) / 96.0f, 8.0f,
                         theme.base_lowest);
}

} // namespace maicord
