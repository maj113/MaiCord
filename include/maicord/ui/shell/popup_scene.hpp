#pragma once
#include "maicord/ui/layout/surface_geometry.hpp"
#include "maicord/ui/widgets/menu_row.hpp"
#include <stddef.h>

#include "maicord/core/arena.hpp"
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/ui/core/cursor.hpp"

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
// The command picker (the application command browser): a fixed
// 420-DIP panel; a rail card of 32-DIP section icons 40 DIPs apart below an
// 8-DIP lead, with 8 more DIPs and a divider before Built-in, inset from the
// panel's left, top and bottom edges by the composer's 8-DIP gap (the body
// starts the same gap after the card); a body of
// 32-DIP section headers and 56-DIP rows inset 8 DIPs, sections 16 DIPs apart.
// Query results drop the rail: a 40-DIP title, then the rows.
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
// The generic autocomplete row and its Loading row.
inline constexpr float kCommandGenericRowHeight = 36.0f;
inline constexpr float kCommandGenericLoadingHeight = 40.0f;

enum class PopupKind : u8 {
    none,
    context_menu,
    autocomplete,
    popover,
    tooltip,
    settings_choice,
};
enum class PopupPanelMaterial : u8 {
    tinted,
    gradient
};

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
static_assert(__is_trivial(PopupItem) && __is_standard_layout(PopupItem));
static_assert(offsetof(PopupItem, media_flags) == 32 && offsetof(PopupItem, regional_flag) == 34);
static_assert(offsetof(PopupItem, detail) == 40 && offsetof(PopupItem, media_variant) == 56);
static_assert(offsetof(PopupItem, status) == 60 && offsetof(PopupItem, presentation) == 61);

constexpr bool popup_item_menu_row(const PopupItem& item) noexcept {
    constexpr u16 specialized = popup_item_emoji | popup_item_custom_emoji | popup_item_quick_reaction |
                                popup_item_command_category | popup_item_command_section;
    return (item.flags & specialized) == 0;
}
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
void popup_item_set(PopupItem* item, Utf8View label, u32 action, u16 flags = popup_item_none,
                    u16 shortcut = popup_shortcut_none) noexcept;

UiMenuRowPresentation popup_item_menu_presentation(const PopupItem& item) noexcept;

float popup_item_menu_row_height(const PopupItem& item, bool compact = true,
                                 const UiResolvedThemeStyles* styles = nullptr) noexcept;

struct PopupRowWidget {
    UiWidgetHandle widget;
    UiWidgetHandle label;
    u32 source_index;
};

enum class PopupSceneError : u8 {
    none,
    invalid_input,
    capacity,
    widget,
    layout,
};

struct PopupSceneResult {
    PopupSceneError error;
    bool changed;

    constexpr bool ok() const noexcept {
        return error == PopupSceneError::none;
    }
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
    UiRect visible_rectangle;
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
    // selected_index came from the pointer, not the keyboard: the picker rail
    // shows no keyboard focus ring for it once the pointer leaves.
    bool prefer_above : 1;
    bool pointer_selection : 1;
    // Some menu row has a leading icon (labels keep the icon column) or a member avatar (glyph rows centre on the
    // avatar column); set when the rows open, so a row's geometry does not scan the list.
    bool icon_column : 1;
    bool avatar_column : 1;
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
PopupSceneResult popup_scene_open_below(PopupScene* scene, PopupKind kind, u64 owner_id,
                                        ConstSlice<PopupItem> items, const UiRect& anchor, const UiRect& viewport,
                                        float preferred_width) noexcept;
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
bool popup_scene_set_panel_material(PopupScene*, PopupPanelMaterial) noexcept;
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
inline UiCursor ui_popup_scene_cursor(const PopupScene& scene, float x, float y) noexcept {
    return ui_action_cursor(popup_scene_hit_test(scene, x, y).enabled);
}

} // namespace maicord
