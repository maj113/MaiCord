#pragma once
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/chat/threads/forum_channel_scene.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {
inline constexpr u32 kUiThreadBrowserPageCapacity = 25;
// Forum/media parents add the sort control, the List/Gallery pair and tag chips.
inline constexpr u32 kUiThreadBrowserForumControlCapacity = 3 + kUiForumTagCapacity;
inline constexpr u32 kUiThreadBrowserWidgetCapacity = 9 + kUiThreadBrowserPageCapacity +
    kUiThreadBrowserForumControlCapacity;
// The panel has no search field: the shell header's search bar is its single
// search entry point and submits thread-name queries into the search tab.
enum class UiThreadBrowserTab : u8 { active, archived, search };
enum class UiThreadBrowserAction : u8 {
    none, close, active, archived, previous, next, retry, open_thread, create_post,
    // Forum/media post list controls; forum_tag carries the tag ID in thread_id.
    forum_sort, forum_list, forum_gallery, forum_tag,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch layout's Tags button: the tag filter sheet (Discord's ForumTagFilterActionSheet).
    forum_tags,
#endif
};
struct UiThreadBrowserRow {
    u64 thread_id;
    Utf8View name;
    bool archived, joined, membership_known;
    u8 type;
};
// Borrowed page and labels: bump the revision after changing any field.
// source_publication must change when the page's account/parent/response is invalidated.
// Archived totals are unknown; total is used only for Active/Search.
struct UiThreadBrowserView {
    ConstSlice<UiThreadBrowserRow> rows;
    Utf8View title, status;
    u64 source_publication;
    u32 revision, page_index, total;
    UiThreadBrowserTab tab;
    bool loading, error, has_previous, has_next, inventory_synced;
    // Browser location; presentation can show this parent without selecting a chat.
    u64 parent_id;
    bool can_create_post;
    // Present for forum/media parents: rows are shown as post cards.
    const UiForumChannelView* forum;
};
struct UiThreadBrowserTarget {
    UiThreadBrowserAction action;
    u64 thread_id, source_publication;
    UiWidgetHandle widget;
};
constexpr bool ui_thread_browser_target_equal(UiThreadBrowserTarget a, UiThreadBrowserTarget b) noexcept {
    return a.action == b.action && a.thread_id == b.thread_id && a.source_publication == b.source_publication &&
        ui_widget_handle_equal(a.widget, b.widget);
}
struct UiThreadBrowserStyle {
    float header_height, tabs_height, status_height, footer_height;
    float row_height, inset, gap, button_height, radius;
    u32 title_flags, name_flags, detail_flags;
    float create_button_width;
};
// Every thread browser has this one style.
inline constexpr UiThreadBrowserStyle kUiThreadBrowserStyle{
    44, 44, 32, 44, 56, 12, 8, 32, 6,
    text_style_bold, text_style_bold, text_style_subtext, 104
};
static_assert([](const UiThreadBrowserStyle& s) {
    return s.header_height >= 44 && s.header_height <= 80 && s.tabs_height >= 36 && s.tabs_height <= 64 &&
        s.status_height >= 32 && s.status_height <= 64 && s.footer_height >= 36 && s.footer_height <= 64 &&
        s.row_height >= 54 && s.row_height <= 96 && s.inset >= 8 && s.inset <= 24 && s.gap >= 4 && s.gap <= 16 &&
        s.button_height >= 28 && s.button_height <= s.header_height && s.button_height <= s.tabs_height &&
        s.button_height <= s.status_height && s.button_height <= s.footer_height && s.radius >= 0 &&
        s.radius <= 16 && s.create_button_width >= 96 && s.create_button_width <= 160;
}(kUiThreadBrowserStyle));
struct UiThreadBrowserBacking {
    UiThreadBrowserTarget targets[kUiThreadBrowserWidgetCapacity];
    UiWidgetHandle rows[kUiThreadBrowserPageCapacity];
    UiRect cards[kUiThreadBrowserPageCapacity];
    UiWidgetHandle chips[kUiForumTagCapacity];
    UiForumToolbar toolbar;
    UiForumGrid grid;
    char replies[kUiThreadBrowserPageCapacity][12];
    u8 reply_bytes[kUiThreadBrowserPageCapacity];
};
// No dynamic initialization. Storage is allocated only when this panel opens.
struct UiThreadBrowserScene {
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiThreadBrowserBacking* backing;
    const UiThreadBrowserView* view;
    const UiThreadBrowserRow* observed_rows;
    UiRect viewport, panel, header, tabs, status, body, footer;
    UiWidgetHandle root, body_owner, close, active_tab, archived_tab, previous, next, retry, create_post;
    // Forum/media mode: toolbar band between status and body, and its controls.
    UiRect toolbar;
    UiWidgetHandle forum_sort, forum_list, forum_gallery;
    bool forum;
    UiThreadBrowserTarget focused;
    u64 source_publication;
    u32 content_revision, page_index, count, revision, rebuilds;
    UiThreadBrowserTab tab;
    float scroll_dips;
    char page_text[64];
    u8 page_bytes;
    bool active;
    // Host-sampled UiSpinnerClock phase; part of the panel's paint stamp.
    u8 spinner_phase;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch layout (Discord Android's forum and thread lists): the host sets it on a phone or tablet; the panel
    // then has no header of its own (the page header names the channel), a row of pill buttons, cards and a New
    // Post button floating at its foot.
    bool touch;
    UiWidgetHandle forum_tags;
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
// The touch layout's measures (Discord Android 358's ForumChannel, ForumPostContainer, ForumPostList* and the
// design system's Button, Card and FloatingActionButton): the header row 8 + 32 + 8 over a 1-DIP divider, its
// buttons ("secondary", size sm) 32 high with radius 8, 12 padding, a 12 icon 4 from the label, 8 apart; the list
// 12 from the sides and 8 from the divider, cards 12 apart; a card (surface-high) radius 16 with 12 padding: an
// optional row of the pin and the tag pills (24 high, 8 under it), the author and age line (18, 6 under it), the
// title (20, 6 under it), two lines of the preview (18 each) beside an 80 thumbnail 12 away (radius 4), 12 under
// them the reply count line (18). Tag pills: 8 padding, radius 12, 4 apart, a 1 border. A pinned post's round 23
// brand badge with a 14 pin. The New Post button: 56 round, 16 from the panel's right and foot.
struct UiThreadBrowserTouchStyle {
    float row_height, divider, side, button_height, button_radius, button_padding, button_icon, button_icon_gap,
        button_gap, list_top, card_gap, card_radius, card_padding, card_header, card_header_gap, details,
        details_gap, title, title_gap, preview_line, content_gap, footer, thumbnail, thumbnail_gap, thumbnail_radius,
        pill_padding, pill_gap, pin, pin_glyph, fab, fab_margin, gallery_columns_width;
};
inline constexpr UiThreadBrowserTouchStyle kUiThreadBrowserTouchStyle{
    48, 1, 12, 32, 8, 12, 12, 4,
    8, 8, 12, 16, 12, 24, 8, 18,
    6, 20, 6, 18, 12, 18, 80, 12, 4,
    8, 4, 23, 14, 56, 16, 600};
// The header row's buttons fit their labels at body-sm semibold: Sort & View and Tags with their 12 glyphs, Older
// Posts; a thread list's Active and Archived.
inline constexpr float kUiForumTouchSortWidth = 124, kUiForumTouchTagsWidth = 80, kUiForumTouchOlderWidth = 112,
                       kUiForumTouchActiveWidth = 76, kUiForumTouchArchivedWidth = 96;
// A touch list card's height: its header row only when the post is pinned or tagged.
float ui_forum_touch_card_height(const UiForumPost&) noexcept;
#endif
static_assert(__is_trivial(UiThreadBrowserScene) && __is_standard_layout(UiThreadBrowserScene));
// A first-class content panel fills the supplied main-content viewport.
bool ui_thread_browser_scene_update(UiThreadBrowserScene*, const UiThreadBrowserView*, const UiRect& viewport) noexcept;
void ui_thread_browser_scene_release(UiThreadBrowserScene*) noexcept;
bool ui_thread_browser_scene_current(const UiThreadBrowserScene&) noexcept;
bool ui_thread_browser_scene_contains(const UiThreadBrowserScene&, float x, float y) noexcept;
UiThreadBrowserTarget ui_thread_browser_scene_target(const UiThreadBrowserScene&, UiWidgetHandle) noexcept;
// Captured input requires the enabled widget's current generation and publication.
bool ui_thread_browser_scene_target_current(const UiThreadBrowserScene&, UiThreadBrowserTarget) noexcept;
UiThreadBrowserTarget ui_thread_browser_scene_hit_test(const UiThreadBrowserScene&, float x, float y) noexcept;
UiThreadBrowserTarget ui_thread_browser_scene_focused_target(const UiThreadBrowserScene&) noexcept;
bool ui_thread_browser_scene_set_hover(UiThreadBrowserScene*, float x, float y, bool* changed) noexcept;
// Programmatic reveal may omit widget; a supplied widget must be current.
bool ui_thread_browser_scene_focus(UiThreadBrowserScene*, UiThreadBrowserTarget) noexcept;
// Full Tab/Shift+Tab traversal reveals clipped page rows by stable thread ID.
bool ui_thread_browser_scene_move_focus(UiThreadBrowserScene*, bool reverse) noexcept;
float ui_thread_browser_scene_scroll_maximum(const UiThreadBrowserScene&) noexcept;
bool ui_thread_browser_scene_scroll(UiThreadBrowserScene*, float offset) noexcept;
// True while the panel paints its loading spinner (no rows yet).
bool ui_thread_browser_scene_spinner_visible(const UiThreadBrowserScene&) noexcept;
bool ui_thread_browser_scene_paint(const UiThreadBrowserScene&, const Theme&, PaintStream*) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch layout's New Post button, which floats over the list: the renderer paints it in a layer after the list's
// pictures and text, so its circle covers them.
bool ui_thread_browser_scene_paint_overlay(const UiThreadBrowserScene&, const Theme&, PaintStream*) noexcept;
#endif
bool ui_thread_browser_scene_text_output(const UiThreadBrowserScene&, const Theme&, UiTextOutput*) noexcept;
inline UiCursor ui_thread_browser_scene_cursor(const UiThreadBrowserScene& scene, float x, float y) noexcept {
    return ui_action_cursor(ui_thread_browser_scene_hit_test(scene, x, y).action != UiThreadBrowserAction::none);
}
} // namespace maicord
