#pragma once

#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/text/composition.hpp"
#include "maicord/ui/widgets/color_picker.hpp"
#include "maicord/ui/widgets/qr_code.hpp"

namespace maicord {

struct UiTextMeasureCache;

enum class TextFormElement : u8 {
    root,
    panel,
    title,
    context,
    // An optional QR code under the context (an authenticator app's setup link), centred on its light square, and
    // the text under it (its manual-entry key).
    qr,
    qr_caption,
    // An optional radio group above the editor.
    choices_label,
    choice_0,
    choice_1,
    choice_2,
    choice_3,
    // Colour pickers: the saturation/value square and the hue bar above the field.
    color_field,
    color_hue,
    label,
    // Confirmations: read-only text under the label. Static wrapping text,
    // never focused or edited; it scrolls with the panel.
    detail,
    // Colour pickers: the row holding the hex field and the eyedropper.
    color_row,
    edit,
    // Colour pickers: the eyedropper beside the field and the suggested swatches below it.
    eyedropper,
    color_swatches,
    // An optional dropdown below the editor; its options list while open.
    select_label,
    select,
    select_0,
    select_1,
    select_2,
    select_3,
    select_4,
    select_5,
    select_6,
    select_7,
    status,
    option, // optional checkbox row
    actions,
    cancel,
    accept,
    count
};
inline constexpr u32 kTextFormElements = static_cast<u32>(TextFormElement::count);
inline constexpr u32 kTextFormChoices = 4;
inline constexpr u32 kTextFormSelectOptions = 8;

// A colour picker form's picker state (ui/widgets/color_picker.hpp): the colour as HSV, the suggested swatches
// (0xRRGGBB, at most kColorPickerSuggestedColors) with the keyboard's position among them, and the eyedropper:
// whether the desktop offers one and whether a pick is under way.
struct TextFormColorPicker {
    ColorPickerHsv hsv;
    ConstSlice<u32> suggested;
    u32 focused_swatch;
    bool eyedropper, picking;
};

// Borrowed immutable projection. All strings outlive presentation; the host
// owns editing, validation, translation, modal routing and semantic actions.
struct TextFormContent {
    Utf8View title, context, label, status, cancel, accept, text;
    u32 anchor_utf16, caret_utf16;
    bool can_accept, caret_visible;
    ConstSlice<TextCompositionSpan> composition;
    bool focus_visible;
    // Native confirmation uses context/status/buttons without an editor.
    // Editing fields are ignored; the host dispatches the selected action.
    bool confirmation_only = false;
    bool editable = true;
    bool single_line = false;
    bool can_cancel = true;
    // Accept is destructive: it uses the danger fill instead of the accent.
    bool danger = false;
    // A checkbox row above the actions when the label is not empty.
    Utf8View option;
    bool option_checked = false;
    // A radio group above the editor (up to kTextFormChoices) under its
    // label; ~0u selects none. When choice_editor names an option the editor
    // collapses unless that option is chosen. An editor with choices needs no
    // label.
    Utf8View choices_label;
    ConstSlice<Utf8View> choices;
    u32 choice_selected = ~0u;
    u32 choice_editor = ~0u;
    // A dropdown below the editor (up to kTextFormSelectOptions options)
    // showing the selected option; while expanded its options list beneath.
    Utf8View select_label;
    ConstSlice<Utf8View> select_options;
    u32 select_selected = 0;
    bool select_expanded = false;
    // Editors: a hint shown while the field is empty; an error outlines the
    // field and shows the status in the danger colour; a swatch previews the
    // colour the text names (0xRRGGBBAA) at the field's end.
    Utf8View placeholder;
    bool error = false;
    bool swatch = false;
    u32 swatch_rgba = 0;
    // Confirmations: read-only text shown under `label` (see detail above), and its style spans (a markdown text in the
    // theme's styles, measured with them); empty spans draw it plain.
    Utf8View detail;
    ConstSlice<TextStyleSpan> detail_styles;
    // One footer button: Accept is the only action and Cancel is absent
    // (`cancel` may be empty); can_cancel still lets Escape dismiss.
    bool single_action = false;
    // Editors with a swatch: the colour picker (square, hue bar, eyedropper, suggested swatches) around the field,
    // which then shows no label (the label still names the field for screen readers).
    bool picker = false;
    TextFormColorPicker color{};
    // The QR code element's symbol (size 0 for none) and the caption under it; borrowed like the strings.
    QrCodeModules qr{};
    Utf8View qr_caption;
#if defined(MAICORD_TOUCH_SHELL)
    // An editor as a touch page of its own (Discord Android's CreateThreadView): the panel is the whole viewport with no
    // corner, its parts from its top, 16 padding, and 48-DIP field and buttons.
    bool page = false;
    // A password on a touch page (secret_page): an eye at the field's end shows or hides it (`revealed`: the host
    // gives the text itself, else bullets), and the actions cross the page's bottom, above the keyboard: Accept a
    // full-width button over Cancel as a text button.
    bool secret_page = false, revealed = false;
    // An editor as a touch bottom sheet (Discord Android's image description editor), instead of a page: the panel
    // along the bottom of the viewport clear of `sheet_insets` (the system bars and the keyboard, which it rides on),
    // as wide as a sheet (kUiTouchSheetMaximumWidth at most), on the sheets' ground with the drag handle, under the
    // sheets' scrim; the title heading-md, the field on a card, Accept one full-width button (with single_action).
    // `remaining` (sheet_counter) counts the characters left at the label's end.
    bool sheet = false, sheet_counter = false;
    UiInsets sheet_insets{};
    u32 remaining = 0;
#endif
};

struct UiResolvedThemeStyles;
struct TextFormScene {
    const UiResolvedThemeStyles* theme_styles;
    u32 theme_geometry_revision;
    u16 measure_revision{1};
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiWidgetHandle elements[kTextFormElements];
    UiTextMeasureCache* measure;
    TextFormContent content;
    UiRect viewport;
    u64 layout_signature;
    u64 text_signature;
    u64 composition_signature;
    // The elements the widgets were built with, one bit each.
    u64 built;
    // A colour picker's square, hue and keyboard swatch as screen readers read them.
    char color_values[3][40];
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet's counter (TextFormContent::remaining) as text.
    char remaining[12];
    u8 remaining_bytes;
#endif
    u32 revision;
    bool active;
};

struct TextFormEditGeometry {
    UiRect text_rectangle;
    ConstSlice<UiRect> selections;
    UiRect caret;
    ConstSlice<TextCompositionMark> composition;
};

bool text_form_bind_measure_revision(TextFormScene*, u16) noexcept;
bool text_form_bind_theme_styles(TextFormScene*, const UiResolvedThemeStyles*) noexcept;
bool text_form_update(TextFormScene* scene, const TextFormContent& content, const UiRect& viewport,
                      UiTextMeasureCache* measure) noexcept;
void text_form_release(TextFormScene* scene) noexcept;
const UiLayoutNode* text_form_node(const TextFormScene& scene, TextFormElement element) noexcept;
// The option row's checkbox square (empty when the form has no option).
UiRect text_form_option_box(const TextFormScene& scene) noexcept;
// The colour preview square inside the editor (empty without a swatch).
UiRect text_form_swatch_box(const TextFormScene& scene) noexcept;
// A radio row's circle (a choice or an open dropdown's option); empty for
// other or absent elements.
UiRect text_form_choice_marker(const TextFormScene& scene, TextFormElement element) noexcept;
// Choice and dropdown option elements as indexes; false for other elements.
bool text_form_choice_index(TextFormElement element, u32* index) noexcept;
bool text_form_select_index(TextFormElement element, u32* index) noexcept;
TextFormElement text_form_hit_test(const TextFormScene& scene, float x, float y) noexcept;
TextFormElement text_form_focused(const TextFormScene& scene) noexcept;
bool text_form_focus(TextFormScene* scene, TextFormElement element) noexcept;
bool text_form_move_focus(TextFormScene* scene, bool reverse) noexcept;
bool text_form_scroll(TextFormScene* scene, float delta) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A secret page's eye at the editor's end (TextFormContent::secret_page); empty on other forms. A tap there shows or
// hides the text (the host's), before the editor takes it.
UiRect text_form_reveal_box(const TextFormScene& scene) noexcept;
// Whether a downward swipe from (x, y) closes a sheet (TextFormContent::sheet): it starts on the sheet but not on its
// field, while the sheet shows its top.
bool text_form_sheet_swipe(const TextFormScene& scene, float x, float y) noexcept;
#endif
bool text_form_paint(const TextFormScene& scene, const TextFormEditGeometry& edit, const Theme& theme,
                     PaintStream* paint) noexcept;
bool text_form_text_output(const TextFormScene& scene, const TextFormEditGeometry& edit, const Theme& theme,
                           UiTextOutput* stream) noexcept;
} // namespace maicord
