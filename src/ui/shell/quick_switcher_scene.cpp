#include "maicord/ui/shell/quick_switcher_scene.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"
#include "maicord/ui/layout/rect_edges.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/guild/icon_media.hpp"
#include "maicord/ui/media/avatar_media.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/layout/scrollbar.hpp"
#include "maicord/ui/text/presentation.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#endif

namespace maicord {
namespace {
bool current(const UiQuickSwitcherScene& s) noexcept { return ui_row_scene_current(s); }
bool row_valid(const UiQuickSwitcherRow& row) noexcept {
    return row.key && row.kind <= UiQuickSwitcherKind::voice_channel && row.presence <= UiPresence::offline &&
        row.label.bytes && row.label.bytes <= 256 &&
        row.detail.bytes <= 512 && row.metadata.bytes <= 128 && row.avatar_hash.bytes <= 64 &&
        utf8_validate(row.label).valid && utf8_validate(row.detail).valid &&
        utf8_validate(row.metadata).valid && utf8_validate(row.avatar_hash).valid;
}
UiQuickSwitcherTarget row_target(const UiQuickSwitcherScene& s, u32 index) noexcept {
    if (index >= s.accepted_count || !s.accepted[index].enabled) return {};
    const auto& row = s.accepted[index];
    return {UiQuickSwitcherAction::activate, row.key, row.guild_id, row.channel_id, row.user_id,
            index, s.source_revision, row.kind};
}
bool initialize(UiQuickSwitcherScene& s) noexcept {
    if (s.storage.arena.base) return true;
    if (!ui_scene_open(&s.storage, &s.widgets, kUiQuickSwitcherWidgetCapacity,
                       sizeof(UiQuickSwitcherRow) * kUiQuickSwitcherMaximumRows, alignof(UiQuickSwitcherRow)))
        return false;
    s.accepted = ui_fixed_widget_storage_sidecar<UiQuickSwitcherRow>(s.storage);
    s.root = ui_scene_part_root(&s.widgets, utf8_literal("Quick switcher"));
    if (!s.root.generation) return false;
    const auto add = [&](UiWidgetHandle parent, UiWidgetKind kind, Utf8View name) noexcept {
        return ui_scene_part(&s.widgets, parent, kind, name);
    };
    s.edit = add(s.root, UiWidgetKind::text_field, utf8_literal("Quick switch query"));
    s.close = add(s.root, UiWidgetKind::button, utf8_literal("Close quick switcher"));
    s.confirm = add(s.root, UiWidgetKind::button, utf8_literal("Confirm selection"));
    s.body_owner = add(s.root, UiWidgetKind::container, utf8_literal("Quick switch results"));
    if (!s.edit.generation || !s.close.generation || !s.confirm.generation || !s.body_owner.generation) return false;
    for (auto& handle : s.rows)
        if (!(handle = add(s.body_owner, UiWidgetKind::button, utf8_literal("Quick switch result"))).generation)
            return false;
#if defined(MAICORD_TOUCH_SHELL)
    s.new_group = add(s.body_owner, UiWidgetKind::button, utf8_literal("New Group"));
    s.add_friend = add(s.body_owner, UiWidgetKind::button, utf8_literal("Add a Friend"));
    if (!s.new_group.generation || !s.add_friend.generation) return false;
#endif
    return true;
}
bool rectangle(UiQuickSwitcherScene& s, UiWidgetHandle handle, const UiRect& r, const UiRect& parent,
               bool visible, bool enabled, bool focusable = true) noexcept {
    return ui_widget_manager_place_part(&s.widgets, handle, r, parent, visible, enabled, focusable);
}
void cancel_row_capture(UiQuickSwitcherScene& s) noexcept {
    for (auto row : s.rows) if (ui_widget_handle_matches(row, s.widgets.captured)) {
        ui_widget_manager_capture(&s.widgets, ui_widget_invalid_handle()); break;
    }
    ui_widget_manager_hover(&s.widgets, ui_widget_invalid_handle());
}
bool checked(const UiQuickSwitcherScene& s, u64 key) noexcept {
    for (u32 i = 0; s.content->picker && i < s.content->checked.count; ++i)
        if (s.content->checked[i] == key) return true;
    return false;
}
UiIcon icon(UiQuickSwitcherKind kind) noexcept {
    switch (kind) {
    case UiQuickSwitcherKind::voice_channel: return UiIcon::speaker;
    case UiQuickSwitcherKind::private_channel: return UiIcon::direct_message;
    case UiQuickSwitcherKind::group_private: return UiIcon::members;
    case UiQuickSwitcherKind::user: return UiIcon::user;
    case UiQuickSwitcherKind::guild: return UiIcon::guild;
    default: return UiIcon::channel;
    }
}
// Close button and row cards: dialog material plates on hover; the selected row has the emphasis outline.
constexpr UiLook kClose{.fill = UI_TOKEN(surface_high), .border = UI_TOKEN(tokens.border.focus), .radius = 6,
                        .flags = ui_look_hot_only | ui_look_dialog};
constexpr UiLook kRow{.fill = UI_TOKEN(surface_high), .selected_border = UI_TOKEN(tokens.emphasis.outline), .radius = 6,
                      .flags = ui_look_hot_only | ui_look_dialog};
#if defined(MAICORD_TOUCH_SHELL)
// Discord Android's New Message page (and its New Group step, the picker): under the status bar a header (back at
// the start, the title centred), the "To:" field, then on table cards the New Group and Add a Friend links, the
// suggested friends under "Suggested" and the rest under each first letter of their name. The picker ends on its
// button.
constexpr float kPageHeader = 56, kPageField = 40, kPageTitle = 20, kPageTitleGap = 8, kPageAvatar = 32,
                kPageButton = 48;
bool page(const UiQuickSwitcherScene& s) noexcept { return s.content && s.content->page; }
// The first character of a label as its section letter: an ASCII letter in upper case, '#' for another ASCII
// character, else the whole first code point. The text output borrows it: the letters are constant, a code point lies
// in the row's label.
Utf8View letter(Utf8View label) noexcept {
    static constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ#";
    const u8 lead = label.bytes ? static_cast<u8>(label.data[0]) : 0;
    if (lead < 0x80) {
        const u8 upper = lead >= 'a' && lead <= 'z' ? static_cast<u8>(lead - 32) : lead;
        return {kLetters + (upper >= 'A' && upper <= 'Z' ? upper - 'A' : 26), 1};
    }
    return {label.data, minimum<u32>(label.bytes, lead >= 0xf0 ? 4u : lead >= 0xe0 ? 3u : 2u)};
}
// The section title over accepted row `index`, empty inside a section.
Utf8View section(const UiQuickSwitcherScene& s, u32 index) noexcept {
    const u32 suggested = minimum(s.content->suggested, s.accepted_count);
    if (index < suggested) return index ? Utf8View{} : utf8_literal("Suggested");
    const Utf8View mine = letter(s.accepted[index].label);
    if (index == suggested) return mine;
    const Utf8View theirs = letter(s.accepted[index - 1].label);
    return mine.bytes == theirs.bytes && bytes_equal(mine.data, theirs.data, mine.bytes) ? Utf8View{} : mine;
}
// The parts of the page (the comment at kPageHeader) and each row's top in the body.
void page_geometry(UiQuickSwitcherScene& s) noexcept {
    const UiRect v = s.viewport;
    const UiInsets in = s.content->insets;
    const float left = v.left + in.left, right = v.right - in.right, top = v.top + in.top;
    const float bottom = v.bottom - in.bottom, pad = kUiTouchCardMargin;
    s.panel = v;
    s.field = {left + pad, top + kPageHeader + 4, right - pad, top + kPageHeader + 4 + kPageField};
    s.text = {s.field.left + 40, s.field.top + 6, s.field.right - 12, s.field.bottom - 6};
    s.hint = {};
    s.footer = s.content->picker ? UiRect{left + pad, bottom - pad - kPageButton, right - pad, bottom - pad} : UiRect{};
    s.confirm_rectangle = s.footer;
    s.body = {left, s.field.bottom + pad, right, s.content->picker ? s.footer.top - 8 : bottom};
    float y = 0;
    s.links = {};
    if (s.content->links) {
        s.links = {left + pad, 0, right - pad, 2 * kUiTouchRowHeight};
        y = s.links.bottom + pad;
    }
    for (u32 i = 0; i < s.accepted_count; ++i) {
        if (section(s, i).bytes) y += (i ? pad : 0.f) + kPageTitle + kPageTitleGap;
        s.row_top[i] = y;
        y += kUiTouchRowHeight;
    }
    s.extent = y + pad;
}
UiRect page_offset(const UiQuickSwitcherScene& s, UiRect r) noexcept {
    const float y = s.body.top - s.scroll_dips;
    return {r.left, r.top + y, r.right, r.bottom + y};
}
// A row's 32 avatar, 12 in and centred.
UiRect page_avatar(const UiRect& row) noexcept {
    constexpr float in = (kUiTouchRowHeight - kPageAvatar) * .5f;
    return ui_rect_edges(row, ui_start(12), ui_start(in), ui_start(12 + kPageAvatar), ui_start(in + kPageAvatar));
}
#else
constexpr bool page(const UiQuickSwitcherScene&) noexcept { return false; }
#endif
bool layout(UiQuickSwitcherScene& s, bool force = false) noexcept {
    bool dirty = force;
    const bool picker = s.content && s.content->picker;
    UiRect close = ui_rect_edges(s.panel, ui_end(-44), ui_start(8), ui_end(-12), ui_start(40));
#if defined(MAICORD_TOUCH_SHELL)
    const bool on_page = page(s);
    if (on_page) {
        const UiRect header{s.panel.left, s.field.top - 4 - kPageHeader, s.panel.right, s.field.top - 4};
        close = {header.left + 4, header.top + 4, header.left + 52, header.bottom - 4};
    }
#endif
    dirty |= rectangle(s, s.edit, s.field, s.panel, true, true);
    dirty |= rectangle(s, s.close, close, s.panel, true, true);
    dirty |= rectangle(s, s.body_owner, s.body, s.panel, true, false, false);
    dirty |= rectangle(s, s.confirm, picker ? s.confirm_rectangle : UiRect{}, s.panel, picker,
                       picker && s.content->can_confirm);
    u32 first = static_cast<u32>(s.scroll_dips / kUiQuickSwitcherRowHeight);
#if defined(MAICORD_TOUCH_SHELL)
    if (on_page) {
        const UiRect links = s.content->links ? page_offset(s, s.links) : UiRect{};
        const float middle = links.top + kUiTouchRowHeight;
        const UiRect group{links.left, links.top, links.right, middle}, add{links.left, middle, links.right, links.bottom};
        const bool group_shown = s.content->links && ui_rect_intersects(group, s.body);
        const bool add_shown = s.content->links && ui_rect_intersects(add, s.body);
        dirty |= rectangle(s, s.new_group, group_shown ? ui_rect_intersection(group, s.body) : UiRect{}, s.body,
                           group_shown, group_shown, false);
        dirty |= rectangle(s, s.add_friend, add_shown ? ui_rect_intersection(add, s.body) : UiRect{}, s.body,
                           add_shown, add_shown, false);
        first = 0;
        while (first < s.accepted_count && s.row_top[first] + kUiTouchRowHeight <= s.scroll_dips) ++first;
    }
#endif
    // Rows share the search field's edges; only a scrollable list reserves the bar gutter.
    const float right = s.body.right - (ui_quick_switcher_scene_scroll_maximum(s) > 0 ? 16 : 4);
    if (s.first != first) cancel_row_capture(s);
    s.first = first;
    s.count = 0;
    for (u32 i = 0; i < kUiQuickSwitcherVisibleRows; ++i) {
        const u32 index = first + i;
        UiRect row{};
        bool visible = index < s.accepted_count;
        if (visible) {
#if defined(MAICORD_TOUCH_SHELL)
            if (on_page)
                row = page_offset(s, {s.body.left + kUiTouchCardMargin, s.row_top[index],
                                      s.body.right - kUiTouchCardMargin, s.row_top[index] + kUiTouchRowHeight});
            else
#endif
            {
                const float top = s.body.top + index * kUiQuickSwitcherRowHeight - s.scroll_dips;
                row = {s.body.left + 4, top, right, top + kUiQuickSwitcherRowHeight};
            }
            visible = ui_rect_intersects(row, s.body);
        }
        if (visible) {
            s.visible[i] = s.accepted[index];
            s.row_rectangles[i] = row;
            ++s.count;
        } else {
            reset_value(&s.visible[i]);
            reset_value(&s.row_rectangles[i]);
        }
        dirty |= rectangle(s, s.rows[i], visible ? ui_rect_intersection(row, s.body) : UiRect{}, s.body, visible,
                           visible && s.accepted[index].enabled, false);
    }
    if (dirty && !ui_widget_manager_layout_rectangle(&s.widgets, s.panel).ok()) return false;
    ui_widget_manager_reconcile_input(&s.widgets);
    return true;
}
} // namespace

bool ui_quick_switcher_scene_current(const UiQuickSwitcherScene& s) noexcept { return current(s); }
float ui_quick_switcher_scene_scroll_maximum(const UiQuickSwitcherScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (page(s)) return maximum(0.f, s.extent - ui_rect_height(s.body));
#endif
    return maximum(0.f, s.accepted_count * kUiQuickSwitcherRowHeight - ui_rect_height(s.body));
}
bool ui_quick_switcher_scene_update(UiQuickSwitcherScene* s, const UiQuickSwitcherSource* source,
    const UiQuickSwitcherContent* content, const UiRect& viewport) noexcept {
    if (current(*s) && s->source == source && s->content == content && ui_rect_equal(s->viewport, viewport)) return true;
    if (!ui_rect_valid(viewport) || ui_rect_width(viewport) < 240 ||
        ui_rect_height(viewport) < 224 || content->phase > UiQuickSwitcherPhase::unavailable ||
        !utf8_validate(content->edit.text).valid || content->edit.anchor > content->edit.text.bytes ||
        content->edit.caret > content->edit.text.bytes || !utf8_validate(content->heading).valid ||
        !utf8_validate(content->hint).valid || !utf8_validate(content->status).valid ||
        !utf8_validate(content->action).valid || (content->checked.count && !content->checked.data) ||
        (source && (source->count > kUiQuickSwitcherMaximumRows || !source->resolve ||
                   (source->current && !source->current(source->context))))) return false;
    const bool receipt = !s->active || s->source != source ||
        s->source_revision != (source ? source->revision : 0) || s->accepted_count != (source ? source->count : 0);
    const u32 count = source ? source->count : 0;
    u64 selected_key = s->active && s->selected < s->accepted_count ? s->accepted[s->selected].key : 0;
    const auto selected_kind = s->active && s->selected < s->accepted_count ?
        s->accepted[s->selected].kind : UiQuickSwitcherKind::text_channel;
    if (receipt) {
        if (!initialize(*s)) return false;
        cancel_row_capture(*s);
        // Rows resolve straight into the bank. The old rows belong to a superseded receipt, so a rejected row
        // leaves the scene inactive rather than half published.
        s->accepted_count = 0;
        for (u32 i = 0; i < count; ++i) {
            auto& row = s->accepted[i];
            if (!source->resolve(source->context, i, &row) || !row_valid(row)) { s->active = false; return false; }
        }
        s->accepted_count = count; s->selected = ~0u; s->scroll_dips = 0;
        for (u32 i = 0; i < count; ++i)
            if (s->accepted[i].enabled && (s->selected == ~0u ||
                (s->accepted[i].key == selected_key && s->accepted[i].kind == selected_kind))) s->selected = i;
    } else if (!initialize(*s)) return false;
    const auto old_panel = s->panel;
    s->source = source; s->content = content; s->viewport = viewport;
    s->source_revision = source ? source->revision : 0; s->content_revision = content->revision;
#if defined(MAICORD_TOUCH_SHELL)
    if (content->page) {
        page_geometry(*s);
        if (!ui_rect_has_area(s->body)) return false;
    } else {
#endif
    const float inset = ui_rect_width(viewport) < 400 ? 12.f : 24.f;
    const float width = minimum(640.f, ui_rect_width(viewport) - inset * 2);
    const float height = minimum(520.f, ui_rect_height(viewport) - 32.f);
    const float left = viewport.left + (ui_rect_width(viewport) - width) * .5f;
    const float top = viewport.top + (ui_rect_height(viewport) - height) * .5f;
    s->panel = {left, top, left + width, top + height};
    s->field = {left + 16, top + 48, left + width - 16, top + 96};
    s->text = {s->field.left + 40, s->field.top + 6, s->field.right - 12, s->field.bottom - 6};
    s->hint = {left + 20, top + 100, left + width - 20, top + 124};
    s->body = {left + 12, top + 132, left + width - 12, top + height - (content->picker ? 64.f : 40.f)};
    if (!ui_rect_has_area(s->body)) return false;
    s->footer = content->picker ? UiRect{left + 16, s->body.bottom + 12, left + width - 16, s->panel.bottom - 12}
                                : UiRect{left + 16, s->body.bottom + 4, left + width - 16, s->panel.bottom - 4};
    s->confirm_rectangle = {s->footer.right - minimum(176.f, ui_rect_width(s->footer) * .5f), s->footer.top,
                            s->footer.right, s->footer.bottom};
#if defined(MAICORD_TOUCH_SHELL)
    }
#endif
    s->scroll_dips = minimum(s->scroll_dips, ui_quick_switcher_scene_scroll_maximum(*s));
    // The touch page has no keyboard selection to keep in view: a new list starts at its top (its links), whatever
    // row the selection lands on.
    if ((receipt || !ui_rect_equal(old_panel, s->panel)) && s->selected < s->accepted_count && !page(*s)) {
        const float row_top = s->selected * kUiQuickSwitcherRowHeight;
        const float row_bottom = row_top + kUiQuickSwitcherRowHeight;
        if (row_top < s->scroll_dips) s->scroll_dips = row_top;
        else if (row_bottom > s->scroll_dips + ui_rect_height(s->body))
            s->scroll_dips = minimum(ui_quick_switcher_scene_scroll_maximum(*s),
                                    maximum(0.f, row_bottom - ui_rect_height(s->body)));
    }
    s->active = true;
    if (!layout(*s, !ui_rect_equal(old_panel, s->panel))) { s->active = false; return false; }
    if (content->edit.focused) ui_widget_manager_focus(&s->widgets, s->edit);
    ++s->revision;
    return true;
}
void ui_quick_switcher_scene_release(UiQuickSwitcherScene* s) noexcept { ui_scene_release(s); }
bool ui_quick_switcher_scene_contains(const UiQuickSwitcherScene& s, float x, float y) noexcept {
    return current(s) && ui_rect_contains(s.viewport, x, y);
}
UiQuickSwitcherTarget ui_quick_switcher_scene_target(const UiQuickSwitcherScene& s, UiWidgetHandle handle) noexcept {
    if (!current(s)) return {};
    if (ui_widget_handle_matches(handle, s.edit)) return {UiQuickSwitcherAction::edit};
    if (ui_widget_handle_matches(handle, s.close)) return {UiQuickSwitcherAction::close};
    if (ui_widget_handle_matches(handle, s.confirm))
        return s.content->picker && s.content->can_confirm ? UiQuickSwitcherTarget{UiQuickSwitcherAction::confirm}
                                                           : UiQuickSwitcherTarget{};
    for (u32 i = 0; i < s.count; ++i) if (ui_widget_handle_matches(handle, s.rows[i])) return row_target(s, s.first + i);
#if defined(MAICORD_TOUCH_SHELL)
    if (ui_widget_handle_matches(handle, s.new_group)) return {UiQuickSwitcherAction::new_group};
    if (ui_widget_handle_matches(handle, s.add_friend)) return {UiQuickSwitcherAction::add_friend};
#endif
    return {};
}
UiQuickSwitcherTarget ui_quick_switcher_scene_hit_test(const UiQuickSwitcherScene& s, float x, float y) noexcept {
    if (!ui_quick_switcher_scene_contains(s, x, y)) return {};
    if (!ui_rect_contains(s.panel, x, y)) return {UiQuickSwitcherAction::close};
    return ui_quick_switcher_scene_target(s, ui_widget_manager_hit_test(s.widgets, x, y));
}
UiQuickSwitcherTarget ui_quick_switcher_scene_selected(const UiQuickSwitcherScene& s) noexcept {
    return current(s) ? row_target(s, s.selected) : UiQuickSwitcherTarget{};
}
bool ui_quick_switcher_scene_scroll(UiQuickSwitcherScene* s, float offset) noexcept {
    if (!current(*s) || !is_finite(offset)) return false;
    offset = minimum(maximum(0.f, offset), ui_quick_switcher_scene_scroll_maximum(*s));
    if (offset == s->scroll_dips) return true;
    cancel_row_capture(*s); s->scroll_dips = offset;
    if (!layout(*s)) return false;
    ++s->revision; return true;
}
bool ui_quick_switcher_scene_select(UiQuickSwitcherScene* s, u32 index, bool reveal) noexcept {
    if (!current(*s) || index >= s->accepted_count || !s->accepted[index].enabled) return false;
    const u32 previous = s->selected; s->selected = index;
    if (reveal) {
#if defined(MAICORD_TOUCH_SHELL)
        const float top = page(*s) ? s->row_top[index] : index * kUiQuickSwitcherRowHeight,
                    bottom = top + kUiQuickSwitcherRowHeight;
#else
        const float top = index * kUiQuickSwitcherRowHeight, bottom = top + kUiQuickSwitcherRowHeight;
#endif
        const float height = ui_rect_height(s->body);
        const float offset = top < s->scroll_dips ? top : bottom > s->scroll_dips + height ? bottom - height : s->scroll_dips;
        if (!ui_quick_switcher_scene_scroll(s, offset)) return false;
    }
    if (previous != index) ++s->revision;
    return true;
}
bool ui_quick_switcher_scene_move(UiQuickSwitcherScene* s, UiQuickSwitcherMove move) noexcept {
    if (!current(*s) || move > UiQuickSwitcherMove::page_previous || !s->accepted_count) return false;
    const u32 index = ui_quick_switcher_move_target(s->accepted, s->accepted_count, s->selected,
                                                    ui_rect_height(s->body) / kUiQuickSwitcherRowHeight, move);
    return index != ~0u && ui_quick_switcher_scene_select(s, index);
}
bool ui_quick_switcher_scene_set_hover(UiQuickSwitcherScene* s, float x, float y, bool* changed) noexcept {
    *changed = false;
    if (!current(*s)) return false;
    const auto hit = ui_widget_manager_hit_test(s->widgets, x, y);
    const auto before = s->widgets.hovered; const u32 selected = s->selected;
    if (!ui_widget_manager_hover(&s->widgets, hit)) return false;
    const auto target = ui_quick_switcher_scene_target(*s, hit);
    if (target.action == UiQuickSwitcherAction::activate) ui_quick_switcher_scene_select(s, target.index, false);
    const bool delta = !ui_widget_handle_matches(before, hit) && (before.generation || hit.generation);
    if (delta) ++s->revision;
    *changed = delta || selected != s->selected;
    return true;
}

bool ui_quick_switcher_scene_media(const UiQuickSwitcherScene& s, u32 slot, const ChatStateStore* state,
                                   UiQuickSwitcherMedia* output) noexcept {
    if (!current(s) || slot >= s.count) // layout() keeps count within kUiQuickSwitcherVisibleRows
        return false;
    const auto& row = s.visible[slot];
    MediaAssetKey key{};
    Utf8View hash{};
    if ((row.kind == UiQuickSwitcherKind::user || row.kind == UiQuickSwitcherKind::private_channel) &&
        row.user_id) {
        if (!avatar_media_key(row.user_id, row.avatar_hash, &key)) return false;
        hash = row.avatar_hash;
    } else if (row.kind == UiQuickSwitcherKind::guild && row.guild_id && state) {
        if (!guild_icon_media_key(*state, row.guild_id, &key, &hash)) return false;
    } else return false;
    // A 24-DIP circle centred on the 20-DIP kind glyph.
    const auto r = s.row_rectangles[slot];
#if defined(MAICORD_TOUCH_SHELL)
    const UiRect rectangle = page(s) ? page_avatar(r) : ui_rect_edges(r, ui_start(10), ui_start(16), ui_start(34), ui_start(40));
#else
    const UiRect rectangle = ui_rect_edges(r, ui_start(10), ui_start(16), ui_start(34), ui_start(40));
#endif
    const UiRect clip{maximum(rectangle.left, s.body.left), maximum(rectangle.top, s.body.top),
                      minimum(rectangle.right, s.body.right), minimum(rectangle.bottom, s.body.bottom)};
    if (clip.left >= clip.right || clip.top >= clip.bottom) return false;
    *output = {key, hash, rectangle, clip};
    return true;
}

UiRect ui_quick_switcher_scene_status_rectangle(const UiQuickSwitcherScene& s, u32 slot) noexcept {
    if (!current(s) || slot >= s.count) return {};
    const auto& row = s.visible[slot];
    if ((row.kind != UiQuickSwitcherKind::user && row.kind != UiQuickSwitcherKind::private_channel) ||
        row.presence == UiPresence::unknown)
        return {};
    // The 24-DIP avatar of ui_quick_switcher_scene_media, with the DM header's dot.
    const auto r = s.row_rectangles[slot];
#if defined(MAICORD_TOUCH_SHELL)
    if (page(s)) return ui_private_row_status_rectangle(page_avatar(r));
#endif
    return ui_private_row_status_rectangle(ui_rect_edges(r, ui_start(10), ui_start(16), ui_start(34), ui_start(40)));
}
bool ui_quick_switcher_scene_presence_paint(const UiQuickSwitcherScene& s, const Theme& theme,
                                            PaintStream* out) noexcept {
    if (!current(s)) return true;
    if (!paint_stream_push_clip(out, s.body)) return false;
    bool ok = true;
    for (u32 i = 0; ok && i < s.count; ++i) {
        const auto dot = ui_quick_switcher_scene_status_rectangle(s, i);
        if (!ui_rect_has_area(dot)) continue;
        // The cutout repeats the row's card behind the avatar.
        const bool card = s.first + i == s.selected || ui_widget_handle_matches(s.widgets.hovered, s.rows[i]);
#if defined(MAICORD_TOUCH_SHELL)
        if (page(s)) {
            ok = ui_presence_paint(out, dot, s.visible[i].presence, ui_touch_table_colors(theme).card, theme,
                                   s.visible[i].mobile);
            continue;
        }
#endif
        ok = ui_presence_paint(out, dot, s.visible[i].presence, card ? theme.surface_high : theme.base_lower, theme,
                               s.visible[i].mobile);
    }
    return paint_stream_pop_clip(out) && ok;
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// Whether accepted row `index` opens (first) or closes (last) its section's card.
bool section_first(const UiQuickSwitcherScene& s, u32 index) noexcept {
    return !index || section(s, index).bytes;
}
bool section_last(const UiQuickSwitcherScene& s, u32 index) noexcept {
    return index + 1 >= s.accepted_count || section_first(s, index + 1);
}
UiRect page_header(const UiQuickSwitcherScene& s) noexcept {
    return {s.panel.left, s.field.top - 4 - kPageHeader, s.panel.right, s.field.top - 4};
}
// The page (the comment at kPageHeader): its ground, the back arrow, the field with the accent border while it has
// focus, the cards with their dividers, the link rows' icons and chevrons, the avatars' wells, the picker's check
// boxes and its button.
bool page_paint(const UiQuickSwitcherScene& s, const Theme& t, PaintStream* out, const UiEditGeometry* geometry,
                u32 dpi) noexcept {
    const UiTouchTableColors c = ui_touch_table_colors(t);
    const Color brand = t.tokens.emphasis.fill, on_brand = ui_surface_foreground(t, brand);
    const UiRect back = ui_widget_manager_rectangle(s.widgets, s.close);
    UiPaint p{out, t};
    p.clip(s.viewport);
    if (ui_background_active(t))
        p.use<ui_background_paint_surface>(s.viewport, t, t.base_lowest, Color{}, 0.f, 0.f, 1.f,
                                           UiBackgroundSurfaceMode::gradient, UiBackgroundTier::chat,
                                           UiBackgroundBorderTone::semantic);
    else p.fill(s.viewport, c.sheet);
    p.icon(UiIcon::arrow_left, ui_rect_shrink(back, .25f * ui_rect_width(back)), c.label)
        .rounded_border(s.field, c.sheet, s.content->edit.focused ? brand : c.divider, 8,
                        s.content->edit.focused ? 2.f : 1.f);
    if (p && !ui_edit_field_paint_content(out, s.text, s.content->edit, geometry, t, dpi)) p.fail();
    p.clip(s.body);
    const float radius = kUiTouchCardRadius, divider = kUiTouchRowDivider;
    if (s.content->links) {
        const UiRect links = page_offset(s, s.links);
        const float middle = links.top + kUiTouchRowHeight;
        p.rounded(links, c.card, radius)
            .fill({links.left + kUiTouchRowLabelInset, middle - divider * .5f, links.right, middle + divider * .5f},
                  c.divider);
        const UiIcon icons[]{UiIcon::members, UiIcon::user_plus};
        for (u32 i = 0; i < 2; ++i) {
            const UiRect row{links.left, links.top + i * kUiTouchRowHeight, links.right,
                             links.top + (i + 1) * kUiTouchRowHeight};
            const UiRect well = page_avatar(row);
            p.icon(icons[i], ui_rect_shrink(well, 4), c.label)
                .icon(UiIcon::chevron_right, ui_rect_edges(row, ui_end(-36), ui_start(18), ui_end(-16), ui_start(38)),
                      c.muted);
        }
    }
    for (u32 i = 0; p && i < s.count; ++i) {
        const UiRect r = s.row_rectangles[i];
        const u32 index = s.first + i;
        const bool first = section_first(s, index), last = section_last(s, index);
        // A middle row's card runs past its edges so the section's card rounds its first and last rows alone.
        p.clip(ui_rect_intersection(r, s.body))
            .rounded({r.left, first ? r.top : r.top - radius, r.right, last ? r.bottom : r.bottom + radius}, c.card,
                     radius)
            .unclip();
        if (!first) p.fill({r.left + kUiTouchRowLabelInset, r.top, r.right, r.top + divider}, c.divider);
        p.rounded(page_avatar(r), c.tile, kPageAvatar * .5f);
        if (s.content->picker) {
            const float mid = (r.top + r.bottom) * .5f;
            const UiRect box{r.right - 16 - kUiTouchCheck, mid - kUiTouchCheck * .5f, r.right - 16,
                             mid + kUiTouchCheck * .5f};
            if (checked(s, s.visible[i].key))
                p.rounded(box, brand, kUiTouchCheckRadius).icon(UiIcon::check, ui_rect_shrink(box, 3), on_brand);
            else p.rounded_border(box, c.card, c.muted, kUiTouchCheckRadius, 2);
        }
    }
    p.unclip();
    if (s.content->picker) p.rounded(s.confirm_rectangle, s.content->can_confirm ? brand : c.tile, 8);
    return p.end();
}
bool page_text(const UiQuickSwitcherScene& s, const Theme& t, UiTextOutput* out,
               const UiEditGeometry* geometry) noexcept {
    const UiTouchTableColors c = ui_touch_table_colors(t);
    const UiRect header = page_header(s), back = ui_widget_manager_rectangle(s.widgets, s.close);
    UiTextPen<UiTextClip::label> text{out, s.widgets, s.panel, s.body};
    text(s.root, s.content->heading, {back.right + 8, header.top, header.right - (back.right - header.left) - 8,
                                      header.bottom},
         c.label, text_style_heading_3 | text_style_bold, ui_text_center);
    text(s.edit, utf8_literal("To:"), {s.field.left + 12, s.field.top, s.text.left, s.field.bottom}, c.muted,
         text_style_none);
    if (text.ok() && !ui_edit_field_text_output(out, {&s.widgets, s.edit}, s.text, s.content->edit, geometry,
                                                utf8_literal("Find a friend"), c.label))
        text.fail();
    if (s.content->links) {
        const UiRect links = page_offset(s, s.links);
        const UiWidgetHandle owners[]{s.new_group, s.add_friend};
        const Utf8View labels[]{utf8_literal("New Group"), utf8_literal("Add a Friend")};
        for (u32 i = 0; i < 2; ++i) {
            const float top = links.top + i * kUiTouchRowHeight;
            text(owners[i], labels[i], {links.left + kUiTouchRowLabelInset, top, links.right - 44,
                                        top + kUiTouchRowHeight},
                 c.label, text_style_none, ui_text_in_body);
        }
    }
    for (u32 i = 0; text.ok() && i < s.count; ++i) {
        const UiRect r = s.row_rectangles[i];
        const auto& row = s.visible[i];
        if (const Utf8View title = section(s, s.first + i); title.bytes)
            text(s.body_owner, title, {r.left, r.top - kPageTitleGap - kPageTitle, r.right, r.top - kPageTitleGap},
                 c.muted, text_style_none, ui_text_in_body);
        const float right = r.right - (s.content->picker ? 56.f : 16.f);
        const float line = row.detail.bytes ? r.top + 9 : r.top + 18;
        text(s.rows[i], row.label, {r.left + kUiTouchRowLabelInset, line, right, line + kUiTouchLabelLine},
             row.enabled ? c.label : c.muted, text_style_none, ui_text_in_body);
        text(s.rows[i], row.detail, {r.left + kUiTouchRowLabelInset, line + kUiTouchLabelLine, right,
                                     line + kUiTouchLabelLine + kUiTouchSubLabelLine},
             c.muted, text_style_subtext, ui_text_in_body);
    }
    if (!s.accepted_count && s.content->edit.text.bytes) {
        const float top = s.body.top + (s.content->links ? s.links.bottom + 24 : 24.f);
        text(s.body_owner, utf8_literal("No matches"), {s.body.left + 16, top, s.body.right - 16, top + 24}, c.muted,
             text_style_none, ui_text_in_body | ui_text_center);
    }
    if (s.content->picker)
        text(s.confirm, s.content->action, s.confirm_rectangle,
             s.content->can_confirm ? ui_surface_foreground(t, t.tokens.emphasis.fill) : c.muted, text_style_bold,
             ui_text_center);
    return text.ok();
}
} // namespace
#endif

bool ui_quick_switcher_scene_paint(const UiQuickSwitcherScene& s, const Theme& theme, PaintStream* out,
    const UiEditGeometry* geometry, u32 dpi) noexcept {
    if (!current(s)) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (page(s)) return page_paint(s, theme, out, geometry, dpi);
#endif
    UiPaint p{out, theme};
    p.clip(s.viewport).fill(s.viewport, theme.tokens.overlay.scrim_light);
    if (p && !(ui_surface_paint(out, s.panel, theme, UiElevation::dialog, theme.scale.radius_lg, nullptr,
                                &theme.interactive_hover) &&
               ui_edit_field_paint(out, s.field, s.text, s.content->edit, geometry, theme.base_lowest, theme, dpi, 8)))
        p.fail();
    p.icon(UiIcon::search, ui_rect_edges(s.field, ui_start(12), ui_start(14), ui_start(32), ui_start(34)), theme.text_secondary)
        .control<kClose>(s.widgets, s.close)
        .icon(UiIcon::close, ui_rect_edges(s.panel, ui_end(-38), ui_start(14), ui_end(-18), ui_start(34)), theme.text_secondary)
        .clip(s.body);
    for (u32 i = 0; p && i < s.count; ++i) {
        const auto r = s.row_rectangles[i]; const bool selected = s.first + i == s.selected;
        p.look<kRow>(ui_rect_edges(r, ui_start(0), ui_start(2), ui_end(0), ui_end(-2)),
                     static_cast<u8>((selected ? ui_state_selected : 0) | (ui_hovered(s, s.rows[i]) ? ui_state_hovered : 0)))
            .icon(icon(s.visible[i].kind), ui_rect_edges(r, ui_start(12), ui_start(18), ui_start(32), ui_start(38)),
                  selected ? theme.tokens.emphasis.outline : theme.text_secondary);
        if (s.content->picker) {
            const UiRect box = ui_rect_edges(r, ui_end(-32), ui_start(18), ui_end(-12), ui_start(38));
            const bool on = checked(s, s.visible[i].key);
            p.surface(box, on ? theme.tokens.emphasis.fill : theme.base_lowest,
                      on ? theme.tokens.emphasis.fill : s.visible[i].enabled ? theme.interactive : theme.surface_high, 5, true);
            if (on)
                p.icon(UiIcon::check, ui_rect_shrink(box, 3), ui_surface_foreground(theme, theme.tokens.emphasis.fill));
        } else if (selected)
            p.icon(UiIcon::chevron_right, ui_rect_edges(r, ui_end(-26), ui_start(20), ui_end(-10), ui_start(36)), theme.tokens.emphasis.outline);
    }
    p.unclip()
        .scrollbar(ui_scrollbar_geometry(s.body, s.scroll_dips, s.accepted_count * kUiQuickSwitcherRowHeight))
        .separator({s.panel.left + 16, s.footer.top - 4, s.panel.right - 16, s.footer.top - 3});
    if (s.content->picker) {
        const bool enabled = s.content->can_confirm;
        const bool emphasis = ui_hovered(s, s.confirm) || ui_focused(s, s.confirm);
        p.surface(s.confirm_rectangle, enabled ? theme.tokens.emphasis.fill : theme.surface_high,
                  enabled && emphasis ? theme.text_primary : enabled ? theme.tokens.emphasis.fill : theme.surface_high, 8, true);
    }
    return p.end();
}
bool ui_quick_switcher_scene_text_output(const UiQuickSwitcherScene& s, const Theme& theme, UiTextOutput* out,
    const UiEditGeometry* geometry) noexcept {
    if (!current(s)) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (page(s)) return page_text(s, theme, out, geometry);
#endif
    UiTextPen<UiTextClip::label> text{out, s.widgets, s.panel, s.body};
    const auto p = s.panel;
    text(s.root, s.content->heading.bytes ? s.content->heading : utf8_literal("Quick switcher"),
         ui_rect_edges(p, ui_start(20), ui_start(10), ui_end(-52), ui_start(38)), theme.text_primary, text_style_bold);
    if (text.ok() && !ui_edit_field_text_output(out, {&s.widgets, s.edit}, s.text, s.content->edit, geometry,
            s.content->picker ? utf8_literal("Type the username of a friend") : utf8_literal("Where would you like to go?"),
            theme.text_primary))
        text.fail();
    text(s.root, s.content->hint.bytes ? s.content->hint : utf8_literal("@ people   # channels   * servers"), s.hint,
         theme.text_secondary, text_style_subtext);
    for (u32 i = 0; text.ok() && i < s.count; ++i) {
        const auto r = s.row_rectangles[i]; const bool selected = s.first + i == s.selected;
        const float metadata = s.visible[i].metadata.bytes && ui_rect_width(r) >= 380 ? 92.f : 0.f;
        const float right = r.right - (selected || s.content->picker ? 40.f : 12.f) - metadata;
        text(s.rows[i], s.visible[i].label, {r.left + 44, r.top + 7, right, r.top + 29},
             s.visible[i].enabled ? theme.text_primary : theme.text_secondary, selected ? text_style_bold : text_style_none,
             ui_text_in_body);
        text(s.rows[i], s.visible[i].detail, ui_rect_edges(r, ui_start(44), ui_start(29), ui_end(-40), ui_end(-5)),
             theme.text_secondary, text_style_subtext, ui_text_in_body);
        if (metadata)
            text(s.rows[i], s.visible[i].metadata, {right + 8, r.top + 7, r.right - (selected ? 36.f : 12.f), r.top + 29},
                 theme.text_secondary, text_style_subtext, ui_text_in_body | ui_text_end);
    }
    if (!s.accepted_count) {
        const float middle = s.body.top + ui_rect_height(s.body) * .4f;
        const auto heading = s.content->phase == UiQuickSwitcherPhase::no_matches ? utf8_literal("No matches") :
            s.content->phase == UiQuickSwitcherPhase::unavailable ? utf8_literal("Nothing to switch to") : utf8_literal("Start typing to jump");
        const auto detail = s.content->status.bytes ? s.content->status :
            s.content->phase == UiQuickSwitcherPhase::no_matches ? utf8_literal("Try another name or a search prefix.") : utf8_literal("Search your channels, servers and people.");
        text(s.body_owner, heading, {s.body.left + 12, middle - 22, s.body.right - 12, middle + 2}, theme.text_primary,
             text_style_bold, ui_text_in_body | ui_text_center);
        text(s.body_owner, detail, {s.body.left + 12, middle + 4, s.body.right - 12, middle + 28}, theme.text_secondary,
             text_style_subtext, ui_text_in_body | ui_text_center);
    }
    if (s.content->picker) {
        text(s.root, s.content->status, {s.footer.left, s.footer.top, s.confirm_rectangle.left - 12, s.footer.bottom},
             theme.text_secondary, text_style_subtext);
        return text(s.confirm, s.content->action, {s.confirm_rectangle.left + 8, s.confirm_rectangle.top,
                    s.confirm_rectangle.right - 8, s.confirm_rectangle.bottom},
                    s.content->can_confirm ? ui_surface_foreground(theme, theme.tokens.emphasis.fill) : theme.text_secondary,
                    text_style_bold, ui_text_center).ok();
    }
    const float third = ui_rect_width(s.footer) / 3.f;
    const Utf8View hints[]{utf8_literal("↑↓ Select"), utf8_literal("Enter Open"), utf8_literal("Esc Close")};
    for (u32 i = 0; i < 3; ++i)
        text(s.root, hints[i], {s.footer.left + third * i, s.footer.top, s.footer.left + third * (i + 1), s.footer.bottom},
             theme.text_secondary, text_style_subtext, ui_text_center);
    return text.ok();
}
} // namespace maicord
