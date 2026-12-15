#include "maicord/ui/chat/inbox_scene.hpp"
#include "maicord/ui/layout/rect_edges.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {
constexpr float header_height = 52.f, filter_height = 40.f, footer_height = 48.f, inset = 12.f, gap = 8.f;
// Tabs are the shared pills (kUiTab); filter chips always show, outlined while checked.
constexpr UiLook kChip{.fill = UI_TOKEN(base_lower), .hover = UI_TOKEN(surface), .selected = UI_TOKEN(surface_high),
                       .border = UI_TOKEN(surface_high), .focus = UI_TOKEN(tokens.emphasis.outline),
                       .selected_border = UI_TOKEN(tokens.emphasis.outline), .flags = ui_look_pill};
constexpr UiLook kCard{.fill = UI_TOKEN(surface), .hover = UI_TOKEN(surface_high), .border = UI_TOKEN(surface_high)};
constexpr UiLook kChannel{.fill = UI_TOKEN(surface_high), .radius = 4, .flags = ui_look_hot_only};
constexpr UiLook kRowAction{.fill = UI_TOKEN(surface), .flags = ui_look_hot_only | ui_look_radius_sm};
constexpr UiLook kMore{.fill = UI_TOKEN(surface), .hover = UI_TOKEN(surface_high), .border = UI_TOKEN(interactive),
                       .radius = 6};
constexpr float mention_text_left = 12.f + kUiInboxAvatarExtent + 10.f;
constexpr float mention_body_top = 48.f, mention_body_line = 22.f, mention_bottom = 10.f;
constexpr u32 mention_body_lines_maximum = 3;
Utf8View mention_body(const UiInboxRow& row) noexcept {
    return row.body.bytes ? row.body : utf8_literal("Message has no text");
}
// Cards fit their message: one to three estimated lines (the estimate errs
// wide so a wrapped line is never clipped). panel_width is the inbox panel.
float row_height(const UiInboxRow& row, float panel_width) noexcept {
    if (row.kind != UiInboxRowKind::mention)
        return row.kind == UiInboxRowKind::group ? kUiInboxGroupHeight : kUiInboxChannelHeight;
    const float text_width = panel_width - inset * 2 - 4 - mention_text_left - 12;
    const u32 lines = minimum(mention_body_lines_maximum,
                              maximum(1u, ui_settings_text_lines(mention_body(row), 15.f * 1.08f, text_width)));
    return gap + mention_body_top + lines * mention_body_line + mention_bottom;
}
// The tabs whose list pages on: Mentions, and on touch the bookmarks.
bool paged_tab(UiInboxTab tab) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (tab == UiInboxTab::bookmarks) return true;
#endif
    return tab == UiInboxTab::mentions;
}
UiRect mention_avatar(UiRect card) noexcept {
    return {card.left + 12, card.top + 30, card.left + 12 + kUiInboxAvatarExtent,
            card.top + 30 + kUiInboxAvatarExtent};
}
// The touch shell's Notifications page (UiInboxScene::page); never in the desktop clients.
bool touch_page(const UiInboxScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return s.page;
#else
    static_cast<void>(s);
    return false;
#endif
}
#if defined(MAICORD_TOUCH_SHELL)
// The Notifications page (Discord's mobile page, the owner's capture 15): the shell's header names the page, the
// inbox's own header is the list's title, Recent Activity, without tabs or filters. An item is its author's avatar
// (48) 24 from the edge beside the line naming the author and where they mentioned you (two lines at most), the time
// at its end, and the message quoted under it behind a bar; server and channel rows are a touch target high.
constexpr float kPageTitle = 44, kPageItem = 84, kPageInset = 24, kPageAvatar = 48, kPagePad = 10;
constexpr float kPageText = kPageInset + kPageAvatar + 16, kPageTime = 56, kPageQuoteBar = 3;
constexpr UiLook kPageItemLook{.fill = UI_TOKEN(surface), .flags = ui_look_hot_only};
// A For Later card (Discord's ForLaterMessageCard): a reminder's due line, where the message was sent, then its author's
// avatar (40) beside the author, the message's age and two lines of it (46 with their descenders); the options button
// at the card's top end.
constexpr float kSavedAvatar = 40, kSavedText = kPageInset + kSavedAvatar + 12, kSavedOptions = 40;
constexpr float kSavedBody = 46;
float saved_top(const UiInboxRow& row, float top) noexcept {
    return top + kPagePad + (row.status.bytes ? kUiTouchLabelLine : 0) + kUiTouchLabelLine + 6;
}
UiRect saved_options(const UiRect& r) noexcept {
    return {r.right - kUiTouchCardMargin - kSavedOptions, r.top + 4, r.right - kUiTouchCardMargin,
            r.top + 4 + kSavedOptions};
}
// The page shows a For Later list (its Bookmarks and Reminders tabs).
bool for_later(const UiInboxScene& s) noexcept {
    return touch_page(s) && (s.tab == UiInboxTab::bookmarks || s.tab == UiInboxTab::reminders);
}
float page_row_height(const UiInboxScene& s, const UiInboxRow& row, float panel_width) noexcept {
    return !touch_page(s)                      ? row_height(row, panel_width)
           : row.kind == UiInboxRowKind::saved   ? saved_top(row, 0) + kUiTouchLabelLine + kSavedBody + kPagePad
           : row.kind == UiInboxRowKind::mention ? kPageItem
                                                 : 48.f;
}
UiRect item_avatar(const UiInboxScene& s, const UiInboxRow& row, UiRect r) noexcept {
    if (touch_page(s) && row.kind == UiInboxRowKind::saved) {
        const float top = saved_top(row, r.top);
        return {r.left + kPageInset, top, r.left + kPageInset + kSavedAvatar, top + kSavedAvatar};
    }
    return touch_page(s) ? UiRect{r.left + kPageInset, r.top + kPagePad, r.left + kPageInset + kPageAvatar,
                                  r.top + kPagePad + kPageAvatar}
                         : mention_avatar(r);
}
// "<author> mentioned you in <#channel · server>:" over two lines at most, composed here (owned by the output).
bool page_summary(const UiInboxScene& s, u32 slot, const UiRect& lines, Color color, UiTextOutput* out) noexcept {
    const UiInboxRow& row = s.visible[slot];
    char text[320];
    u32 used = 0;
    const auto put = [&](Utf8View part) noexcept {
        const u32 take = utf8_truncated_length(part, sizeof(text) - used);
        copy_bytes(text + used, part.data, take);
        used += take;
    };
    put(row.title);
    put(utf8_literal(" mentioned you in "));
    put(row.detail);
    put(utf8_literal(":"));
    // The clip leaves the second line's descenders room.
    const UiRect clip = ui_rect_intersection({lines.left, lines.top, lines.right, lines.bottom + 4}, s.body);
    return !ui_rect_has_area(clip) ||
           ui_text_output_push_owned(out, {{text, used}, {&s.widgets, s.rows[slot]}, lines, clip, color, 0,
                                           UiTextAlignment::start, UiTextAlignment::start, TextWrapping::wrap,
                                           TextOverflow::clip});
}
#endif
// The scene shows the content and the source rows it measured.
bool current(const UiInboxScene& s) noexcept {
    return s.active && s.content->revision == s.content_revision && s.content->tab == s.tab &&
           s.source->revision == s.source_revision && s.source->count == s.measured_count;
}
// Server headers carry a quiet "Mark all read" text button; channel rows a
// check icon button that only shows while the row is hovered or focused
// (it stays in the focus order, so the keyboard reveals it too).
constexpr float group_action_width = 104.f, channel_action_extent = 28.f, badge_width = 22.f;
UiRect action_rectangle(const UiInboxRow& row, const UiRect& r) noexcept {
    const float middle = (r.top + r.bottom) * .5f;
    if (row.kind == UiInboxRowKind::group)
        return {r.right - group_action_width - 4, middle - 12, r.right - 4, middle + 12};
    const float half = channel_action_extent * .5f;
    return {r.right - channel_action_extent - 4, middle - half, r.right - 4, middle + half};
}
bool rebuild(UiInboxScene& s) noexcept {
    clear_bytes(s.targets, sizeof(s.targets));
    clear_bytes(s.rows, sizeof(s.rows));
    clear_bytes(s.actions, sizeof(s.actions));
    clear_bytes(s.chips, sizeof(s.chips));
    s.body_owner = s.more = {};
    s.first = s.count = 0;
    s.root = ui_scene_root(&s.widgets, utf8_literal("Inbox"));
    if (!s.root.generation) return false;
    const auto& c = *s.content;
    const auto p = s.panel;
#if defined(MAICORD_TOUCH_SHELL)
    // The page's header is the shell's: no tabs, close or filters here.
    if (!touch_page(s)) {
#endif
    s.tabs[0] = ui_scene_add(s, ui_rect_edges(p, ui_start(92), ui_start(12), ui_start(184), ui_start(40)),
                             {UiInboxAction::tab_mentions}, utf8_literal("Mentions"), true, s.root);
    s.tabs[1] = ui_scene_add(s, ui_rect_edges(p, ui_start(188), ui_start(12), ui_start(272), ui_start(40)),
                             {UiInboxAction::tab_unreads}, utf8_literal("Unreads"), true, s.root);
    s.close = ui_scene_add(s, ui_rect_edges(p, ui_end(-44), ui_start(10), ui_end(-12), ui_start(42)),
                           {UiInboxAction::close}, utf8_literal("Close inbox"), true, s.root);
    if (!s.tabs[0].generation || !s.tabs[1].generation || !s.close.generation) return false;
    if (s.tab == UiInboxTab::mentions) {
        float left = s.filters.left + inset;
        const float top = s.filters.top + 6, bottom = s.filters.bottom - 6;
        const float widths[]{c.this_server_available ? 104.f : 0.f, 96.f, 72.f};
        static constexpr UiInboxAction actions[]{UiInboxAction::filter_server, UiInboxAction::filter_everyone,
                                                 UiInboxAction::filter_roles};
        static constexpr Utf8View names[]{utf8_literal("Server filter"), utf8_literal("Include @everyone mentions"),
                                          utf8_literal("Include @role mentions")};
        for (u32 i = 0; i < 3; ++i) {
            if (!widths[i]) continue;
            s.chips[i] =
                ui_scene_add(s, {left, top, left + widths[i], bottom}, {actions[i]}, names[i], !c.loading_more, s.root);
            left += widths[i] + 8;
        }
    }
#if defined(MAICORD_TOUCH_SHELL)
    } else {
        clear_bytes(s.tabs, sizeof(s.tabs));
        if (for_later(s)) {
            const float top = s.header.top + 6, bottom = s.header.bottom - 6, left = p.left + kUiTouchCardMargin;
            s.tabs[0] = ui_scene_add(s, {left, top, left + 112, bottom}, {UiInboxAction::tab_bookmarks},
                                     utf8_literal("Bookmarks"), true, s.root);
            s.tabs[1] = ui_scene_add(s, {left + 120, top, left + 232, bottom}, {UiInboxAction::tab_reminders},
                                     utf8_literal("Reminders"), true, s.root);
            if (!s.tabs[0].generation || !s.tabs[1].generation) return false;
        }
    }
#endif
    s.body_owner = ui_scene_add(s, s.body, {}, utf8_literal("Inbox items"), false, s.root);
    if (!s.body_owner.generation) return false;
    while (s.first < s.measured_count && s.offsets[s.first + 1] <= s.scroll_dips) ++s.first;
    for (u32 i = s.first; i < s.measured_count && s.count < kUiInboxVisibleRows; ++i) {
        const float top = s.body.top + s.offsets[i] - s.scroll_dips;
        if (top >= s.body.bottom) break;
        // ui_inbox_scene_update validated every row of this source revision.
        UiInboxRow row{};
        if (!s.source->resolve(s.source->context, i, &row)) return false;
#if defined(MAICORD_TOUCH_SHELL)
        const float height = page_row_height(s, row, ui_rect_width(s.panel));
#else
        const float height = row_height(row, ui_rect_width(s.panel));
#endif
        const bool card = row.kind == UiInboxRowKind::mention;
#if defined(MAICORD_TOUCH_SHELL)
        // The page's items run from edge to edge; its server and channel rows keep a card's margin.
        const float side = card || row.kind == UiInboxRowKind::saved ? 0.f : kUiTouchCardMargin;
        const UiRect r = touch_page(s) ? UiRect{s.body.left + side, top, s.body.right - side, top + height}
                                       : UiRect{s.body.left + inset, top + (card ? gap : 0), s.body.right - inset - 4,
                                                top + height};
#else
        const UiRect r{s.body.left + inset, top + (card ? gap : 0), s.body.right - inset - 4, top + height};
#endif
        const u32 slot = s.count++;
        s.visible[slot] = row;
        s.row_rectangles[slot] = r;
        const auto clipped = ui_rect_intersection(r, s.body);
#if defined(MAICORD_TOUCH_SHELL)
        if (row.kind == UiInboxRowKind::saved) {
            s.rows[slot] = ui_scene_add(s, clipped, {UiInboxAction::jump, row.id, row.channel_id},
                                        utf8_literal("Jump to message"), true, s.body_owner);
            const auto options = ui_rect_intersection(saved_options(r), s.body);
            if (ui_rect_has_area(options))
                s.actions[slot] = ui_scene_add(s, options, {UiInboxAction::options, row.id, row.channel_id},
                                               utf8_literal("Options"), true, s.body_owner);
            continue;
        }
#endif
        if (card) {
            s.rows[slot] = ui_scene_add(s, clipped, {UiInboxAction::jump, row.id, row.channel_id},
                                        utf8_literal("Jump to message"), !c.loading_more, s.body_owner);
            continue;
        }
        const bool group = row.kind == UiInboxRowKind::group;
        if (!group)
            s.rows[slot] = ui_scene_add(s, clipped, {UiInboxAction::open_channel, row.channel_id, row.channel_id},
                                        utf8_literal("Open channel"), true, s.body_owner);
        const auto action = ui_rect_intersection(action_rectangle(row, r), s.body);
        if (ui_rect_has_area(action))
            s.actions[slot] = ui_scene_add(s, action,
                                           group ? UiInboxTarget{UiInboxAction::mark_guild, row.guild_id, 0}
                                                 : UiInboxTarget{UiInboxAction::mark_channel, row.channel_id, row.channel_id},
                                           group ? utf8_literal("Mark all as read") : utf8_literal("Mark as read"), true,
                                           s.body_owner);
    }
    if (ui_rect_has_area(s.footer)
#if defined(MAICORD_TOUCH_SHELL)
        // The page's next page loading shows a spinner there, no button.
        && !(touch_page(s) && c.loading_more)
#endif
    ) {
        const float middle = (s.footer.left + s.footer.right) * .5f;
        const bool retry = c.phase == UiInboxPhase::failed;
        s.more = ui_scene_add(s, {middle - 64, s.footer.top + 8, middle + 64, s.footer.bottom - 8},
                              {retry ? UiInboxAction::retry : UiInboxAction::load_more},
                              retry ? utf8_literal("Try again") : utf8_literal("Load more"), !c.loading_more, s.root);
    }
    return ui_scene_commit(&s.widgets, s.panel, s.targets, s.focused, ui_inbox_target_equal, &s.revision);
}
// A channel row is "hot" while it or its mark-read button is hovered or focused.
bool row_hot(const UiInboxScene& s, u32 slot) noexcept {
    return ui_widget_state(s.widgets, s.rows[slot]) | ui_widget_state(s.widgets, s.actions[slot]);
}
// Mention badge: at the trailing edge, stepping left of the revealed button.
UiRect badge_rectangle(const UiInboxScene& s, u32 slot) noexcept {
    const auto r = s.row_rectangles[slot];
    const float right = row_hot(s, slot) && s.actions[slot].generation
                            ? action_rectangle(s.visible[slot], r).left - 6
                            : r.right - 10;
    return {right - badge_width, r.top + 10, right, r.bottom - 10};
}
} // namespace

bool ui_inbox_scene_channel_action_visible(const UiInboxScene& s, u32 slot) noexcept {
    return current(s) && slot < s.count && s.visible[slot].kind == UiInboxRowKind::channel &&
           s.actions[slot].generation && row_hot(s, slot);
}

bool ui_inbox_scene_current(const UiInboxScene& s) noexcept { return current(s); }
bool ui_inbox_scene_avatar(const UiInboxScene& s, u32 slot, UiRect* rectangle, UiRect* clip) noexcept {
    if (!current(s) || slot >= s.count) return false;
#if defined(MAICORD_TOUCH_SHELL)
    const UiInboxRow& row = s.visible[slot];
    if (row.kind != UiInboxRowKind::mention && row.kind != UiInboxRowKind::saved) return false;
    *rectangle = item_avatar(s, row, s.row_rectangles[slot]);
#else
    if (s.visible[slot].kind != UiInboxRowKind::mention) return false;
    *rectangle = mention_avatar(s.row_rectangles[slot]);
#endif
    *clip = s.body;
    return ui_rect_intersects(*rectangle, *clip);
}
float ui_inbox_scene_scroll_maximum(const UiInboxScene& s) noexcept {
    return maximum(0.f, s.offsets[s.measured_count] - ui_rect_height(s.body));
}
bool ui_inbox_scene_update(UiInboxScene* s, const UiInboxSource* source, const UiInboxContent* content,
                           UiRect viewport) noexcept {
    // A current scene accepted this content and source at their revisions: they were valid then.
    if (current(*s) && s->source == source && s->content == content && ui_rect_equal(s->viewport, viewport))
        return true;
    if (!ui_rect_valid(viewport) || ui_rect_width(viewport) < 240 || ui_rect_height(viewport) < 200 ||
        source->count > kUiInboxMaximumRows)
        return false;
    float offsets[kUiInboxMaximumRows + 1]{};
    const u32 count = source->count;
    const float width =
        touch_page(*s) ? ui_rect_width(viewport) : minimum(kUiInboxPreferredWidth, ui_rect_width(viewport) - 16);
    for (u32 i = 0; i < count; ++i) {
        UiInboxRow row{};
        if (!source->resolve(source->context, i, &row)) return false;
#if defined(MAICORD_TOUCH_SHELL)
        offsets[i + 1] = offsets[i] + page_row_height(*s, row, width);
#else
        offsets[i + 1] = offsets[i] + row_height(row, width);
#endif
    }
    if (s->active && s->tab != content->tab) {
        s->scroll_dips = 0;
        s->focused = {content->tab == UiInboxTab::mentions ? UiInboxAction::tab_mentions : UiInboxAction::tab_unreads};
    }
    if (!s->storage.arena.base && !ui_scene_open(&s->storage, &s->widgets, kUiInboxWidgetCapacity))
        return false;
    s->viewport = viewport;
    const float height = minimum(kUiInboxPreferredHeight, ui_rect_height(viewport) - 8);
    s->panel = touch_page(*s)
                   ? viewport
                   : UiRect{viewport.right - 8 - width, viewport.top + 4, viewport.right - 8, viewport.top + 4 + height};
    s->header = {s->panel.left, s->panel.top, s->panel.right, s->panel.top + header_height};
    const bool mentions = content->tab == UiInboxTab::mentions;
    s->filters = mentions ? UiRect{s->panel.left, s->header.bottom, s->panel.right, s->header.bottom + filter_height}
                          : UiRect{};
    bool footer = paged_tab(content->tab) && count && (content->has_more || content->loading_more ||
                                        content->phase == UiInboxPhase::failed);
#if defined(MAICORD_TOUCH_SHELL)
    // The page loads on as its end nears (ui_inbox_scene_wants_more): no Load more, only the next page's spinner or a
    // failed page's Try again.
    if (touch_page(*s))
        footer = footer && (content->loading_more || content->phase == UiInboxPhase::failed);
#endif
    s->footer = footer ? UiRect{s->panel.left, s->panel.bottom - footer_height, s->panel.right, s->panel.bottom}
                       : UiRect{};
    s->body = {s->panel.left, mentions ? s->filters.bottom : s->header.bottom, s->panel.right,
               footer ? s->footer.top : s->panel.bottom - 4};
#if defined(MAICORD_TOUCH_SHELL)
    if (touch_page(*s)) {
        s->header.bottom = s->panel.top + kPageTitle;
        s->filters = {};
        s->body.top = s->header.bottom;
    }
#endif
    if (!ui_rect_has_area(s->body)) return false;
    s->source = source;
    s->content = content;
    s->source_revision = source->revision;
    s->content_revision = content->revision;
    s->measured_count = count;
    s->tab = content->tab;
    copy_bytes(s->offsets, offsets, sizeof(offsets));
    // Mention cards keep a bottom gap under the last card.
    if (mentions && count) s->offsets[count] += gap;
    s->scroll_dips = minimum(maximum(0.f, s->scroll_dips), ui_inbox_scene_scroll_maximum(*s));
    s->active = true;
    if (!rebuild(*s)) {
        s->active = false;
        return false;
    }
    return true;
}
void ui_inbox_scene_release(UiInboxScene* s) noexcept { ui_scene_release(s); }
bool ui_inbox_scene_contains(const UiInboxScene& s, float x, float y) noexcept {
    return current(s) && ui_rect_contains(s.panel, x, y);
}
UiInboxTarget ui_inbox_scene_hit_test(const UiInboxScene& s, float x, float y) noexcept {
    return current(s) ? ui_scene_target(s, ui_widget_manager_hit_test(s.widgets, x, y)) : UiInboxTarget{};
}
UiInboxTarget ui_inbox_scene_focused_target(const UiInboxScene& s) noexcept {
    return current(s) ? ui_scene_target(s, s.widgets.focused) : UiInboxTarget{};
}
bool ui_inbox_scene_set_hover(UiInboxScene* s, float x, float y, bool* changed) noexcept {
    return current(*s) && ui_scene_hover(&s->widgets, &s->revision, x, y, changed);
}
bool ui_inbox_scene_scroll(UiInboxScene* s, float offset) noexcept {
    if (!current(*s) || !ui_coordinate_valid(offset)) return false;
    return !ui_scroll_offset_store(&s->scroll_dips, offset, ui_inbox_scene_scroll_maximum(*s)) || rebuild(*s);
}
UiScrollbarGeometry ui_inbox_scene_scrollbar(const UiInboxScene& s) noexcept {
    return current(s) ? ui_scrollbar_geometry(s.body, s.scroll_dips, s.offsets[s.measured_count])
                      : UiScrollbarGeometry{};
}
bool ui_inbox_scene_focus(UiInboxScene* s, UiInboxTarget target) noexcept {
    if (!current(*s) || target.action == UiInboxAction::none) return false;
    if (target.action == UiInboxAction::jump || target.action == UiInboxAction::open_channel ||
        target.action == UiInboxAction::mark_channel || target.action == UiInboxAction::mark_guild) {
        for (u32 i = 0; i < s->measured_count; ++i) {
            UiInboxRow row{};
            if (!s->source->resolve(s->source->context, i, &row)) return false;
            const u64 key = target.action == UiInboxAction::jump         ? row.id
                            : target.action == UiInboxAction::mark_guild ? row.guild_id
                                                                         : row.channel_id;
            const bool kind = target.action == UiInboxAction::jump         ? row.kind == UiInboxRowKind::mention
                              : target.action == UiInboxAction::mark_guild ? row.kind == UiInboxRowKind::group
                                                                           : row.kind == UiInboxRowKind::channel;
            if (!kind || key != target.id) continue;
            const float first = s->offsets[i], last = s->offsets[i + 1], height = ui_rect_height(s->body);
            const float offset = first < s->scroll_dips ? first
                                 : last > s->scroll_dips + height ? last - height
                                                                  : s->scroll_dips;
            s->focused = target;
            if (!ui_inbox_scene_scroll(s, offset)) return false;
            break;
        }
    }
    if (!ui_scene_focus_target(&s->widgets, s->targets, target, ui_inbox_target_equal)) return false;
    s->focused = target;
    ++s->revision;
    return true;
}
bool ui_inbox_scene_move_focus(UiInboxScene* s, UiInboxFocusMove move) noexcept {
    if (!current(*s)) return false;
    UiInboxTarget pick{};
    return ui_ring_pick(
               [&](auto emit) noexcept {
                   emit({UiInboxAction::tab_mentions});
                   emit({UiInboxAction::tab_unreads});
                   if (s->tab == UiInboxTab::mentions) {
                       if (s->content->this_server_available) emit({UiInboxAction::filter_server});
                       emit({UiInboxAction::filter_everyone});
                       emit({UiInboxAction::filter_roles});
                   }
                   for (u32 i = 0; i < s->measured_count; ++i) {
                       UiInboxRow row{};
                       if (!s->source->resolve(s->source->context, i, &row)) return false;
                       if (row.kind == UiInboxRowKind::mention)
                           emit({UiInboxAction::jump, row.id, row.channel_id});
                       else if (row.kind == UiInboxRowKind::group)
                           emit({UiInboxAction::mark_guild, row.guild_id, 0});
                       else {
                           emit({UiInboxAction::open_channel, row.channel_id, row.channel_id});
                           emit({UiInboxAction::mark_channel, row.channel_id, row.channel_id});
                       }
                   }
                   if (s->more.generation) emit(s->targets[s->more.slot]);
                   emit({UiInboxAction::close});
                   return true;
               },
               ui_inbox_target_equal, ui_inbox_scene_focused_target(*s), ui_ring(move), &pick) &&
           ui_inbox_scene_focus(s, pick);
}

bool ui_inbox_scene_spinner_visible(const UiInboxScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The page's next page loading: the footer's spinner.
    if (current(s) && touch_page(s) && ui_rect_has_area(s.footer) && s.content->loading_more) return true;
#endif
    return current(s) && !s.measured_count && s.content->phase == UiInboxPhase::loading;
}
#if defined(MAICORD_TOUCH_SHELL)
bool ui_inbox_scene_wants_more(const UiInboxScene& s) noexcept {
    return current(s) && touch_page(s) && paged_tab(s.tab) && s.content->has_more && !s.content->loading_more &&
           s.content->phase == UiInboxPhase::ready && s.measured_count &&
           s.scroll_dips + 2 * ui_rect_height(s.body) >= s.offsets[s.measured_count];
}
#endif
bool ui_inbox_scene_paint(const UiInboxScene& s, const Theme& theme, PaintStream* out) noexcept {
    if (!current(s)) return true;
    const auto& c = *s.content;
    UiPaint p{out, theme};
#if defined(MAICORD_TOUCH_SHELL)
    // The page lies on the page's ground with no header of its own; a For Later list's header holds its tabs. On a
    // gradient theme the ground is the shell's page canvas (the theme's backdrop, on under the navigation bar).
    if (touch_page(s)) {
        if (!ui_background_active(theme)) p.fill(s.panel, theme.base_lower);
        if (for_later(s))
            p.control<kUiTab>(s.widgets, s.tabs[0], s.tab == UiInboxTab::bookmarks)
                .control<kUiTab>(s.widgets, s.tabs[1], s.tab == UiInboxTab::reminders);
    } else {
#endif
    p.popover(s.panel, theme.scale.radius_md)
        .rule_below(s.header)
        .icon(UiIcon::inbox, ui_rect_edges(s.panel, ui_start(14), ui_start(16), ui_start(34), ui_start(36)),
              theme.text_secondary)
        .control<kUiTab>(s.widgets, s.tabs[0], s.tab == UiInboxTab::mentions)
        .control<kUiTab>(s.widgets, s.tabs[1], s.tab == UiInboxTab::unreads)
        .icon_control<kUiGhostButton>(s.widgets, s.close, UiIcon::close, 7, theme.text_secondary);
    if (s.tab == UiInboxTab::mentions)
        p.control<kChip>(s.widgets, s.chips[0], c.this_server)
            .control<kChip>(s.widgets, s.chips[1], c.everyone)
            .control<kChip>(s.widgets, s.chips[2], c.roles)
            .rule_below(s.filters);
#if defined(MAICORD_TOUCH_SHELL)
    }
#endif
    p.clip(s.body);
    for (u32 i = 0; p && i < s.count; ++i) {
        const auto& row = s.visible[i];
        const auto r = s.row_rectangles[i];
#if defined(MAICORD_TOUCH_SHELL)
        if (touch_page(s) && row.kind == UiInboxRowKind::saved) {
            p.look<kPageItemLook>(r, ui_widget_state(s.widgets, s.rows[i]))
                .rounded(item_avatar(s, row, r), theme.avatar_placeholder, kSavedAvatar * .5f)
                .icon_control<kUiGhostButton>(s.widgets, s.actions[i], UiIcon::ellipsis, 8, theme.text_secondary);
            continue;
        }
        if (touch_page(s) && row.kind == UiInboxRowKind::mention) {
            const float quote = r.top + kPagePad + 2 * kUiTouchLabelLine + 6;
            p.look<kPageItemLook>(r, ui_widget_state(s.widgets, s.rows[i]))
                .rounded(item_avatar(s, row, r), theme.avatar_placeholder, kPageAvatar * .5f)
                .fill({r.left + kPageText, quote, r.left + kPageText + kPageQuoteBar, quote + kUiTouchLabelLine},
                      ui_touch_table_colors(theme).divider);
            continue;
        }
#endif
        if (row.kind == UiInboxRowKind::mention) {
            p.look<kCard>(r, ui_widget_state(s.widgets, s.rows[i]))
                .rounded(mention_avatar(r), theme.avatar_placeholder, kUiInboxAvatarExtent * .5f);
        } else if (row.kind == UiInboxRowKind::channel) {
            p.look<kChannel>(r, ui_widget_state(s.widgets, s.rows[i]))
                .icon(row.guild_id ? UiIcon::channel : UiIcon::direct_message,
                      ui_rect_edges(r, ui_start(8), ui_start(9), ui_start(26), ui_start(27)),
                      row.muted ? theme.interactive : theme.text_secondary);
            if (row.mention_count) {
                const auto badge = badge_rectangle(s, i);
                p.rounded(badge, theme.notification, ui_rect_height(badge) * .5f);
            }
            if (ui_inbox_scene_channel_action_visible(s, i)) {
                const auto a = ui_bounds(s, s.actions[i]);
                const float icon = ui_icon_button_extent(ui_rect_width(a) - 8), x = (a.left + a.right - icon) * .5f,
                            y = (a.top + a.bottom - icon) * .5f;
                p.control<kRowAction>(s.widgets, s.actions[i])
                    .icon(UiIcon::check, {x, y, x + icon, y + icon},
                          ui_widget_state(s.widgets, s.actions[i]) ? theme.text_primary : theme.text_secondary);
            }
        } else {
            p.control<kRowAction>(s.widgets, s.actions[i]);
        }
    }
    if (!s.measured_count) {
        const auto r = s.body;
        const float x = (r.left + r.right) * .5f, y = r.top + minimum(56.f, ui_rect_height(r) * .25f);
        if (c.phase == UiInboxPhase::loading)
            p.spinner({x - 12, y - 12, x + 12, y + 12}, theme.tokens.emphasis.outline, s.spinner_phase);
        else
            p.icon(c.phase == UiInboxPhase::failed ? UiIcon::warning
#if defined(MAICORD_TOUCH_SHELL)
                   : s.tab == UiInboxTab::bookmarks ? UiIcon::bookmark
                   : s.tab == UiInboxTab::reminders ? UiIcon::recent
#endif
                   : s.tab == UiInboxTab::mentions ? UiIcon::mention
                                                   : UiIcon::check,
                   {x - 16, y - 16, x + 16, y + 16}, theme.text_secondary);
    }
    p.unclip();
    if (s.more.generation) p.control<kMore>(s.widgets, s.more).rule_above(s.footer);
#if defined(MAICORD_TOUCH_SHELL)
    else if (touch_page(s) && ui_rect_has_area(s.footer)) {
        const float x = (s.footer.left + s.footer.right) * .5f, y = (s.footer.top + s.footer.bottom) * .5f;
        p.spinner({x - 12, y - 12, x + 12, y + 12}, theme.tokens.emphasis.outline, s.spinner_phase);
    }
#endif
    return p.scrollbar(ui_inbox_scene_scrollbar(s)).end();
}

bool ui_inbox_scene_text_output(const UiInboxScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    if (!current(s)) return true;
    UiTextPen text{out, s.widgets, s.panel, s.body};
    const auto& c = *s.content;
    const bool mentions = s.tab == UiInboxTab::mentions;
#if defined(MAICORD_TOUCH_SHELL)
    const bool page = touch_page(s);
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    if (page && for_later(s)) {
        const bool bookmarks = s.tab == UiInboxTab::bookmarks;
        text(s.tabs[0], utf8_literal("Bookmarks"), ui_bounds(s, s.tabs[0]),
             bookmarks ? theme.text_primary : theme.text_secondary, text_style_bold, ui_text_center);
        text(s.tabs[1], utf8_literal("Reminders"), ui_bounds(s, s.tabs[1]),
             bookmarks ? theme.text_secondary : theme.text_primary, text_style_bold, ui_text_center);
    } else if (page)
        text(s.root, utf8_literal("Recent Activity"),
             {s.header.left + kPageInset, s.header.top + 20, s.header.right - kPageInset, s.header.bottom},
             colors.muted, kTextStyleSizeCodeSm | text_style_bold);
    else {
#endif
    text(s.root, utf8_literal("Inbox"), ui_rect_edges(s.panel, ui_start(40), ui_start(12), ui_start(88), ui_start(40)),
         theme.text_primary, text_style_bold);
    text(s.tabs[0], utf8_literal("Mentions"), ui_bounds(s, s.tabs[0]), mentions ? theme.text_primary : theme.text_secondary,
         text_style_bold, ui_text_center);
    text(s.tabs[1], utf8_literal("Unreads"), ui_bounds(s, s.tabs[1]), mentions ? theme.text_secondary : theme.text_primary,
         text_style_bold, ui_text_center);
    if (mentions) {
        const Utf8View labels[]{c.this_server ? utf8_literal("This server") : utf8_literal("All servers"),
                                utf8_literal("@everyone"), utf8_literal("@roles")};
        const bool checked[]{c.this_server, c.everyone, c.roles};
        for (u32 i = 0; i < 3; ++i)
            if (s.chips[i].generation)
                text(s.chips[i], labels[i], ui_bounds(s, s.chips[i]), checked[i] ? theme.text_primary : theme.text_secondary,
                     text_style_subtext | text_style_bold, ui_text_center);
    }
#if defined(MAICORD_TOUCH_SHELL)
    }
#endif
    for (u32 i = 0; i < s.count; ++i) {
        const auto& row = s.visible[i];
        const auto r = s.row_rectangles[i];
#if defined(MAICORD_TOUCH_SHELL)
        // A For Later card: a reminder's due line (red once due), where the message was sent, then its author, its
        // age at the end, and two lines of the message.
        if (page && row.kind == UiInboxRowKind::saved) {
            const float right = saved_options(r).left - 8;
            float y = r.top + kPagePad;
            if (row.status.bytes) {
                text(s.rows[i], row.status, {r.left + kPageInset, y, right, y + kUiTouchLabelLine},
                     row.overdue ? colors.danger : colors.muted, kTextStyleSizeCodeXs | text_style_bold,
                     ui_text_in_body);
                y += kUiTouchLabelLine;
            }
            text(s.rows[i], row.detail, {r.left + kPageInset, y, right, y + kUiTouchLabelLine}, colors.muted,
                 kTextStyleSizeCodeXs, ui_text_in_body);
            y = saved_top(row, r.top);
            const float left = r.left + kSavedText, end = r.right - kUiTouchCardMargin;
            text(s.rows[i], row.timestamp, {end - kPageTime, y, end, y + kUiTouchLabelLine}, colors.muted,
                 kTextStyleSizeCodeXs, ui_text_in_body | ui_text_end);
            text(s.rows[i], row.title, {left, y, end - kPageTime, y + kUiTouchLabelLine}, colors.label,
                 text_style_bold, ui_text_in_body);
            text(s.rows[i], mention_body(row), {left, y + kUiTouchLabelLine, end, y + kUiTouchLabelLine + kSavedBody},
                 colors.label, 0, ui_text_wrap | ui_text_in_body);
            continue;
        }
        // A page item: who mentioned you where (two lines), the time at the end, the message quoted under it.
        if (page && row.kind == UiInboxRowKind::mention) {
            const UiRect lines{r.left + kPageText, r.top + kPagePad, r.right - kPageTime,
                               r.top + kPagePad + 2 * kUiTouchLabelLine};
            const float quote = lines.bottom + 6;
            text(s.rows[i], row.timestamp,
                 {lines.right, lines.top, r.right - kUiTouchCardMargin, lines.top + kUiTouchLabelLine}, colors.muted,
                 kTextStyleSizeCodeXs, ui_text_in_body | ui_text_end);
            text(s.rows[i], mention_body(row),
                 {lines.left + kPageQuoteBar + 9, quote - 2, r.right - kUiTouchCardMargin, quote + kUiTouchLabelLine + 2},
                 colors.label, 0, ui_text_in_body);
            if (!page_summary(s, i, lines, colors.label, out)) text.fail();
            continue;
        }
#endif
        if (row.kind == UiInboxRowKind::mention) {
            constexpr auto left = ui_start(static_cast<int>(mention_text_left));
            text(s.rows[i], row.detail, ui_rect_edges(r, ui_start(12), ui_start(8), ui_end(-12), ui_start(26)),
                 theme.text_secondary, text_style_subtext, ui_text_in_body);
            text(s.rows[i], row.title, ui_rect_edges(r, left, ui_start(26), ui_end(-140), ui_start(46)), theme.text_primary,
                 text_style_bold, ui_text_in_body);
            text(s.rows[i], row.timestamp, ui_rect_edges(r, ui_end(-140), ui_start(26), ui_end(-12), ui_start(46)),
                 theme.text_secondary, text_style_subtext, ui_text_in_body | ui_text_end);
            text(s.rows[i], mention_body(row),
                 ui_rect_edges(r, left, ui_start(static_cast<int>(mention_body_top)), ui_end(-12), ui_end(-8)),
                 theme.text_primary, 0, ui_text_wrap | ui_text_in_body);
            continue;
        }
        const bool channel = row.kind == UiInboxRowKind::channel;
        // Channel names stop before the revealed button and badge, so hovering never reflows them.
        const float right = action_rectangle(row, r).left - (row.mention_count ? badge_width + 14 : 8);
        text(channel ? s.rows[i] : s.root, row.title, {channel ? r.left + 32 : r.left + 4, r.top, right, r.bottom},
             !channel ? theme.text_secondary : row.muted ? theme.interactive : theme.text_primary,
             channel ? text_style_bold : text_style_subtext | text_style_bold, ui_text_in_body);
        if (row.mention_count && channel) {
            char digits[2];
            text(s.rows[i], {digits, decimal_write(digits, minimum(row.mention_count, 99u))}, badge_rectangle(s, i),
                 theme.tokens.text.on_accent, text_style_subtext | text_style_bold, ui_text_in_body | ui_text_center);
        }
        if (!channel && s.actions[i].generation)
            text(s.actions[i], utf8_literal("Mark all read"), ui_bounds(s, s.actions[i]),
                 ui_widget_state(s.widgets, s.actions[i]) ? theme.text_primary : theme.tokens.text.link,
                 text_style_subtext | text_style_bold, ui_text_in_body | ui_text_center);
    }
    if (!s.measured_count) {
        const auto r = s.body;
        const float top = r.top + minimum(84.f, ui_rect_height(r) * .4f);
        // Discord's ForLaterIntro on touch.
        text(s.root, c.phase == UiInboxPhase::loading  ? utf8_literal("Loading…")
                     : c.phase == UiInboxPhase::failed ? utf8_literal("Couldn't load your inbox")
#if defined(MAICORD_TOUCH_SHELL)
                     : s.tab == UiInboxTab::bookmarks ? utf8_literal("Messages you save show here")
                     : s.tab == UiInboxTab::reminders ? utf8_literal("Reminders you set show here")
#endif
                     : mentions                        ? utf8_literal("No recent mentions")
                                                       : utf8_literal("No new notifications"),
             {r.left + 20, top, r.right - 20, top + 28}, theme.text_primary, text_style_bold,
             ui_text_in_body | ui_text_center);
        text(s.root, c.status.bytes                 ? c.status
                     : c.phase != UiInboxPhase::ready ? Utf8View{}
#if defined(MAICORD_TOUCH_SHELL)
                     : s.tab == UiInboxTab::bookmarks
                         ? utf8_literal("Long press a message and tap Bookmark Message. Only you see it here.")
                     : s.tab == UiInboxTab::reminders
                         ? utf8_literal("Long press a message and tap Create Reminder. It shows here when it is due.")
#endif
                     : mentions ? utf8_literal("Mentions of you will show up here.")
                                : utf8_literal("Channels with new messages will show up here."),
             {r.left + 24, top + 32, r.right - 24, top + 80}, theme.text_secondary, 0,
             ui_text_wrap | ui_text_in_body | ui_text_center);
    }
    if (s.more.generation)
        text(s.more, c.loading_more ? utf8_literal("Loading…") : c.phase == UiInboxPhase::failed ? utf8_literal("Try again")
                                                                                              : utf8_literal("Load more"),
             ui_bounds(s, s.more), c.loading_more ? theme.text_secondary : theme.text_primary, text_style_bold,
             ui_text_center);
    return text.ok();
}
} // namespace maicord
