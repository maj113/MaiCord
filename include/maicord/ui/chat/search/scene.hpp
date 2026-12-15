#pragma once
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/ui/chat/search/filter_context.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {
struct MessageMediaCommandStream;
struct UiShellHeaderGeometry;
struct UiSearchRichProjection;
struct MessageTextPresentation;
inline constexpr u32 kUiSearchVisibleRows = 24;
inline constexpr u32 kUiSearchWidgetCapacity =
    48 + 2 * kUiSearchVisibleRows * kGatewayMessageAttachmentMaximum;
// Media, Files and Links tabs lay out individual attachments/links rather than messages.
#if defined(MAICORD_TOUCH_SHELL)
// The touch list holds every page of its search's bank (app search: kSearchBankPages of 125 messages).
inline constexpr u32 kUiSearchSourceMaximum = 1000;
inline constexpr u32 kUiSearchItemMaximum = 1280;
#else
inline constexpr u32 kUiSearchSourceMaximum = 125;
inline constexpr u32 kUiSearchItemMaximum = 160;
#endif
inline constexpr u32 kUiSearchVisibleItems = 64;
enum class UiSearchLayout : u8 { list, grid, files, links };
enum class UiSearchPhase : u8 { empty, loading, indexing, ready, failed };
enum class UiSearchAction : u8 {
    none,
    edit,
    submit,
    close,
    filters,
    previous,
    next,
    newest,
    oldest,
    relevance,
    result,
    filter_from,
    filter_in,
    filter_has,
    filter_mentions,
    filter_on,
    filter_before,
    filter_after,
    filter_pinned,
    filter_link_from,
    filter_file_type,
    filter_file_name,
    filter_author_type,
    page,
    sort,
    more_filters,
    rich_item,
    filter_value,
    tab,    // source_index is the MessageSearchTab
    recent, // source_index is the recent search
    clear_recent,
    scope,  // the field's removable scope chip
#if defined(MAICORD_TOUCH_SHELL)
    list_row, // a row of the touch page's Members or Channels tab; source_index is its UiSearchTouchListRow
#endif
};
// The panel's close control: a 32-DIP square icon button at the top right.
inline constexpr float kUiSearchCloseExtent = 32;
constexpr UiRect ui_search_close_rectangle(UiRect panel) noexcept {
    return {panel.right - 8 - kUiSearchCloseExtent, panel.top + 8, panel.right - 8,
            panel.top + 8 + kUiSearchCloseExtent};
}
// A host scope chip sits at the field's leading edge. A field too narrow for
// it and a useful query keeps the scope in the placeholder alone.
inline constexpr float kUiSearchScopeChipWidth = 76, kUiSearchScopeChipMinimumField = 200;
constexpr UiRect ui_search_scope_chip_rectangle(UiRect field) noexcept {
    return field.right - field.left < kUiSearchScopeChipMinimumField
               ? UiRect{}
               : UiRect{field.left + 4, field.top + 4, field.left + 4 + kUiSearchScopeChipWidth, field.bottom - 4};
}
constexpr bool ui_search_action_filter(UiSearchAction action) noexcept {
    return action >= UiSearchAction::filter_from && action <= UiSearchAction::filter_author_type;
}
struct UiSearchTarget {
    UiSearchAction action;
    u64 channel_id, message_id;
    u32 page_offset = 0;
    u32 source_revision = 0, source_index = ~u32{0};
    MessageSceneRichItemKind rich_kind = MessageSceneRichItemKind::attachment;
    u16 rich_index = 0;
    bool snapshot = false;
    MediaEmbedResource resource = MediaEmbedResource::none;
    bool save = false;
};
constexpr bool ui_search_target_equal(const UiSearchTarget& a, const UiSearchTarget& b) noexcept {
    return a.action == b.action && a.channel_id == b.channel_id && a.message_id == b.message_id &&
           a.page_offset == b.page_offset && a.source_revision == b.source_revision &&
           a.source_index == b.source_index && a.rich_kind == b.rich_kind && a.rich_index == b.rich_index &&
           a.snapshot == b.snapshot && a.resource == b.resource && a.save == b.save;
}
struct UiSearchRow {
    u64 channel_id, message_id;
    Utf8View author, channel, body, detail;
    bool hit;
    // Borrowed from the accepted result bank, not the selected channel's
    // user cache. Old pages stop holding media when the source revision changes.
    u64 author_id;
    Utf8View avatar_hash;
    bool unavailable;
    bool access_check; // Metadata-only private membership/hydration action.
};
// A source has rows only with a rich timeline: without one its count is 0.
struct UiSearchSource {
    void* context;
    u32 count, revision;
    bool (*resolve)(void*, u32, UiSearchRow*) noexcept;
    // Optional host guard that invalidates results on profile/account/search scope changes.
    // Offline sources omit it. It must not mutate or resolve any result rows.
    bool (*current)(void*) noexcept;
    // Optional view of the accepted result bank. The store keeps canonical lookup order;
    // rich_order maps Search display indices to bank handles. Full outer/
    // snapshot data are independent of the open conversation. The host keeps
    // this timeline/order valid under revision/current.
    MessageTimeline* rich_timeline;
    ConstSlice<MessageHandle> rich_order;
    const MessageScenePollBinding* polls;
};
#if defined(MAICORD_TOUCH_SHELL)
// A row of the Members or Channels tab: a heading ("Owner — 1", "Text Channels") or a member (avatar, name and
// username) or a channel (its glyph, name and how long ago it was active). id is the user's or the channel's.
struct UiSearchTouchListRow {
    u64 id;
    Utf8View label, detail, avatar_hash;
    bool heading, channel;
};
#endif
struct UiSearchContent {
    UiEditView edit;
    Utf8View status;
    u64 total;
    u32 offset, revision;
    UiSearchPhase phase;
    u8 sort;
    bool panel, stale, previous, next, filters;
    // Host-owned scope labels, never inferred from result channels. Strings are
    // borrowed under content revision like status/edit. Empty values use defaults.
    Utf8View heading{}, placeholder{}, filter_summary{};
    // Optional removable scope chip label inside the field, for example
    // "Threads" while the thread browser is open. Borrowed like heading.
    Utf8View scope_chip{};
    u32 page_size = 25;
    bool suggestions = false, sort_menu = false;
    const UiSearchFilterChoiceSource* filter_choices = nullptr;
    // Tab strip: tab is selected, result_tab describes the published results.
    bool tabs = false;
    u8 tab = 0, result_tab = 0, tab_known = 0;
    u64 tab_totals[5]{};
    // Recent searches shown under the filter list while the field is empty.
    // Borrowed under the content revision, newest first, at most five.
    const Utf8View* recent = nullptr;
    u8 recent_count = 0;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's search page (src/app/chat/search/touch_search.cpp) rather than the desktop's panel: `title` is
    // the page's header, which holds back, the field (the header geometry's search_field) and Filters; then the tabs,
    // in Discord's order (ui_search_touch_tab), each as wide as its label (touch_tab_widths, DIPs, in that order).
    bool touch = false;
    bool touch_server = false; // the page searches a server (its indexing note names the server)
    // The channel details page's Media, Links or Files (channel_details_scene.hpp) rather than the page: the results
    // alone fill the viewport (the details page's list), with no header, field, tabs, count's row or pages; an empty
    // list shows its state in the middle.
    bool touch_details = false;
    // The list's next page failed to load: a row under the list says so, and a tap there asks again (its target's
    // action is next, and `next` is set with this flag so the scene lays out again).
    bool touch_more_failed = false;
    // The Recent tab's empty field on the page for every DM, over media results (result_tab 1): Discord's "Photos &
    // Media" under Suggested. The suggestions take their rows' height alone, a title row with View all (the Media
    // tab) follows, and the results' tiles fill the page under it.
    bool touch_recent_media = false;
    // A server's page has Discord's Members and Channels tabs (kUiSearchTabMembers, kUiSearchTabChannels) after
    // Recent: 7 tabs, else 5. While one of them is selected (`tab`), `touch_list` (borrowed under the revision) fills the
    // page in place of the results: headings and rows, which scroll.
    u8 touch_tab_count = 5;
    const UiSearchTouchListRow* touch_list = nullptr;
    u32 touch_list_count = 0;
    float touch_tab_widths[7]{};
    // The width of scope_chip on the touch page (DIPs, the host measures its label); the chip follows the field's search
    // glyph there. Zero: the desktop's width.
    float scope_chip_width = 0;
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
// The tab slots: on touch the 5 message tabs and a server's Members and Channels.
inline constexpr u32 kUiSearchTabSlots = 7;
inline constexpr u8 kUiSearchTabMembers = 5, kUiSearchTabChannels = 6;
// The Members or Channels tab's list holds at most kUiSearchTouchListMaximum rows, of which at most
// kUiSearchTouchListVisible show at once.
inline constexpr u32 kUiSearchTouchListMaximum = 512, kUiSearchTouchListVisible = 24;
// The touch page's tabs in Discord's order (Recent, a server's Members and Channels, then Media, Pins, Links, Files):
// the tab at `slot`, counted from the left, of `count` (5 or 7).
constexpr u8 ui_search_touch_tab(u32 slot, u32 count = 5) noexcept {
    constexpr u8 kOrder[5]{0, 1, 4, 3, 2};
    constexpr u8 kServerOrder[7]{0, kUiSearchTabMembers, kUiSearchTabChannels, 1, 4, 3, 2};
    return count == 7 ? (slot < 7 ? kServerOrder[slot] : u8{0}) : slot < 5 ? kOrder[slot] : u8{0};
}
// The Members or Channels tab is selected: its list fills the page.
constexpr bool ui_search_touch_list(const UiSearchContent& content) noexcept {
    return content.touch && content.tab >= kUiSearchTabMembers;
}
#else
inline constexpr u32 kUiSearchTabSlots = 5;
#endif
#if defined(MAICORD_TOUCH_SHELL)
// The touch tabs' label style, and the label of MessageSearchTab `tab`: the host measures them for touch_tab_widths.
inline constexpr u32 kUiSearchTouchTabStyle = kTextStyleSizeCodeMd | text_style_bold;
Utf8View ui_search_tab_label(u32 tab) noexcept;
// The touch page's header and the field in its middle (capture 28).
inline constexpr float kUiSearchTouchHeader = 56, kUiSearchTouchField = 40;
// What the touch page says about its search: `note` in the row over the results (the status, else the count), and
// `title` and `body` in the middle of an empty list (no results, or messages still being indexed); empty strings
// where it shows nothing.
struct UiSearchTouchNotice {
    Utf8View note, title, body;
};
struct UiSearchScene;
UiSearchTouchNotice ui_search_scene_touch_notice(const UiSearchScene&) noexcept;
// The Members list's visible row `slot` (from the list's first shown row): the member's row and its avatar circle,
// clipped to the body; false for a heading, a channel or a slot past the shown rows.
bool ui_search_scene_list_avatar(const UiSearchScene&, u32 slot, const UiSearchTouchListRow** row, UiRect* rectangle,
                                 UiRect* clip) noexcept;
#endif
struct UiSearchScene {
    MessageMediaPolicy media_policy;
    bool media_policy_dirty;
    const UiResolvedThemeStyles* theme_styles;
    const UiSearchFilterChoiceSource* choice_source;
    const UiSearchFilterChoiceView* choice_rows;
    u32 choice_source_revision, choice_geometry_revision;
    u16 choice_first, choice_count, choice_total, choice_selected{kUiSearchFilterNoSelection};
    bool choice_details;
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    const UiSearchSource* source;
    const UiSearchContent* content;
    UiRect viewport, field, text, panel, body, chooser, sort_chooser, scope_chip;
    UiWidgetHandle root, edit, scope, buttons[9], rows[kUiSearchVisibleRows];
    UiWidgetHandle pages[5];
    UiWidgetHandle tabs[kUiSearchTabSlots];
    char tab_text[5][12];
    u8 tab_bytes[5];
    UiSearchLayout layout;
    float content_height;
    UiSearchRow visible[kUiSearchVisibleRows];
    UiRect row_rectangles[kUiSearchVisibleRows];
    UiRect group_rectangles[kUiSearchVisibleRows];
    float row_offsets[kUiSearchSourceMaximum + 1];
    u32 measured_count;
    UiSearchTarget* targets;
    u32 first, count, source_revision, content_revision, revision;
    u64 pagination_total;
    u32 pagination_offset, pagination_page_size;
    float scroll_dips;
    char count_text[64];
    char page_text[5][12];
    u8 page_bytes[5], page_count;
    u16 content_layout;
    u8 count_bytes;
    bool active, overlay;
#if defined(MAICORD_TOUCH_SHELL)
    bool recent_media; // the layout's UiSearchContent::touch_recent_media
    // The Members or Channels tab's list (ui_search_touch_list): its height (DIPs), its first shown row, how many
    // show, and their rectangles and widgets.
    float list_height;
    u32 list_first, list_count;
    UiRect list_rows[kUiSearchTouchListVisible];
    UiWidgetHandle list_widgets[kUiSearchTouchListVisible];
    u64 list_key; // the list the layout shows: its tab, count and rows (a new one lays the page out again)
    float touch_tab_gap; // the touch tabs' gap (DIPs): 24, less where a server's seven tabs need the room
#endif
    Arena rich_projection_storage;
    UiSearchRichProjection* rich_projection;
};
bool ui_search_scene_bind_theme_styles(UiSearchScene*, const UiResolvedThemeStyles*) noexcept;
bool ui_search_scene_set_media_policy(UiSearchScene*, const MessageMediaPolicy&) noexcept;
// Wide windows get room for the five tabs; the minimum window keeps its 360-DIP pane.
// The shell reserves this width beside the chat column while the pane is open.
constexpr float ui_search_panel_width(float viewport_width) noexcept {
    return minimum(viewport_width >= 900 ? 420.f : 360.f, maximum(0.f, viewport_width));
}
bool ui_search_scene_update(UiSearchScene*, const UiSearchSource*, const UiSearchContent*, const UiRect& viewport,
                            const UiRect& title, const UiShellHeaderGeometry* header = nullptr) noexcept;
void ui_search_scene_release(UiSearchScene*) noexcept;
bool ui_search_scene_scroll(UiSearchScene*, float offset) noexcept;
float ui_search_scene_scroll_maximum(const UiSearchScene&) noexcept;
bool ui_search_scene_filter_choice_geometry(const UiSearchScene&, u32 source_index, UiRect*,
                                            UiRect*) noexcept;
// A visible from:/mentions: people row's avatar circle; the renderer draws the
// user's avatar over the placeholder.
bool ui_search_scene_filter_choice_avatar(const UiSearchScene&, u32 source_index, UiRect* rectangle,
                                          UiRect* clip) noexcept;
UiSearchTarget ui_search_scene_hit_test(const UiSearchScene&, float x, float y) noexcept;
bool ui_search_scene_contains(const UiSearchScene&, float x, float y) noexcept;
bool ui_search_scene_current(const UiSearchScene&) noexcept;
MessageScene* ui_search_scene_message_scene(UiSearchScene*) noexcept;
const MessageScene* ui_search_scene_message_scene(const UiSearchScene&) noexcept;
// Call after the existing native text coordinator updates measured row heights.
bool ui_search_scene_refresh_rich(UiSearchScene*) noexcept;
bool ui_search_scene_target_current(const UiSearchScene&, const UiSearchTarget&) noexcept;
UiSearchTarget ui_search_scene_rich_widget_target(const UiSearchScene&, UiWidgetHandle) noexcept;
UiRect ui_search_scene_content_clip(const UiSearchScene&, const UiRect& rectangle) noexcept;
bool ui_search_scene_rich_preview_geometry(const UiSearchScene&, const UiSearchTarget&, UiRect* rectangle,
                                           UiRect* clip) noexcept;
bool ui_search_scene_avatar(const UiSearchScene&, u32 visible_slot, UiRect* rectangle,
                            UiRect* clip) noexcept;
// Visible media tiles of the grid layout, for media requests. The target is a
// rich_item whose preview geometry is the tile's cover rectangle.
u32 ui_search_scene_visible_tile_count(const UiSearchScene&) noexcept;
bool ui_search_scene_visible_tile(const UiSearchScene&, u32 slot, UiSearchTarget*) noexcept;
// `rich_text` (the results' text presentation, optional) frames their code blocks.
bool ui_search_scene_paint(const UiSearchScene&, const Theme&, PaintStream*, const UiEditGeometry*, u32 dpi,
                           MessageMediaCommandStream* rich_media = nullptr,
                           const MessageTextPresentation* rich_text = nullptr) noexcept;
bool ui_search_scene_text_output(const UiSearchScene&, const Theme&, UiTextOutput*,
                                 const UiEditGeometry*) noexcept;
inline UiCursor ui_search_scene_cursor(const UiSearchScene& scene, float x, float y) noexcept {
    const auto action = ui_search_scene_hit_test(scene, x, y).action;
    return ui_action_cursor(action != UiSearchAction::none, action == UiSearchAction::edit);
}
} // namespace maicord
