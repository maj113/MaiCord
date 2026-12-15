#include "maicord/ui/account/login_scene.hpp"
#include "maicord/core/intrinsics.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/ui/core/widget_builder.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {

constexpr u32 login_element_id(LoginElement element) noexcept { return static_cast<u32>(element) + 1; }

// Every control is focusable: none clears the focus.
bool focusable(LoginControl control) noexcept { return control <= LoginControl::mfa_other; }

// A phone's multi-factor step of the sign-in: one method at a time, a link to the list of the others (mfa_list) in
// place of the desktop's row of method toggles. The reset's multi-factor step keeps the row.
bool phone_mfa_step(const LoginScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return scene.touch && scene.mfa_capabilities != 0 && !scene.reset_mode && !scene.back_only && !scene.phone_mode &&
           !scene.recovery_mode && !scene.browser_mode;
#else
    (void)scene;
    return false;
#endif
}
bool phone_mfa_list(const LoginScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return phone_mfa_step(scene) && scene.mfa_list;
#else
    (void)scene;
    return false;
#endif
}
u8 other_methods(const LoginScene& scene) noexcept {
    return static_cast<u8>(scene.mfa_capabilities & ~scene.selected_mfa_capability);
}

// The controls of the MFA methods and their capability bits share one order.
static_assert(login_mfa_capability_totp == 1 && login_mfa_capability_sms == 2 &&
              login_mfa_capability_backup == 4 && login_mfa_capability_webauthn == 8);
u8 capability_for_control(LoginControl control) noexcept {
    return control >= LoginControl::mfa_totp && control <= LoginControl::mfa_webauthn
               ? static_cast<u8>(1u << (static_cast<u32>(control) - static_cast<u32>(LoginControl::mfa_totp)))
               : static_cast<u8>(login_mfa_capability_none);
}

// By LoginControl: its widget (Forgot and Back, the password and phone code, SMS and Resend share one).
constexpr LoginElement kControlElements[]{
    LoginElement::count,           LoginElement::login_field,   LoginElement::password_field,
    LoginElement::submit,          LoginElement::forgot_password, LoginElement::qr,
    LoginElement::mfa_totp,        LoginElement::mfa_sms,       LoginElement::mfa_backup,
    LoginElement::mfa_webauthn,    LoginElement::forgot_password, LoginElement::password_field,
    LoginElement::mfa_sms,         LoginElement::browser_sign_in, LoginElement::forgot_password};
LoginElement element_for_control(LoginControl control) noexcept {
    return static_cast<u32>(control) < sizeof(kControlElements) / sizeof(kControlElements[0])
               ? kControlElements[static_cast<u32>(control)]
               : LoginElement::count;
}

// By LoginElement (the elements that are not controls mean none).
constexpr LoginControl kElementControls[static_cast<u32>(LoginElement::count)]{
    LoginControl::none,  LoginControl::none,     LoginControl::none,         LoginControl::none,
    LoginControl::none,  LoginControl::none,     LoginControl::none,         LoginControl::login,
    LoginControl::none,  LoginControl::password, LoginControl::none,         LoginControl::forgot_password,
    LoginControl::mfa_totp, LoginControl::mfa_sms, LoginControl::mfa_backup, LoginControl::mfa_webauthn,
    LoginControl::submit, LoginControl::none,    LoginControl::none,         LoginControl::none,
    LoginControl::none,  LoginControl::qr,       LoginControl::none,         LoginControl::none,
    LoginControl::browser_sign_in};
LoginControl control_for_element(LoginElement element) noexcept {
    return element < LoginElement::count ? kElementControls[static_cast<u32>(element)] : LoginControl::none;
}

// Forgot/Back share one widget, as do the password/phone-code and
// SMS/resend pairs: the control a widget means in the current mode.
LoginControl semantic_control(const LoginScene& scene, LoginControl control) noexcept {
    if (control == LoginControl::forgot_password && phone_mfa_step(scene)) return LoginControl::mfa_other;
    if (control == LoginControl::forgot_password &&
        (scene.back_only || scene.phone_mode || scene.recovery_mode || scene.reset_mode))
        return LoginControl::back;
    if (scene.phone_mode && control == LoginControl::password) return LoginControl::phone_code;
    if (scene.phone_mode && control == LoginControl::mfa_sms) return LoginControl::phone_resend;
    return control;
}

constexpr char kElementNames[] =
    "Login\0Card\0ContentRow\0Form\0Heading\0Subtitle\0LoginLabel\0LoginField\0PasswordLabel\0PasswordField\0"
    "Auxiliary\0ForgotPassword\0MfaTotp\0MfaSms\0MfaBackup\0MfaWebAuthn\0Submit\0Status\0StatusMessage\0"
    "StatusAccount\0QrColumn\0QrCode\0QrTitle\0QrSubtitle\0BrowserSignIn\0";
static_assert(name_list_count(kElementNames) == static_cast<u32>(LoginElement::count));
Utf8View element_name(LoginElement element) noexcept {
    return name_list_at(kElementNames, static_cast<u32>(element));
}

// UiWidgetBuilder stops at its first error, so these report nothing: a failed add leaves
// its element handle invalid and build_login_widgets checks widgets.ok() once.
void add_widget(LoginScene* scene, UiWidgetBuilder& widgets, LoginElement element, UiWidgetHandle parent,
                UiWidgetKind kind, u16 widget_flags, const UiLayoutStyle& style) noexcept {
    const UiWidgetResult result = widgets.widget(parent, {login_element_id(element), element_name(element)}, kind,
                                                 widget_flags, style);
    if (result.ok()) scene->elements[static_cast<u32>(element)] = result.handle;
}

#if defined(MAICORD_TOUCH_SHELL)
// The device's font size over the default, never below it: a text row grows with its text, a wrapped one by its
// lines too (the same text takes more of them at a larger size).
float text_scale(const LoginScene& scene) noexcept { return maximum(1.0f, scene.text_scale); }
float scaled(const LoginScene& scene, float extent) noexcept { return extent * text_scale(scene); }
float scaled_wrapped(const LoginScene& scene, float extent) noexcept {
    return extent * text_scale(scene) * text_scale(scene);
}
// A phone's fields, buttons and links are at least a finger's target high (touch_table.hpp).
float control_height(const LoginScene& scene, float minimum_height, float padding) noexcept {
    return maximum(scene.touch ? maximum(minimum_height, kUiTouchTarget) : minimum_height,
                   20.0f * text_scale(scene) + padding);
}
float link_height(const LoginScene& scene) noexcept {
    return scene.touch ? maximum(kUiTouchTarget, scaled(scene, 22.0f)) : scaled(scene, 22.0f);
}
bool phone_links(const LoginScene& scene) noexcept { return scene.touch; }
// The space above a row: half of it on a short window.
float row_gap(const LoginScene& scene, float margin) noexcept {
    return scene.compact ? margin * 0.5f : margin;
}
#else
constexpr float scaled(const LoginScene&, float extent) noexcept { return extent; }
constexpr float scaled_wrapped(const LoginScene&, float extent) noexcept { return extent; }
constexpr float control_height(const LoginScene&, float minimum_height, float) noexcept {
    return minimum_height;
}
constexpr float link_height(const LoginScene&) noexcept { return 22.0f; }
constexpr bool phone_links(const LoginScene&) noexcept { return false; }
constexpr float row_gap(const LoginScene&, float margin) noexcept { return margin; }
#endif

UiLayoutStyle text_style(float height, float margin_top, UiLayoutAlignment alignment) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = alignment == UiLayoutAlignment::stretch ? ui_layout_fill() : ui_layout_content();
    style.height = ui_layout_fixed(height);
    style.margin.top = margin_top;
    style.horizontal_alignment = alignment;
    style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_text_content);
    return style;
}

void add_text(LoginScene* scene, UiWidgetBuilder& widgets, LoginElement element, UiWidgetHandle parent, float width,
              float height, float margin_top, UiLayoutAlignment alignment) noexcept {
    const UiWidgetResult result =
        widgets.text(parent, {login_element_id(element), element_name(element)},
                     text_style(height, margin_top, alignment), {width, height});
    if (result.ok()) scene->elements[static_cast<u32>(element)] = result.handle;
}

void add_control(LoginScene* scene, UiWidgetBuilder& widgets, LoginElement element, UiWidgetHandle parent,
                 UiWidgetKind kind, const UiLayoutStyle& style, bool keyboard_focusable = true) noexcept {
    const UiWidgetKey key{login_element_id(element), element_name(element)};
    if (kind != UiWidgetKind::button && kind != UiWidgetKind::text_field) {
        add_widget(scene, widgets, element, parent, kind,
                   static_cast<u16>(ui_widget_enabled | ui_widget_hit_test |
                                    (keyboard_focusable ? ui_widget_focusable : 0)),
                   style);
        return;
    }
    const UiWidgetResult result = kind == UiWidgetKind::button ? widgets.button(parent, key, style, keyboard_focusable)
                                                               : widgets.text_field(parent, key, style, keyboard_focusable);
    if (result.ok()) scene->elements[static_cast<u32>(element)] = result.handle;
}

void add_auxiliary_link(LoginScene* scene, UiWidgetBuilder& widgets, UiWidgetHandle parent,
                        float margin_top) noexcept {
    const UiSize extent{scaled(*scene, 144.0f), link_height(*scene)};
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fixed(extent.width);
    style.height = ui_layout_fixed(extent.height);
    style.margin.top = margin_top;
    style.vertical_alignment = UiLayoutAlignment::center;
    style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_text_content);
    add_control(scene, widgets, LoginElement::forgot_password, parent, UiWidgetKind::button, style);
    UiLayoutNode* node = ui_widget_manager_layout_node(
        &scene->widgets, scene->elements[static_cast<u32>(LoginElement::forgot_password)]);
    if (node) node->spec.intrinsic_size = extent;
}

constexpr const LoginLayoutMetrics& metrics = kDefaultLoginLayoutMetrics;

u8 login_layout_variant(bool full_viewport, bool qr_visible, float width, float height) noexcept {
    const bool intermediate_width = !full_viewport && width < metrics.intermediate_max_width;
    const bool short_viewport = height < metrics.short_viewport_height;
    return static_cast<u8>((full_viewport ? 1u : 0u) | (qr_visible ? 2u : 0u) |
                           (intermediate_width ? 4u : 0u) | (short_viewport ? 8u : 0u));
}

#if defined(MAICORD_TOUCH_SHELL)
UiInsets window_insets(const LoginScene& scene) noexcept { return scene.insets; }
// Whether what the card's spacing follows moved since the last layout, the layout then keeps it: the insets, and the
// width that a wide window centres its form in.
bool spacing_moved(LoginScene* scene, float width) noexcept {
    const bool moved =
        scene->layout_width != width || !bytes_equal(&scene->layout_insets, &scene->insets, sizeof(UiInsets));
    scene->layout_insets = scene->insets;
    return moved;
}
// A card that fills the window keeps its surface under the insets and its content clear of them; a centred card keeps
// clear of them by its margin.
void keep_clear_of_insets(const LoginScene& scene, UiLayoutStyle* card) noexcept {
    UiInsets& spacing = scene.full_viewport ? card->padding : card->margin;
    spacing.left += scene.insets.left;
    spacing.top += scene.insets.top;
    spacing.right += scene.insets.right;
    spacing.bottom += scene.insets.bottom;
}
constexpr float kCompactPadding = 12.0f;
// The window less its insets, as the layout takes it: a window shorter than a card is short (its rows sit closer).
void follow_window(LoginScene* scene, float inner_width, float inner_height) noexcept {
    scene->inner_width = inner_width;
    scene->compact = inner_height < metrics.short_viewport_height;
}
// A short window, or a font size that outgrows the card's rows, gives the card the whole window (as Discord's own
// page has it): the form scrolls in it, and a wide window centres the form at the width of the card's.
bool fills_window(const LoginScene& scene) noexcept { return scene.compact || scene.text_scale > 1.0f; }
void fit_card_spacing(const LoginScene& scene, UiLayoutStyle* card) noexcept {
    if (!scene.full_viewport) return;
    if (scene.inner_width > metrics.full_viewport_max_width) {
        const float form = (scene.qr_visible ? metrics.wide_card_width : metrics.compact_card_width) -
                           metrics.card_padding.left - metrics.card_padding.right;
        card->padding.left = card->padding.right = maximum(card->padding.left, (scene.inner_width - form) * 0.5f);
    }
    if (scene.compact) card->padding.top = card->padding.bottom = kCompactPadding;
}
// The QR column (the code, its title and its subtitle) stays while it fits the height that the card gives its content:
// the window's where the card fills it, else the card's own.
bool keep_qr_column(const LoginScene& scene, float inner_height, bool visible) noexcept {
    const float padding = scene.compact        ? 2.0f * kCompactPadding
                          : fills_window(scene) ? metrics.full_viewport_padding.top + metrics.full_viewport_padding.bottom
                                                : metrics.card_padding.top + metrics.card_padding.bottom;
    const float available = (fills_window(scene) ? inner_height : metrics.card_height) - padding;
    return visible && row_gap(scene, 44.0f) + metrics.qr_extent + row_gap(scene, 14.0f) + scaled(scene, 20.0f) + 6.0f +
                              scaled(scene, 40.0f) <=
                          available;
}
// The layout rebuilds when the font size changes: the rows' heights follow it.
bool same_text_scale(const LoginScene& scene, bool same) noexcept {
    return same && scene.layout_text_scale == scene.text_scale;
}
void fill_window(LoginScene* scene) noexcept {
    scene->full_viewport = scene->full_viewport || fills_window(*scene);
}
void remember_text_scale(LoginScene* scene) noexcept { scene->layout_text_scale = scene->text_scale; }
// The form scrolls where the card fills the window; a scrolling node clips its children.
void make_form_scroll(UiLayoutStyle* form) noexcept {
    form->flags = static_cast<u16>(form->flags | ui_layout_node_scroll_vertical | ui_layout_node_clip_children);
}
void restore_scroll(LoginScene* scene, UiWidgetHandle form) noexcept {
    ui_widget_manager_set_scroll(&scene->widgets, form, UiPoint{0.0f, scene->scroll});
}
float form_overflow(const LoginScene& scene) noexcept {
    const UiLayoutNode* form = login_scene_element(scene, LoginElement::form);
    const UiLayoutNode* last = login_scene_element(scene, LoginElement::status_account);
    return form && last ? maximum(0.0f, last->rectangle.bottom + form->scroll_offset.y - form->content_rectangle.bottom)
                        : 0.0f;
}
// The scroll that shows the focused control (and the label above a field) with a margin, wherever the form is now;
// what is taller than the viewport shows its start. On a phone a field and the submit button bring the status line
// under them too: an error stays in sight above the keyboard.
float reveal_offset(const LoginScene& scene) noexcept {
    const UiLayoutNode* form = login_scene_element(scene, LoginElement::form);
    const LoginElement element = element_for_control(scene.focus);
    if (!form || element == LoginElement::count || element == LoginElement::qr) return scene.scroll;
    const UiLayoutNode* control = login_scene_element(scene, element);
    const LoginElement label = element == LoginElement::login_field      ? LoginElement::login_label
                               : element == LoginElement::password_field ? LoginElement::password_label
                                                                         : element;
    const UiLayoutNode* above = login_scene_element(scene, label);
    if (!control) return scene.scroll;
    if (!above) above = control;
    constexpr float kMargin = 8.0f;
    const UiRect& view = form->content_rectangle;
    const UiLayoutNode* status =
        scene.touch && (element == LoginElement::login_field || element == LoginElement::password_field ||
                        element == LoginElement::submit)
            ? login_scene_element(scene, LoginElement::status_message)
            : nullptr;
    const float first = above->rectangle.top - kMargin,
                last = maximum(control->rectangle.bottom, status ? status->rectangle.bottom : 0.0f) + kMargin;
    const float up = view.top - first, down = last - view.bottom;
    if (last - first > ui_rect_height(view)) return scene.scroll - up;
    return down > 0.0f ? scene.scroll + down : up > 0.0f ? scene.scroll - up : scene.scroll;
}
bool scroll_form(LoginScene* scene, float width, float height, float offset) noexcept {
    UiLayoutNode* form =
        ui_widget_manager_layout_node(&scene->widgets, scene->elements[static_cast<u32>(LoginElement::form)]);
    if (!form) return true;
    scene->scroll = clamp_value(offset, 0.0f, form_overflow(*scene));
    return form->scroll_offset.y == scene->scroll ||
           (ui_widget_manager_set_scroll(&scene->widgets, scene->elements[static_cast<u32>(LoginElement::form)],
                                         UiPoint{0.0f, scene->scroll}) &&
            ui_widget_manager_layout_rectangle(&scene->widgets, {0, 0, width, height}, true).ok());
}
// After a layout: the scroll back within the rows, and the focused control in view where it is new or `reveal`
// (the keyboard moved the insets, the window resized).
bool settle_form(LoginScene* scene, float width, float height, bool reveal) noexcept {
    const bool shown = reveal || scene->revealed != scene->focus;
    scene->revealed = scene->focus;
    return scroll_form(scene, width, height, shown ? reveal_offset(*scene) : scene->scroll);
}
// A page of another kind starts at its top; the rebuilds of the keyboard (another variant) keep the scroll.
void new_screen(LoginScene* scene, u8 variant) noexcept {
    if (scene->layout_variant == variant) scene->scroll = 0.0f;
}
#else
// A desktop window has no insets.
constexpr UiInsets window_insets(const LoginScene&) noexcept { return {}; }
constexpr bool spacing_moved(LoginScene*, float) noexcept { return false; }
constexpr void keep_clear_of_insets(const LoginScene&, UiLayoutStyle*) noexcept {}
constexpr void follow_window(LoginScene*, float, float) noexcept {}
constexpr void fit_card_spacing(const LoginScene&, UiLayoutStyle*) noexcept {}
constexpr bool keep_qr_column(const LoginScene&, float, bool visible) noexcept { return visible; }
constexpr bool same_text_scale(const LoginScene&, bool same) noexcept { return same; }
constexpr void fill_window(LoginScene*) noexcept {}
constexpr void remember_text_scale(LoginScene*) noexcept {}
constexpr void make_form_scroll(UiLayoutStyle*) noexcept {}
constexpr void restore_scroll(LoginScene*, UiWidgetHandle) noexcept {}
constexpr bool settle_form(LoginScene*, float, float, bool) noexcept { return true; }
constexpr void new_screen(LoginScene*, u8) noexcept {}
#endif

void set_card_spacing(const LoginScene& scene, UiLayoutStyle* style) noexcept {
    style->margin = scene.full_viewport ? UiInsets{} : metrics.outer_margin;
    style->padding = scene.full_viewport ? metrics.full_viewport_padding : metrics.card_padding;
    fit_card_spacing(scene, style);
    keep_clear_of_insets(scene, style);
}

bool build_login_widgets(LoginScene* scene, float width, float height) noexcept {
    if (!scene->widgets.storage.data) {
        if ((!scene->storage.arena.base &&
             !ui_fixed_widget_storage_initialize(&scene->storage, kMaximumLoginWidgets)) ||
            !ui_widget_manager_initialize(&scene->widgets, scene->storage.widgets,
                                          scene->storage.layout_nodes))
            return false;
    } else {
        ui_widget_manager_reset(&scene->widgets);
    }
    for (u32 index = 0; index < static_cast<u32>(LoginElement::count); ++index)
        scene->elements[index] = ui_widget_invalid_handle();

    UiWidgetBuilder widgets(scene->widgets);

    UiLayoutStyle root_style = ui_layout_style();
    root_style.width = ui_layout_fill();
    root_style.height = ui_layout_fill();
    root_style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_clip_children);
    add_widget(scene, widgets, LoginElement::root, ui_widget_invalid_handle(), UiWidgetKind::container,
               ui_widget_enabled, root_style);
    const UiWidgetHandle root = scene->elements[static_cast<u32>(LoginElement::root)];

    const UiInsets insets = window_insets(*scene);
    const bool short_viewport = height - insets.top - insets.bottom < metrics.short_viewport_height;
    const bool intermediate_width =
        !scene->full_viewport && width - insets.left - insets.right < metrics.intermediate_max_width;
    UiLayoutStyle card_style = ui_layout_style();
    card_style.flow = UiLayoutFlow::horizontal;
    card_style.width =
        scene->full_viewport || intermediate_width
            ? ui_layout_fill()
            : ui_layout_fixed(scene->qr_visible ? metrics.wide_card_width : metrics.compact_card_width);
    card_style.height =
        scene->full_viewport || short_viewport ? ui_layout_fill() : ui_layout_fixed(metrics.card_height);
    card_style.horizontal_alignment = UiLayoutAlignment::center;
    card_style.vertical_alignment = UiLayoutAlignment::center;
    set_card_spacing(*scene, &card_style);
    card_style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_clip_children);
    add_widget(scene, widgets, LoginElement::card, root, UiWidgetKind::container, ui_widget_enabled, card_style);
    const UiWidgetHandle card = scene->elements[static_cast<u32>(LoginElement::card)];

    UiLayoutStyle row_style = ui_layout_style();
    row_style.flow = UiLayoutFlow::horizontal;
    row_style.width = ui_layout_fill();
    row_style.height = ui_layout_fill();
    row_style.gap = scene->qr_visible ? metrics.qr_gap : 0.0f;
    row_style.horizontal_alignment = UiLayoutAlignment::stretch;
    row_style.vertical_alignment = UiLayoutAlignment::stretch;
    add_widget(scene, widgets, LoginElement::content_row, card, UiWidgetKind::container, ui_widget_enabled,
               row_style);
    const UiWidgetHandle row = scene->elements[static_cast<u32>(LoginElement::content_row)];

    UiLayoutStyle form_style = ui_layout_style();
    form_style.flow = UiLayoutFlow::vertical;
    form_style.width = ui_layout_fill();
    form_style.height = ui_layout_fill();
    form_style.horizontal_alignment = UiLayoutAlignment::stretch;
    form_style.vertical_alignment = UiLayoutAlignment::stretch;
    make_form_scroll(&form_style);
    add_widget(scene, widgets, LoginElement::form, row, UiWidgetKind::container, ui_widget_enabled, form_style);
    restore_scroll(scene, scene->elements[static_cast<u32>(LoginElement::form)]);
    const UiWidgetHandle form = scene->elements[static_cast<u32>(LoginElement::form)];
    // The heading and subtitle span the form and centre their text (login_text_presentation.cpp): a body size larger
    // than the default (a theme's, or the device's font size on Android) keeps them centred. Recovery copy reserves two
    // subtitle lines before laying out Back/fields.
    const bool alternate = scene->phone_mode || scene->recovery_mode || scene->reset_mode || scene->browser_mode;
    add_text(scene, widgets, LoginElement::heading, form, 200.0f, scaled(*scene, 30.0f), 0.0f,
             UiLayoutAlignment::stretch);
    add_text(scene, widgets, LoginElement::subtitle, form, 300.0f,
             alternate ? scaled_wrapped(*scene, 44.0f) : scaled(*scene, 20.0f), 4.0f, UiLayoutAlignment::stretch);
    // A phone's multi-factor step is a page of its own, as in Discord's app: it has no sign-in name.
    const bool phone_mfa = phone_mfa_step(*scene), list = phone_mfa_list(*scene);
    const bool identity = !scene->phone_mode && !scene->reset_mode && !scene->browser_mode &&
                          !(scene->recovery_mode && scene->back_only) && !phone_mfa;
    if (identity)
        add_text(scene, widgets, LoginElement::login_label, form, 180.0f, scaled(*scene, 16.0f),
                 row_gap(*scene, 13.0f), UiLayoutAlignment::start);

    UiLayoutStyle field_style = ui_layout_style();
    field_style.width = ui_layout_fill();
    field_style.height = ui_layout_fixed(control_height(*scene, metrics.input_height, 16.0f));
    field_style.margin.top = 9.0f;
    field_style.padding = scene->phone_mode ? UiInsets{} : UiInsets{12.0f, 8.0f, 12.0f, 8.0f};
    field_style.horizontal_alignment = UiLayoutAlignment::stretch;
    // The password field reserves room for its show/hide toggle.
    UiLayoutStyle secret_style = field_style;
    if (!scene->phone_mode) secret_style.padding.right = 40.0f;
    if (identity)
        add_control(scene, widgets, LoginElement::login_field, form, UiWidgetKind::text_field, field_style,
                    scene->mfa_capabilities == 0);
    // A phone's list of the methods stands in for the code field: a table row per method (touch_table.hpp), its label
    // at the start and its radio at the end.
#if defined(MAICORD_TOUCH_SHELL)
    const float method_row = control_height(*scene, kUiTouchRowHeight, 2.0f * kUiTouchRowPadding);
#else
    constexpr float method_row = 0.0f;
#endif
    const u32 others = population_count(other_methods(*scene));
    if ((scene->phone_mode || !scene->credential_fields_hidden) && !list) {
        add_text(scene, widgets, LoginElement::password_label, form, 180.0f, scaled(*scene, 16.0f),
                 row_gap(*scene, 15.0f), UiLayoutAlignment::start);
        add_control(scene, widgets, LoginElement::password_field, form, UiWidgetKind::text_field, secret_style);
    }

    UiLayoutStyle auxiliary_style = ui_layout_style();
    auxiliary_style.flow = list ? UiLayoutFlow::vertical : UiLayoutFlow::horizontal;
    auxiliary_style.width = ui_layout_fill();
    auxiliary_style.height =
        ui_layout_fixed(list            ? static_cast<float>(population_count(scene->mfa_capabilities)) * method_row
                        : phone_links(*scene) ? link_height(*scene)
                                        : scaled(*scene, phone_mfa ? 28.0f : 24.0f));
    auxiliary_style.margin.top = list ? row_gap(*scene, 13.0f) : 4.0f;
    auxiliary_style.gap = list ? 0.0f : 4.0f;
    auxiliary_style.horizontal_alignment = UiLayoutAlignment::stretch;
    add_widget(scene, widgets, LoginElement::auxiliary, form, UiWidgetKind::container, ui_widget_enabled,
               auxiliary_style);
    const UiWidgetHandle auxiliary = scene->elements[static_cast<u32>(LoginElement::auxiliary)];
    if (scene->mfa_capabilities == 0 || (phone_mfa && !list && others != 0))
        add_auxiliary_link(scene, widgets, auxiliary, 0.0f);
    if (scene->browser_available) {
        auto browser_style = text_style(link_height(*scene), 0.0f, UiLayoutAlignment::end);
        browser_style.width = ui_layout_fill();
        add_control(scene, widgets, LoginElement::browser_sign_in, auxiliary, UiWidgetKind::button, browser_style);
    }
    if (scene->phone_mode) {
        UiLayoutStyle resend_style = ui_layout_style();
        resend_style.width = ui_layout_fixed(scaled(*scene, 128.0f));
        resend_style.height = ui_layout_fill();
        resend_style.horizontal_alignment = UiLayoutAlignment::end;
        add_control(scene, widgets, LoginElement::mfa_sms, auxiliary, UiWidgetKind::button, resend_style);
    }
    if (phone_mfa) {
        // The method's screen: SMS sends its code on opening, and offers to send it again; the list: a row per method
        // in Discord's order, its label clear of the radio at its end.
        for (u32 index = 0; index < kLoginMfaPresentationMethodCount; ++index) {
            const LoginMfaPresentationMethod& method = kLoginMfaPresentationMethods[index];
            const bool shown = list ? (scene->mfa_capabilities & method.capability) != 0
                                    : method.capability == login_mfa_capability_sms &&
                                          scene->selected_mfa_capability == login_mfa_capability_sms;
            if (!shown) continue;
            UiLayoutStyle method_style = ui_layout_style();
            method_style.width = list ? ui_layout_fill() : ui_layout_fixed(scaled(*scene, 128.0f));
            method_style.height = list ? ui_layout_fixed(method_row) : ui_layout_fill();
            method_style.horizontal_alignment = list ? UiLayoutAlignment::stretch : UiLayoutAlignment::end;
            method_style.vertical_alignment = UiLayoutAlignment::stretch;
#if defined(MAICORD_TOUCH_SHELL)
            if (list)
                method_style.padding = {kUiTouchCardMargin, 0.0f,
                                        2.0f * ui_touch_row_inset(method_row, kUiTouchRadio) + kUiTouchRadio, 0.0f};
#endif
            add_control(scene, widgets, method.element, auxiliary, UiWidgetKind::button, method_style);
        }
    } else if (scene->mfa_capabilities != 0) {
        for (u32 index = 0; index < kLoginMfaPresentationMethodCount; ++index) {
            const LoginMfaPresentationMethod& method = kLoginMfaPresentationMethods[index];
            if ((scene->mfa_capabilities & method.capability) == 0) continue;
            UiLayoutStyle method_style = ui_layout_style();
            method_style.width = ui_layout_fill();
            method_style.height = ui_layout_fill();
            method_style.horizontal_alignment = UiLayoutAlignment::stretch;
            method_style.vertical_alignment = UiLayoutAlignment::stretch;
            add_control(scene, widgets, method.element, auxiliary, UiWidgetKind::button, method_style);
        }
    }
    // Allocate the separate reset Back row after its visual method row. Native
    // focus traversal follows widget order, so Tab and Shift+Tab agree with it.
    if (scene->reset_mode && scene->mfa_capabilities) add_auxiliary_link(scene, widgets, form, 4.0f);

    UiLayoutStyle submit_style = ui_layout_style();
    submit_style.width = ui_layout_fill();
    submit_style.height = ui_layout_fixed(control_height(*scene, metrics.submit_height, 19.0f));
    submit_style.margin.top = row_gap(*scene, 17.0f);
    submit_style.horizontal_alignment = UiLayoutAlignment::stretch;
    add_control(scene, widgets, LoginElement::submit, form, UiWidgetKind::button, submit_style);
    // The list's way back, under its Continue.
    if (list) add_auxiliary_link(scene, widgets, form, row_gap(*scene, 13.0f));
    UiLayoutStyle status_style = ui_layout_style();
    status_style.flow = UiLayoutFlow::vertical;
    status_style.width = ui_layout_fill();
    status_style.height = ui_layout_fill();
    status_style.margin.top = row_gap(*scene, 8.0f);
    status_style.horizontal_alignment = UiLayoutAlignment::stretch;
    status_style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_allow_zero_size);
    add_widget(scene, widgets, LoginElement::status, form, UiWidgetKind::container, ui_widget_none, status_style);
    const UiWidgetHandle status = scene->elements[static_cast<u32>(LoginElement::status)];
    // On a phone every status wraps (login_text_presentation): its line holds three lines of it.
#if defined(MAICORD_TOUCH_SHELL)
    const bool touch = scene->touch;
#else
    constexpr bool touch = false;
#endif
    add_text(scene, widgets, LoginElement::status_message, status, 0.0f,
             scene->reset_mode && scene->mfa_capabilities ? scaled_wrapped(*scene, 48.0f)
             : alternate                                  ? scaled_wrapped(*scene, 64.0f)
             : touch                                      ? scaled_wrapped(*scene, 54.0f)
                                                          : scaled(*scene, 18.0f),
             0.0f, UiLayoutAlignment::stretch);
    add_text(scene, widgets, LoginElement::status_account, status, 0.0f, scaled(*scene, 18.0f), 0.0f,
             UiLayoutAlignment::stretch);

    if (scene->qr_visible) {
        UiLayoutStyle qr_column_style = ui_layout_style();
        qr_column_style.flow = UiLayoutFlow::vertical;
        qr_column_style.width = ui_layout_fixed(metrics.qr_column_width);
        qr_column_style.height = ui_layout_fill();
        qr_column_style.horizontal_alignment = UiLayoutAlignment::stretch;
        qr_column_style.vertical_alignment = UiLayoutAlignment::stretch;
        add_widget(scene, widgets, LoginElement::qr_column, row, UiWidgetKind::container, ui_widget_enabled,
                   qr_column_style);
        const UiWidgetHandle qr_column = scene->elements[static_cast<u32>(LoginElement::qr_column)];
        UiLayoutStyle qr_style = ui_layout_style();
        qr_style.width = ui_layout_fixed(metrics.qr_extent);
        qr_style.height = ui_layout_fixed(metrics.qr_extent);
        qr_style.margin.top = row_gap(*scene, 44.0f);
        qr_style.horizontal_alignment = UiLayoutAlignment::center;
        add_control(scene, widgets, LoginElement::qr, qr_column, UiWidgetKind::image, qr_style);
        add_text(scene, widgets, LoginElement::qr_title, qr_column, 216.0f, scaled(*scene, 20.0f),
                 row_gap(*scene, 14.0f), UiLayoutAlignment::center);
        add_text(scene, widgets, LoginElement::qr_subtitle, qr_column, 240.0f, scaled(*scene, 40.0f), 6.0f,
                 UiLayoutAlignment::center);
    }
    return widgets.ok() && ui_widget_manager_layout_rectangle(&scene->widgets, {0, 0, width, height}).ok();
}

void discard_login_layout(LoginScene* scene) noexcept {
    ui_widget_manager_reset(&scene->widgets);
    for (auto& element : scene->elements) element = ui_widget_invalid_handle();
    scene->layout_width = 0;
    scene->layout_height = 0;
}

bool control_input_enabled(const LoginScene& scene, LoginControl control) noexcept {
    if (scene.restoring_session) return false;
    if (scene.auth_retry_resume && control != LoginControl::back)
        return control == LoginControl::submit && !scene.submit_disabled;
    if (control == LoginControl::browser_sign_in) return scene.browser_available;
    if (control == LoginControl::submit && scene.captcha_action) return !scene.submit_disabled;
    if (scene.back_only) return control == LoginControl::back;
    if (scene.phone_mode)
        return control == LoginControl::back ||
               (!scene.action_disabled &&
                (control == LoginControl::phone_code ||
                 (control == LoginControl::submit && !scene.submit_disabled) ||
                 (control == LoginControl::phone_resend && !scene.phone_resend_disabled)));
    if (scene.recovery_mode)
        return control == LoginControl::back ||
               (!scene.action_disabled && (control == LoginControl::login ||
                                           (control == LoginControl::submit && !scene.submit_disabled)));
    if (scene.reset_mode) {
        if (control == LoginControl::back) return true;
        if (control == LoginControl::login || control == LoginControl::qr ||
            control == LoginControl::forgot_password)
            return false;
    }
    if (control == LoginControl::mfa_other) return phone_mfa_step(scene) && !scene.action_disabled;
    if (control == LoginControl::forgot_password)
        return !scene.recovery_disabled && !scene.action_disabled && !scene.mfa_capabilities;
    if (control == LoginControl::back) return false;
    // The multi-factor step answers for the name already sent: the name only shows it.
    if (control == LoginControl::login && scene.mfa_capabilities) return false;
    const bool credential = control == LoginControl::login || control == LoginControl::password ||
                            control == LoginControl::submit;
    return !(scene.action_disabled && credential) &&
           !(scene.submit_disabled && control == LoginControl::submit);
}

void sync_login_input(LoginScene* scene) noexcept {
    static constexpr LoginControl controls[]{
        LoginControl::login,           LoginControl::password,   LoginControl::submit,
        LoginControl::forgot_password, LoginControl::qr,         LoginControl::mfa_totp,
        LoginControl::mfa_sms,         LoginControl::mfa_backup, LoginControl::mfa_webauthn,
        LoginControl::browser_sign_in};
    for (const auto control : controls) {
        const auto handle = scene->elements[static_cast<u32>(element_for_control(control))];
        if (ui_widget_manager_resolve(scene->widgets, handle)) {
            // Forgot and Back share one widget; apply its current meaning once.
            const auto semantic = semantic_control(*scene, control);
            ui_widget_manager_block_input(&scene->widgets, handle,
                                          !control_input_enabled(*scene, semantic));
        }
    }
    if (!control_input_enabled(*scene, scene->focus)) scene->focus = LoginControl::none;
}

} // namespace

// Callers pass a laid-out field and a cell below kLoginPhoneCodeDigits: application_phone_materialize keeps the
// phone edit at six cells with its anchor and caret at most six, and text stores pass ranges with first <= last.
UiRect login_phone_cell_rectangle(const UiRect& bounds, u32 cell) noexcept {
    const float gap = minimum(8.0f, ui_rect_width(bounds) / 36.0f);
    const float width = minimum(44.0f, (ui_rect_width(bounds) - gap * 6.0f) / 6.0f);
    const float height = minimum(44.0f, ui_rect_height(bounds));
    const float inset = (ui_rect_width(bounds) - width * 6.0f - gap * 6.0f) * 0.5f;
    const float left = bounds.left + inset + cell * (width + gap) + (cell >= 3 ? gap : 0.0f);
    const float top = bounds.top + (ui_rect_height(bounds) - height) * 0.5f;
    return {left, top, left + width, top + height};
}
UiRect login_phone_caret_rectangle(const UiRect& bounds, u32 position) noexcept {
    const auto cell = login_phone_cell_rectangle(bounds, minimum(position, 5u));
    if (!ui_rect_has_area(cell)) return {};
    const float glyph_half = minimum(4.5f, ui_rect_width(cell) * 0.25f);
    const float x = (cell.left + cell.right) * 0.5f + (position == 6 ? glyph_half : -glyph_half);
    return {x, cell.top + ui_rect_height(cell) * 0.2f, x + 1.0f, cell.bottom - ui_rect_height(cell) * 0.2f};
}
UiRect login_phone_range_rectangle(UiRect bounds, u32 first, u32 last) noexcept {
    if (first == last) return login_phone_caret_rectangle(bounds, first);
    const auto begin = login_phone_cell_rectangle(bounds, first);
    const auto end = login_phone_cell_rectangle(bounds, last - 1);
    return {begin.left, begin.top, end.right, end.bottom};
}
bool login_phone_point_position(const UiRect& bounds, float x, float y, bool round_nearest, u32* position,
                                bool* inside) noexcept {
    if (!ui_coordinate_valid(x) || !ui_coordinate_valid(y)) return false;
    *inside = x >= bounds.left && x <= bounds.right && y >= bounds.top && y <= bounds.bottom;
    // Every box remains addressable even when earlier boxes are empty. Points
    // inside a box select that slot; nearest rounding in gaps selects a box.
    for (u32 i = 0; i < kLoginPhoneCodeDigits; ++i) {
        const auto cell = login_phone_cell_rectangle(bounds, i);
        const auto next = login_phone_cell_rectangle(bounds, minimum(i + 1, 5u));
        const float edge = round_nearest && i < 5 ? (cell.right + next.left) * 0.5f : cell.right;
        if (x <= edge) {
            *position = i;
            return true;
        }
    }
    *position = kLoginPhoneCodeDigits;
    return true;
}

void login_scene_release(LoginScene* scene) noexcept {
    // The window's insets belong to the window, not to the layout: a later login page keeps clear of them.
    [[maybe_unused]] const UiInsets insets = window_insets(*scene);
    ui_fixed_widget_storage_release(&scene->storage);
    reset_value<LoginScene>(scene);
#if defined(MAICORD_TOUCH_SHELL)
    scene->insets = insets;
#endif
}

bool login_scene_layout(LoginScene* scene, float width, float height) noexcept {
    if (!ui_extent_valid(width) || !ui_extent_valid(height) || width <= 0.0f || height <= 0.0f)
        return false;
    const LoginControl focus = scene->focus;
    scene->focus = focusable(focus) ? focus : LoginControl::none;
    // Retained MFA metadata cannot replace the only escape control when the
    // independent QR flow reports a challenge.
    if (scene->back_only) {
        scene->mfa_capabilities = 0;
        scene->credential_fields_hidden = scene->phone_mode || scene->recovery_mode || scene->reset_mode || scene->browser_mode;
    }
    scene->mfa_capabilities &= login_mfa_capability_all;
    const u8 selected = scene->selected_mfa_capability & scene->mfa_capabilities;
    scene->selected_mfa_capability = selected != 0 && (selected & static_cast<u8>(selected - 1)) == 0
                                         ? selected
                                         : login_mfa_capability_none;
    const UiInsets insets = window_insets(*scene);
    const float inner_width = width - insets.left - insets.right;
    const float inner_height = height - insets.top - insets.bottom;
    follow_window(scene, inner_width, inner_height);
    const bool full_viewport = inner_width <= metrics.full_viewport_max_width;
    if (scene->phone_mode) scene->mfa_capabilities = scene->selected_mfa_capability = 0;
    bool qr_visible = !scene->phone_mode && !scene->recovery_mode && !scene->reset_mode && !scene->browser_mode &&
                      !full_viewport && inner_width >= metrics.qr_min_width;
    qr_visible = keep_qr_column(*scene, inner_height, qr_visible);
    const u8 variant = login_layout_variant(full_viewport, qr_visible, inner_width, inner_height);
    // A phone's multi-factor screen is built for its method (SMS adds Resend) and for the list.
    const u8 mfa_shape = phone_mfa_step(*scene) ? static_cast<u8>(0x80 | (phone_mfa_list(*scene) ? 0x40 : 0) |
                                                                  scene->selected_mfa_capability)
                                                : 0;
    bool same_structure =
        scene->widgets.count != 0 && scene->layout_mfa_capabilities == scene->mfa_capabilities &&
        scene->layout_mfa_shape == mfa_shape &&
        scene->layout_credential_fields_hidden == scene->credential_fields_hidden &&
        scene->layout_recovery_mode == scene->recovery_mode &&
        scene->layout_reset_mode == scene->reset_mode && scene->layout_phone_mode == scene->phone_mode &&
        scene->layout_browser_mode == scene->browser_mode && scene->layout_browser_available == scene->browser_available &&
        scene->layout_recovery_result == (scene->recovery_mode && scene->back_only) &&
        scene->layout_variant == variant;
    same_structure = same_text_scale(*scene, same_structure);
    const bool moved = spacing_moved(scene, width);
    const bool reusable = same_structure && scene->layout_width == width && scene->layout_height == height && !moved;
    scene->full_viewport = full_viewport;
    fill_window(scene);
    scene->qr_visible = qr_visible;
    if (reusable) {
        sync_login_input(scene);
        settle_form(scene, width, height, false);
        if (scene->focus == LoginControl::none)
            return ui_widget_manager_focus(&scene->widgets, ui_widget_invalid_handle());
        return login_scene_focus(scene, scene->focus);
    }
    if (same_structure) {
        // The insets move as the keyboard opens: only the card's spacing follows them.
        UiLayoutNode* card = moved ? ui_widget_manager_layout_node(
                                         &scene->widgets, scene->elements[static_cast<u32>(LoginElement::card)])
                                   : nullptr;
        if (card) set_card_spacing(*scene, &card->spec.style);
        if (!ui_widget_manager_layout_rectangle(&scene->widgets, {0, 0, width, height}).ok()) {
            discard_login_layout(scene);
            return false;
        }
    } else {
        new_screen(scene, variant);
        if (!build_login_widgets(scene, width, height)) {
            discard_login_layout(scene);
            return false;
        }
        ++scene->layout_rebuilds;
    }
    ++scene->layout_passes;
    scene->layout_width = width;
    scene->layout_height = height;
    scene->layout_mfa_capabilities = scene->mfa_capabilities;
    scene->layout_mfa_shape = mfa_shape;
    scene->layout_credential_fields_hidden = scene->credential_fields_hidden;
    scene->layout_recovery_mode = scene->recovery_mode;
    scene->layout_reset_mode = scene->reset_mode;
    scene->layout_phone_mode = scene->phone_mode;
    scene->layout_browser_mode = scene->browser_mode;
    scene->layout_browser_available = scene->browser_available;
    scene->layout_recovery_result = scene->recovery_mode && scene->back_only;
    scene->layout_variant = variant;
    remember_text_scale(scene);
    sync_login_input(scene);
    if (scene->focus != LoginControl::none && !login_scene_focus(scene, scene->focus))
        scene->focus = LoginControl::none;
    if (!settle_form(scene, width, height, true)) {
        discard_login_layout(scene);
        return false;
    }
    return true;
}

LoginControl login_scene_hit_test(const LoginScene& scene, float x, float y) noexcept {
    const UiWidgetHandle hit = ui_widget_manager_hit_test(scene.widgets, x, y);
    const UiWidget* widget = ui_widget_manager_resolve(scene.widgets, hit);
    if (!widget || widget->id == 0 || widget->id > static_cast<u32>(LoginElement::count))
        return LoginControl::none;
    const LoginControl control =
        semantic_control(scene, control_for_element(static_cast<LoginElement>(widget->id - 1)));
    if (!control_input_enabled(scene, control)) return LoginControl::none;
    return control;
}

UiRect login_password_reveal_rectangle(const LoginScene& scene) noexcept {
    if (!scene.password_reveal_available || scene.phone_mode || scene.credential_fields_hidden) return {};
    const UiRect field = login_scene_rectangle(scene, LoginElement::password_field);
    if (!ui_rect_has_area(field) || ui_rect_width(field) < 64.0f) return {};
    const float extent = minimum(28.0f, ui_rect_height(field) - 8.0f);
    const float top = field.top + (ui_rect_height(field) - extent) * 0.5f;
    return {field.right - 8.0f - extent, top, field.right - 8.0f, top + extent};
}

bool login_password_reveal_hit_test(const LoginScene& scene, float x, float y) noexcept {
    const UiRect box = login_password_reveal_rectangle(scene);
    return ui_rect_has_area(box) && !scene.restoring_session && !scene.action_disabled && x >= box.left &&
           x <= box.right && y >= box.top && y <= box.bottom;
}

LoginMfaScreen login_scene_mfa_screen(const LoginScene& scene) noexcept {
    return phone_mfa_list(scene)    ? LoginMfaScreen::list
           : phone_mfa_step(scene) ? LoginMfaScreen::method
                                   : LoginMfaScreen::none;
}

bool login_scene_focus(LoginScene* scene, LoginControl control) noexcept {
    if (!focusable(control) || !control_input_enabled(*scene, control) ||
        (control == LoginControl::qr && !scene->qr_visible) ||
        (control == LoginControl::password && scene->credential_fields_hidden) ||
        (capability_for_control(control) != login_mfa_capability_none &&
         (scene->mfa_capabilities & capability_for_control(control)) == 0))
        return false;
    if (control == LoginControl::none) {
        scene->focus = control;
        return ui_widget_manager_focus(&scene->widgets, ui_widget_invalid_handle());
    }
    const LoginElement element = element_for_control(control);
    const UiWidgetHandle widget = scene->elements[static_cast<u32>(element)];
    if (!ui_widget_manager_focus(&scene->widgets, widget)) return false;
    scene->focus = control;
    return true;
}

LoginControl login_scene_move_focus(LoginScene* scene, bool reverse) noexcept {
    sync_login_input(scene);
    const UiWidgetHandle focused = ui_widget_manager_move_focus(&scene->widgets, reverse);
    const UiWidget* widget = ui_widget_manager_resolve(scene->widgets, focused);
    if (!widget || widget->id == 0 || widget->id > static_cast<u32>(LoginElement::count)) {
        scene->focus = LoginControl::none;
        return LoginControl::none;
    }
    const LoginControl control = semantic_control(
        *scene, control_for_element(static_cast<LoginElement>(widget->id - 1)));
    scene->focus = control;
    return control;
}

const UiLayoutNode* login_scene_element(const LoginScene& scene, LoginElement element) noexcept {
    return ui_widget_manager_layout_node(scene.widgets, scene.elements[static_cast<u32>(element)]);
}

UiRect login_scene_rectangle(const LoginScene& scene, LoginElement element) noexcept {
    const UiLayoutNode* node = login_scene_element(scene, element);
    return node ? node->rectangle : UiRect{};
}

UiRect login_scene_content_rectangle(const LoginScene& scene, LoginElement element) noexcept {
    const UiLayoutNode* node = login_scene_element(scene, element);
    return node ? node->content_rectangle : UiRect{};
}

#if defined(MAICORD_TOUCH_SHELL)
bool login_scene_scroll_range(const LoginScene& scene, UiRect* viewport, float* most, float* offset) noexcept {
    const UiLayoutNode* form = login_scene_element(scene, LoginElement::form);
    if (!form) return false;
    *viewport = form->content_rectangle;
    *most = form_overflow(scene);
    *offset = form->scroll_offset.y;
    return true;
}

bool login_scene_scroll_to(LoginScene* scene, float offset) noexcept {
    return scroll_form(scene, scene->layout_width, scene->layout_height, offset);
}
#endif

} // namespace maicord
