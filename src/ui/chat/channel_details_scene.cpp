#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/chat/channel_details_scene.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/shell/channel_topic.hpp"

namespace maicord {
namespace {

// Measured on capture 14 (dp). The tabs go 24 apart, down to 16 when the six do not fit the page, past which the row
// scrolls. A label draws in its measured width and 8 more (kLabelRoom): a screen's pixel grid can draw it a little
// wider than measured, which would otherwise shorten it to an ellipsis.
constexpr float kButton = 48, kTile = 40, kTileTop = 4, kNameLine = 22, kTabGap = 24, kTabGapMinimum = 16,
                kLabelRoom = 8, kTabRow = 42, kUnderline = 2, kTopicLine = 18;
static_assert(kLabelRoom <= kTabGapMinimum && kLabelRoom <= kUiTouchCardMargin);
constexpr u32 kNameStyle = text_style_heading_3 | text_style_bold, kTabStyle = kTextStyleSizeCodeSm | text_style_bold;
constexpr Utf8View kTabLabels[]{utf8_literal("Members"), utf8_literal("Media"), utf8_literal("Pins"),
                                utf8_literal("Threads"), utf8_literal("Links"), utf8_literal("Files")};
static_assert(sizeof(kTabLabels) / sizeof(kTabLabels[0]) == static_cast<u32>(UiChannelDetailsTab::count));

Utf8View kind(u8 type) noexcept {
    switch (type) {
    case 2: return utf8_literal("Voice Channel");
    case 3: return utf8_literal("Group DM");
    case 5: return utf8_literal("Announcement Channel");
    case 10:
    case 11:
    case 12: return utf8_literal("Thread");
    case 13: return utf8_literal("Stage Channel");
    case 15: return utf8_literal("Forum Channel");
    case 16: return utf8_literal("Media Channel");
    default: return utf8_literal("Text Channel");
    }
}

float tab_width(UiTextMeasureCache* measure, u32 index) noexcept {
    const Utf8View label = kTabLabels[index];
    const TextStyleSpan span{0, label.bytes, kTabStyle, 0, {}};
    UiTextMeasureValue measured{};
    return measure && ui_text_measure_cache_measure(measure,
                                                    {{0x44455441, hash64_words(kHash64Seed, label.data, label.bytes),
                                                      0, static_cast<u16>(index), 0},
                                                     label,
                                                     {&span, 1},
                                                     {200, 40},
                                                     true,
                                                     UiTextFace::normal},
                                                    &measured)
                          .ok()
               ? measured.size.width
               : static_cast<float>(label.bytes) * 8.f;
}

// The topic's wrapped height at `width` in its spans (text-sm), at most kUiChannelDetailsTopicLines lines.
float topic_height(UiTextMeasureCache* measure, const UiChannelTopicText& topic, float width) noexcept {
    const float most = kTopicLine * kUiChannelDetailsTopicLines;
    u64 key = hash64_words(kHash64Seed, topic.text.data, topic.text.bytes);
    key = hash64_words(key, topic.styles.data, topic.styles.count * u32{sizeof(TextStyleSpan)});
    UiTextMeasureValue measured{};
    return measure && ui_text_measure_cache_measure(measure,
                                                    {{0x544f5049, key, 0, 0, 0},
                                                     topic.text,
                                                     topic.styles,
                                                     {width, most},
                                                     false,
                                                     UiTextFace::normal},
                                                    &measured)
                          .ok()
               ? minimum(most, measured.size.height)
               : most;
}

// Invite Members' chevron: its glyph box centred in the square at the row's end (ui_touch_row_inset).
UiRect invite_chevron(const UiRect& card) noexcept {
    const float right = card.right - ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconGlyph);
    const float middle = (card.top + card.bottom) * .5f;
    return {right - kUiTouchRowIconGlyph, middle - kUiTouchRowIconGlyph * .5f, right,
            middle + kUiTouchRowIconGlyph * .5f};
}

bool push(UiTextOutput* out, const UiWidgetManager& manager, UiWidgetHandle owner, Utf8View text, const UiRect& box,
          const UiRect& clip, Color color, u32 style) noexcept {
    return ui_text_output_push(out, {text, {&manager, owner}, box, clip, color, style, UiTextAlignment::start,
                                     UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::ellipsis});
}

} // namespace

bool ui_channel_details_update(UiChannelDetails* details, const UiChannelDetailsInput& in, const ChatStateStore& state,
                               const UserStore* users, UiTextMeasureCache* measure) noexcept {
    const ChannelRecord* channel = chat_state_store_find_channel(state, in.channel_id);
    if (!channel) return false;
    char storage[sizeof(details->name_text)];
    const Utf8View name = channel_is_private(channel->type)
                              ? private_channel_title(state, users, *channel, {storage, sizeof(storage)})
                              : chat_state_store_channel_name(state, *channel);
    details->name_bytes = static_cast<u16>(utf8_truncated_length(name, sizeof(details->name_text)));
    copy_bytes(details->name_text, name.data, details->name_bytes);
    details->kind_label = kind(channel->type);
    details->glyph = ui_channel_icon(channel->type);
    const float left = in.body.left, right = in.body.right, middle = (in.header.top + in.header.bottom) * .5f;
    // The trailing buttons follow the rows' rule (ui_touch_row_inset): centred in a square as tall as the header.
    const float end = in.header.right - ui_touch_row_inset(ui_rect_height(in.header), kButton);
    details->settings = in.settings ? UiRect{end - kButton, middle - kButton * .5f, end, middle + kButton * .5f} : UiRect{};
    const float bell = in.settings ? end - kButton : end;
    details->notifications = {bell - kButton, middle - kButton * .5f, bell, middle + kButton * .5f};
    details->search = in.search ? UiRect{details->notifications.left - kButton, details->notifications.top,
                                         details->notifications.left, details->notifications.bottom}
                                : UiRect{};
    details->tile = {left + kUiTouchCardMargin, in.body.top + kTileTop, left + kUiTouchCardMargin + kTile,
                     in.body.top + kTileTop + kTile};
    details->name = {details->tile.right + kUiTouchRowPadding, details->tile.top, right - kUiTouchCardMargin,
                     details->tile.top + kNameLine};
    details->kind = {details->name.left, details->name.bottom, details->name.right, details->tile.bottom};
    // The topic under the identity, across the page's margins.
    const bool topic = in.topic && in.topic->channel_id == in.channel_id && in.topic->text.bytes;
    details->topic_text = topic ? in.topic : nullptr;
    details->topic = {};
    if (details->topic_text) {
        const float topic_top = details->tile.bottom + kUiTouchRowPadding;
        const float width = right - left - 2 * kUiTouchCardMargin;
        details->topic = {left + kUiTouchCardMargin, topic_top, right - kUiTouchCardMargin,
                          topic_top + topic_height(measure, *details->topic_text, width)};
    }
    const float top = (details->topic_text ? details->topic.bottom : details->tile.bottom) + kUiTouchCardMargin;
    constexpr u32 kTabs = static_cast<u32>(UiChannelDetailsTab::count);
    const bool offered[kTabs]{true, in.search, in.pins, in.threads, in.search, in.search};
    float widths[kTabs]{}, labels = 0;
    u32 shown = 0;
    for (u32 i = 0; i < kTabs; ++i)
        if (offered[i]) {
            widths[i] = tab_width(measure, i);
            labels += widths[i];
            ++shown;
        }
    const float room = right - left - 2 * kUiTouchCardMargin - labels;
    const float fitting = shown > 1 ? room / static_cast<float>(shown - 1) : kTabGap;
    const float gap = clamp_value(fitting, kTabGapMinimum, kTabGap);
    float x = left + kUiTouchCardMargin;
    for (u32 i = 0; i < kTabs; ++i) {
        details->tabs[i] = offered[i] ? UiRect{x, top, x + widths[i], top + kTabRow} : UiRect{};
        if (offered[i]) x = details->tabs[i].right + gap;
    }
    const u32 selected = static_cast<u32>(in.selected);
    const bool pane = in.selected == UiChannelDetailsTab::members || in.selected == UiChannelDetailsTab::media ||
                      in.selected == UiChannelDetailsTab::links || in.selected == UiChannelDetailsTab::files;
    const UiChannelDetailsTab before = details->selected;
    details->selected = selected < kTabs && offered[selected] && pane ? in.selected : UiChannelDetailsTab::members;
    details->invite = in.invite && details->selected == UiChannelDetailsTab::members;
    details->hairline = {left, top + kTabRow + kUnderline, right, top + kTabRow + kUnderline + kUiTouchRowDivider};
    details->tab_row = {left, top, right, details->hairline.bottom};
    // The row scrolls by what the tabs overrun it; it keeps its scroll, starts at the start for another channel and
    // brings a newly selected tab just into view (Discord's scroll view does not centre it).
    details->tabs_scroll_maximum = maximum(0.f, x - gap + kUiTouchCardMargin - right);
    float scroll = details->channel_id == in.channel_id ? details->tabs_scroll : 0.f;
    const UiRect& chosen = details->tabs[static_cast<u32>(details->selected)];
    if (details->channel_id == in.channel_id && details->selected != before) {
        if (chosen.left - scroll < left + kUiTouchCardMargin)
            scroll = chosen.left - left - kUiTouchCardMargin;
        else if (chosen.right - scroll > right - kUiTouchCardMargin)
            scroll = chosen.right - right + kUiTouchCardMargin;
    }
    details->channel_id = in.channel_id;
    details->tabs_scroll = 0;
    ui_channel_details_scroll_tabs(details, scroll);
    details->underline = {chosen.left, chosen.bottom, chosen.right, chosen.bottom + kUnderline};
    details->list = {left, details->hairline.bottom, right, maximum(details->hairline.bottom, in.body.bottom)};
    return true;
}

bool ui_channel_details_scroll_tabs(UiChannelDetails* details, float offset) noexcept {
    const float scroll = clamp_value(offset, 0.f, details->tabs_scroll_maximum), by = details->tabs_scroll - scroll;
    if (by == 0) return false;
    for (UiRect& tab : details->tabs)
        if (ui_rect_has_area(tab)) {
            tab.left += by;
            tab.right += by;
        }
    details->underline.left += by;
    details->underline.right += by;
    details->tabs_scroll = scroll;
    return true;
}

UiRect ui_channel_details_label(const UiChannelDetails& d, u32 tab) noexcept {
    const UiRect& t = d.tabs[tab];
    return ui_rect_has_area(t) ? UiRect{t.left, t.top, t.right + kLabelRoom, t.bottom} : UiRect{};
}

UiRect ui_channel_details_invite(const UiChannelDetails& d, float scroll) noexcept {
    const float top = d.list.top + kUiTouchCardGap - scroll;
    return d.invite ? UiRect{d.list.left + kUiTouchCardMargin, top, d.list.right - kUiTouchCardMargin,
                             top + kUiTouchRowHeight}
                    : UiRect{};
}

UiChannelDetailsTarget ui_channel_details_hit_test(const UiChannelDetails& d, float scroll, float x, float y) noexcept {
    if (ui_rect_contains(d.search, x, y)) return UiChannelDetailsTarget::search;
    if (ui_rect_contains(d.notifications, x, y)) return UiChannelDetailsTarget::notifications;
    if (ui_rect_contains(d.settings, x, y)) return UiChannelDetailsTarget::settings;
    // A tab takes the row's height and the gaps beside it, half to each side, where the row shows it.
    constexpr u32 kTabs = static_cast<u32>(UiChannelDetailsTab::count);
    float before = -1;
    for (u32 i = 0; i < kTabs && ui_rect_contains(d.tab_row, x, y); ++i) {
        if (!ui_rect_has_area(d.tabs[i])) continue;
        u32 next = i + 1;
        while (next < kTabs && !ui_rect_has_area(d.tabs[next])) ++next;
        const float start = before < 0 ? d.tabs[i].left - kTabGap * .5f : (before + d.tabs[i].left) * .5f;
        const float end = next < kTabs ? (d.tabs[i].right + d.tabs[next].left) * .5f : d.tabs[i].right + kTabGap * .5f;
        if (x >= start && x < end)
            return static_cast<UiChannelDetailsTarget>(static_cast<u32>(UiChannelDetailsTarget::members) + i);
        before = d.tabs[i].right;
    }
    return y >= d.list.top && ui_rect_contains(ui_channel_details_invite(d, scroll), x, y)
               ? UiChannelDetailsTarget::invite
               : UiChannelDetailsTarget::none;
}

bool ui_channel_details_paint(const UiChannelDetails& d, float scroll, const Theme& theme,
                              PaintStream* stream) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    // The header's buttons in the muted colour, as Discord's subtle header icons.
    if ((ui_rect_has_area(d.settings) &&
         !ui_icon_paint(stream, UiIcon::settings, ui_rect_centered(d.settings, kUiTouchRowIconGlyph), colors.muted)) ||
        (ui_rect_has_area(d.search) &&
         !ui_icon_paint(stream, UiIcon::search, ui_rect_centered(d.search, kUiTouchRowIconGlyph), colors.muted)) ||
        !ui_icon_paint(stream, UiIcon::bell, ui_rect_centered(d.notifications, kUiTouchRowIconGlyph), colors.muted) ||
        !paint_stream_push_rounded(stream, d.tile, colors.card, kUiTouchTileRadius) ||
        !ui_icon_paint(stream, d.glyph, ui_rect_centered(d.tile, kUiTouchRowIconGlyph), colors.label) ||
        !paint_stream_push(stream, d.hairline, colors.divider) || !paint_stream_push_clip(stream, d.tab_row) ||
        !paint_stream_push_rounded(stream, d.underline, theme.tokens.emphasis.outline, kUnderline * .5f) ||
        !paint_stream_pop_clip(stream))
        return false;
    if (!d.invite) return true;
    const UiRect card = ui_channel_details_invite(d, scroll);
    const float middle = (card.top + card.bottom) * .5f;
    const float lead = ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconBox);
    const UiRect icon{card.left + lead, middle - kUiTouchRowIconBox * .5f, card.left + lead + kUiTouchRowIconBox,
                      middle + kUiTouchRowIconBox * .5f};
    return paint_stream_push_clip(stream, d.list) &&
           paint_stream_push_rounded_border(stream, card, colors.tile, colors.divider, kUiTouchCardRadius,
                                            kUiTouchRowDivider) &&
           ui_icon_paint(stream, UiIcon::user_plus, ui_rect_centered(icon, kUiTouchRowIconGlyph), colors.label) &&
           ui_icon_paint(stream, UiIcon::chevron_right, invite_chevron(card), colors.muted) &&
           paint_stream_pop_clip(stream);
}

UiRect ui_channel_details_row_card(const MemberListScene& s, u32 index, const UiRect& row) noexcept {
    // A row not yet arrived continues its card.
    const auto heading = [&s](u32 source_index) noexcept {
        const MemberListRow* r = member_list_view_row(*s.source, source_index);
        return r && r->kind != MemberListRowKind::member;
    };
    const u32 at = s.rows[index].source_index;
    const bool first = at == 0 || heading(at - 1), last = at + 1 >= s.source_count || heading(at + 1);
    return {s.viewport.left + kUiTouchCardMargin, row.top - (first ? 0 : kUiTouchCardRadius),
            s.viewport.right - kUiTouchCardMargin, row.bottom + (last ? 0 : kUiTouchCardRadius)};
}

bool ui_channel_details_paint_row(const MemberListScene& s, u32 index, const UiRect& row, const Theme& theme,
                                  PaintStream* stream) noexcept {
    const UiRect card = ui_channel_details_row_card(s, index, row);
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    return paint_stream_push_clip(stream, {card.left, row.top, card.right, row.bottom}) &&
           paint_stream_push_rounded(stream, card, colors.card, kUiTouchCardRadius) &&
           (card.top == row.top ||
            paint_stream_push(stream,
                              {card.left + kUiTouchRowLabelInset, row.top, card.right, row.top + kUiTouchRowDivider},
                              colors.divider)) &&
           paint_stream_pop_clip(stream);
}

bool ui_channel_details_text_output(const UiChannelDetails& d, float scroll, const UiWidgetManager& manager,
                                    UiWidgetHandle owner, const Theme& theme, UiTextOutput* out) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    // The bold name's line can be taller than its box and a pixel grid rounds it up: the clip keeps 4 DIPs below the
    // box for the descenders (g, y).
    const UiRect name_clip{d.name.left, d.name.top, d.name.right, d.name.bottom + 4};
    if (!push(out, manager, owner, {d.name_text, d.name_bytes}, d.name, name_clip, theme.text_primary, kNameStyle) ||
        !push(out, manager, owner, d.kind_label, d.kind, d.kind, colors.muted, kTextStyleSizeCodeSm))
        return false;
    // The topic in its markdown styles; the renderer gives its links, mentions and custom emoji their semantics.
    if (d.topic_text) {
        UiTextEffect themed{};
        themed.themed_styles = true;
        if (!ui_text_output_push(out, {d.topic_text->text, {&manager, owner}, d.topic, d.topic, colors.label,
                                       text_style_none, UiTextAlignment::start, UiTextAlignment::start,
                                       TextWrapping::wrap, TextOverflow::ellipsis, UiTextFace::normal, themed,
                                       d.topic_text->styles}))
            return false;
    }
    for (u32 i = 0; i < static_cast<u32>(UiChannelDetailsTab::count); ++i) {
        const UiRect label = ui_channel_details_label(d, i), clip = ui_rect_intersection(label, d.tab_row);
        if (ui_rect_has_area(clip) &&
            !push(out, manager, owner, kTabLabels[i], label, clip,
                  i == static_cast<u32>(d.selected) ? ui_emphasis_ink(theme) : colors.muted, kTabStyle))
            return false;
    }
    if (!d.invite) return true;
    const UiRect card = ui_channel_details_invite(d, scroll);
    const UiRect label{card.left + kUiTouchRowLabelInset, card.top, invite_chevron(card).left - kUiTouchRowChevronGap,
                       card.bottom};
    const UiRect clip = ui_rect_intersection(label, d.list);
    return !ui_rect_has_area(clip) ||
           push(out, manager, owner, utf8_literal("Invite Members"), label, clip, colors.label, text_style_none);
}

} // namespace maicord
#endif
