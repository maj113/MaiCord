#pragma once

#include "maicord/ui/chat/search/scene.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/widgets/menu_row.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/core/scene.hpp"
#endif

namespace maicord {

enum class UiSearchItemKind : u8 { attachment, embed, content_link };
struct UiSearchItem {
    UiRect rectangle; // body-relative, before scrolling
    u64 message_id, channel_id;
    u32 source_index, text_offset, text_bytes;
    u16 rich_index;
    UiSearchItemKind kind;
    MediaEmbedResource resource;
    bool snapshot;
};
struct UiSearchRichProjection {
    MessageScene scene;
    UiWidgetStorageOwner widgets;
    MessageTimeline* timeline;
    u32 source_revision, height_updates, layout_passes;
    UiSearchItem items[kUiSearchItemMaximum];
    const UiSearchSource* item_source;
    u32 item_count, item_revision, visible_count;
    float item_width;
    UiSearchLayout item_layout;
    u16 visible[kUiSearchVisibleItems];
    UiWidgetHandle primary[kUiSearchVisibleItems], secondary[kUiSearchVisibleItems];
    UiRect screens[kUiSearchVisibleItems];
    char details[kUiSearchVisibleItems][16];
    u8 detail_bytes[kUiSearchVisibleItems];
};

} // namespace maicord

namespace maicord::search_scene_detail {

constexpr auto kGradient = UiBackgroundSurfaceMode::gradient;
constexpr auto kSemantic = UiBackgroundBorderTone::semantic;
using Pen = UiTextPen<>;
bool rich_enabled(const UiSearchScene& s) noexcept;
const MessageRichRecord* rich_scoped(const MessageRichStore& store, u64 message_id, bool snapshot) noexcept;
UiSearchTarget rich_target(const UiSearchScene& s, u64 channel_id, u64 message_id, u32 source_index,
                           MessageSceneRichItemKind kind, u32 index, bool snapshot) noexcept;
UiRect rich_viewport(const UiSearchScene& s) noexcept;
void configure_rich_input(MessageScene& scene, const UiSearchSource& source) noexcept;
bool bind_rich(UiSearchScene& s) noexcept;
bool chooser_open(const UiSearchScene& s) noexcept;
bool recent_shown(const UiSearchScene& s) noexcept;
float recent_top(const UiSearchScene& s) noexcept;
UiIcon choice_icon(const UiSearchFilterChoiceSource& source, const UiSearchFilterChoiceView& row) noexcept;
bool choices_current(const UiSearchScene& scene) noexcept;
float choice_heading_height(const UiSearchScene& scene) noexcept;
float choice_hint_height(const UiSearchScene& scene) noexcept;
float choice_row_height(const UiSearchScene& scene) noexcept;
UiRect choice_rows_rectangle(const UiSearchScene& scene) noexcept;
bool choice_menu_geometry(const UiSearchScene& scene, const UiRect& rectangle,
                          UiMenuRowGeometry* geometry) noexcept;
bool choice_person(const UiSearchFilterChoiceSource& source, const UiSearchFilterChoiceView& row) noexcept;
UiRect choice_avatar_rectangle(const UiMenuRowGeometry& geometry, const UiRect& row) noexcept;
Utf8View tab_label(u32 tab) noexcept;
Utf8View url_hostname(Utf8View url) noexcept;
MessageMediaObscure item_obscure(const UiSearchScene& s, const UiSearchItem& item) noexcept;
UiSearchLayout layout_for(const UiSearchSource* source, const UiSearchContent& content) noexcept;
bool tiled(const UiSearchScene& s) noexcept;
UiRect tile_cover(const UiSearchScene& s, const UiSearchItem& item, const UiRect& tile) noexcept;
UiSearchTarget item_target(const UiSearchScene& s, const UiSearchItem& item, bool primary) noexcept;
const UiSearchItem* target_item(const UiSearchScene& s, const UiSearchTarget& target, u32* slot) noexcept;
bool measure_rows(UiSearchScene& s) noexcept;
UiRect widget_viewport(const UiSearchScene& s) noexcept;
bool current(const UiSearchScene& s) noexcept;
Utf8View label(UiSearchAction a) noexcept;
void count_label(UiSearchScene& s) noexcept;
UiRect overlay_region(const UiSearchScene& s, const UiRect& rectangle) noexcept;
UiRect overlay_clip(const UiSearchScene& s, const UiRect& rectangle) noexcept;
bool menu_hit(const UiSearchScene& s, float x, float y) noexcept;
UiRect item_jump_rectangle(const UiRect& row) noexcept;
Utf8View item_title(const UiSearchScene& s, const UiSearchItem& item) noexcept;
Utf8View item_link(const UiSearchScene& s, const UiSearchItem& item) noexcept;
bool paint_items(PaintStream* out, const UiSearchScene& s, const Theme& theme,
                 MessageMediaCommandStream* media) noexcept;
bool paint_tabs(PaintStream* out, const UiSearchScene& s, const Theme& theme) noexcept;
bool rebuild(UiSearchScene& s) noexcept;
void text(Pen& out, const UiSearchScene& s, UiWidgetHandle owner, const Utf8View& value, const UiRect& r,
          const Color& color, u32 style, u32 mode = 0, bool chooser_text = false) noexcept;
UiRect rich_item_clip(const UiSearchScene& s, const UiRect& rectangle, const UiRect& node_clip) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch page (UiSearchContent::touch, DiscordMobileRef.md §2, capture 28) under its header: the tabs' row with a
// 2-DIP accent line under the selected tab's label and a hairline across, the row of the count and the sort, then the
// results to the page's bottom (they grow as they scroll). The header's back and Filters buttons are squares as tall
// as the header at its ends; the tabs and the results start kUiTouchCardMargin from the page's edges, the tabs 24
// apart; the field rounds as a tile.
inline constexpr float kTouchTabRow = 48, kTouchCountRow = 40, kTouchUnderline = 2, kTouchTabGap = 24;
// The touch chooser's rows (Suggested people, filter values): a person's 48-DIP avatar in a tall table row, under
// the list's title.
inline constexpr float kTouchChoiceRow = kUiTouchRowTallHeight, kTouchChoiceAvatar = 48, kTouchChoiceHeading = 44;
// An empty list's state: its title this far into the list, then its line of text under it.
inline constexpr float kTouchEmptyTop = 48, kTouchEmptyTitle = 28, kTouchEmptyBody = 44;
// The Recent tab's "Photos & Media" title row over its tiles, with View all at its end (DocsRE Q13).
inline constexpr float kTouchMediaTitleRow = 44, kTouchMediaViewAll = 88;
// Discord's media tiles round with radius xs and show their author's 24-DIP avatar 8 in from their top right corner
// (PhoenixRE: MediaGridItem, 4).
inline constexpr float kTouchMediaRadius = 4, kTouchMediaAvatar = 24, kTouchMediaAvatarInset = 8;
constexpr UiRect touch_tile_avatar(const UiRect& tile) noexcept {
    return {tile.right - kTouchMediaAvatarInset - kTouchMediaAvatar, tile.top + kTouchMediaAvatarInset,
            tile.right - kTouchMediaAvatarInset, tile.top + kTouchMediaAvatarInset + kTouchMediaAvatar};
}
// Discord's Files and Links (PhoenixRE: SearchListCard, FILES_OR_LINKS_NUM_COLUMNS): cards two across, each a
// thumbnail under rounded top corners with a hairline under it, then the title and its second line (the file's size,
// or the link in the link colour), the author and the channel.
inline constexpr float kTouchCardGap = 8, kTouchCardThumb = .72f, kTouchCardRadius = 16, kTouchCardPad = 12,
                       kTouchCardTitle = 22, kTouchCardLine = 18, kTouchCardRow = 18, kTouchCardAvatar = 16,
                       kTouchCardGlyph = 12, kTouchCardIcon = 32;
inline constexpr float kTouchCardText = kTouchCardPad + kTouchCardTitle + kTouchCardLine + 4 + 4 + kTouchCardRow + 4 +
                                        kTouchCardRow + kTouchCardPad;
struct UiSearchCardGeometry {
    UiRect thumb, title, line, avatar, author, glyph, channel;
};
constexpr UiSearchCardGeometry touch_card_geometry(const UiRect& card) noexcept {
    const float left = card.left + kTouchCardPad, right = card.right - kTouchCardPad;
    const float thumb = card.top + (card.right - card.left) * kTouchCardThumb;
    const float title = thumb + kTouchCardPad, line = title + kTouchCardTitle, author = line + kTouchCardLine + 8,
                channel = author + kTouchCardRow + 4;
    const float avatar = author + (kTouchCardRow - kTouchCardAvatar) * .5f;
    const float glyph = channel + (kTouchCardRow - kTouchCardGlyph) * .5f,
                glyph_left = left + (kTouchCardRow - kTouchCardGlyph) * .5f;
    return {{card.left, card.top, card.right, thumb},
            {left, title, right, line},
            {left, line, right, line + kTouchCardLine},
            {left, avatar, left + kTouchCardAvatar, avatar + kTouchCardAvatar},
            {left + kTouchCardAvatar + 4, author, right, author + kTouchCardRow},
            {glyph_left, glyph, glyph_left + kTouchCardGlyph, glyph + kTouchCardGlyph},
            {left + kTouchCardRow + 4, channel, right, channel + kTouchCardRow}};
}
constexpr bool touch(const UiSearchScene& s) noexcept { return s.content && s.content->touch; }
// The details page's results (UiSearchContent::touch_details): the panel and the body are the viewport.
constexpr bool touch_details(const UiSearchScene& s) noexcept {
    return touch(s) && s.content->touch_details;
}
constexpr bool touch_cards(const UiSearchScene& s) noexcept {
    return touch(s) && (s.layout == UiSearchLayout::files || s.layout == UiSearchLayout::links);
}
// The touch page's items that show their author's avatar (ui_search_scene_avatar): cards under their thumbnail, media
// tiles in their corner (touch_tile_avatar).
constexpr bool touch_item_avatars(const UiSearchScene& s) noexcept {
    return touch_cards(s) || (touch(s) && s.layout == UiSearchLayout::grid);
}
// A failed next page's row under the touch results (which end kTouchMoreRow higher for it): a touch row of text whose
// tap asks for the page again.
inline constexpr float kTouchMoreRow = kUiTouchTarget;
inline constexpr Utf8View kTouchMoreText = utf8_literal("Couldn't load more results. Tap to try again.");
constexpr float touch_more_height(const UiSearchScene& s) noexcept {
    return touch(s) && s.content->touch_more_failed ? kTouchMoreRow : 0;
}
constexpr UiRect touch_more_rectangle(const UiSearchScene& s) noexcept {
    return {s.body.left + kUiTouchCardMargin, s.body.bottom, s.body.right - kUiTouchCardMargin,
            s.body.bottom + kTouchMoreRow};
}
// A card's picture in its thumbnail: a file's image, or the image of a link's embed (`picture` is the item with the
// embed's resource); false where the thumbnail shows a glyph instead (another file, a link with no image, hidden media).
bool card_picture(const UiSearchScene& s, const UiSearchItem& item, UiSearchItem* picture) noexcept;
// The rich item target of a card's picture (no widget: the card's own target opens or saves).
UiSearchTarget card_picture_target(const UiSearchScene& s, const UiSearchItem& picture) noexcept;
// The Recent tab's Photos & Media under its suggestions (UiSearchContent::touch_recent_media): the body starts under
// the title's row, which follows the suggestions.
constexpr bool touch_recent_media(const UiSearchScene& s) noexcept {
    return touch(s) && !s.content->touch_details && s.content->touch_recent_media && s.choice_source;
}
// The page header: the panel's top down to the tabs (over the Members and Channels lists, which start under the tabs,
// as over Photos & Media).
constexpr UiRect touch_header(const UiSearchScene& s) noexcept {
    const bool under_tabs =
        touch_recent_media(s) || (touch(s) && !s.content->touch_details && ui_search_touch_list(*s.content));
    const float tabs = under_tabs ? s.chooser.top - kUiTouchRowDivider : s.body.top - kTouchCountRow;
    return {s.panel.left, s.panel.top, s.panel.right, tabs - kTouchTabRow};
}
constexpr UiRect touch_media_title(const UiSearchScene& s) noexcept {
    return {s.body.left + kUiTouchCardMargin, s.body.top - kTouchMediaTitleRow, s.body.right - kUiTouchCardMargin,
            s.body.top};
}
// The Members or Channels tab's list (ui_search_touch_list) in the body.
inline constexpr float kTouchListHeading = 40, kTouchListRow = 56, kTouchListAvatar = 40, kTouchListGlyph = 24,
                       kTouchListText = kUiTouchCardMargin + kTouchListAvatar + 12;
constexpr bool touch_list(const UiSearchScene& s) noexcept {
    return touch(s) && !s.content->touch_details && ui_search_touch_list(*s.content);
}
// The list's shown row `slot` (from its first shown row).
constexpr UiRect touch_list_row(const UiSearchScene& s, u32 slot) noexcept { return s.list_rows[slot]; }
constexpr UiRect touch_list_avatar(const UiRect& row) noexcept {
    const float left = row.left + kUiTouchCardMargin, top = (row.top + row.bottom - kTouchListAvatar) * .5f;
    return {left, top, left + kTouchListAvatar, top + kTouchListAvatar};
}
// The list's rows in it (its count, capped).
constexpr u32 touch_list_count(const UiSearchScene& s) noexcept {
    return s.content->touch_list ? minimum(s.content->touch_list_count, kUiSearchTouchListMaximum) : 0;
}
#endif

} // namespace maicord::search_scene_detail
