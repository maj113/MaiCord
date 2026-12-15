#pragma once
#include "maicord/ui/layout/surface_geometry.hpp"
#include "maicord/ui/widgets/menu_row.hpp"
#include <stddef.h>

#include "maicord/core/arena.hpp"
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/ui/core/cursor.hpp"
#include "maicord/ui/core/scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/ui/controls/touch_switch.hpp"
#endif

namespace maicord {
struct UiTextMeasureCache;

inline constexpr float kPopupAvatarRowHeight = 44.0f;
inline constexpr float kPopupOuterMargin = 8.0f;
inline constexpr u32 kPopupWidgetsPerItem = 2;
inline constexpr u32 kPopupQuickReactionCount = 4;
inline constexpr float kPopupQuickReactionExtent = 44.0f;
inline constexpr float kPopupQuickReactionGap = 4.0f;
inline constexpr float kPopupQuickReactionTop = 10.0f;
inline constexpr float kPopupQuickReactionBottomGap = 8.0f;
inline constexpr float kPopupContextSeparatorGap = 16.0f;
// The command picker (the application command browser): a fixed 420-DIP panel with a rail
// card of section icons and a body of section headers and rows; the card and the body are
// inset by the composer's 8-DIP gap. Query results drop the rail: a title, then the rows.
inline constexpr float kCommandPickerHeight = 420.0f;
inline constexpr float kCommandRailInset = kUiFloatingSurfaceInset;
inline constexpr float kCommandRailWidth = 48.0f;
inline constexpr float kCommandRailColumn = kCommandRailInset + kCommandRailWidth + kCommandRailInset;
inline constexpr float kCommandRailLead = kCommandRailInset;
inline constexpr float kCommandRailIcon = 32.0f;
inline constexpr float kCommandRailStride = 40.0f;
inline constexpr float kCommandRailDivider = 8.0f;
inline constexpr float kCommandListInset = 8.0f;
inline constexpr float kCommandSectionHeight = 32.0f;
inline constexpr float kCommandRowHeight = 56.0f;
inline constexpr float kCommandSectionGap = 16.0f;
inline constexpr float kCommandTitleHeight = 40.0f;
inline constexpr float kCommandGenericRowHeight = 36.0f;
inline constexpr float kCommandGenericLoadingHeight = 40.0f;

enum class PopupKind : u8 { none, context_menu, autocomplete, popover, tooltip, settings_choice };
enum class PopupPanelMaterial : u8 { tinted, gradient };

struct UiPopupFeedbackStyle {
    float height, text_inset;
};
// A menu row of the theme: its height, and the menu padding as the text inset.
constexpr UiPopupFeedbackStyle ui_popup_feedback_style(const UiThemeMetrics& metrics) noexcept {
    return {metrics.menu_row_height, metrics.menu_padding};
}
// The host owns persistent text. A reserved footer is decorative, never a row
// or input target, and changing its text does not rebuild the widget tree.
struct UiPopupFeedback {
    Utf8View text;
    UiPopupFeedbackStyle style;
    bool error;
    // Optional slider under the text (fewer than two steps: none). The host owns
    // value and pointer input; see popup_feedback_slider.
    u16 slider_count, slider_value;
};

enum PopupItemFlag : u16 {
    popup_item_none = 0,
    popup_item_enabled = 1u << 0,
    popup_item_danger = 1u << 1,
    popup_item_separator_before = 1u << 2,
    popup_item_checked = 1u << 3,
    // Touch sheets (MAICORD_TOUCH_SHELL; touch_table.hpp): a separator starts a new card, kUiTouchCardGap below the
    // last. A group title over the card it starts, never actionable itself: its detail is an optional trailing link on
    // the same line, tapped as the row's action. A radio row: a radio at its end, filled when checked. A group title
    // with popup_item_avatar or popup_item_guild_icon is a list sheet's header (popup_item_sheet_header).
    popup_item_group_title = 1u << 4,
    popup_item_radio = 1u << 5,
    popup_item_emoji = 1u << 6,
    popup_item_custom_emoji = 1u << 7,
    popup_item_quick_reaction = 1u << 8,
    popup_item_avatar = 1u << 9,
    // The command picker's section header (an app, Frequently Used, Built-in) or,
    // without a category rail, its "Commands matching" title. Never actionable.
    popup_item_command_section = 1u << 10,
    // A section header pinned to the top of the picker body over the rows it
    // leads (a sticky header); listed after the scrolled items.
    popup_item_command_pinned = 1u << 11,
    popup_item_emoji_preview = 1u << 12,
    popup_item_guild_icon = 1u << 13,
    popup_item_command_row = 1u << 14,
    popup_item_command_category = 1u << 15,
};

enum PopupShortcut : u16 {
    popup_shortcut_none,
    popup_shortcut_undo,
    popup_shortcut_redo,
    popup_shortcut_cut,
    popup_shortcut_copy,
    popup_shortcut_paste,
    popup_shortcut_delete,
    popup_shortcut_select_all,
    popup_shortcut_count,
};

struct PopupItem {
    Utf8View label;
    u32 action;
    u16 flags;
    // Standard edit-command hint (PopupShortcut); zero is none.
    u16 shortcut;
    u64 media_id;
    u8 media_flags;
    // Occupies the padding after media_flags: positional initializers leave it
    // unset, emoji rows assign it by name.
    u16 regional_flag; // Unicode preview identity; never a custom emoji snowflake.
    Utf8View detail;
    u32 media_variant;
    u8 status; // 0 unknown, 1 online, 2 idle, 3 busy, 4 offline
    // Published descriptors use aggregate/value initialization, not a default
    // constructor, so large constinit banks stay plain data.
    UiMenuRowPresentation presentation;
};
static_assert(sizeof(PopupItem) == 64);
// media_flags bit for rows without media: media_variant is a 0xRRGGBB tint
// for the leading menu icon (a role colour). Zero keeps the theme colour.
inline constexpr u8 kPopupItemMediaIconTint = 1u << 1;
// media_flags bit: a loading placeholder row (a skeleton). It is
// never actionable, draws rounded bars instead of text and needs no media;
// media_variant seeds the bar widths so a row keeps its look between frames.
inline constexpr u8 kPopupItemPlaceholder = 1u << 2;
constexpr bool popup_item_placeholder(const PopupItem& item) noexcept {
    return (item.media_flags & kPopupItemPlaceholder) != 0 && !(item.flags & popup_item_enabled);
}
// media_flags bit with popup_item_avatar: a picture fetched by URL (an app's
// icon, a bot's server or default avatar) under a profile-image key; media_id
// is the URL's hash, media_variant its MediaAttachmentFormat, and the popup's
// owner resolves the URL.
inline constexpr u8 kPopupItemMediaUrl = 1u << 3;
#if defined(MAICORD_TOUCH_SHELL)
// media_flags bit for a touch sheet's row that opens another sheet: a trailing chevron in the place of a check, after
// its leading icon (Discord's "Apps ›").
inline constexpr u8 kPopupItemSheetChevron = 1u << 4;
// media_flags bits for a touch sheet's row with a switch at its end (touch_table.hpp), on with kPopupItemSheetSwitchOn:
// a tap flips it in place (popup_scene_set_item_switch) and the sheet stays (Discord's call sheet: Deafen).
inline constexpr u8 kPopupItemSheetSwitch = 1u << 5, kPopupItemSheetSwitchOn = 1u << 6;
// With kPopupItemSheetSwitch: a checkbox in the switch's place (Discord's attachment sheet: Mark as spoiler), checked
// with kPopupItemSheetSwitchOn; it flips in place as the switch does.
inline constexpr u8 kPopupItemSheetCheckbox = 1u << 7;
#endif
static_assert(__is_trivial(PopupItem) && __is_standard_layout(PopupItem));
static_assert(offsetof(PopupItem, media_flags) == 32 && offsetof(PopupItem, regional_flag) == 34);
static_assert(offsetof(PopupItem, detail) == 40 && offsetof(PopupItem, media_variant) == 56);
static_assert(offsetof(PopupItem, status) == 60 && offsetof(PopupItem, presentation) == 61);

constexpr bool popup_item_menu_row(const PopupItem& item) noexcept {
    constexpr u16 specialized = popup_item_emoji | popup_item_custom_emoji | popup_item_quick_reaction |
                                popup_item_command_category | popup_item_command_section;
    return (item.flags & specialized) == 0;
}
// Rows show their edit-command hint (PopupShortcut) only where a keyboard gives it: never on a touch screen.
inline constexpr bool kPopupShortcutHints = !kUiTouchShell;
// The command picker: discovery (led by its category rail) or query results
// (led by their title). A selected command's option header is not the picker.
constexpr bool popup_items_command_picker(ConstSlice<PopupItem> items) noexcept {
    return items.count && (items[0].flags & (popup_item_command_category | popup_item_command_section));
}
// A loading placeholder row: in the command picker (popup_item_command_row)
// the command skeleton (usage, description and source bars); elsewhere its
// generic Loading row (one 60-120 DIP bar).
PopupItem popup_placeholder_row(u32 action, u32 seed, u16 flags = popup_item_none) noexcept;
// Fills one menu row (every other field zero) from a label, an action and flags; the one shared body of the
// row literals that would each store the zeroed tail fields inline.
void popup_item_set(PopupItem* item, Utf8View label, u32 action, u16 flags = popup_item_none) noexcept;

UiMenuRowPresentation popup_item_menu_presentation(const PopupItem& item) noexcept;

float popup_item_menu_row_height(const PopupItem& item, bool compact = true,
                                 const UiResolvedThemeStyles* styles = nullptr) noexcept;

struct PopupRowWidget {
    UiWidgetHandle widget;
    UiWidgetHandle label;
    u32 source_index;
};

enum class PopupSceneError : u8 { none, invalid_input, capacity, widget, layout };

struct PopupSceneResult {
    PopupSceneError error;
    bool changed;

    constexpr bool ok() const noexcept { return error == PopupSceneError::none; }
};

struct PopupHit {
    u32 action;
    u32 source_index;
    bool inside;
    bool enabled;
};

struct PopupItemLayout {
    const UiLayoutNode* row;
    const UiLayoutNode* label;
    UiRect clip_rectangle;
    bool visible;
};

struct PopupScene {
    UiPopupFeedback feedback;
    bool feedback_reserved;
    bool themed_menu;
    // Header popouts (the server dropdown and its follow-up menus) stay below
    // their anchor, shortened to the space down to the viewport bottom and
    // scrolled internally, never flipping or sliding over the header.
    bool anchored_below;
    u32 source_revision;
    u32 theme_geometry_revision;
    // Borrowed apply-time bank. Specialized command geometry remains independent.
    const UiResolvedThemeStyles* theme_styles;
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet's title (heading-md, centred under its drag handle, or at the sheet's start with sheet_title_start);
    // empty for none. Set before popup_scene_open. Its subtitle (body-md, centred, 4 under it; the voice channel's
    // people); empty for none.
    Utf8View sheet_title, sheet_subtitle;
    bool sheet_title_start;
    // A picture under the title (an attachment's thumbnail in the preview atlas) and its size in pixels; set before
    // popup_scene_open, cleared by popup_scene_close. The sheet shows it aspect-fit (popup_scene_sheet_picture).
    MediaAssetKey sheet_picture;
    u32 sheet_picture_width, sheet_picture_height;
    // The shaped width (DIPs, one line, kPopupSheetButtonTextStyle) of the sheet's filled button's label, which its
    // owner measures before popup_scene_open (shell_text_width); the button centres its icon and label by it.
    float sheet_button_width;
    // Instead of a sheet, an anchored card (Discord's server rail popout, touch_table.hpp's kUiTouchPopout*): its
    // top-left corner and its width (left, top, right), its first row its header. Set before popup_scene_open, cleared
    // by popup_scene_close; empty for a sheet.
    UiRect card;
    // The sheet rows' latest switch flip (popup_scene_set_item_switch), keyed by item index + 1.
    UiTouchSwitchMotion switch_flip;
    // The suggestion card's title over its rows (popup_scene_suggestions; "Emoji matching :sk"); empty for none. Set
    // before popup_scene_open, and before the rows change in place; cleared by popup_scene_close.
    Utf8View suggestion_title;
#endif
    // Optional dormant backing used by initialize_owned: address space is
    // reserved at initialization, pages and arrays are committed when the first
    // popup opens.
    Arena owned_storage;
    UiWidgetManager widgets;
    Slice<PopupItem> items;
    Slice<PopupRowWidget> rows;
    UiWidgetHandle root;
    UiWidgetHandle panel;
    UiRect viewport;
    UiRect anchor;
    UiRect rectangle;
    u64 owner_id;
    u32 item_count;
    u32 selected_index;
    u32 revision;
    u32 opens;
    u32 closes;
    u32 owned_capacity;
    float preferred_width;
    float scroll_offset;
    float scroll_max;
    // The command picker's body scrolls in its owner (virtual rows); the owner
    // publishes its offset and content height here for the thin scrollbar.
    float picker_scroll_offset;
    float picker_scroll_extent;
    PopupKind kind;
    // Set by an owner around the popup_scene_open that rebuilds its own open popup (same kind and owner) for new
    // content: the popup keeps its lifetime (opens), so it does not show its entrance again.
    bool content_update : 1;
    // selected_index came from the pointer, not the keyboard: the picker rail
    // shows no keyboard focus ring for it once the pointer leaves.
    bool prefer_above : 1;
    bool pointer_selection : 1;
    // Some menu row has a leading icon (labels keep the icon column) or a member avatar (glyph rows centre on the
    // avatar column); set when the rows open, so a row's geometry does not scan the list.
    bool icon_column : 1;
    bool avatar_column : 1;
    // Host setting: context menus open as bottom sheets (the touch shell, kUiPopupSheetHandle).
    bool sheets : 1;
    bool active;
    // Occupies the tail padding after active (see the size assert).
    PopupPanelMaterial panel_material;
};
static_assert(sizeof(PopupScene) ==
              ((offsetof(PopupScene, active) + sizeof(bool) + alignof(PopupScene) - 1) /
               alignof(PopupScene)) *
                  alignof(PopupScene));

bool popup_scene_initialize_owned(PopupScene* scene, u32 item_capacity, Slice<UiWidget> widgets,
                                  Slice<UiLayoutNode> layout_nodes) noexcept;
void popup_scene_release(PopupScene* scene) noexcept;
// Reflows an active ordinary menu in place, preserving input/widget identity.
// Paint-only changes and unchanged bank/revision pairs keep retained geometry.
bool popup_scene_bind_theme_styles(PopupScene*, const UiResolvedThemeStyles*) noexcept;
// Autocomplete anchors are the outer composer surface: match its width and
// stay kUiAutocompleteGap above it, shrinking the list to the available height.
// The scroll fractions position the command palette's body and category rail.
PopupSceneResult popup_scene_open(PopupScene* scene, PopupKind kind, u64 owner_id,
                                  const ConstSlice<PopupItem>& items, const UiRect& anchor, const UiRect& viewport,
                                  float preferred_width, bool prefer_above = false,
                                  float grid_scroll_fraction = 0.0f, float category_scroll_fraction = 0.0f,
                                  u32 source_revision = 0,
                                  const UiPopupFeedback* feedback = nullptr) noexcept;
// popup_scene_open for a header popout: always below the anchor, capped to the
// height left below it. A later open with the same anchor (a follow-up menu
// that replaces the popout) keeps this placement.
PopupSceneResult popup_scene_open_below(PopupScene* scene, u64 owner_id, ConstSlice<PopupItem> items,
                                        const UiRect& anchor, const UiRect& viewport, float preferred_width) noexcept;
// A bottom sheet (PopupScene::sheets): a context menu or a popover menu (the account menu, its account switcher) the
// viewport's full width along its bottom edge, a drag handle band this high over the rows, at most 90% of the
// viewport high with the rows scrolling inside; the anchor only names the subject.
inline constexpr float kUiPopupSheetHandle = 16.0f;
#if defined(MAICORD_TOUCH_SHELL)
// Whether the popup opens (or is) an anchored card (PopupScene::card).
inline bool popup_scene_card(const PopupScene& scene) noexcept {
    return scene.card.right > scene.card.left;
}
#endif
// Whether an autocomplete of `items` opens (or is) the touch layout's suggestion card, as the official mobile app shows
// the composer's '@', '#' and ':' lists (PopupScene::sheets; not the command picker): a card as wide as the anchor (the
// composer's box) right above it, inside the viewport (the window clear of the system bars and the keyboard), with
// touch_table.hpp's kUiTouchSuggestion* title and rows and the box's accessory material.
// Never in the desktop clients (MAICORD_TOUCH_SHELL).
inline bool popup_scene_suggestions(const PopupScene& scene, PopupKind kind, ConstSlice<PopupItem> items) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return scene.sheets && kind == PopupKind::autocomplete && !popup_items_command_picker(items);
#else
    static_cast<void>(scene), static_cast<void>(kind), static_cast<void>(items);
    return false;
#endif
}
inline bool popup_scene_suggestions(const PopupScene& scene) noexcept {
    return popup_scene_suggestions(scene, scene.kind, {scene.items.data, scene.item_count});
}
// Whether a popup of `kind` opens as a bottom sheet; never in the desktop clients (MAICORD_TOUCH_SHELL).
inline bool popup_scene_sheet(const PopupScene& scene, PopupKind kind) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return scene.sheets && !popup_scene_card(scene) &&
           (kind == PopupKind::context_menu || kind == PopupKind::popover);
#else
    static_cast<void>(scene), static_cast<void>(kind);
    return false;
#endif
}
// Sizes an open menu to its content, as the official client's menus are: wider (from its preferred width up to
// maximum_width) until each row's label and second line fit on one line, then a second line still too long wraps
// onto up to kUiMenuDetailLinesMaximum lines. Without a measure or for an autocomplete, the command picker or a
// reaction strip it leaves the menu as opened. False when the menu cannot be laid out again.
bool popup_scene_fit_content(PopupScene* scene, UiTextMeasureCache* measure, float maximum_width) noexcept;
UiRect popup_feedback_rectangle(const PopupScene&) noexcept;
// One wheel line of the menu: a compact menu row of its theme.
float popup_scene_scroll_step(const PopupScene&) noexcept;
// The command picker's scrolling body column, after the rail card and its gap
// (empty for any other popup), and its rail card (empty without a rail).
UiRect popup_scene_picker_body(const PopupScene&) noexcept;
UiRect popup_scene_picker_rail(const PopupScene&) noexcept;
bool popup_scene_set_feedback(PopupScene*, const Utf8View& text, bool error = false) noexcept;
// Footer slider track area (empty without a slider) and value update.
UiRect popup_feedback_slider(const PopupScene&) noexcept;
bool popup_scene_set_feedback_slider(PopupScene*, u16 value) noexcept;
bool popup_scene_close(PopupScene* scene) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A sheet row's switch (kPopupItemSheetSwitch) set on or off in place: nothing is laid out again; a change flips it
// (touch_switch.hpp), moved by popup_scene_tick_switch. False for no row.
bool popup_scene_set_item_switch(PopupScene* scene, u32 index, bool on) noexcept;
// Advances a flipped sheet switch to now_ms: true while it moves (the popup needs a frame).
bool popup_scene_tick_switch(PopupScene* scene, u64 now_ms, bool reduced_motion) noexcept;
#endif
// An open popup's panel takes the gradient material (the account menu).
void popup_scene_set_gradient_panel(PopupScene*) noexcept;
PopupHit popup_scene_hit_test(const PopupScene& scene, float x, float y) noexcept;
// Actionable pointer hover transfers focus. Padding, disabled rows and leaving
// the popup clear pointer hover while preserving its visible keyboard selection.
bool popup_scene_set_hover(PopupScene* scene, float x, float y, bool* changed) noexcept;
bool popup_scene_move_selection(PopupScene* scene, i32 direction, bool* changed) noexcept;
// Pages one content viewport without wrapping, preserving visible focus position.
// Command virtual models keep their owner-specific paging policy.
// A quick-reaction strip is one logical paging row; arrows select its reactions.
// The scene is active and its kind scrollable (context menu, autocomplete, popover or settings choice).
bool popup_scene_page_selection(PopupScene* scene, bool reverse, bool* changed) noexcept;
bool popup_scene_scroll(PopupScene* scene, float delta, bool* changed) noexcept;
bool popup_scene_select_index(PopupScene* scene, u32 index, bool* changed) noexcept;
u32 popup_scene_selected_action(const PopupScene& scene) noexcept;
const UiLayoutNode* popup_scene_layout_node(const PopupScene& scene, UiWidgetHandle widget) noexcept;
bool popup_scene_resolve_item_layout(const PopupScene& scene, u32 index, PopupItemLayout* layout) noexcept;
// The rows [*first, *end) that reach into the panel: the others are scrolled out of it. Rows stack in item order, so
// two binary searches find the run; a command picker (rail and body columns) gives every row.
void popup_scene_visible_rows(const PopupScene& scene, u32* first, u32* end) noexcept;
bool popup_scene_menu_row_geometry(const PopupScene& scene, u32 index,
                                   UiMenuRowGeometry* geometry) noexcept;
// The metrics the scene's rows are laid out and painted in: a touch sheet's or an anchored card's (touch_table.hpp's
// rows over the bound theme's styles), a themed menu's theme's, else the defaults.
const UiThemeMetrics& popup_scene_metrics(const PopupScene& scene) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A suggestion card's row picture (a member's avatar, an emoji's image or glyph; a menu glyph beside avatars centres
// on it) in the row `row`: kUiTouchSuggestionPicture square, kUiTouchSuggestionInset in; its label as far again after
// it. Other menus' rows: a 24 DIP picture 8 in, the label 48 in.
inline UiRect popup_suggestion_picture(const UiRect& row) noexcept {
    const float y = (row.top + row.bottom - kUiTouchSuggestionPicture) * .5f;
    return {row.left + kUiTouchSuggestionInset, y, row.left + kUiTouchSuggestionInset + kUiTouchSuggestionPicture,
            y + kUiTouchSuggestionPicture};
}
inline float popup_suggestion_label(const UiRect& row) noexcept {
    return row.left + 2 * kUiTouchSuggestionInset + kUiTouchSuggestionPicture;
}
// A list sheet's header: its picture (a user's avatar, or a server's icon when it has one) and its name in bold beside
// it, kUiTouchHeaderPicture high (touch_table.hpp); never actionable.
constexpr bool popup_item_sheet_header(const PopupItem& item) noexcept {
    return (item.flags & popup_item_group_title) && (item.flags & (popup_item_avatar | popup_item_guild_icon));
}
// A sheet's reaction tiles: its kUiTouchReactionTiles leading popup_item_quick_reaction rows, side by side; a tile
// with a presentation icon (Add reaction) shows its glyph. The nudge under them: a group title with popup_item_emoji,
// its label centred with its link after it, tapped anywhere on its line.
constexpr bool popup_item_sheet_nudge(const PopupItem& item) noexcept {
    return (item.flags & popup_item_group_title) && (item.flags & popup_item_emoji);
}
// A sheet's picture (PopupScene::sheet_picture): aspect-fit in the sheet's width less its card margins and at most
// kUiTouchSheetPictureShare of the viewport high, centred under the title; empty without one.
UiRect popup_scene_sheet_picture(const PopupScene& scene) noexcept;
// A sheet's filled button (UiMenuRowPresentation::sheet_button): its card filled with the danger colour (the only kind
// the sheets use), its icon and label (kPopupSheetButtonTextStyle, PopupScene::sheet_button_width wide) centred as one
// in the on-accent colour, kUiTouchSheetButton high.
inline constexpr u32 kPopupSheetButtonTextStyle = kTextStyleSizeCodeMd | text_style_bold;
constexpr bool popup_item_sheet_button(const PopupItem& item) noexcept {
    return item.presentation.sheet_button;
}
// Orders `count` sheet rows into their cards: a stable sort by `place` (the card in its high four bits, the rank in
// the card in the low four), and a separator on each row that starts a card and on no other.
void popup_items_sheet_cards(Slice<PopupItem> items, u32 count, u8 (*place)(const PopupItem&) noexcept) noexcept;
#endif
inline UiCursor ui_popup_scene_cursor(const PopupScene& scene, float x, float y) noexcept {
    return ui_action_cursor(popup_scene_hit_test(scene, x, y).enabled);
}

} // namespace maicord
