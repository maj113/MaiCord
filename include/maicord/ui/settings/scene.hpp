#pragma once

#include "maicord/ui/shell/page_registry.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/cursor.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/theme/styles.hpp"

namespace maicord {
enum class UiIcon : u8;
struct UiMarkdownBank;
struct UiTextMeasureCache;

enum class UiSettingsControlKind : u8 {
    toggle,
    choice,
    action,
    edit,
    multiline,
    slider,
    palette,
    radio,
    category,
    // A notice row; `checked` marks it as loading (a spinner at its end).
    notice,
    // Joined option buttons at the row end; selected_choice is the pressed one.
    segments,
    // Compact grid of colour squares; colours come from the presentation.
    swatches,
    // A tab bar across the page: choices are the tabs, selected_choice the
    // active one; it activates like segments.
    tabs,
    // A titled group of buttons under the label (choices; the first is
    // primary). The activation's selected_choice is the pressed button.
    buttons,
    // Large captioned colour swatches (choices are the captions; colours
    // through the palette source). An action_label adds a trailing
    // secondary button, reported as choice choices.count.
    colors,
    // One line of critical text under the row before it (a field error).
    error,
    // A status card (page-level state): label is the title, description the meta line, choices the chips
    // (tones in the presentation), action_label the button, detail the caption under it; checked marks a busy
    // state (spinner on the icon tile and in the button), the variant is the tone, enabled the button's state.
    status,
    // A collapsible header (title, meta description, tag chip in detail); checked = expanded. The `plain`
    // presentation makes it a static line of a list (no chevron, not focusable).
    disclosure,
    // Markdown source in description (borrowed until the next revision), parsed while the row is in view;
    // checked = shown in full, else clipped with the detail text as the link that shows it.
    markdown,
    // An info line under a card; action_label is an optional link at its end.
    footnote,
    // Accessibility's preview card (UiSettingsControl::preview): two example messages of yours, then example
    // avatars and a button, drawn with the current accessibility choices. Not focusable; label is "Preview".
    preview
};
// Selection sentinel for palette and radio controls showing no current value.
inline constexpr u32 kUiSettingsNoChoice = ~0u;
// The most swatches a colors row takes: a display name effect has up to five colours.
inline constexpr u32 kUiSettingsColorsMaximum = 5;

// Projection only. The host owns text, selection, IME, editor scrolling and
// geometry lifetime; publish changes through the page content revision.
struct UiSettingsEditor {
    UiEditView view;
    const UiEditGeometry* geometry;
    Utf8View placeholder;
};

// The form geometry the rows read: by default the theme's form metrics.
struct UiSettingsStyle {
    float field_padding, single_height, multiline_height;
};
// Styles come from constants and the theme's clamped tokens; this is the contract they meet.
constexpr bool ui_settings_style_valid(const UiSettingsStyle& s) noexcept {
    return ui_extent_valid(s.field_padding) && ui_extent_valid(s.single_height) &&
           ui_extent_valid(s.multiline_height) && s.field_padding >= 4 && s.field_padding <= 24 &&
           s.single_height >= 32 && s.single_height <= 128 && s.multiline_height >= 96 &&
           s.multiline_height <= 1024 && s.field_padding * 2 < s.multiline_height;
}

struct UiSettingsFooter {
    Utf8View status, save_label, reset_label;
    bool visible, can_save, saving, failed;
};
struct UiSettingsAvatarMedia;
inline constexpr u32 kUiSettingsMaterializedWidgetLimit = 512;
// The scrolling body runs from the form column to this inset from the
// panel's right edge, so its scrollbar sits in a lane right of the column.
inline constexpr float kUiSettingsBodyEdgeInset = 4;
// The column-wide footer bar pads its status text by the leading inset and
// its buttons by the inset from the top, trailing and bottom edges.
inline constexpr float kUiSettingsFooterLeadingInset = 16;
inline constexpr float kUiSettingsFooterInset = 12;

// Immutable projection between update calls. IDs are stable within their page;
// labels, choices and controls are borrowed until update/release. The host owns
// values, persistence and action dispatch, including plugin module callbacks.
// Category rows head the controls that follow; notice rows show status text
// with an optional action button. A single-line edit row's action_label is a
// primary button beside its field (a list search with its create button).
// The preview row's sample (kind preview): the author, the role colour and how it shows, the display mode and the
// accessibility choices the sample follows. The sample is chat text, set in the chat face at text_size; the rest of
// the page keeps the interface's size. Zoom and interface saturation reach it through the theme.
struct UiSettingsPreview {
    Utf8View author, time;
    u32 role_rgb;    // 0xRRGGBB at the user-colour saturation; 0 for none
    u8 role_style;   // 0 on names, 1 a dot before names, 2 not shown
    bool compact;    // Chat Message Display: Compact
    bool reactions;  // Show emoji reactions
    bool underline;  // Always underline links
    float group_gap; // Space Between Message Groups, DIPs
    float text_size; // Text size in chat, DIPs (the chat em); 0 is 16
    // Null, or four avatars drawn over the sample's plain plates: yours (both messages), then the default avatars
    // of the idle, do-not-disturb and mobile-online examples. An unusable entry keeps its placeholder.
    const UiSettingsAvatarMedia* avatars;
};
struct UiSettingsControl {
    u64 id;
    Utf8View label, description;
    UiSettingsControlKind kind;
    bool enabled, checked;
    ConstSlice<Utf8View> choices;
    u32 selected_choice;
    Utf8View action_label;
    const UiSettingsEditor* editor;
    // A second small text of the kinds that have one (status caption, disclosure tag, markdown link,
    // footnote link); a category row's detail is the inline note after its title.
    Utf8View detail;
};

enum class UiSettingsVariant : u8 { standard, primary, critical, positive };
enum UiSettingsPresentationFlag : u8 {
    // Sliders show every choice label as a mark above the bar.
    ui_settings_presentation_marks = 1u << 0,
    // Category rows activate as navigation links (search result groups).
    ui_settings_presentation_link = 1u << 1,
    // Action rows: a drag handle leads the row.
    ui_settings_presentation_grip = 1u << 2,
    // Segments: the tri-state permission switch (deny / neutral / allow).
    ui_settings_presentation_tristate = 1u << 3,
    // Action rows: a circular avatar with the label's initials leads the row.
    ui_settings_presentation_avatar = 1u << 4,
    // The row is drawn as the current selection of a list.
    ui_settings_presentation_selected = 1u << 5,
    // List rows use half the vertical row padding.
    ui_settings_presentation_compact = 1u << 6,
    // Action rows: a leading colour dot (or the avatar fill) resolved through
    // the palette source with kUiSettingsAccentChoice.
    ui_settings_presentation_accent = 1u << 7,
};
// Swatches colours, chip dots and row accents resolve through the bound
// palette source: colors[0] holds 0xRRGGBB; false or zero alpha draws none.
// Chips (action-row choices) ask for their choice index; a "+" label has no dot.
inline constexpr u32 kUiSettingsAccentChoice = 0xFFFF'FFFEu;
// Optional per-control presentation parallel to UiSettingsPageContent::controls.
// default_choice marks a slider's default value; kUiSettingsNoDefault for none. On a touch page an avatar action row's
// default_choice (other than zero and kUiSettingsNoDefault) is its avatar's size in DIPs.
inline constexpr u16 kUiSettingsNoDefault = 0xffff;
inline constexpr u16 kUiSettingsNoMeter = 0xffff;
// A status card's meter that runs without a level (a check in progress).
inline constexpr u16 kUiSettingsIndeterminateMeter = 0xfffe;
// Chip tones of status and disclosure rows, two bits per chip in UiSettingsControlPresentation::chip_tones.
enum UiSettingsChipTone : u8 {
    ui_settings_chip_neutral,
    ui_settings_chip_positive,
    ui_settings_chip_brand,
    ui_settings_chip_warning,
};
enum UiSettingsPresentationMore : u8 {
    // A status row's meter fills its button (a download's progress) instead of showing as a bar.
    ui_settings_more_progress_button = 1u << 0,
    // A disclosure row that is a static line of a list: no chevron, never focusable.
    ui_settings_more_plain = 1u << 1,
    // A status row's meta line is " · "-separated parts, the first one (the identity) bold and bright. The scene
    // flows whole parts left to right and wraps between them, drawing a separator only between parts on one line.
    ui_settings_more_meta_parts = 1u << 2,
    // One cell of a grid: consecutive cell rows flow into lines of default_choice columns (at least one), cells of
    // a line sharing its height. An edit cell (a Server Profile trait) has a leading button showing its detail text
    // (an emoji; empty shows a placeholder glyph) and, when action_label is set, a trailing clear button inside its
    // field: pointer activations report the clear button as choice 0 and the leading one as choice 1. An action cell
    // (a game tile) is a cover (its avatar media, drawn square) with the label under it and, when checked, a check.
    ui_settings_more_cell = 1u << 3,
    // Swatches drawn as profile-banner tiles: five to a line, each the radial banner gradient of its colour.
    ui_settings_more_banner_tiles = 1u << 4,
    // Swatches drawn as glyph tiles (UiSettingsPageContent::glyph_tiles from default_choice on, one per choice):
    // each the tile's icon outlined in its ink over its fill, with an optional corner mark (a lock on a badge the
    // server has not unlocked). A disabled row dims its tiles.
    ui_settings_more_glyphs = 1u << 5,
    // An avatar action row that previews a name in chat: never focusable and never highlighted, its label (the
    // name, in the accent colour) followed by a server tag chip: the detail text led by the glyph tile at
    // default_choice; the description is the message under it.
    ui_settings_more_name_tag = 1u << 6,
    // With banner tiles: the last tile uploads a picture (a Discoverable server's custom banner). The row's avatar
    // media, when set, covers it, else an image glyph shows; a pencil sits over it either way.
    ui_settings_more_upload_tile = 1u << 7,
};
// Action rows' choices become chips under the text.
struct UiSettingsControlPresentation {
    UiSettingsVariant variant;
    u8 flags;
    u16 default_choice;
    u16 chip_tones;
    // UiIcon + 1 (zero: none) of a status tile, or of a palette's last tile when the palette leaves it
    // unresolved (an action tile such as Browse, drawn as this icon on a neutral surface).
    u8 icon_plus_one;
    u8 more;
};

// Real image for an avatar row. An invalid key keeps the initials placeholder.
// The hash (CDN asset hash, e.g. "a_" + 32 hex) is copied so the host's
// user cache may change while the page borrows this record. A profile_image
// key may instead name its picture by a full URL (url, borrowed like the
// page's labels): a game's cover from the CDN.
inline constexpr u32 kUiSettingsAvatarHashBytes = 34;
struct UiSettingsAvatarMedia {
    MediaAssetKey key;
    u8 hash_bytes;
    char hash[kUiSettingsAvatarHashBytes];
    Utf8View url;
};

// Administration list rows (UiSettingsPageContent::list_items), by style:
// row: an action row as a table row. The lead glyph (tinted with the row
// accent), a lock when locked, the label, a count column (choices[0], then
// count_icon) and up to two trailing icon buttons shown on hover or focus.
// card: a raised action row with a lead tile, label, description and a
// chevron. header: a category row naming the count column (choices[0]),
// aligned with the rows below it. UiIcon::count leaves a glyph out; set
// every icon of a styled entry. Pointer activations of a row report the part
// (UiSettingsListPart) in selected_choice; the keyboard reports the row.
enum class UiSettingsListStyle : u8 { none, row, card, header };
enum UiSettingsListPart : u32 { ui_settings_list_row, ui_settings_list_count, ui_settings_list_action };
inline constexpr u32 kUiSettingsListActions = 2;
struct UiSettingsListItem {
    UiSettingsListStyle style;
    UiIcon lead, count_icon;
    UiIcon actions[kUiSettingsListActions];
    bool locked;
};

// One glyph tile (ui_settings_more_glyphs, the name tag chip's badge): an icon
// stroked in ink (0xRRGGBB) over closed shapes filled with fill, and a mark
// (UiIcon::count for none) in the tile's top end corner. A tile whose media names
// a picture by URL (a profile_image key with its url) is that picture instead of
// the icon once the renderer holds it (UiSettingsMediaResidency): a square
// kUiSettingsGlyphImageDips wide on a tile, kUiBadgeCompactIcon on the chip.
// Until then, and for a picture that fails, the icon shows.
inline constexpr float kUiSettingsGlyphImageDips = 32;
struct UiSettingsGlyphTile {
    u32 ink, fill;
    UiIcon icon, mark;
    UiSettingsAvatarMedia media;
};

inline constexpr u32 kUiSettingsPageFormat = 0x53544731u;
// UiPage.context must point to this type for registries passed to this scene.
// Bump revision after replacing descriptors, text, choices or control values.
// Unregister the page/owner before freeing this object or any borrowed data.
struct UiSettingsPageContent {
    Utf8View title, description;
    ConstSlice<UiSettingsControl> controls;
    u32 revision;
    u32 format = kUiSettingsPageFormat;
    // Style is validated and copied as a whole. Invalid styles use the safe
    // shared default. Absence retains existing settings page geometry.
    const UiSettingsStyle* style = nullptr;
    const UiSettingsFooter* footer = nullptr;
    // Null, or one entry per control.
    const UiSettingsControlPresentation* presentation = nullptr;
    // Null, or one live level per control in slider steps: a slider with a
    // level other than kUiSettingsNoMeter shows it as a meter behind its thumb
    // (lit strongly past the thumb); an action row shows its level, in
    // thousandths, as a progress bar under its text. Read at paint; request a
    // frame on change (an action row's bar also changes its height, so
    // publish a revision when one appears or goes).
    const u16* meters = nullptr;
    // Null, or one entry per control: avatar rows whose key (user avatar or
    // server icon) is valid draw the resident image over their initials. Bump
    // revision when an entry changes.
    const UiSettingsAvatarMedia* avatar_media = nullptr;
    // Customization sections (the profile editor): rows are
    // sections with no card, each closed by a divider 24 DIP below it; error
    // rows stay with the section above. A multiline row's action_label is a
    // counter inside its field (critical variant: over the limit).
    bool sectioned = false;
    // A host-drawn column (the profile preview card) beside the rows from
    // aside_row on. When the column is too narrow for both, the aside sits
    // above that row instead. aside_height excludes the heading line.
    float aside_width = 0, aside_height = 0;
    u32 aside_row = 0;
    Utf8View aside_label{};
    // Null, or one entry per control (UiSettingsListItem).
    const UiSettingsListItem* list_items = nullptr;
    // A host page: the scene keeps the modal, sidebar, close button and focus zones but draws no title,
    // subtitle or rows; the host draws the column (ui_settings_scene_host_rect) and owns its scrolling and
    // inner focus (the store pages). `wide` takes the store column: from the panel's padding to 16 DIP before
    // the close button, at most kUiSettingsWideMaximum.
    bool host = false;
    bool wide = false;
    // Null, or the glyph tiles the rows index (ui_settings_more_glyphs, ui_settings_more_name_tag).
    const UiSettingsGlyphTile* glyph_tiles = nullptr;
    u32 glyph_tile_count = 0;
    // The sample of the page's preview row (kind preview); null on pages without one.
    const UiSettingsPreview* preview = nullptr;
#if defined(MAICORD_TOUCH_SHELL)
    // A touch page that asks one thing (a QR code login's confirmation, its result): its status row is the page's
    // centre, a large round glyph tile over its title, its text and its detail (a warning, in the critical colour),
    // centred and with no card (a checked row's tile a spinner). The footer's save is a full-width primary button at
    // the page's bottom, its reset (when labelled) a text button under it, instead of a save in the header.
    bool touch_hero = false;
#endif
};

enum class UiSettingsTargetKind : u8 {
    none,
    page,
    control,
    close,
    save,
    reset,
    search,
    search_clear,
    action,
    // The inner focus of a host page: one stop of the panel zone, control_id the host's own id.
    host
};
struct UiSettingsTarget {
    UiSettingsTargetKind kind;
    UiPageKey page;
    u64 control_id;
};
constexpr bool ui_settings_target_equal(const UiSettingsTarget& a, const UiSettingsTarget& b) noexcept {
    return a.kind == b.kind && ui_page_key_equal(a.page, b.page) && a.control_id == b.control_id;
}

struct UiSettingsActivation {
    UiSettingsTarget target;
    UiSettingsControlKind kind;
    bool checked;
    u32 selected_choice;
};

struct UiSettingsControlGeometry {
    UiSettingsTarget target;
    UiWidgetReference owner;
    UiRect control, field, text, clip;
    bool enabled, multiline;
};
struct UiSettingsSliderGeometry {
    UiSettingsControlGeometry control;
    UiRect track, thumb;
};
// Arrows step by one; Page keys by ui_slider_page_step on sliders and by
// one on option rows.
enum class UiSettingsSliderKey : u8 { decrease, increase, home, end, page_decrease, page_increase };
struct UiSettingsPaletteSource {
    void* context;
    bool (*resolve)(void*, u64 control_id, u32 choice, BackgroundTheme*) noexcept;
    u64 revision;
};
static_assert(sizeof(UiSettingsPaletteSource) == 24);

// Modal presents the sidebar and panel inside a rounded dialog over a scrim;
// layer fills the viewport (channel settings). Dialog is a single-page form
// (rules, reports, events, custom status): a compact centred dialog without
// sidebar or search, sized to its content, with a footer band for its actions.
enum class UiSettingsPresentation : u8 { layer, modal, dialog };
inline constexpr float kUiSettingsDialogWidth = 600;
inline constexpr float kUiSettingsDialogPadding = 24;
// Space below the last row of a dialog's body before its footer band.
inline constexpr float kUiSettingsDialogBodyEnd = 8;
// Sidebar data. Page entries reference registered pages; action entries
// report UiSettingsTargetKind::action with their id. Labels are borrowed.
enum class UiSettingsNavKind : u8 {
    header,
    page,
    separator,
    action,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch list's banner over its groups (Discord mobile's Server Settings): the server's icon centred, an
    // image badge at its corner and the label (the server's name) under it. It reports its action as an action
    // entry does; the picture is the scene's stack_banner_media.
    banner
#endif
};
// A badge on a page entry: none, an attention dot, or a count.
inline constexpr u16 kUiSettingsNavDot = 0xffff;
struct UiSettingsNavEntry {
    UiSettingsNavKind kind;
    bool destructive;
    UiIcon icon;
    Utf8View label;
    UiPageKey page;
    u64 action;
    // Pinned entries sit in the sidebar's foot under a hairline and do not scroll with the others.
    bool pinned;
    u16 badge;
    // A page entry also shows selected while this page (one of its subpages) is the one shown.
    UiPageKey subpage;
#if defined(MAICORD_TOUCH_SHELL)
    // On the touch shell's list, the row's current value at its end before the chevron ("Dark").
    Utf8View value;
#endif
};
inline constexpr u32 kUiSettingsNavigationMaximum = 48;

// Narrowest layer sidebar (channel and server settings at the minimum window).
inline constexpr float kUiSettingsLayerMinimumSidebar = 176;
struct UiSettingsModalLayout {
    UiRect modal, sidebar, panel, column, close;
    bool compact;
};
// The widest store column; wide pages take the panel's padding to 16 DIP before the close button.
inline constexpr float kUiSettingsWideMaximum = 1040;
UiSettingsModalLayout ui_settings_modal_layout(const UiSettingsLayoutTokens&, const UiRect& viewport,
                                               UiSettingsPresentation, bool wide = false) noexcept;
// Dialogs: shrinks a non-compact layout to the content height (title through
// footer band) and re-centres it vertically; taller content keeps the full
// height and scrolls its body.
void ui_settings_dialog_fit(UiSettingsModalLayout*, const UiRect& viewport, float content_height) noexcept;

struct UiSettingsAnimation {
    u64 control_id, started_ms;
    bool checked;
};

// The selection plate of one segments row sliding from the option it left (paint only; one row at a time).
// control_id 0 is idle. `memory` holds what the scene last showed selected in the page's segments rows, so a
// projection that changes one starts the slide without the host saying so.
inline constexpr u32 kUiSettingsSegmentMemory = 16;
struct UiSettingsSegmentMotion {
    UiMotionTransition transition;
    u64 control_id;
    u32 from;
    u64 memory_ids[kUiSettingsSegmentMemory];
    u8 memory_choices[kUiSettingsSegmentMemory];
    u8 memory_count;
};

struct UiResolvedThemeStyles;
struct UiSettingsScene {
    // The host's text cache; null keeps the per-character estimate.
    UiTextMeasureCache* measure;
    const UiResolvedThemeStyles* theme_styles;
    u32 theme_geometry_revision, projected_theme_geometry_revision;
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiPageRegistry* registry;
    UiSettingsPageContent content;
    UiPageKey selected_page;
    UiSettingsTarget focus;
    UiWidgetHandle sidebar, body, title, description, close;
    UiWidgetHandle footer_status, footer_save, footer_reset;
    UiSettingsStyle style;
    UiSettingsFooter footer;
    u64 layout_signature, page_generation;
    UiRect viewport;
    float sidebar_offset, content_offset;
    u32 capacity, prefix_capacity, registry_revision, content_revision, revision;
    // The generation of the text cache when the scene measured its row heights.
    u32 rows_measure_generation;
    bool active, focus_visible;
    // A widget could not be added during the last build.
    bool build_failed;
    UiSettingsPaletteSource palette;
    u32 palette_hovered_index = ~u32{0};
    UiSettingsPresentation presentation;
    bool reduced_motion;
    // Unsaved-changes bar motion in padding: shake offset in 1/16 DIP and
    // alert tint in 1/255; the drop marker sits below its row when set.
    i16 footer_shift_q;
    u8 footer_alert_q;
    bool drop_after;
    UiWidgetHandle search_field;
    ConstSlice<UiSettingsNavEntry> navigation;
    u32 navigation_revision, projected_navigation_revision;
    UiSettingsEditor search;
    UiSettingsModalLayout layout;
    u64 flash_control, clock_ms;
    float flash;
    UiSettingsAnimation animation;
    UiSettingsSegmentMotion segment;
    // Button hover colour fades (kUiMotionHover), keyed by widget handle; ticked with the scene clock.
    UiMotionHover hover_motion;
    // Counts activations of an inactive scene; retained across release.
    u64 opens;
    // Paint-only changes (toggle motion, flash) that need no text or layout.
    u32 motion_revision;
    // Drag feedback by control index + 1 (zero is none): the dragged row is
    // tinted and a line marks the drop edge.
    u16 drag_row, drop_row;
    // The shared loading spinner's phase (host frame clock; paint only).
    u8 spinner_phase;
    // Control index the focus last sat on: where it lands when that control is removed.
    u32 focus_row;
    // The first control whose row is materialized as a widget.
    u32 rows_first;
    // Retained markdown blocks of the page's markdown rows (allocated on first use); freed when the scene releases.
    mutable UiMarkdownBank* markdown;
    // The modal sidebar's last lines, under its pinned rows (the build and system, as the official client's version
    // info): borrowed, at most kUiSettingsNavigationNoteLines '\n'-separated lines.
    Utf8View navigation_note;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's settings pages (ui/shell/touch_stack.hpp), a compact modal laid out as two pages: the list of
    // sections (a page header with its back button and title, the search field, the sidebar) and the section (the
    // panel), each stack_width wide, at stack_list and stack_section from the viewport's left, clear of the viewport's
    // top and bottom by stack_top and stack_bottom (the system bars, which the pages' background still fills). A query
    // shows its results on the list's page, under the field. Beside: both pages show side by side (a tablet's width),
    // so the section has no back button. Zero width: the presentation's own layout; an Android build has no other
    // layout than the pages (ui_settings_scene_update lays a scene without them out beside).
    float stack_width, stack_list, stack_section, stack_top, stack_bottom;
    bool stack_beside;
    // A touch screen (set by the host before the first update): the search field shows no keyboard shortcut hint.
    bool touch;
    // The list page's title (empty: "Settings"), the host's own (Server Settings, Channel Settings). Outside Settings
    // itself (the modal presentation) the pages' titles are centred, as Discord's.
    Utf8View stack_title;
    // The banner entry's picture (UiSettingsNavKind::banner): the server's icon, drawn when resident.
    UiSettingsAvatarMedia stack_banner_media;
    // A touch page's switches as the last projection showed them: the on ones by their order on the page (the first
    // 64) and a hash of their ids. A switch that changed since flips (animation) without the host saying so.
    u64 toggle_on, toggle_ids;
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
// Whether the touch shell's pages have a list of sections; a single page (a dialog) lies with its list past the strip
// (two pages or more from the page's left).
constexpr bool ui_settings_scene_stack_paged(const UiSettingsScene& scene) noexcept {
    return scene.stack_width > 0 && scene.stack_list < 2 * scene.stack_width;
}
#endif
// Whether the touch list shows its banner (UiSettingsNavKind::banner), whose badge goes over its picture
// (ui_settings_scene_paint_cell_marks). Off the touch shell there is none.
inline bool ui_settings_scene_banner([[maybe_unused]] const UiSettingsScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    for (u32 i = 0; i < scene.navigation.count; ++i)
        if (scene.navigation[i].kind == UiSettingsNavKind::banner) return true;
#endif
    return false;
}
inline constexpr u32 kUiSettingsNavigationNoteLines = 3;
void ui_settings_scene_set_navigation_note(UiSettingsScene*, Utf8View note) noexcept;
// True while the page shows a loading notice, whose spinner needs the clock.
bool ui_settings_scene_spinner_visible(const UiSettingsScene&) noexcept;

// Lazy one-allocation retained scene. Only viewport rows and two spacers per
// list are materialized; inactive scenes have no widget allocation. UI thread.
bool ui_settings_scene_bind_theme_styles(UiSettingsScene*, const UiResolvedThemeStyles*) noexcept;
// Binds the host's text cache (kept across release); layout then measures instead of estimating.
bool ui_settings_scene_bind_measure(UiSettingsScene*, UiTextMeasureCache*) noexcept;
// A host page's column: the rectangle the host draws in (in page coordinates, under the title band's
// place) and its clip (the panel's body, reaching ui_settings_focus_reach past the column's start and top so
// focus rings at those edges stay whole). False when the page is not a host page or the scene is inactive.
bool ui_settings_scene_host_rect(const UiSettingsScene&, UiRect* page, UiRect* clip) noexcept;
bool ui_settings_scene_update(UiSettingsScene* scene, UiPageRegistry* registry, const UiRect& viewport) noexcept;
// The page check ui_settings_scene_update applies; owners use it to tell a
// malformed projection apart from a transient (viewport) rejection.
bool ui_settings_page_content_valid(const UiSettingsPageContent& content) noexcept;
void ui_settings_scene_release(UiSettingsScene* scene) noexcept;
UiSettingsTarget ui_settings_scene_hit_test(const UiSettingsScene& scene, float x, float y) noexcept;
UiSettingsTarget ui_settings_scene_focused(const UiSettingsScene& scene) noexcept;
bool ui_settings_scene_focus(UiSettingsScene* scene, UiSettingsTarget target) noexcept;
bool ui_settings_scene_move_focus(UiSettingsScene* scene, bool reverse) noexcept;
// Modal keyboard zones: search, sidebar, panel and close. Tab moves between
// zones; arrows move within the sidebar or between panel rows.
enum class UiSettingsFocusZone : u8 { none, search, sidebar, panel, close };
UiSettingsFocusZone ui_settings_scene_focus_zone(const UiSettingsScene&) noexcept;
bool ui_settings_scene_move_zone(UiSettingsScene* scene, bool reverse) noexcept;
bool ui_settings_scene_move_within(UiSettingsScene* scene, bool reverse) noexcept;
void ui_settings_scene_set_focus_visible(UiSettingsScene* scene, bool visible) noexcept;
bool ui_settings_scene_scroll(UiSettingsScene* scene, bool sidebar, float delta) noexcept;
// The region the sidebar (or the page) scrolls under the wheel: its rows and its scrollbar. False when inactive.
bool ui_settings_scene_scroll_viewport(const UiSettingsScene& scene, bool sidebar, UiRect* viewport) noexcept;
UiScrollbarGeometry ui_settings_scene_scrollbar(const UiSettingsScene& scene, bool sidebar) noexcept;
// Builds a semantic request; never mutates settings or invokes module code.
// Page selection and close are also returned to the host as target kinds.
bool ui_settings_scene_activation(const UiSettingsScene& scene, const UiSettingsTarget& target, bool reverse,
                                  UiSettingsActivation* activation) noexcept;
// Borrowed descriptor and value anchor for host-owned native controls. Reject
// stale scenes; descriptor remains immutable until its content revision changes.
const UiSettingsControl* ui_settings_scene_control(const UiSettingsScene&, const UiSettingsTarget&,
                                                   u32* index = nullptr) noexcept;
bool ui_settings_scene_control_anchor(const UiSettingsScene&, const UiSettingsTarget&, UiRect*) noexcept;
// Full field/text coordinates plus exact visible clip. A field clipped away
// by the scrolling body or sticky footer has no geometry/input target.
bool ui_settings_scene_control_geometry(const UiSettingsScene&, const UiSettingsTarget&,
                                        UiSettingsControlGeometry*) noexcept;
// Only inline edit/multiline fields participate, never their labels or footer.
bool ui_settings_scene_editor_hit(const UiSettingsScene&, float x, float y,
                                  UiSettingsControlGeometry*) noexcept;
void ui_settings_scene_bind_palette(UiSettingsScene*, UiSettingsPaletteSource) noexcept;
bool ui_settings_scene_slider_geometry(const UiSettingsScene&, const UiSettingsTarget&,
                                       UiSettingsSliderGeometry*) noexcept;
bool ui_settings_scene_slider_hit(const UiSettingsScene&, const UiSettingsTarget&, float x, float y) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// On the touch shell's pages a slider has − and + at its track's ends: -1 or 1 when the point is on one, else 0.
int ui_settings_scene_slider_step(const UiSettingsScene&, const UiSettingsTarget&, float x, float y) noexcept;
#endif
bool ui_settings_scene_slider_pointer(const UiSettingsScene&, const UiSettingsTarget&, float x,
                                      UiSettingsActivation*) noexcept;
bool ui_settings_scene_slider_key(const UiSettingsScene&, const UiSettingsTarget&, UiSettingsSliderKey,
                                  UiSettingsActivation*) noexcept;
// The option under the pointer, by the row's kind: a palette's swatch, a radio option, an option of a segments,
// swatches, tabs, buttons or colors row, a list row's part (UiSettingsListPart), or an edit row's button (choice 0;
// an edit cell's leading button is choice 1).
bool ui_settings_scene_choice_pointer(const UiSettingsScene&, const UiSettingsTarget&, float x, float y,
                                      UiSettingsActivation*) noexcept;
bool ui_settings_scene_palette_hover(UiSettingsScene*, const UiSettingsTarget&, float x, float y) noexcept;
// Notice and action rows activate only on their button (list rows on the
// whole row); edit rows with an action_label on the button beside the field.
bool ui_settings_scene_button_hit(const UiSettingsScene&, const UiSettingsTarget&, float x, float y) noexcept;
// Full rectangle of one option of a radio or segments row, or one part of a
// list row (what the pointer helpers above hit-test); false for other kinds
// or an unmaterialized row.
bool ui_settings_scene_choice_rectangle(const UiSettingsScene&, const UiSettingsTarget&, u32 choice, UiRect*) noexcept;
bool ui_settings_scene_grip_hit(const UiSettingsScene&, const UiSettingsTarget&, float x, float y) noexcept;
// Materialized row nearest to y and whether y falls in its lower half.
bool ui_settings_scene_drop_target(const UiSettingsScene&, float y, u64* control_id, bool* after) noexcept;
// Drag feedback for list reordering; zero ids clear it.
void ui_settings_scene_set_drag(UiSettingsScene*, u64 dragged, u64 drop_control, bool after) noexcept;
// Unsaved-changes bar shake offset (DIPs) and alert tint in [0, 1].
bool ui_settings_scene_set_footer_motion(UiSettingsScene*, float shift, float alert) noexcept;

// Modal chrome and host-driven state. All return whether anything changed.
bool ui_settings_scene_set_presentation(UiSettingsScene*, UiSettingsPresentation) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Lays the scene out as the touch shell's settings pages (see UiSettingsScene::stack_width; width 0 ends it), from
// the next update on. The sidebar's sections are then a touch target high, and the close button is the section's back
// button at its top left. Returns whether anything changed.
bool ui_settings_scene_set_stack(UiSettingsScene*, float width, float list, float section, float top, float bottom,
                                 bool beside) noexcept;
// The list page's header, as the touch shell's page headers: a touch target high, its back button a touch target wide
// at its start (it hit tests as close, as the section's back button does), then the title. Empty outside the pages.
UiRect ui_settings_scene_stack_header(const UiSettingsScene&) noexcept;
UiRect ui_settings_scene_stack_back(const UiSettingsScene&) noexcept;
#endif
bool ui_settings_scene_bind_navigation(UiSettingsScene*, ConstSlice<UiSettingsNavEntry>, u32 revision) noexcept;
// The host owns query text and editing; geometry comes from the renderer.
bool ui_settings_scene_set_search(UiSettingsScene*, const UiSettingsEditor&) noexcept;
bool ui_settings_scene_search_geometry(const UiSettingsScene&, UiSettingsControlGeometry*) noexcept;
// Tints a control row; strength 0 removes the flash.
bool ui_settings_scene_set_flash(UiSettingsScene*, u64 control_id, float strength) noexcept;
// Starts the thumb animation of a toggled switch. Ticks advance the clock;
// tick returns whether a frame is needed.
bool ui_settings_scene_animate_toggle(UiSettingsScene*, const UiSettingsTarget&, bool checked, u64 now_ms) noexcept;
bool ui_settings_scene_tick(UiSettingsScene*, u64 now_ms, bool reduced_motion) noexcept;
bool ui_settings_scene_animating(const UiSettingsScene&) noexcept;
// Scrolls a control into view (with padding) without changing focus.
bool ui_settings_scene_reveal(UiSettingsScene*, const UiSettingsTarget&) noexcept;

struct UiSettingsPaintRanges {
    // Quads drawn with the modal transform; the scrim precedes them.
    u32 modal_first_quad, modal_end_quad;
};
bool ui_settings_scene_page_owner(const UiSettingsScene&, UiWidgetReference) noexcept;
// The host-drawn aside (UiSettingsPageContent::aside_*) in page coordinates:
// its heading line, its card and the visible clip. False when the page has none or it is out of view.
bool ui_settings_scene_aside(const UiSettingsScene&, UiRect* heading, UiRect* card, UiRect* clip) noexcept;
// Whether a card the host laid out in the aside (at `anchor`, clipped to `clip`; `shown` while it draws) is where the
// scene's aside is now: the scene lays out again with its host's pane spaces, which the touch stack changes when its
// page settles, and a card left where it was draws off its page until the host lays it out once more.
bool ui_settings_scene_aside_holds(const UiSettingsScene&, const UiRect& anchor, const UiRect& clip, bool shown) noexcept;
// Visible avatar rows with media and glyph tiles with a picture (UiSettingsGlyphTile::media), in page coordinates
// (before the modal layer transform), one each call; false after the last one.
struct UiSettingsAvatarGeometry {
    const UiSettingsAvatarMedia* media;
    UiWidgetReference owner;
    UiRect avatar, clip;
    // A cell's cover: a rounded rectangle (radius) instead of a circle; cover: the picture fills the rectangle
    // keeping its aspect, cropped to it (a banner upload tile). A glyph tile's picture is a tile with no radius.
    bool tile, cover;
    float radius;
    // 1, or a disabled row's dimming (a glyph tile's picture).
    float opacity;
};
// Start each walk from a fresh cursor (`UiSettingsAvatarCursor cursor;`). The first call builds the layout tokens
// and keeps them here for the rest of the walk.
struct UiSettingsAvatarCursor {
    u32 at = 0;
    UiSettingsLayoutTokens tokens;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch list's banner picture went out (it leads the walk).
    bool banner = false;
#endif
};
bool ui_settings_scene_next_avatar(const UiSettingsScene&, UiSettingsAvatarCursor* cursor,
                                   UiSettingsAvatarGeometry*) noexcept;
// What sits over the avatar media of grid cells and an upload tile (drawn after it): a game tile's hover outline or
// focus ring and the check of a chosen one; the upload tile's shade and pencil.
bool ui_settings_scene_paint_cell_marks(const UiSettingsScene& scene, const Theme& theme, PaintStream* paint) noexcept;
// Whether the renderer holds the picture of a key (as ui_settings_scene_next_avatar's consumers draw it). A glyph
// tile whose picture is held leaves its icon out; without a source every tile shows its icon.
struct UiSettingsMediaResidency {
    bool (*resident)(const void* context, const MediaAssetKey& key);
    const void* context;
};
bool ui_settings_scene_paint(const UiSettingsScene& scene, const Theme& theme, PaintStream* paint,
                             u32 dpi = 96, UiSettingsPaintRanges* ranges = nullptr,
                             const UiSettingsMediaResidency* residency = nullptr) noexcept;
bool ui_settings_scene_text_output(const UiSettingsScene& scene, const Theme& theme,
                                   UiTextOutput* stream) noexcept;
// Settings rows activate only on their actual control: action/notice rows on
// the button, option rows on an option, editors inside their field. Grips and
// an active list drag present the move shape.
UiCursor ui_settings_scene_cursor(const UiSettingsScene& scene, float x, float y, bool dragging = false) noexcept;

} // namespace maicord

static_assert(sizeof(maicord::UiSettingsStyle) == 12);
static_assert(sizeof(maicord::UiSettingsControl) == 112);
static_assert(sizeof(maicord::UiSettingsControlPresentation) == 8);
