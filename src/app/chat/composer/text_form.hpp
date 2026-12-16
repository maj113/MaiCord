#pragma once
#include "maicord/core/color_hex.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "../threads/forum_post.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/ui/widgets/qr_code.hpp"
#include "maicord/ui/text/style.hpp"

namespace maicord::app_detail {
struct TextFormOwnerKey {
    u64 scope, collection, item;
};
using TextFormOwnerValid = bool (*)(TextFormOwnerKey key) noexcept;
using TextFormSave = bool (*)(TextFormOwnerKey key, Utf8View text) noexcept;
// Confirmations with an option row receive its state instead of text.
using TextFormSaveOption = bool (*)(TextFormOwnerKey key, bool option_checked) noexcept;
// Forms with a radio group or dropdown: the text, whether it was typed since
// the last choice, the chosen option (~0u for none) and the dropdown's.
using TextFormSaveChoices = bool (*)(TextFormOwnerKey key, Utf8View text, bool typed, u32 choice,
                                     u32 select) noexcept;
struct ApplicationTextFormProgress {
    Utf8View status, accept;
    u64 revision;
    bool editable = true, can_accept = true, complete = false;
    bool can_cancel = true, dismissible = true;
};
using TextFormProgress = ApplicationTextFormProgress (*)(TextFormOwnerKey key) noexcept;
// Reads an editor's text after every edit: whether it is acceptable, and the
// colour it names (0xRRGGBBAA) for forms with a swatch.
using TextFormCheck = bool (*)(TextFormOwnerKey key, Utf8View text, u32* swatch_rgba) noexcept;
using TextFormClosed = void (*)(TextFormOwnerKey key) noexcept;
// An aggregate whose default is all zero bytes: `ApplicationTextFormRequest request{}` is one fill, not a
// store per field at every one of its dozens of call sites.
struct ApplicationTextFormRequest {
    Utf8View title, context, label, accept, initial;
    TextFormOwnerKey owner;
    TextFormOwnerValid valid;
    TextFormSave save;
    u32 maximum_codepoints;
    bool confirmation_only;
    u32 maximum_bytes;
    bool single_line;
    // Optional asynchronous controller. Polls are borrowed views only; closing
    // cancels this form's controller while accepted transport responses finish.
    TextFormProgress progress;
    TextFormClosed closed;
    // A child may cover only this live post intent. All other forms keep
    // the ordinary modal rule.
    ApplicationForumPostTicket forum_parent;
    // Startup recovery may cover login without allocating or loading an
    // account. This exception is limited to a current confirmation dialog.
    bool login_owner;
    // The accept action is destructive and uses the danger fill.
    bool danger;
    // Confirmations only: Enter accepts (initial focus on accept, not Cancel).
    bool accept_focused;
    // The dismiss button's label; empty keeps "Cancel".
    Utf8View cancel;
    // A checkbox row above the buttons (confirmations only), and the accept
    // handler that receives its state; it replaces `save`.
    Utf8View option;
    bool option_checked;
    TextFormSaveOption save_option;
    // Editors only: a radio group above the field and a dropdown below it;
    // save_choices replaces `save`. Choosing an option clears the text, and
    // the field shows only while the choice numbered choice_editor - 1 is chosen (0: always).
    Utf8View choices_label;
    ConstSlice<Utf8View> choices;
    u32 choice_editor;
    u32 choice_start; // the option chosen when the form opens, plus 1 (0: none)
    Utf8View select_label;
    ConstSlice<Utf8View> select_options;
    u32 select_selected;
    TextFormSaveChoices save_choices;
    // Editors only: a hint while the field is empty.
    Utf8View placeholder;
    // Editors only: a live check of the text. Accept with text the check
    // rejects restores the last accepted text and shows `rejected` as an
    // error instead of saving; with `swatch` the field previews the colour of
    // the last accepted text.
    TextFormCheck check;
    Utf8View rejected;
    bool swatch;
    // Editors only: a password field (single line, at most kApplicationTextFormSecretCodepoints). Its text shows as
    // bullets, keeps no undo history, is never copied and takes no input method.
    bool secret;
    // Editors: a QR code under `context` (size 0 for none) and the text under it, borrowed until the form closes.
    QrCodeModules qr;
    Utf8View qr_caption;
    // Confirmations only: read-only text under `label` (static and wrapping,
    // never editable or focused), up to kApplicationTextFormDetailBytes, and its style spans (sorted, within it, at
    // most kApplicationTextFormDetailStyles; copied like the text).
    Utf8View detail;
    ConstSlice<TextStyleSpan> detail_styles;
    // Confirmations only: Accept is the only button; Escape and a click
    // outside still dismiss the form.
    bool single_action;
    // Editors with `swatch` and `check` only: the colour picker around the hex field (application_color_picker_open
    // sets these; a form may also set them itself and keep its text `save`). `color_changed` (optional) sees every
    // valid colour as it changes (dragging, keys, typing, a swatch, the eyedropper); `color_save` is the RGB save
    // application_color_picker_open's Apply calls.
    bool picker;
    ConstSlice<u32> suggested_colors;
    void (*color_changed)(TextFormOwnerKey key, u32 rgb) noexcept;
    bool (*color_save)(TextFormOwnerKey key, u32 rgb) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
    // Editors only: the touch layout shows the editor as a bottom sheet (TextFormContent::sheet) instead of a page:
    // Accept its one button, a swipe down, Back or a tap on the scrim its dismissal, and with maximum_codepoints a
    // counter of the characters left.
    bool sheet;
#endif
};
// Check for colour editors: #RGB or #RRGGBB, with or without the '#'.
inline bool application_text_form_color_check(TextFormOwnerKey, Utf8View text, u32* swatch_rgba) noexcept {
    return color_hex_parse(text, false, swatch_rgba);
}
// The colour picker, as in the official client's custom colour popout, shared by every colour field: a
// saturation/value square and a hue bar, the hex field with an eyedropper beside it where the desktop can pick from
// the screen, and suggested swatches (ui/widgets/color_picker.hpp). All of it works from the keyboard and reads to
// screen readers. `preview` (optional) sees every change for a live preview; Apply calls `save` (required; true
// closes the picker); every close calls `closed` (optional; after a close without Apply, restore what preview
// showed). `valid` gates the callbacks as for any text form, and application_text_form_cancel_owner(valid) closes
// the picker.
struct ApplicationColorPickerRequest {
    Utf8View title, label; // the dialog's title; the field's name for screen readers
    TextFormOwnerKey owner;
    TextFormOwnerValid valid;
    u32 rgb;                 // 0xRRGGBB to start from
    ConstSlice<u32> suggested; // up to kColorPickerSuggestedColors swatches (0xRRGGBB)
    void (*preview)(TextFormOwnerKey key, u32 rgb) noexcept;
    bool (*save)(TextFormOwnerKey key, u32 rgb) noexcept;
    TextFormClosed closed;
};
bool application_color_picker_open(const ApplicationColorPickerRequest& request) noexcept;
// Screen readers set a colour picker's slider under `point` (the square's saturation in 0-100, the hue in 0-360).
bool application_text_form_set_slider(UiPoint point, double value) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A finger over the open form (the touch shell gives it every gesture): whether a pan from a DIP point drags the
// pointer (a colour picker's square or hue bar), else the pan scrolls the form by `delta` DIPs.
bool application_text_form_touch_drag(float x, float y) noexcept;
void application_text_form_touch_scroll(float delta) noexcept;
// Whether a downward swipe from a DIP point closes the open form (a sheet's, text_form_sheet_swipe), and closing it
// that way (as Cancel does, when the form may be dismissed).
bool application_text_form_touch_swipe(float x, float y) noexcept;
void application_text_form_touch_dismiss() noexcept;
#endif
// A modal form takes the input from the chat surface. Text input, drags, typing and the popup end, and the draft
// loses the focus. Returns whether the draft had the focus.
bool application_form_take_input() noexcept;
// A closed form returns the focus to `previous`. `composer` says that the draft had the focus before the form.
void application_form_restore_focus(const UiWidgetReference& previous, bool composer) noexcept;
bool application_text_form_forum_child(const ApplicationForumPostTicket&) noexcept;
bool application_text_form_open(const ApplicationTextFormRequest& request) noexcept;
// The official client's notice dialog: a title, a sentence and one "Okay" button that closes it.
bool application_text_form_notice(Utf8View title, Utf8View context) noexcept;
void application_text_form_close(bool restore_focus = true, bool redraw = true) noexcept;
// The open form's password field has the focus. Its edit takes no input method: a touch keyboard types into it as
// keys and characters, as into the sign-in password.
bool application_text_form_secret_focused() noexcept;
void application_text_form_cancel_owner(TextFormOwnerValid validator) noexcept;
bool application_text_form_input(UiInputKind kind, u32 code, bool repeated) noexcept;
bool application_text_form_filter(const WindowEvent& event) noexcept;
bool application_text_form_window_event(const WindowEvent& event) noexcept;
bool application_text_form_synchronize() noexcept;
// Every committed font-bank change, including hidden owners and token wrap.
void application_text_form_theme_changed() noexcept;
void application_text_form_tick(u64 now_ms) noexcept;
u64 application_text_form_next_wake() noexcept;
}
