#pragma once
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/text/edit_menu.hpp"

namespace maicord {

// The selection handles and the edit toolbar of a text field on a touch screen (MobileUI.md §4.4, Android's text
// selection), as geometry and paint quads: the host gives the caret rectangles at the selection's two ends and draws
// the quads over the page (src/app/android/touch_text.cpp).
// - A handle is a 22-DIP teardrop under the text line, pointing at its end of the selection; a finger takes it within
//   its 48-DIP square. The caret's handle is a disc on a stem under the caret.
// - The toolbar is a row of 48-DIP icon buttons (Cut, Copy, Paste, Select all: each only when it applies) on a pill
//   8 DIPs above the selection, or below its handles when there is no room above, inside the viewport. A field that
//   takes Markdown (the composer) adds Format, which shows the styles in their place, as Discord's chat input does.
inline constexpr float kUiTouchHandleSize = 22, kUiTouchHandleHit = 48;
inline constexpr float kUiTouchToolbarButton = 48, kUiTouchToolbarGap = 8, kUiTouchToolbarPadding = 4;
// The caret's handle hides after 4 s untouched, as Android's does.
inline constexpr u64 kUiTouchCaretHandleUs = 4'000'000;
// The six styles; the edit row holds four commands and Format.
inline constexpr u32 kUiTouchToolbarButtons = 6;
// Two teardrops of two quads each, the pill and its icons.
inline constexpr u32 kUiTouchSelectionQuads = 4 + 1 + kUiTouchToolbarButtons;

enum class UiTouchHandle : u8 { none, caret, start, end };
// A toolbar button: an edit command, Format, or a Markdown style of the selection.
enum class UiTouchTextAction : u8 {
    none,
    cut,
    copy,
    paste,
    select_all,
    format,
    bold,
    italic,
    underline,
    strikethrough,
    spoiler,
    code,
};
// The edit menu's command of an edit button; none for Format and the styles.
TextEditCommand ui_touch_text_command(UiTouchTextAction action) noexcept;

struct UiTouchSelectionInput {
    UiRect start, end;   // the caret rectangles at the selection's start and end, DIPs (the same for a caret)
    UiRect field;        // the field's visible text area: a handle whose end is outside it hides
    UiRect viewport;     // the window's area clear of the system bars and the keyboard
    bool caret_handle;   // a caret (no selection) shows its handle
    bool toolbar;
    TextEditMenuState edit;
    bool format;         // the field takes Markdown: the toolbar ends with Format
    bool styles;         // Format was tapped: the styles take the commands' place
};

struct UiTouchSelectionLayout {
    UiRect handles[2];   // the teardrops' squares: the start's (or the caret's), then the end's
    UiRect lines[2];     // the caret rectangle each handle stands for
    UiTouchHandle kinds[2];
    u32 handle_count;
    UiRect toolbar;
    UiRect buttons[kUiTouchToolbarButtons];
    UiTouchTextAction actions[kUiTouchToolbarButtons];
    u32 button_count;
};

UiTouchSelectionLayout ui_touch_selection_layout(const UiTouchSelectionInput& input) noexcept;
// The handle within reach of a finger at (x, y), the nearest when both are.
UiTouchHandle ui_touch_selection_hit_handle(const UiTouchSelectionLayout& layout, float x, float y) noexcept;
// The toolbar button at (x, y); none off it.
UiTouchTextAction ui_touch_selection_hit_action(const UiTouchSelectionLayout& layout, float x, float y) noexcept;
// The text point a held handle stands for: the middle of its line, where the finger moved the handle.
UiPoint ui_touch_selection_handle_point(const UiTouchSelectionLayout& layout, UiTouchHandle handle) noexcept;
// The quads of the handles (in `handle`) and of the toolbar (a `fill` pill with `ink` icons); their count, at most
// kUiTouchSelectionQuads.
u32 ui_touch_selection_paint(const UiTouchSelectionLayout& layout, Color handle, Color fill, Color ink,
                             PaintQuad* quads) noexcept;

// A Markdown style toggled around the selection [low, high) of `text` (UTF-8 bytes), as Discord's chat input does:
// on each side the run of the style's marker inside the selection and just outside it is counted and XORed with the
// style's count (Bold **, Italic *, Underline __, Strikethrough ~~, Spoiler ||, Code `), so italic over bold makes
// bold italic and a second tap takes a style off. The right side's edit applies first (it leaves the left's place),
// then the left's; each removes markers at its place or inserts them there. The selection after holds the text and
// the markers it gained (a caret stays between a new pair).
struct UiTouchStyleEdit {
    u32 right, right_remove, right_insert;
    u32 left, left_remove, left_insert;
    u32 low, high;
    char marker;
};
UiTouchStyleEdit ui_touch_text_style(Utf8View text, u32 low, u32 high, UiTouchTextAction style) noexcept;

// The word a long press or a double tap selects at the caret `position` of a field's UTF-16 text, as a double click
// selects it on the desktop (utf8_word_range_near: a run of word characters, of punctuation, of spaces, a Han run or an
// emoji; the trailing half of a word's last letter takes that word), in [*first, *last). One path for every field: a
// field's own double click places only the caret (Settings' editors and search); the composer's selects its word
// itself. The text is at most kUiTouchWordUnits units (the caller takes them around the caret); false when there is
// no word there (an empty line) or the position is not a scalar's start. An unpaired surrogate counts as one scalar.
inline constexpr u32 kUiTouchWordUnits = 2048;
bool ui_touch_text_word(ConstSlice<u16> text, u32 position, u32* first, u32* last) noexcept;

} // namespace maicord
