#pragma once

#include "maicord/ui/settings/scene.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/core/visit_ref.hpp"
#include "maicord/ui/widgets/kit.hpp"
#include "maicord/ui/widgets/kit_markdown.hpp"
#include "maicord/ui/core/scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/controls/touch_switch.hpp"
#endif

namespace maicord::settings_scene_detail {

enum class EntryRole : u8 { normal, nav, row, footer_status };
struct Entry {
    UiSettingsTarget target;
    u32 source_index;
    EntryRole role;
};

// Customization geometry (profile editor): tab bar items (20 DIP
// labels over 16 DIP padding and a hairline, then a 16 DIP margin), section
// dividers 24 DIP below their section, captioned 69x50 swatches and the
// aside column (300 DIP beside the form with a 36 DIP gap).
constexpr float kTabBarHeight = 37, kTabBarMargin = 16, kTabGap = 32;
constexpr float kSectionGap = 24;
constexpr float kColorSwatchWidth = 69, kColorSwatchHeight = 50, kColorSwatchGap = 16, kColorCaption = 20;
// A colours row narrower than its swatches: the swatches narrow to share it. A trailing button without room after
// them goes kColorButtonGap under the captions.
constexpr float kColorButtonGap = 8;
// kAsideFormMaximum: a form beside its aside stops this wide (the official Server Profile form), the aside following
// it at kAsideGap; only a wide page has room past it.
constexpr float kAsideGap = 36, kAsideFormMinimum = 280, kAsideFormMaximum = 525, kAsideHeadingGap = 8;
#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's settings pages (UiSettingsScene::stack_width) take Discord Android's table rows
// (ui/theme/touch_table.hpp): the list's sections are 56-DIP rows in cards 16 from the page's sides, their glyph 24
// wide 16 in (the label 56 in), under a 40-DIP search field; a section's rows sit in cards of radius 12 16 from the
// sides, at least a row high, with the touch switch and radio. The layout (SceneTokens), the paint and the text take
// the same metrics. An Android build has no other layout: there stacked() is a constant, so the desktop's sidebar,
// modal and section chrome compile out of the image (ui_settings_scene_update lays every scene out as the pages).
inline bool stacked(const UiSettingsScene& scene) noexcept {
    if constexpr (kUiTouchShell)
        return static_cast<void>(scene), true;
    else return scene.stack_width > 0;
}
inline void touch_metrics(const UiSettingsScene& scene, UiSettingsMetrics* m) noexcept {
    if (!stacked(scene)) return;
    m->sidebar_top = 8;
    m->search_height = 40;
    m->sidebar_padding = kUiTouchCardMargin;
    m->nav_header_height = kUiTouchLabelLine + kUiTouchGroupGap;
    m->nav_item_height = kUiTouchRowHeight;
    m->nav_item_gap = 0;
    m->nav_item_padding = kUiTouchRowLabelInset - kUiTouchRowIconGlyph - kUiTouchRowIconBox * .5f;
    m->nav_icon = kUiTouchRowIconGlyph;
    m->panel_padding_x = 2 * kUiTouchCardMargin;
    m->card_radius = kUiTouchCardRadius;
    m->card_gap = kUiTouchCardGap;
    m->row_min_height = kUiTouchRowHeight;
    m->switch_width = kUiTouchSwitchWidth;
    // A row's switch (and its text) keeps the gap to the card's edge it has to the row's top (ui_touch_row_inset).
    m->card_inset = ui_touch_row_inset(kUiTouchRowHeight, kUiTouchSwitchHeight);
    m->switch_height = kUiTouchSwitchHeight;
    m->switch_thumb = kUiTouchSwitchKnob;
    m->radio_size = kUiTouchRadio;
}
// The touch list's banner (UiSettingsNavKind::banner), as Discord mobile's Server Settings header: the server's icon
// (64, rounded 16) 28 under the row's top, a 26-DIP image badge in its top-right corner, and the name on a 20-DIP line
// 10 under the icon; 20 below it the first group's gap starts.
inline constexpr float kTouchBannerTop = 28, kTouchBannerIcon = 64, kTouchBannerRadius = 16, kTouchBannerBadge = 26,
                       kTouchBannerGap = 10, kTouchBannerName = 20, kTouchBannerBottom = 20;
inline constexpr float kTouchBannerHeight =
    kTouchBannerTop + kTouchBannerIcon + kTouchBannerGap + kTouchBannerName + kTouchBannerBottom;
inline UiRect touch_banner_icon(const UiRect& row) noexcept {
    const float middle = (row.left + row.right) * .5f, top = row.top + kTouchBannerTop;
    return {middle - kTouchBannerIcon * .5f, top, middle + kTouchBannerIcon * .5f, top + kTouchBannerIcon};
}
inline UiRect touch_banner_badge(const UiRect& row) noexcept {
    const UiRect icon = touch_banner_icon(row);
    return {icon.right - kTouchBannerBadge, icon.top, icon.right, icon.top + kTouchBannerBadge};
}
inline UiRect touch_banner_name(const UiRect& row) noexcept {
    const float top = touch_banner_icon(row).bottom + kTouchBannerGap;
    return {row.left, top, row.right, top + kTouchBannerName};
}
#endif
// The scene's layout tokens, computed in place (a by-value return would be copied).
struct SceneTokens : UiSettingsLayoutTokens {
    explicit SceneTokens(const UiSettingsScene& scene) noexcept {
        ui_settings_fill_layout_tokens(scene.theme_styles, this);
#if defined(MAICORD_TOUCH_SHELL)
        touch_metrics(scene, &metric);
#endif
    }
};
#if defined(MAICORD_TOUCH_SHELL)
struct PaintTokens : UiSettingsThemeTokens {
    PaintTokens(const UiSettingsScene& scene, const Theme& theme) noexcept : UiSettingsThemeTokens(theme) {
        touch_metrics(scene, &metric);
    }
};
#endif
// How a row meets its neighbours: grouped rows share one card, solo rows (a status card)
// are a card of their own, and the rest (headings, notices, footnotes, list rows) draw their own plate or none.
enum CardEdge : u8 { card_none = 0, card_member = 1, card_first = 2, card_last = 4 };
// What a layout needs besides the content: text measuring (null estimates), the retained markdown blocks and
// whether field rows group into cards (the modal's pages).
struct RowContext {
    UiTextMeasureCache* measure;
    UiMarkdownBank** markdown;
    bool cards;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's pages (stacked): Discord's table rows (row_layout); results: a query's, each its own card;
    // hero: the page's status row is its centre (UiSettingsPageContent::touch_hero).
    bool touch, results, hero;
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
// On the touch shell's pages a radio group or a segmented row of a card is a group of table rows: its label and
// description, then one row per option with its radio at the end (row_layout); option `i` is the i-th row.
inline bool touch_option_rows(const UiSettingsControl& c, bool tristate, bool touch, bool card) noexcept {
    return touch && card &&
           (c.kind == UiSettingsControlKind::radio || (c.kind == UiSettingsControlKind::segments && !tristate));
}
// The touch shell's table rows (row_layout): a query's hit, and in a card of a touch page a choice (its value at the
// end, its sheet on a tap) or a link (a disclosure, its description under its label); each ends with a chevron.
inline bool touch_table_row(const UiSettingsControl& c, const RowContext& context, bool card) noexcept {
    return (context.results && c.kind == UiSettingsControlKind::disclosure) ||
           (context.touch && card &&
            (c.kind == UiSettingsControlKind::choice || c.kind == UiSettingsControlKind::disclosure));
}
// A touch page's danger row (Delete Channel), as the list's Delete Server: a critical action without a button in a
// card, its icon (the presentation's) and its label in the critical colour; the whole row is the control.
inline bool touch_danger_row(const UiSettingsControl& c, UiSettingsVariant variant, const RowContext& context,
                             bool card) noexcept {
    return context.touch && card && c.kind == UiSettingsControlKind::action && !c.action_label.bytes &&
           variant == UiSettingsVariant::critical;
}
// A touch page's row button answers a tap in at least kUiTouchTarget square around its smaller pill, as Android's
// 48dp touch target: the press (row_pointer_region) and the release (ui_settings_scene_button_hit) both take it.
inline UiRect touch_button_target(const UiRect& pill) noexcept {
    const float x = maximum(0.f, (kUiTouchTarget - ui_rect_width(pill)) * .5f),
                y = maximum(0.f, (kUiTouchTarget - ui_rect_height(pill)) * .5f);
    return ui_rect_inset(pill, {-x, -y, -x, -y});
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// The footer's save button as the touch shell's page header shows it (Discord's "Save"): its own label, else Save.
inline Utf8View touch_save_label(const UiSettingsScene& scene) noexcept {
    return scene.footer.save_label.bytes ? scene.footer.save_label : utf8_literal("Save");
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// A touch hero page (UiSettingsPageContent::touch_hero): its round glyph tile kTouchHeroTile wide (the glyph
// kTouchHeroGlyph) kTouchHeroTop under the page's top, the title kTouchHeroGap under it and the text kTouchHeroTextGap
// under the title; at the page's bottom the footer's buttons, kTouchHeroButton tall and kTouchHeroButtonGap apart, end
// kUiTouchCardMargin above it, and the body ends kTouchHeroButtonGap above them.
inline constexpr float kTouchHeroTop = 48, kTouchHeroTile = 88, kTouchHeroGlyph = 40, kTouchHeroGap = 24,
                       kTouchHeroTextGap = 8, kTouchHeroButton = 48, kTouchHeroButtonGap = 8;
inline bool touch_hero(const UiSettingsScene& scene) noexcept {
    return stacked(scene) && scene.content.touch_hero;
}
// The hero page's footer: the save button over the reset (when labelled).
inline float touch_hero_footer_height(const UiSettingsScene& scene) noexcept {
    return kTouchHeroButton + (scene.footer.reset_label.bytes ? kTouchHeroButtonGap + kTouchHeroButton : 0.f);
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// The value a touch choice row shows at its end: its detail when set (a host's own wording, "Tomorrow at 8:31 PM"),
// else the selected choice; empty for none.
inline Utf8View touch_choice_value(const UiSettingsControl& c) noexcept {
    return c.detail.bytes                       ? c.detail
           : c.selected_choice < c.choices.count ? c.choices[c.selected_choice]
                                                 : Utf8View{};
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// A touch page's colors row of one swatch captioned as the row (the profile editor's Banner Color) shows the swatch
// alone under its title: no caption, and no caption line in its height. A row with a button keeps its caption.
inline bool touch_colors_bare(const UiSettingsControl& c, bool touch) noexcept {
    return touch && c.kind == UiSettingsControlKind::colors && c.choices.count == 1 && !c.action_label.bytes &&
           utf8_equal(c.choices[0], c.label);
}
#endif
#if defined(MAICORD_TOUCH_SHELL)
// A touch slider's − and + buttons (RowLayout::icon and ::tag): round, at the ends of its track.
inline constexpr float kTouchSliderStep = 32;
#endif
// One row's geometry, shared by measurement, paint, text and hit-testing. Rectangles a kind does not use
// stay empty: control is the one pointer target (a button, switch, field, the markdown link), value the
// slider's value column or a status caption, tag the chip of a disclosure or the note after a category title,
// icon a status tile's glyph, meter a status card's bar and body a markdown block.
struct RowLayout {
    UiRect row, label, description, control, lead, chips, value, tag, icon, meter, body;
    float height;
};
// The preview row (kind preview): body is the card; lead (cozy), tag and description the first message's avatar,
// header (compact: the time column) and text line; chips its reactions; value the second message's text line; icon
// the column of status avatars; control the example button. The rest follows from those.
inline constexpr float kPreviewPadding = 24, kPreviewAvatar = 40, kPreviewReaction = 30, kPreviewStatusAvatar = 32,
                       kPreviewStatusPitch = 38;
inline UiRect preview_header(const RowLayout& r, u32 message, bool compact) noexcept {
    const UiRect& text = message ? r.value : r.description;
    return compact ? UiRect{r.tag.left, text.top, r.tag.right, text.bottom}
                   : UiRect{text.left, text.top - ui_rect_height(text), text.right, text.top};
}
// The line a message's name starts: its header (cozy) or its text line (compact).
inline UiRect preview_name_line(const RowLayout& r, u32 message, bool compact) noexcept {
    return compact ? (message ? r.value : r.description) : preview_header(r, message, false);
}
inline UiRect preview_avatar(const RowLayout& r, u32 message) noexcept {
    const float top = preview_header(r, message, false).top + 2;
    return {r.lead.left, top, r.lead.right, top + ui_rect_height(r.lead)};
}
inline UiRect preview_status_avatar(const RowLayout& r, u32 index) noexcept {
    const float top = r.icon.top + static_cast<float>(index) * kPreviewStatusPitch;
    return {r.icon.left, top, r.icon.right, top + kPreviewStatusAvatar};
}
// Parts of a list row or card, from its row rectangle.
struct ListParts {
    UiRect content, icon, lock, column, chevron;
    UiRect actions[kUiSettingsListActions];
};
// Sidebar rows, bound navigation or a header plus every registered page; pinned rows stand in the foot.
struct NavRow {
    UiSettingsNavKind kind;
    bool destructive, pinned;
    UiIcon icon;
    Utf8View label;
    UiSettingsTarget target;
    u16 badge;
    UiPageKey subpage{};
#if defined(MAICORD_TOUCH_SHELL)
    // On the touch shell's list a row's card starts or ends at it, and the gap above it (visit_nav); its value at its
    // end (UiSettingsNavEntry::value).
    bool card_first{}, card_last{};
    float above{};
    Utf8View value{};
#endif
};
// Whether a sidebar row shows as the selected one: its page, or its subpage, is shown.
bool nav_selected(const UiSettingsScene& scene, const NavRow& row) noexcept;
// A sidebar row in view with its widget: the handle and the laid-out node. Only a modal pins rows to its foot.
struct NavWidget {
    UiWidgetHandle handle;
    const UiLayoutNode* node;
    NavRow row;
};
// Visits the sidebar rows in view in their order, until the visitor returns false.
void visit_nav_widgets(const UiSettingsScene& scene, UiVisitRef<const NavWidget&> visit) noexcept;
// A line of the sidebar note (12/16).
inline constexpr float kNavNoteLine = 16;
struct Frame {
    // nav_note: the sidebar's note lines, the last of its foot.
    UiRect nav, nav_foot, nav_rule, nav_note, body, title, description, footer, rule;
};
// The host aside: beside rows from aside_row on when the column fits both,
// else a block above that row. block includes the heading line.
struct AsideLayout {
    bool active, beside;
    float width, form, block;
};

Entry* entries(UiSettingsScene& scene) noexcept;
const Entry* entries(const UiSettingsScene& scene) noexcept;
bool editor_kind(UiSettingsControlKind kind) noexcept;
float section_trailing(const UiSettingsPageContent& content, u32 index) noexcept;
const UiSettingsControlPresentation* presentation(const UiSettingsPageContent& content, u32 index) noexcept;
// A row's presentation read once: its flags (UiSettingsPresentationFlag), more bits (UiSettingsPresentationMore)
// and variant (standard when out of range); all zero without a presentation.
struct RowLook {
    u8 flags, more;
    UiSettingsVariant variant;
};
RowLook row_look(const UiSettingsPageContent& content, u32 index) noexcept;
bool marks(const UiSettingsPageContent& content, u32 index) noexcept;
bool link(const UiSettingsPageContent& content, u32 index) noexcept;
bool has_flag(const UiSettingsPageContent& content, u32 index, u8 flag) noexcept;
bool accent(const UiSettingsPageContent& content, u32 index) noexcept;
bool avatar_backed(const UiSettingsPageContent& content, u32 index) noexcept;
// A hashed user avatar, guild icon or default avatar (its CDN path as the hash) the host can request.
bool avatar_media_ready(const UiSettingsAvatarMedia& media) noexcept;
UiRect avatar_rect(const UiSettingsMetrics& m, const UiSettingsPageContent& content, u32 index, const UiRect& lead) noexcept;
const UiSettingsListItem* list_item(const UiSettingsPageContent& content, u32 index) noexcept;
bool list_style(const UiSettingsPageContent& content, u32 index, UiSettingsListStyle style) noexcept;
bool progress_fill(const UiSettingsPageContent& content, u32 index) noexcept;
float button_label_width(UiTextMeasureCache* measure, const Utf8View& label) noexcept;
// A status card's action leads with a 16 DIP refresh glyph unless it is running (spinner) or fills as a progress
// button. With the glyph the pair is centred in the button; the label then starts after the glyph.
inline constexpr float kStatusGlyphSize = 16, kStatusGlyphGap = 8;
bool status_glyph(const UiSettingsPageContent& content, u32 index) noexcept;
UiRect status_button_label(UiTextMeasureCache* measure, const Utf8View& label, const UiRect& button, UiRect* glyph) noexcept;
// A status meta line of " · "-separated parts, flowed in `box`: each part is one unbreakable label and a line breaks
// only between parts. A part that is not first on its line leads with its separator ("· Stable channel"); the
// separator at a break is dropped, so no line ends with a dot or starts with one. `out` (kStatusMetaParts entries,
// optional) receives each label and its rectangle; the result is the number of lines.
inline constexpr u32 kStatusMetaParts = 8;
struct StatusMetaPart {
    Utf8View text;
    UiRect rect;
    bool lead;
#if defined(MAICORD_TOUCH_SHELL)
    bool wrap; // wider than the box: the part wraps in its rectangle
#endif
};
u32 status_meta_flow(UiTextMeasureCache* measure, const Utf8View& meta, const UiRect& box, StatusMetaPart* out,
                     u32* count) noexcept;
ListParts list_parts(const UiSettingsLayoutTokens& t, const UiSettingsPageContent& content, u32 index,
                     const UiRect& row) noexcept;
// True when the row's presentation `more` byte has `flag` (UiSettingsPresentationMore).
bool more(const UiSettingsPageContent& content, u32 index, u8 flag) noexcept;
// Grid cells (ui_settings_more_cell): the run of consecutive cells a row belongs to, the line of that run it is on
// (rows [line_first, line_end)), its column and the run's column count; cell is false for any other row.
struct CellPlace {
    bool cell;
    u32 run_first, run_end, line_first, line_end, column, columns;
};
CellPlace cell_place(const UiSettingsPageContent& content, u32 index) noexcept;
// The width of one cell of a `columns`-wide line `width` wide; cells and lines are lead_gap apart.
float cell_width(const UiSettingsLayoutTokens& t, float width, u32 columns) noexcept;
// Banner tiles (ui_settings_more_banner_tiles): five a line, 3:5 tall, lead_gap apart.
inline constexpr u32 kBannerTileColumns = 5;
UiRect banner_tile_rect(const UiSettingsLayoutTokens& t, const UiRect& field, u32 index) noexcept;
inline float banner_tiles_height(const UiSettingsLayoutTokens& t, u32 count, float width) noexcept;
u32 banner_tile_hit(const UiSettingsLayoutTokens& t, const UiRect& field, u32 count, float x, float y) noexcept;
// Glyph tiles (ui_settings_more_glyphs): kGlyphTile squares lead_gap apart, as many to a line as fit, the icon
// kGlyphTileIcon wide in the middle.
inline constexpr float kGlyphTile = 40, kGlyphTileIcon = 28;
UiRect glyph_tile_rect(const UiSettingsLayoutTokens& t, const UiRect& field, u32 index) noexcept;
inline float glyph_tiles_height(const UiSettingsLayoutTokens& t, u32 count, float width) noexcept;
u32 glyph_tile_hit(const UiSettingsLayoutTokens& t, const UiRect& field, u32 count, float x, float y) noexcept;
// The glyph tile a row names at default_choice + offset, or null.
const UiSettingsGlyphTile* glyph_tile(const UiSettingsPageContent& content, u32 index, u32 offset) noexcept;
// A glyph tile's picture (UiSettingsGlyphTile::media) when it names one, and where it sits: kUiSettingsGlyphImageDips
// in the middle of a Choose tile, kUiBadgeCompactIcon leading the name tag chip's (`tag`) label.
bool glyph_image(const UiSettingsGlyphTile* glyph) noexcept;
UiRect glyph_image_rect(const UiRect& tile) noexcept;
UiRect glyph_chip_image_rect(const UiRect& tag) noexcept;
// An edit cell's leading (emoji) button and trailing clear button inside its field.
inline UiRect cell_lead_button(const UiSettingsLayoutTokens& t, const UiRect& field) noexcept;
inline UiRect cell_clear_button(const UiSettingsLayoutTokens& t, const UiRect& field) noexcept;
// The layout context of a scene: its measuring hooks and markdown bank, and whether it groups rows into cards.
RowContext row_context(const UiSettingsScene& scene) noexcept;
// CardEdge bits of a row: member of a card, and the first and last row of its card.
u8 card_edges(const UiSettingsPageContent& content, u32 index, const RowContext& context) noexcept;
RowLayout row_layout(const UiSettingsLayoutTokens& t, const UiSettingsStyle& style, const UiSettingsPageContent& content,
                     u32 index, float left, float top, float width, const RowContext& context) noexcept;
// The markdown block of a row, parsed from its source (null without memory or when the source is too long).
UiMarkdown* markdown_block(const UiSettingsPageContent& content, u32 index, const RowContext& context) noexcept;
// The status button of a row's presentation: kinds and tones of its chips.
u8 chip_tone(const UiSettingsPageContent& content, u32 index, u32 chip) noexcept;
// Chips of a status row flowed left to right inside `width`: each chip's rectangle in `out`, the flow's height.
void flow_chips(const UiSettingsControl& c, UiTextMeasureCache* measure, float left, float top, float width, UiRect* out,
                float* height) noexcept;
// The height of the sidebar's scrolling rows; `rows` receives the number of sidebar rows.
float nav_extent(const UiSettingsScene& scene, const UiSettingsMetrics& m, u32* rows = nullptr) noexcept;
float dialog_footer_height(const UiSettingsMetrics& m) noexcept;
Frame frame(const UiSettingsScene& scene, const UiSettingsMetrics& m) noexcept;
float body_width(const UiSettingsScene& scene) noexcept;
AsideLayout aside_layout(const UiSettingsPageContent& content, float full) noexcept;
float row_start(const UiSettingsScene& scene, u32 row) noexcept;
float content_extent(const UiSettingsScene& scene, const UiSettingsMetrics& m) noexcept;
float scroll_extent(const UiSettingsScene& scene, bool sidebar, const UiSettingsMetrics& m) noexcept;
// An offset of the sidebar or the page kept between 0 and the extent past its visible height in the frame.
float clamp_offset(float offset, float extent, const Frame& f, bool sidebar) noexcept;
bool geometry_valid(const UiEditGeometry* geometry) noexcept;
bool current(const UiSettingsScene& scene) noexcept;
bool valid_text(const Utf8View& text) noexcept;
bool valid_content(const UiSettingsPageContent& content) noexcept;
bool valid_navigation(ConstSlice<UiSettingsNavEntry> navigation) noexcept;
const UiSettingsControl* find_control(const UiSettingsScene& scene, const UiSettingsTarget& target,
                                      u32* index = nullptr) noexcept;
bool target_exists(const UiSettingsScene& scene, const UiSettingsTarget& target) noexcept;
UiWidgetHandle target_handle(const UiSettingsScene& scene, const UiSettingsTarget& target) noexcept;
// scrolled: only the scroll offset changed since the last build. The row heights stay if nothing that they depend
// on changed (the layout signature is set and the text cache has the same generation).
bool build(UiSettingsScene* scene, bool scrolled = false) noexcept;
bool row_layout_for(const UiSettingsScene& scene, const UiSettingsLayoutTokens& t, UiWidgetHandle handle, u32 source,
                    RowLayout* layout, UiRect* clip = nullptr) noexcept;
// The signature of the row geometry of `content` in a body `width` wide.
u64 layout_signature(const UiSettingsScene& scene, const UiSettingsPageContent& content, const UiSettingsStyle& style,
                     UiRect viewport, UiPageKey page, u32 registry_revision, float width) noexcept;
void synchronize_input(UiSettingsScene& scene) noexcept;
// Keeps the focus valid after the page or its rows changed: a control that stopped being focusable (a button
// replaced by a status row) keeps the focus parked on its slot, a removed one hands it to the nearest focusable
// row, and anything else falls back to the selected page, else the search field or the close button.
void settle_focus(UiSettingsScene& scene) noexcept;
// True while the focus rests on a control that still exists but is not focusable; its row index goes to `row`.
bool focus_parked(const UiSettingsScene& scene, u32* row) noexcept;
// True when `target` comes after the parked control `row` in the panel's tab order (a later row, the footer
// buttons, the close button).
bool after_parked_focus(const UiSettingsScene& scene, const UiSettingsTarget& target, u32 row) noexcept;
UiControlState hover_option(const UiSettingsScene& scene, UiControlState state, u32 index) noexcept;
UiControlState widget_state(const UiSettingsScene& scene, UiWidgetHandle handle, const UiSettingsTarget& target,
                            bool enabled) noexcept;
// A widget's identity in the scene's hover fade (0 for none).
constexpr u64 hover_motion_id(UiWidgetHandle handle) noexcept {
    return handle.generation ? static_cast<u64>(handle.generation) << 16 | handle.slot : 0;
}
float toggle_motion(const UiSettingsScene& scene, const UiSettingsTarget& target, const UiSettingsLayoutTokens& t,
                    bool checked) noexcept;
// The plate slide of a segments row while its selection moves (at rest otherwise), and how far option `option`
// shows as the selected one (0..1): the labels cross-fade with the plate.
UiSegmentedMotion segment_motion(const UiSettingsScene& scene, const UiSettingsControl& control) noexcept;
float segment_selection(const UiSegmentedMotion& motion, u32 selected, u32 option) noexcept;
void reveal_range(UiSettingsScene* scene, bool sidebar, float first, float last, const UiSettingsMetrics& m) noexcept;
float nav_offset_of(const UiSettingsScene& scene, const UiSettingsMetrics& m, const UiSettingsTarget& target,
                    float* height) noexcept;
bool apply_scroll(UiSettingsScene* scene, bool sidebar, float previous) noexcept;
bool visit_targets(const UiSettingsScene& scene, UiSettingsFocusZone zone,
                   UiVisitRef<UiSettingsTarget> visit) noexcept;
UiSettingsFocusZone zone_of(const UiSettingsTarget& target) noexcept;
UiRect option_rect(const UiSettingsLayoutTokens& t, const UiSettingsControl& c, const UiRect& field, u32 index,
                   UiTextMeasureCache* measure) noexcept;
// How a colours row `width` wide places its swatches and its trailing button (zero wide without one).
struct ColorRow {
    float swatch, button;
    bool button_below;
};
ColorRow color_row(const UiSettingsLayoutTokens& t, const UiSettingsControl& c, float width,
                   UiTextMeasureCache* measure) noexcept;

} // namespace maicord::settings_scene_detail
