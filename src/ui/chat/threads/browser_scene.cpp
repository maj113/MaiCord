#include "maicord/ui/chat/threads/browser_scene.hpp"
#include "maicord/ui/layout/rect_edges.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {
constexpr const UiThreadBrowserStyle& style = kUiThreadBrowserStyle;
bool current(const UiThreadBrowserScene& s) noexcept {
    return s.active && s.backing && s.view && s.view->source_publication == s.source_publication &&
        s.view->revision == s.content_revision && s.view->rows.data == s.observed_rows &&
        s.view->rows.count == s.count && s.view->tab == s.tab && s.view->page_index == s.page_index;
}
bool eligible(const UiThreadBrowserScene& s, UiThreadBrowserTarget value) noexcept {
    if (!current(s) || value.source_publication != s.source_publication || value.action == UiThreadBrowserAction::none)
        return false;
    const auto& view = *s.view;
    switch (value.action) {
    case UiThreadBrowserAction::close:
    case UiThreadBrowserAction::active:
    case UiThreadBrowserAction::archived: return !value.thread_id;
    case UiThreadBrowserAction::create_post: return !value.thread_id && view.can_create_post;
    case UiThreadBrowserAction::previous: return !value.thread_id && view.has_previous && !view.loading && !view.error;
    case UiThreadBrowserAction::next: return !value.thread_id && view.has_next && !view.loading && !view.error;
    case UiThreadBrowserAction::retry: return !value.thread_id && view.error && !view.loading;
    case UiThreadBrowserAction::open_thread:
        if (!value.thread_id || view.loading || view.error) return false;
        for (u32 i = 0; i < view.rows.count; ++i) if (view.rows[i].thread_id == value.thread_id) return true;
        return false;
    case UiThreadBrowserAction::forum_sort:
    case UiThreadBrowserAction::forum_list:
    case UiThreadBrowserAction::forum_gallery: return !value.thread_id && view.forum;
    case UiThreadBrowserAction::forum_tag:
        if (!value.thread_id || !view.forum) return false;
        for (u32 i = 0; i < view.forum->tags.count; ++i) if (view.forum->tags[i].id == value.thread_id) return true;
        return false;
#if defined(MAICORD_TOUCH_SHELL)
    case UiThreadBrowserAction::forum_tags: return !value.thread_id && view.forum && view.forum->tags.count;
#endif
    default: return false;
    }
}
UiThreadBrowserTarget target(const UiThreadBrowserScene& s, UiThreadBrowserAction action, u64 id = 0) noexcept {
    return {action, id, s.source_publication};
}
bool semantic_equal(UiThreadBrowserTarget a, UiThreadBrowserTarget b) noexcept {
    return a.action == b.action && a.thread_id == b.thread_id;
}

UiWidgetHandle add(UiThreadBrowserScene& s, const UiRect& r, UiThreadBrowserAction action,
    const Utf8View& label, UiWidgetHandle parent, u64 id = 0) noexcept {
    if (!ui_rect_has_area(r)) return {};
    const auto origin = ui_widget_handle_matches(s.body_owner, parent) ? s.body : s.panel;
    const auto value = target(s, action, id);
    const bool enabled = eligible(s, value);
    const auto result = ui_widget_manager_add_placed(&s.widgets, parent,
        action == UiThreadBrowserAction::none ? UiWidgetKind::container : UiWidgetKind::button,
        static_cast<u16>(enabled ? ui_widget_enabled | ui_widget_hit_test | ui_widget_focusable : 0), label, r,
        origin);
    if (!result.ok()) return {};
    s.backing->targets[result.handle.slot] = value;
    s.backing->targets[result.handle.slot].widget = result.handle;
    return result.handle;
}
// Forum cards share the plain rows' horizontal extent (inset, scrollbar gutter).
UiRect card_area(const UiThreadBrowserScene& s) noexcept {
    return {s.panel.left + style.inset, s.body.top, s.panel.right - style.inset - 10, s.body.bottom};
}
UiForumGrid forum_grid(const UiThreadBrowserScene& s) noexcept {
    return ui_forum_grid(ui_rect_width(card_area(s)), s.view->forum->layout);
}
#if defined(MAICORD_TOUCH_SHELL)
constexpr const UiThreadBrowserTouchStyle& touch_style = kUiThreadBrowserTouchStyle;
// A card's or a row's place in the touch list, from the list's top (body.top, unscrolled): one column of forum cards
// each as tall as its parts, a gallery's two columns (three from a tablet's width) of one height, plain thread rows.
UiRect touch_slot(const UiThreadBrowserScene& s, u32 index) noexcept {
    const auto& k = touch_style;
    const float left = s.panel.left + k.side, right = s.panel.right - k.side;
    // A thread list: one card of 64-high table rows (Discord's ThreadListTableRow: the name over its state).
    if (!s.forum) {
        const float top = k.list_top + static_cast<float>(index) * kUiTouchRowTallHeight;
        return {left, top, right, top + kUiTouchRowTallHeight};
    }
    const auto& forum = *s.view->forum;
    if (forum.layout == UiForumLayout::gallery) {
        const u32 columns = ui_rect_width(s.panel) >= k.gallery_columns_width ? 3 : 2;
        const float width = (right - left - k.card_gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
        const float x = left + static_cast<float>(index % columns) * (width + k.card_gap);
        const float top = k.list_top + static_cast<float>(index / columns) *
                                           (kUiForumStyle.gallery_card_height + k.card_gap);
        return {x, top, x + width, top + kUiForumStyle.gallery_card_height};
    }
    float top = k.list_top;
    for (u32 i = 0; i < index; ++i) top += ui_forum_touch_card_height(forum.posts[i]) + k.card_gap;
    return {left, top, right, top + ui_forum_touch_card_height(forum.posts[index])};
}
// The list's extent: its last card, then room for the New Post button floating over the list's end.
float touch_content_height(const UiThreadBrowserScene& s) noexcept {
    if (!s.count) return 0;
    const auto& k = touch_style;
    return touch_slot(s, s.count - 1).bottom + (s.view->can_create_post ? k.fab + 2 * k.fab_margin : k.list_top);
}
#endif
float content_height(const UiThreadBrowserScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (s.touch) return touch_content_height(s);
#endif
    return s.forum && s.view && s.view->forum ? ui_forum_content_height(forum_grid(s), s.count)
        : s.count * style.row_height;
}
UiRect control(const UiRect& band, float left, float right) noexcept {
    const float top = band.top + (ui_rect_height(band) - style.button_height) * .5f;
    return {left, top, right, top + style.button_height};
}
#if defined(MAICORD_TOUCH_SHELL)
// The touch layout: the header row's pill buttons (a forum's Sort & View, Tags when it has tags, and Older Posts at
// the row's end, on while the archived posts show; a thread list's Active and Archived), the cards, Retry on the status
// line after a failure, the page buttons when there are other pages, and the New Post button over the list's foot.
bool rebuild_touch(UiThreadBrowserScene& s) noexcept {
    const auto& k = touch_style;
    clear_bytes(s.backing, sizeof(*s.backing));
    s.body_owner = s.retry = s.create_post = s.forum_sort = s.forum_list = s.forum_gallery = s.forum_tags = s.close =
        s.active_tab = s.archived_tab = s.previous = s.next = {};
    s.root = ui_scene_root(&s.widgets, utf8_literal("Thread browser"));
    if (!s.root.generation) return false;
    const float left = s.panel.left + k.side, right = s.panel.right - k.side;
    const float top = s.tabs.top + (k.row_height - k.button_height) * .5f;
    const auto pill = [&](float x, float width) noexcept { return UiRect{x, top, x + width, top + k.button_height}; };
    const bool archived = s.tab == UiThreadBrowserTab::archived;
    if (s.forum) {
        const UiRect sort = pill(left, kUiForumTouchSortWidth);
        s.forum_sort = add(s, sort, UiThreadBrowserAction::forum_sort, utf8_literal("Sort & View"), s.root);
        if (!s.forum_sort.generation) return false;
        if (s.view->forum->tags.count) {
            s.forum_tags = add(s, pill(sort.right + k.button_gap, kUiForumTouchTagsWidth),
                               UiThreadBrowserAction::forum_tags, utf8_literal("Tags"), s.root);
            if (!s.forum_tags.generation) return false;
        }
        // One button turns the older (archived) posts on and off.
        const UiRect older = pill(right - kUiForumTouchOlderWidth, kUiForumTouchOlderWidth);
        if (archived)
            s.active_tab = add(s, older, UiThreadBrowserAction::active, utf8_literal("Older posts, shown"), s.root);
        else
            s.archived_tab = add(s, older, UiThreadBrowserAction::archived, utf8_literal("Older posts"), s.root);
        for (u32 i = 0; i < s.count; ++i)
            s.backing->reply_bytes[i] =
                static_cast<u8>(decimal_write(s.backing->replies[i], s.view->forum->posts[i].reply_count));
    } else {
        const UiRect active = pill(left, kUiForumTouchActiveWidth);
        s.active_tab = add(s, active, UiThreadBrowserAction::active, utf8_literal("Active threads"), s.root);
        s.archived_tab = add(s, pill(active.right + k.button_gap, kUiForumTouchArchivedWidth),
                             UiThreadBrowserAction::archived, utf8_literal("Archived threads"), s.root);
        if (!s.active_tab.generation || !s.archived_tab.generation) return false;
    }
    s.body_owner = add(s, s.body, UiThreadBrowserAction::none,
                       s.forum ? utf8_literal("Post list viewport") : utf8_literal("Thread list viewport"), s.root);
    if (!s.body_owner.generation) return false;
    for (u32 i = 0; i < s.count; ++i) {
        UiRect card = touch_slot(s, i);
        card.top += s.body.top - s.scroll_dips;
        card.bottom += s.body.top - s.scroll_dips;
        s.backing->cards[i] = card;
        const auto clip = ui_rect_intersection(card, s.body);
        if (!ui_rect_has_area(clip)) continue;
        const auto& row = s.view->rows[i];
        s.backing->rows[i] = add(s, clip, UiThreadBrowserAction::open_thread,
                                 row.name.bytes ? row.name
                                 : s.forum      ? utf8_literal("Untitled post")
                                                : utf8_literal("Unnamed thread"),
                                 s.body_owner, row.thread_id);
        if (!s.backing->rows[i].generation) return false;
    }
    if (ui_rect_height(s.footer) > 0) {
        const float button_width = minimum(84.f, (right - left) * .32f);
        s.previous = add(s, control(s.footer, left, left + button_width), UiThreadBrowserAction::previous,
                         utf8_literal("Previous page"), s.root);
        s.next = add(s, control(s.footer, right - button_width, right), UiThreadBrowserAction::next,
                     utf8_literal("Next page"), s.root);
        if (!s.previous.generation || !s.next.generation) return false;
    }
    if (s.view->error) {
        const float retry_width = minimum(72.f, ui_rect_width(s.status) * .4f);
        s.retry = add(s, control(s.status, right - retry_width, right), UiThreadBrowserAction::retry,
                      utf8_literal("Retry loading threads"), s.root);
        if (!s.retry.generation) return false;
    }
    // Last, so it takes a tap over the cards under it.
    if (s.view->can_create_post) {
        const float end = s.panel.right - k.fab_margin, foot = s.body.bottom - k.fab_margin;
        s.create_post = add(s, {end - k.fab, foot - k.fab, end, foot}, UiThreadBrowserAction::create_post,
                            s.forum ? utf8_literal("New Post") : utf8_literal("Create post"), s.root);
        if (!s.create_post.generation) return false;
    }
    if (!ui_widget_manager_layout_rectangle(&s.widgets, s.panel).ok()) return false;
    if (const u32 slot = ui_scene_focus_target(&s.widgets, s.backing->targets, s.focused, semantic_equal))
        s.focused = s.backing->targets[slot];
    ++s.revision;
    ++s.rebuilds;
    return true;
}
#endif
bool rebuild(UiThreadBrowserScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (s.touch) return rebuild_touch(s);
#endif
    clear_bytes(s.backing, sizeof(*s.backing));
    s.body_owner = s.retry = s.create_post = s.forum_sort = s.forum_list = s.forum_gallery = {};
    s.root = ui_scene_root(&s.widgets, utf8_literal("Thread browser"));
    if (!s.root.generation) return false;
    const float left = s.panel.left + style.inset, right = s.panel.right - style.inset;
    s.close = add(s, control(s.header, right - style.button_height, right),
        UiThreadBrowserAction::close, utf8_literal("Close thread browser"), s.root);
    if (s.view->can_create_post) {
        const float end = right - style.button_height - style.gap;
        s.create_post = add(s, control(s.header, maximum(left, end - style.create_button_width), end),
            UiThreadBrowserAction::create_post, s.forum ? utf8_literal("New post") : utf8_literal("Create post"), s.root);
        if (!s.create_post.generation) return false;
    }
    const float tab_width = (right - left - style.gap) * .5f;
    s.active_tab = add(s, control(s.tabs, left, left + tab_width),
        UiThreadBrowserAction::active, utf8_literal("Active threads"), s.root);
    s.archived_tab = add(s, control(s.tabs, left + tab_width + style.gap, right),
        UiThreadBrowserAction::archived, utf8_literal("Archived threads"), s.root);
    if (s.forum) {
        const auto& forum = *s.view->forum;
        auto& toolbar = s.backing->toolbar;
        ui_forum_toolbar_layout({left, s.toolbar.top, right, s.toolbar.bottom}, forum, &toolbar);
        s.backing->grid = forum_grid(s);
        s.forum_sort = add(s, toolbar.sort, UiThreadBrowserAction::forum_sort, utf8_literal("Sort by"), s.root);
        s.forum_list = add(s, toolbar.list, UiThreadBrowserAction::forum_list, utf8_literal("List"), s.root);
        s.forum_gallery = add(s, toolbar.gallery, UiThreadBrowserAction::forum_gallery, utf8_literal("Gallery"), s.root);
        if (!s.forum_sort.generation || !s.forum_list.generation || !s.forum_gallery.generation) return false;
        for (u32 i = 0; i < toolbar.chip_count; ++i) {
            const auto chip = ui_rect_intersection(toolbar.chips[i], s.toolbar);
            if (!ui_rect_has_area(chip)) continue;
            s.backing->chips[i] = add(s, chip, UiThreadBrowserAction::forum_tag, forum.tags[i].name, s.root,
                forum.tags[i].id);
            if (!s.backing->chips[i].generation) return false;
        }
        for (u32 i = 0; i < s.count; ++i) {
            const u8 bytes = static_cast<u8>(decimal_write(s.backing->replies[i], forum.posts[i].reply_count));
            s.backing->reply_bytes[i] = bytes;
        }
    }
    s.body_owner = add(s, s.body, UiThreadBrowserAction::none,
        s.forum ? utf8_literal("Post list viewport") : utf8_literal("Thread list viewport"), s.root);
    for (u32 i = 0; i < s.count; ++i) {
        const float top = s.body.top + i * style.row_height - s.scroll_dips;
        const UiRect card = s.forum ? ui_forum_card_rectangle(card_area(s), s.backing->grid, i, s.scroll_dips)
            : UiRect{left, top, right - 10, top + style.row_height};
        s.backing->cards[i] = card;
        const auto clip = ui_rect_intersection(card, s.body);
        if (!ui_rect_has_area(clip)) continue;
        const auto& row = s.view->rows[i];
        s.backing->rows[i] = add(s, clip, UiThreadBrowserAction::open_thread,
            row.name.bytes ? row.name : s.forum ? utf8_literal("Untitled post") : utf8_literal("Unnamed thread"),
            s.body_owner, row.thread_id);
        if (!s.backing->rows[i].generation) return false;
    }
    const float button_width = minimum(84.f, (right - left) * .32f);
    s.previous = add(s, control(s.footer, left, left + button_width),
        UiThreadBrowserAction::previous, utf8_literal("Previous page"), s.root);
    s.next = add(s, control(s.footer, right - button_width, right),
        UiThreadBrowserAction::next, utf8_literal("Next page"), s.root);
    if (s.view->error) {
        const float retry_width = minimum(72.f, ui_rect_width(s.status) * .4f);
        s.retry = add(s, control(s.status, right - retry_width, right),
            UiThreadBrowserAction::retry, utf8_literal("Retry loading threads"), s.root);
    }
    if (!s.close.generation || !s.active_tab.generation || !s.archived_tab.generation ||
        !s.body_owner.generation || !s.previous.generation || !s.next.generation ||
        (s.view->error && !s.retry.generation)) return false;
    if (!ui_widget_manager_layout_rectangle(&s.widgets, s.panel).ok()) return false;
    if (const u32 slot = ui_scene_focus_target(&s.widgets, s.backing->targets, s.focused, semantic_equal))
        s.focused = s.backing->targets[slot];
    ++s.revision;
    ++s.rebuilds;
    return true;
}
inline Utf8View state_text(const UiThreadBrowserScene& s) noexcept {
    if (s.view->loading) return utf8_literal("Loading threads…");
    if (s.view->error) return utf8_literal("Couldn't load threads");
    if (s.tab == UiThreadBrowserTab::active && !s.view->inventory_synced)
        return utf8_literal("Loading threads…");
    return s.tab == UiThreadBrowserTab::search ? utf8_literal("No matching threads")
        : s.tab == UiThreadBrowserTab::archived ? utf8_literal("No archived threads on this page")
        : utf8_literal("No active threads");
}
// The empty list's spinner while it loads, else its glyph.
void paint_empty(UiPaint& p, const UiThreadBrowserScene& s, const Theme& t) noexcept {
    const float x = (s.body.left + s.body.right) * .5f, y = s.body.top + minimum(30.f, ui_rect_height(s.body) * .2f);
    if (s.view->loading)
        p.spinner({x - 10, y - 10, x + 10, y + 10}, t.tokens.emphasis.outline, s.spinner_phase);
    else
        p.icon(s.view->error ? UiIcon::warning : UiIcon::thread, {x - 12, y - 12, x + 12, y + 12}, t.text_secondary);
}
} // namespace

bool ui_thread_browser_scene_current(const UiThreadBrowserScene& s) noexcept { return current(s); }
bool ui_thread_browser_scene_spinner_visible(const UiThreadBrowserScene& s) noexcept {
    return current(s) && !s.count && s.view->loading;
}
bool ui_thread_browser_scene_update(UiThreadBrowserScene* s, const UiThreadBrowserView* view,
    const UiRect& viewport) noexcept {
    if (current(*s) && s->view == view && ui_rect_equal(s->viewport, viewport)) return true;
    if (!view->source_publication || view->rows.count > kUiThreadBrowserPageCapacity ||
        (view->rows.count && !view->rows.data) || view->tab > UiThreadBrowserTab::search ||
        !utf8_validate(view->title).valid || !utf8_validate(view->status).valid || !ui_rect_valid(viewport) ||
        ui_rect_width(viewport) < 180 || ui_rect_height(viewport) < style.header_height +
            style.tabs_height + style.status_height + style.footer_height + 24) return false;
    // The browser builds the forum posts with its rows, one each and in the same order, and its sources hold each
    // thread once (app/chat/threads/browser.cpp project_forum, chat-state walk, decoded pages).
    if (view->forum && !ui_forum_view_valid(*view->forum)) return false;
    for (u32 i = 0; i < view->rows.count; ++i) {
        const auto& row = view->rows[i];
        if (!row.thread_id || !utf8_validate(row.name).valid || (row.type != 10 && row.type != 11 && row.type != 12))
            return false;
    }
    if (!s->storage.arena.base) {
        if (!ui_scene_open(&s->storage, &s->widgets, kUiThreadBrowserWidgetCapacity, sizeof(UiThreadBrowserBacking),
                           alignof(UiThreadBrowserBacking))) return false;
        s->backing = ui_fixed_widget_storage_sidecar<UiThreadBrowserBacking>(s->storage);
    }
    const bool same_page = s->active && s->source_publication == view->source_publication &&
        s->tab == view->tab && s->page_index == view->page_index;
    if (!same_page) {
        s->scroll_dips = 0;
        // Borrowed results never transfer row focus to a new account/parent/page.
        if (s->focused.action == UiThreadBrowserAction::open_thread) reset_value(&s->focused);
    }
    s->view = view;
    s->observed_rows = view->rows.data;
    s->source_publication = view->source_publication;
    s->content_revision = view->revision;
    s->page_index = view->page_index;
    s->count = static_cast<u32>(view->rows.count);
    s->tab = view->tab;
    s->viewport = s->panel = viewport;
    s->header = {viewport.left, viewport.top, viewport.right, viewport.top + style.header_height};
    s->tabs = {viewport.left, s->header.bottom, viewport.right, s->header.bottom + style.tabs_height};
    s->status = {viewport.left, s->tabs.bottom, viewport.right, s->tabs.bottom + style.status_height};
    s->footer = {viewport.left, viewport.bottom - style.footer_height, viewport.right, viewport.bottom};
    s->forum = view->forum != nullptr;
    float toolbar_height = 0;
    if (s->forum) {
        UiForumToolbar toolbar{};
        ui_forum_toolbar_layout({viewport.left + style.inset, s->status.bottom, viewport.right - style.inset,
            s->status.bottom}, *view->forum, &toolbar);
        // The band never takes the last 24 DIPs of the body; overflowing chip rows clip.
        toolbar_height = minimum(toolbar.height, maximum(0.f, s->footer.top - s->status.bottom - 24));
    }
    s->toolbar = {viewport.left, s->status.bottom, viewport.right, s->status.bottom + toolbar_height};
    s->body = {viewport.left, s->toolbar.bottom, viewport.right, s->footer.top};
#if defined(MAICORD_TOUCH_SHELL)
    // The touch layout: no header (the page's names the channel), the header row and its divider, the status line
    // only while it says something, the page buttons only while there are other pages.
    if (s->touch) {
        const float status = view->status.bytes || view->error ? style.status_height : 0.f;
        const float footer = view->has_previous || view->has_next ? style.footer_height : 0.f;
        s->header = {viewport.left, viewport.top, viewport.right, viewport.top};
        s->tabs = {viewport.left, viewport.top, viewport.right,
                   viewport.top + touch_style.row_height + touch_style.divider};
        s->status = {viewport.left, s->tabs.bottom, viewport.right, s->tabs.bottom + status};
        s->toolbar = {viewport.left, s->status.bottom, viewport.right, s->status.bottom};
        s->footer = {viewport.left, viewport.bottom - footer, viewport.right, viewport.bottom};
        s->body = {viewport.left, s->toolbar.bottom, viewport.right, s->footer.top};
    }
#endif
    s->scroll_dips = minimum(maximum(0.f, s->scroll_dips), ui_thread_browser_scene_scroll_maximum(*s));
    UiLabelWriter page{s->page_text, &s->page_bytes};
    page << utf8_literal("Page ") << static_cast<u64>(s->page_index) + 1;
    if (view->tab != UiThreadBrowserTab::archived)
        page << utf8_literal(" · ") << view->total << (view->total == 1 ? utf8_literal(" thread") : utf8_literal(" threads"));
    s->active = true;
    if (!rebuild(*s)) { s->active = false; return false; }
    return true;
}
void ui_thread_browser_scene_release(UiThreadBrowserScene* s) noexcept { ui_scene_release(s); }
bool ui_thread_browser_scene_contains(const UiThreadBrowserScene& s, float x, float y) noexcept {
    return current(s) && ui_rect_contains(s.panel, x, y);
}
bool ui_thread_browser_scene_target_current(const UiThreadBrowserScene& s, UiThreadBrowserTarget value) noexcept {
    return eligible(s, value) && value.widget.generation && value.widget.slot < kUiThreadBrowserWidgetCapacity &&
        ui_widget_manager_input_enabled(s.widgets, value.widget) &&
        ui_thread_browser_target_equal(s.backing->targets[value.widget.slot], value);
}
UiThreadBrowserTarget ui_thread_browser_scene_target(const UiThreadBrowserScene& s, UiWidgetHandle handle) noexcept {
    if (!current(s) || handle.slot >= kUiThreadBrowserWidgetCapacity ||
        !ui_widget_manager_input_enabled(s.widgets, handle)) return {};
    const auto value = s.backing->targets[handle.slot];
    return ui_thread_browser_scene_target_current(s, value) ? value : UiThreadBrowserTarget{};
}
UiThreadBrowserTarget ui_thread_browser_scene_hit_test(const UiThreadBrowserScene& s, float x, float y) noexcept {
    if (!current(s)) return {};
    return ui_thread_browser_scene_target(s, ui_widget_manager_hit_test(s.widgets, x, y));
}
UiThreadBrowserTarget ui_thread_browser_scene_focused_target(const UiThreadBrowserScene& s) noexcept {
    return ui_thread_browser_scene_target(s, s.widgets.focused);
}
bool ui_thread_browser_scene_set_hover(UiThreadBrowserScene* s, float x, float y, bool* changed) noexcept {
    return current(*s) && ui_scene_hover(&s->widgets, &s->revision, x, y, changed);
}
float ui_thread_browser_scene_scroll_maximum(const UiThreadBrowserScene& s) noexcept {
    return maximum(0.f, content_height(s) - ui_rect_height(s.body));
}
bool ui_thread_browser_scene_scroll(UiThreadBrowserScene* s, float offset) noexcept {
    if (!current(*s) || !ui_coordinate_valid(offset)) return false;
    return !ui_scroll_offset_store(&s->scroll_dips, offset, ui_thread_browser_scene_scroll_maximum(*s)) ||
           rebuild(*s);
}
bool ui_thread_browser_scene_focus(UiThreadBrowserScene* s, UiThreadBrowserTarget value) noexcept {
    if (!eligible(*s, value) ||
        (value.widget.generation && !ui_thread_browser_scene_target_current(*s, value))) return false;
    if (value.action == UiThreadBrowserAction::open_thread) {
        for (u32 i = 0; i < s->count; ++i) {
            if (s->view->rows[i].thread_id != value.thread_id) continue;
#if defined(MAICORD_TOUCH_SHELL)
            if (s->touch) {
                const UiRect slot = touch_slot(*s, i);
                const float height = ui_rect_height(s->body), extent = ui_rect_height(slot);
                const float offset = slot.top < s->scroll_dips ? slot.top
                    : slot.bottom > s->scroll_dips + height ? (extent > height ? slot.top : slot.bottom - height)
                                                            : s->scroll_dips;
                if (!ui_thread_browser_scene_scroll(s, offset)) return false;
                break;
            }
#endif
            const auto grid = s->forum ? forum_grid(*s) : UiForumGrid{1, 0, style.row_height, 0};
            const float extent = grid.card_height;
            const float first = static_cast<float>(i / grid.columns) * (grid.card_height + grid.gap);
            const float last = first + extent;
            const float height = ui_rect_height(s->body);
            const float offset = first < s->scroll_dips ? first
                : last > s->scroll_dips + height ? (extent > height ? first : last - height) : s->scroll_dips;
            if (!ui_thread_browser_scene_scroll(s, offset)) return false;
            break;
        }
    }
    const u32 slot = ui_scene_focus_target(&s->widgets, s->backing->targets, value, semantic_equal);
    if (!slot) return false;
    s->focused = s->backing->targets[slot];
    ++s->revision;
    return true;
}
bool ui_thread_browser_scene_move_focus(UiThreadBrowserScene* s, bool reverse) noexcept {
    if (!current(*s)) return false;
    UiThreadBrowserTarget pick{};
    // Close, Create post, both tabs, the forum controls (sort, List, Gallery, tag chips), the page rows, then
    // Retry and both page buttons.
    return ui_ring_pick(
               [&](auto emit) noexcept {
                   const auto emit_action = [&](UiThreadBrowserAction action, u64 id = 0) noexcept {
                       const auto value = target(*s, action, id);
                       if (eligible(*s, value)) emit(value);
                   };
                   const UiThreadBrowserAction header[]{UiThreadBrowserAction::close, UiThreadBrowserAction::create_post,
                                                        UiThreadBrowserAction::active, UiThreadBrowserAction::archived,
                                                        UiThreadBrowserAction::forum_sort, UiThreadBrowserAction::forum_list,
                                                        UiThreadBrowserAction::forum_gallery};
                   for (const auto action : header) emit_action(action);
                   if (s->forum && s->view->forum)
                       for (u32 i = 0; i < s->view->forum->tags.count && i < s->backing->toolbar.chip_count; ++i)
                           if (s->backing->chips[i].generation)
                               emit_action(UiThreadBrowserAction::forum_tag, s->view->forum->tags[i].id);
                   for (u32 i = 0; i < s->view->rows.count; ++i)
                       emit_action(UiThreadBrowserAction::open_thread, s->view->rows[i].thread_id);
                   const UiThreadBrowserAction footer[]{UiThreadBrowserAction::retry, UiThreadBrowserAction::previous,
                                                        UiThreadBrowserAction::next};
                   for (const auto action : footer) emit_action(action);
                   return true;
               },
               semantic_equal, ui_thread_browser_scene_focused_target(*s), reverse ? Ring::previous : Ring::next,
               &pick) &&
           ui_thread_browser_scene_focus(s, pick);
}
// The current tab carries the accent selection tint (as selected pills and checked menu rows do), so it reads
// as chosen rather than as a well.
UiLook ui_thread_browser_look() noexcept {
    return {.fill = UI_TOKEN(surface), .hover = UI_TOKEN(surface_high), .border = UI_TOKEN(surface_high),
            .selected_border = UI_TOKEN(tokens.emphasis.outline), .radius = style.radius,
            .flags = ui_look_selected_emphasis};
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// Whether a header row button shows its on state: Tags while a tag filters the posts, Older Posts while the archived
// posts show, a thread list's tab while it is the tab shown.
bool touch_on(const UiThreadBrowserScene& s, UiWidgetHandle handle) noexcept {
    if (ui_widget_handle_equal(handle, s.forum_tags)) {
        for (u32 i = 0; i < s.view->forum->tags.count; ++i)
            if (s.view->forum->tags[i].selected) return true;
        return false;
    }
    if (ui_widget_handle_equal(handle, s.active_tab))
        return s.forum ? true : s.tab == UiThreadBrowserTab::active;
    return !s.forum && ui_widget_handle_equal(handle, s.archived_tab) && s.tab == UiThreadBrowserTab::archived;
}
// The ground, the header row's divider, its buttons ("secondary": a 12% grey plate; on: the brand's), the thread rows
// or the forum's cards, the empty list's spinner or glyph and the page buttons. The New Post button floats over all
// of it: ui_thread_browser_scene_paint_overlay.
bool paint_touch(const UiThreadBrowserScene& s, const Theme& t, PaintStream* out) noexcept {
    const auto& k = touch_style;
    UiPaint p{out, t};
    p.fill(s.panel, t.base_lower).fill(ui_rect_edges(s.tabs, ui_start(0), ui_end(-k.divider), ui_end(0), ui_end(0)),
                                      t.tokens.border.subtle);
    const UiWidgetHandle pills[]{s.forum_sort, s.forum_tags, s.active_tab, s.archived_tab, s.retry, s.previous, s.next};
    for (const UiWidgetHandle handle : pills) {
        if (!handle.generation) continue;
        const UiRect r = ui_bounds(s, handle);
        const bool on = touch_on(s, handle);
        p.rounded_border(r, on ? t.tokens.emphasis.fill : t.tokens.border.outline,
                         on ? t.tokens.emphasis.fill : t.tokens.border.subtle, k.button_radius, 1);
    }
    const UiWidgetHandle glyphs[]{s.forum_sort, s.forum_tags};
    static constexpr UiIcon icons[]{UiIcon::sort, UiIcon::tag};
    for (u32 i = 0; i < 2; ++i)
        if (glyphs[i].generation) {
            const UiRect r = ui_bounds(s, glyphs[i]);
            const float y = (r.top + r.bottom - k.button_icon) * .5f;
            p.icon(icons[i], {r.left + k.button_padding, y, r.left + k.button_padding + k.button_icon, y + k.button_icon},
                   touch_on(s, glyphs[i]) ? t.tokens.emphasis.text : t.tokens.text.normal);
        }
    p.clip(s.body);
    // A thread list's card of rows, a divider from the label's start between them; each row's glyph centred in its
    // 32 box 12 from the card's edge.
    if (!s.forum && s.count) {
        const float shift = s.body.top - s.scroll_dips;
        UiRect card = touch_slot(s, 0);
        card.top += shift;
        card.bottom = touch_slot(s, s.count - 1).bottom + shift;
        p.rounded(card, t.surface_high, kUiTouchCardRadius);
    }
    for (u32 i = 0; p && !s.forum && i < s.count; ++i) {
        if (!s.backing->rows[i].generation) continue;
        const auto r = s.backing->cards[i];
        if (i)
            p.fill({r.left + kUiTouchRowLabelInset, r.top, r.right, r.top + kUiTouchRowDivider}, t.tokens.border.subtle);
        const float x = r.left + kUiTouchRowPadding + (kUiTouchRowIconBox - kUiTouchRowIconGlyph) * .5f;
        const float y = (r.top + r.bottom - kUiTouchRowIconGlyph) * .5f;
        p.icon(s.view->rows[i].type == 12 ? UiIcon::lock : UiIcon::thread,
               {x, y, x + kUiTouchRowIconGlyph, y + kUiTouchRowIconGlyph}, t.tokens.text.muted);
    }
    if (!s.count) paint_empty(p, s, t);
    p.unclip();
    if (s.forum && p && !ui_forum_channel_paint(s, t, out)) p.fail();
    if (ui_rect_height(s.footer) > 0) p.rule_above(s.footer);
    return p.end();
}
bool text_touch(const UiThreadBrowserScene& s, const Theme& t, UiTextOutput* out) noexcept {
    const auto& k = touch_style;
    UiTextPen text{out, s.widgets, s.panel, s.body};
    constexpr u32 label_style = kTextStyleSizeCodeSm | text_style_bold;
    const UiWidgetHandle buttons[]{s.forum_sort, s.forum_tags, s.active_tab, s.archived_tab, s.retry, s.previous, s.next};
    const Utf8View labels[]{utf8_literal("Sort & View"), utf8_literal("Tags"),
                            s.forum ? utf8_literal("Older Posts") : utf8_literal("Active"),
                            s.forum ? utf8_literal("Older Posts") : utf8_literal("Archived"), utf8_literal("Retry"),
                            utf8_literal("Previous"), utf8_literal("Next")};
    for (u32 i = 0; i < 7; ++i) {
        if (!buttons[i].generation) continue;
        const UiRect r = ui_bounds(s, buttons[i]);
        const float lead = i < 2 ? k.button_icon + k.button_icon_gap : 0.f;
        text(buttons[i], labels[i], {r.left + k.button_padding + lead, r.top, r.right - k.button_padding, r.bottom},
             touch_on(s, buttons[i]) ? t.tokens.emphasis.text : t.tokens.text.normal, label_style,
             i < 2 ? 0u : ui_text_center);
    }
    if (ui_rect_height(s.status) > 0)
        text(s.root, s.view->error && !s.view->status.bytes ? utf8_literal("Couldn't load threads") : s.view->status,
             {s.panel.left + k.side, s.status.top,
              s.retry.generation ? ui_bounds(s, s.retry).left - k.button_gap : s.panel.right - k.side, s.status.bottom},
             s.view->error ? t.notification : t.tokens.text.muted, kTextStyleSizeCodeSm);
    for (u32 i = 0; !s.forum && i < s.count; ++i) {
        if (!s.backing->rows[i].generation) continue;
        const auto r = s.backing->cards[i];
        const auto& row = s.view->rows[i];
        const float left = r.left + kUiTouchRowLabelInset, right = r.right - kUiTouchRowPadding;
        const float top = r.top + kUiTouchRowPadding;
        text(s.backing->rows[i], row.name.bytes ? row.name : utf8_literal("Unnamed thread"),
             {left, top, right, top + kUiTouchLabelLine},
             s.view->loading || s.view->error ? t.tokens.text.muted : t.tokens.text.normal, kTextStyleSizeCodeMd,
             ui_text_in_body)
            (s.backing->rows[i],
             row.type == 12 ? (row.archived ? utf8_literal("Private · Archived") : utf8_literal("Private · Active"))
                            : (row.archived ? utf8_literal("Archived") : utf8_literal("Active")),
             {left, top + kUiTouchLabelLine, right, top + kUiTouchLabelLine + kUiTouchSubLabelLine},
             t.tokens.text.muted, kTextStyleSizeCodeSm, ui_text_in_body);
    }
    if (!s.count && !s.forum) {
        // An empty active list says what Discord's does: no threads, and what a thread is for.
        const float top = s.body.top + minimum(52.f, ui_rect_height(s.body) * .35f);
        const bool none = !s.view->loading && !s.view->error && s.tab == UiThreadBrowserTab::active &&
                          s.view->inventory_synced;
        const UiRect line{s.panel.left + 2 * k.side, top, s.panel.right - 2 * k.side, minimum(s.body.bottom, top + 28)};
        text(s.root, none ? utf8_literal("No threads.") : state_text(s), line,
             none ? t.tokens.text.normal : t.tokens.text.muted,
             (none ? kTextStyleSizeCodeMd : kTextStyleSizeCodeSm) | text_style_bold,
             ui_text_in_body | ui_text_center | ui_text_wrap);
        if (none)
            text(s.root, utf8_literal("Threads keep a conversation together in a short-lived text channel."),
                 {line.left, line.bottom + 4, line.right, minimum(s.body.bottom, line.bottom + 48)}, t.tokens.text.muted,
                 kTextStyleSizeCodeSm, ui_text_in_body | ui_text_center | ui_text_wrap);
    }
    if (s.forum && text.ok() && !ui_forum_channel_text_output(s, t, out)) text.fail();
    if (ui_rect_height(s.footer) > 0)
        text(s.root, {s.page_text, s.page_bytes},
             {ui_bounds(s, s.previous).right + k.button_gap, s.footer.top, ui_bounds(s, s.next).left - k.button_gap,
              s.footer.bottom},
             t.tokens.text.muted, kTextStyleSizeCodeSm, ui_text_center);
    return text.ok();
}
} // namespace
bool ui_thread_browser_scene_paint_overlay(const UiThreadBrowserScene& s, const Theme& t, PaintStream* out) noexcept {
    if (!current(s) || !s.touch || !s.create_post.generation) return true;
    const UiRect r = ui_bounds(s, s.create_post);
    const float x = (r.left + r.right) * .5f, y = (r.top + r.bottom) * .5f;
    UiPaint p{out, t};
    return p.rounded(r, t.tokens.emphasis.fill, ui_rect_height(r) * .5f)
        .icon(UiIcon::plus, {x - 12, y - 12, x + 12, y + 12}, t.tokens.emphasis.text)
        .end();
}
#endif
bool ui_thread_browser_scene_paint(const UiThreadBrowserScene& s, const Theme& t, PaintStream* out) noexcept {
    if (!current(s)) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.touch) return paint_touch(s, t, out);
#endif
    const auto look = ui_thread_browser_look();
    UiPaint p{out, t};
    p.popover(s.panel, 0).rule_below(s.header);
    if (!s.create_post.generation || ui_bounds(s, s.create_post).left - style.gap >= s.header.left + style.inset + 32)
        p.icon(UiIcon::thread, {s.header.left + style.inset, s.header.top + 10, s.header.left + style.inset + 24,
                                s.header.top + 34}, t.text_secondary);
    p.control(s.widgets, s.close, look).control(s.widgets, s.create_post, look)
        .control(s.widgets, s.active_tab, look, s.tab == UiThreadBrowserTab::active)
        .control(s.widgets, s.archived_tab, look, s.tab == UiThreadBrowserTab::archived)
        .control(s.widgets, s.previous, look).control(s.widgets, s.next, look).control(s.widgets, s.retry, look)
        .icon(UiIcon::close, ui_rect_shrink(ui_bounds(s, s.close), 6), t.text_secondary)
        .clip(s.body);
    for (u32 i = 0; p && !s.forum && i < s.count; ++i) {
        const auto handle = s.backing->rows[i];
        if (!handle.generation) continue;
        const auto r = s.backing->cards[i];
        p.look(r, look, ui_widget_state(s.widgets, handle))
            .icon(s.view->rows[i].type == 12 ? UiIcon::lock : UiIcon::thread,
                  ui_rect_edges(r, ui_start(8), ui_start(16), ui_start(30), ui_start(38)), t.text_secondary);
    }
    if (!s.count) paint_empty(p, s, t);
    p.unclip();
    if (s.forum && p && !ui_forum_channel_paint(s, t, out)) p.fail();
    return p.scrollbar(ui_scrollbar_geometry(s.body, s.scroll_dips, content_height(s))).rule_above(s.footer).end();
}
bool ui_thread_browser_scene_text_output(const UiThreadBrowserScene& s, const Theme& t, UiTextOutput* out) noexcept {
    if (!current(s)) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.touch) return text_touch(s, t, out);
#endif
    UiTextPen text{out, s.widgets, s.panel, s.body};
    const float left = s.panel.left + style.inset, right = s.panel.right - style.inset;
    const float title_right = ui_bounds(s, s.create_post.generation ? s.create_post : s.close).left - style.gap;
    text(s.root, s.forum ? (s.view->forum->media_channel ? utf8_literal("Media") : utf8_literal("Posts"))
                         : utf8_literal("Threads"),
         {left + 32, s.header.top + 2, title_right, s.header.top + 24}, t.text_primary, style.title_flags);
    text(s.root, s.view->title, {left + 32, s.header.top + 24, title_right, s.header.bottom - 2}, t.text_secondary,
         style.detail_flags);
    const UiWidgetHandle buttons[]{s.active_tab, s.archived_tab, s.previous, s.next, s.retry, s.create_post};
    const Utf8View labels[]{utf8_literal("Active"), utf8_literal("Archived"), utf8_literal("Previous"),
        utf8_literal("Next"), utf8_literal("Retry"), s.forum ? utf8_literal("New post") : utf8_literal("Create post")};
    for (u32 i = 0; i < 6; ++i) {
        if (!buttons[i].generation) continue;
        const bool enabled = ui_thread_browser_scene_target(s, buttons[i]).action != UiThreadBrowserAction::none;
        text(buttons[i], labels[i], ui_bounds(s, buttons[i]), enabled ? t.text_primary : t.text_secondary,
             style.title_flags, ui_text_center);
    }
    const auto status = s.view->status.bytes ? s.view->status
        : s.view->loading ? utf8_literal("Loading threads…") : s.view->error ? utf8_literal("Couldn't load threads")
        : s.tab == UiThreadBrowserTab::search ? utf8_literal("Search results")
        : s.tab == UiThreadBrowserTab::archived ? utf8_literal("Archived threads")
        : s.view->inventory_synced ? utf8_literal("Active threads") : utf8_literal("Loading threads…");
    text(s.root, status, {left, s.status.top, s.retry.generation ? ui_bounds(s, s.retry).left - style.gap : right,
                          s.status.bottom}, s.view->error ? t.notification : t.text_secondary, style.detail_flags);
    if (s.forum && text.ok() && !ui_forum_channel_text_output(s, t, out)) text.fail();
    for (u32 i = 0; !s.forum && i < s.count; ++i) {
        if (!s.backing->rows[i].generation) continue;
        const auto r = s.backing->cards[i];
        const auto& row = s.view->rows[i];
        text(s.backing->rows[i], row.name.bytes ? row.name : utf8_literal("Unnamed thread"),
             ui_rect_edges(r, ui_start(38), ui_start(4), ui_end(-8), ui_start(28)),
             s.view->loading || s.view->error ? t.text_secondary : t.text_primary, style.name_flags, ui_text_in_body);
        // Prepared fixed labels expose archive and membership without inventing server state.
        const auto detail = row.type == 12
            ? (row.archived
                ? (row.membership_known ? (row.joined ? utf8_literal("Private · Archived · Joined") : utf8_literal("Private · Archived · Not joined"))
                    : utf8_literal("Private · Archived"))
                : (row.membership_known ? (row.joined ? utf8_literal("Private · Active · Joined") : utf8_literal("Private · Active · Not joined"))
                    : utf8_literal("Private · Active")))
            : (row.archived
                ? (row.membership_known ? (row.joined ? utf8_literal("Public · Archived · Joined") : utf8_literal("Public · Archived · Not joined"))
                    : utf8_literal("Public · Archived"))
                : (row.membership_known ? (row.joined ? utf8_literal("Public · Active · Joined") : utf8_literal("Public · Active · Not joined"))
                    : utf8_literal("Public · Active")));
        text(s.backing->rows[i], detail, ui_rect_edges(r, ui_start(38), ui_start(28), ui_end(-8), ui_end(-4)),
             t.text_secondary, style.detail_flags, ui_text_in_body);
    }
    if (!s.count && !s.forum) {
        const float top = s.body.top + minimum(52.f, ui_rect_height(s.body) * .35f);
        text(s.root, state_text(s), {left, top, right, minimum(s.body.bottom, top + 60)}, t.text_secondary,
             style.title_flags, ui_text_in_body | ui_text_center | ui_text_wrap);
    }
    return text(s.root, {s.page_text, s.page_bytes},
                {ui_bounds(s, s.previous).right + style.gap, s.footer.top, ui_bounds(s, s.next).left - style.gap,
                 s.footer.bottom}, t.text_secondary, style.detail_flags, ui_text_center).ok();
}
} // namespace maicord
