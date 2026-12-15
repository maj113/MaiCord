#include "picker_internal.hpp"
#include "../chat/composer/text_edit_keys.hpp"
#include "../shell/overlay_input.hpp"
#include "../shell/input.hpp"
#include "../shell/window_events.hpp"
#include "../chat/composer/text_input.hpp"
#include "../settings/emoji_preferences.hpp"
#include "../settings/settings.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/model/chat/forwarded_input.hpp"
#include "maicord/app/media/account_media.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/ui/layout/splitter.hpp"
#include "maicord/ui/media/picker.hpp"

namespace maicord::app_detail {

MessageComposer* application_media_picker_edit_model() noexcept {
    return g_app.media_picker ? &g_app.media_picker->edit : nullptr;
}
bool application_media_picker_edit_focused() noexcept {
    return application_media_picker_active() && g_app.media_picker->focused;
}
UiRect application_media_picker_edit_bounds() noexcept {
    return application_media_picker_edit_focused() ? g_app.media_picker->scene.text : UiRect{};
}
bool application_media_picker_edit_changed(bool content) noexcept {
    auto* p = g_app.media_picker;
    if (!p) return false;
    p->caret_visible = p->focused;
    p->blink_at =
        p->focused ? deadline_after(clock_monotonic_milliseconds(), kDefaultCaretBlinkMilliseconds) : 0;
    if (content) {
        revoke_capture(*p);
        if (p->kind == UiMediaPickerKind::gif && p->favorites_view) {
            if (!projection(*p)) return false;
            ++p->source.revision;
            p->scene.scroll_dips = 0;
        } else if (p->kind == UiMediaPickerKind::gif)
            request(*p,
                    p->edit.bytes ? MediaCatalogOperation::gif_search
                                  : MediaCatalogOperation::gif_categories,
                    true);
        else if (p->kind == UiMediaPickerKind::emoji) {
            if (!p->emoji.storage.base || !emoji_projection(*p)) emoji_unavailable(*p);
            p->scene.scroll_dips = 0;
        } else {
            if (!projection(*p)) return false;
            ++p->source.revision;
            p->scene.scroll_dips = 0;
        }
    }
    return repaint();
}
u64 application_media_picker_next_wake() noexcept {
    const auto* p = g_app.media_picker;
    return p && p->active && p->wanted && !p->submitted_id && !p->admission_busy &&
                   g_app.message_history_request_owner == MessageHistoryRequestOwner::none
               ? p->due_at
               : 0;
}
u64 application_media_picker_caret_wake() noexcept {
    const auto* p = g_app.media_picker;
    const u64 paging = p && ui_media_picker_scene_paging(p->scene) ? kUiNextFrame : 0;
    return earliest_deadline(
        application_media_picker_active() ? earliest_deadline(p->focused ? p->blink_at : 0, p->hover_at) : 0,
        paging);
}
void application_media_picker_tick(u64 now) noexcept {
    auto* p = g_app.media_picker;
    // The account's emoji frecency comes after the first open asked for it: the open emoji tab shows its Frequently
    // Used and Favorites once it arrives (application_media_picker_emoji_preferences_changed), not at the next open.
    if (p && p->active && p->kind == UiMediaPickerKind::emoji) application_emoji_preferences_synchronize();
    if (p && application_media_picker_edit_focused() && deadline_due(now, p->blink_at)) {
        p->caret_visible = !p->caret_visible;
        p->blink_at = deadline_after(now, kDefaultCaretBlinkMilliseconds);
        repaint();
    }
    if (p && application_media_picker_active() && deadline_due(now, p->hover_at)) {
        p->hover_at = 0;
        repaint();
    }
    if (p && ui_media_picker_scene_paging(p->scene) && g_app.renderer.begin_frame_permit &&
        ui_media_picker_scene_page_tick(&p->scene, now))
        repaint(true);
#if defined(__ANDROID__)
    if (renderer_color_glyphs_due(g_app.renderer)) application_request_frame();
#endif
}
namespace {
// The admitted catalog item of a grid cell, or of a sticker pack's rail icon past the cells; null for none.
const MediaCatalogItem* preview_item(const ApplicationMediaPicker& p, u32 cell, const CatalogBank** bank, u32* local,
                                     MediaCatalogItem* temporary) noexcept {
    const MediaCatalogItem* item = nullptr;
    if (cell >= p.scene.cell_count) {
        UiMediaPickerRailMediaSlot rail;
        if (p.kind != UiMediaPickerKind::sticker || !p.packs ||
            !ui_media_picker_scene_rail_media(p.scene, cell - p.scene.cell_count, &rail) || !rail.asset_id)
            return nullptr;
        for (u32 i = 0; !item && i < p.section_count; ++i)
            if (p.sections[i].asset_id == rail.asset_id && p.section_cover[i] < p.packs->count) {
                *bank = p.packs;
                *local = p.section_cover[i];
                item = &p.packs->items[*local];
            }
    } else {
        UiMediaPickerMediaSlot slot;
        if (!ui_media_picker_scene_media(p.scene, cell, &slot) || slot.target.source_index >= p.source.count)
            return nullptr;
        item = item_at(p, slot.target.source_index, bank, local, temporary);
    }
    return item && preview_admitted(**bank, *local) ? item : nullptr;
}
}
bool application_media_picker_preview_request(u32 cell, AccountMediaCatalogPreviewRequest* out) noexcept {
    const auto* p = g_app.media_picker;
    if (!shown(p) || p->kind == UiMediaPickerKind::emoji) return false;
#if defined(__ANDROID__)
    // The media sheet's photos are its own (local thumbnails, application_media_sheet_thumbnails).
    if (p->gallery) return false;
#endif
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard's band reaches past its visible grid: only the tiles it shows (and a row beyond) load
    // and animate, so the GIF tab decodes and uploads no frames for tiles off the screen.
    UiMediaPickerMediaSlot slot;
    if (cell < p->scene.cell_count && ui_media_picker_scene_media(p->scene, cell, &slot) &&
        !ui_media_picker_scene_grid_shows(p->scene, slot.rectangle))
        return false;
#endif
    const CatalogBank* bank = nullptr;
    u32 local = 0;
    MediaCatalogItem temporary;
    const MediaCatalogItem* item = preview_item(*p, cell, &bank, &local, &temporary);
    if (!item) return false;
    reset_value(out);
    out->url = item->preview_url;
    out->key = catalog_key(bank->first_id + local, bank->generation, *item);
    out->catalog_scope = p->scope;
    out->catalog_generation = bank->generation;
    // Fit within 512 px keeping the aspect ratio the proxy sizes from.
    u64 width = item->width ? item->width : 256, height = item->height ? item->height : 256;
    const u64 longest = maximum(width, height);
    if (longest > 512) {
        width = maximum<u64>(1, width * 512 / longest);
        height = maximum<u64>(1, height * 512 / longest);
    }
    out->width = static_cast<u16>(width);
    out->height = static_cast<u16>(height);
    out->format = format(*item);
    return true;
}
bool application_media_picker_preview_current(const MediaAssetKey& key, u64 scope,
                                              u32 generation) noexcept {
    const auto* p = g_app.media_picker;
    if (!p || p->scope != scope || key.variant != generation || !shown(p)) return false;
    return application_media_picker_preview_visible(key);
}
bool application_media_picker_preview_visible(MediaAssetKey key) noexcept {
    const auto* p = g_app.media_picker;
    if (!shown(p) || p->kind == UiMediaPickerKind::emoji || key.kind != MediaAssetKind::catalog_preview)
        return false;
    const auto cells = ui_media_picker_scene_cells(p->scene);
    for (u32 i = 0; i < cells.count; ++i)
        if (cells[i].item.asset_id == key.id && cells[i].item.variant == key.variant &&
            cells[i].item.asset_flags == key.flags &&
            (cells[i].item.enabled || ui_media_picker_item_locked(cells[i].item)))
            return true;
    UiMediaPickerRailMediaSlot rail;
    for (u32 i = 0; i < p->scene.rail_count; ++i)
        if (ui_media_picker_scene_rail_media(p->scene, i, &rail) && rail.asset_id == key.id &&
            rail.variant == key.variant && rail.asset_flags == key.flags)
            return true;
    return false;
}

bool application_media_picker_preview_owner_current(MediaAssetKey key, u64 scope, u32 generation) noexcept {
    const auto* p = g_app.media_picker;
    if (!shown(p) || p->kind == UiMediaPickerKind::emoji ||
        p->scope != scope || !key.id || !generation || key.variant != generation)
        return false;
    const CatalogBank* banks[]{p->kind == UiMediaPickerKind::gif ? (p->favorites_view ? &p->saved : gif_bank(*p))
                                                                 : p->guild,
                               p->kind == UiMediaPickerKind::sticker
                                   ? p->packs
                                   : (landing(*p) && p->favorites_enabled ? &p->favorites_tile : nullptr)};
    for (const auto* bank : banks) {
        if (!bank || bank->generation != generation || key.id < bank->first_id ||
            key.id - bank->first_id >= bank->count)
            continue;
        const u32 index = static_cast<u32>(key.id - bank->first_id);
        if (!preview_admitted(*bank, index)) return false;
        MediaCatalogItem temporary;
        if (bank == &p->saved) {
            const auto saved = application_gif_favorites_view();
            if (index >= saved.records.count) return false;
            favorite_item(saved.records[index], &temporary);
        } else if (bank == &p->favorites_tile) temporary = p->tile_item;
        const auto& item = bank == &p->saved || bank == &p->favorites_tile ? temporary : bank->items[index];
        return media_asset_key_equal(key, catalog_key(key.id, generation, item));
    }
    return false;
}

bool application_media_picker_preview_rejected(MediaAssetKey key, u64 scope, u32 generation) noexcept {
    auto* p = g_app.media_picker;
    if (!application_media_picker_preview_owner_current(key, scope, generation)) return false;
    CatalogBank* banks[]{p->gif, p->categories, p->guild, p->packs, &p->saved, &p->favorites_tile};
    for (auto* bank : banks) {
        if (!bank || bank->generation != generation || key.id < bank->first_id ||
            key.id - bank->first_id >= bank->count || !bank->preview_mask)
            continue;
        const u32 index = static_cast<u32>(key.id - bank->first_id);
        bank->preview_mask[index >> 3] &= static_cast<u8>(~(1u << (index & 7)));
        ++p->source.revision;
        application_request_frame();
        return true;
    }
    return false;
}

namespace {

bool picker_edit_ready(const TextInputTarget& target) noexcept {
    const auto* p = g_app.media_picker;
    return p && application_media_picker_edit_focused() && target.context == &p->edit &&
           target.identity == p->edit_identity;
}
using PickerEditInput = ForwardedInput<picker_edit_ready, text_input_single_line_forbidden>;
bool scroll_read(void* opaque, u64 scope, UiScrollRange* output, bool rail) noexcept {
    if (opaque != g_app.media_picker || !application_media_picker_active()) return false;
    const auto& p = *g_app.media_picker;
    if (p.scope != scope || !ui_media_picker_scene_current(p.scene)) return false;
    const auto viewport = rail ? p.scene.rail : p.scene.body;
    if (!ui_rect_has_area(viewport)) return false;
    const auto scrollbar = ui_media_picker_scene_scrollbar(p.scene, rail);
    if (!scrollbar.visible) return false;
    *output = {viewport,
               rail ? p.scene.rail_scroll_dips : p.scene.scroll_dips,
               scrollbar.maximum_scroll,
               kUiScrollLineDips,
               1,
               0,
               (static_cast<u64>(p.generation) << 32) | p.source.revision};
    return true;
}
bool body_scroll_read(void* opaque, u64 scope, UiScrollRange* out) noexcept {
    return scroll_read(opaque, scope, out, false);
}
bool rail_scroll_read(void* opaque, u64 scope, UiScrollRange* out) noexcept {
    return scroll_read(opaque, scope, out, true);
}
bool scroll_write(void* opaque, u64 scope, double offset, bool* changed, bool rail) noexcept {
    UiScrollRange range;
    if (!scroll_read(opaque, scope, &range, rail)) return false;
    auto& p = *g_app.media_picker;
    *changed = ui_media_picker_scene_scroll(&p.scene, static_cast<float>(offset - range.offset), rail);
    if (*changed) {
        p.hover_at = 0;
        if (p.focused) ui_widget_manager_focus(&p.scene.widgets, p.scene.edit);
        application_composer_text_input_notify_layout();
#if defined(MAICORD_TOUCH_SHELL)
        // Another row came into view: the media pump loads the custom emoji coming into view and keeps those in view
        // marked visible. Without a pending scan a frame that also steps the window's background effect skips the
        // pump; a scroll within a row needs none (each scan costs the frame the pump's pass).
        const i32 row = p.scene.cell_pitch > 0 ? static_cast<i32>(p.scene.scroll_dips / p.scene.cell_pitch) : 0;
        if (rail || row != p.scan_row) {
            p.scan_row = row;
            g_app.message_media.scan_pending = true;
        }
#endif
        application_request_frame();
    }
    return true;
}
bool body_scroll_write(void* opaque, u64 scope, double offset, bool* changed) noexcept {
    return scroll_write(opaque, scope, offset, changed, false);
}
bool rail_scroll_write(void* opaque, u64 scope, double offset, bool* changed) noexcept {
    return scroll_write(opaque, scope, offset, changed, true);
}

}
namespace picker_detail {

void revoke_capture(ApplicationMediaPicker& p) noexcept {
    const bool was_resizing = p.resizing;
    p.captured = p.dragging = p.scrollbar_dragging = p.scrollbar_follow_pending = p.resizing = false;
    ui_media_picker_scene_cancel_capture(&p.scene);
    application_release_capture();
    if (was_resizing) {
        const u16 width = ui_splitter_persisted_width(p.preferred_width);
        if (g_app.preferences.expression_picker_width != width) {
            g_app.preferences.expression_picker_width = width;
            application_settings_commit_preferences();
        }
    }
}

}
namespace {

inline UiMediaPickerTarget focused_target(const ApplicationMediaPicker& p) noexcept {
    const auto* node = ui_widget_manager_layout_node(p.scene.widgets, p.scene.widgets.focused);
    if (!node) return {};
    const auto r = node->rectangle;
    return ui_media_picker_scene_hit_test(p.scene, (r.left + r.right) * .5f, (r.top + r.bottom) * .5f);
}
void focus_selected(ApplicationMediaPicker& p) noexcept {
    const auto cells = ui_media_picker_scene_cells(p.scene);
    for (u32 i = 0; i < cells.count; ++i) {
        const auto& cell = cells[i];
        if (cell.source_index != p.scene.selected_index) continue;
        ui_widget_manager_focus(&p.scene.widgets, cell.widget);
        break;
    }
    g_app.context_focus = &p.scene.widgets;
}
void focus_results(ApplicationMediaPicker& p) noexcept {
    focus(p, false);
    ui_media_picker_scene_edge_selection(&p.scene, false);
    focus_selected(p);
}
bool edit_pointer(ApplicationMediaPicker& p, float x, float y, bool extend) noexcept {
    u32 position = 0, byte = 0;
    if (!text_edit_layout_hit_test(g_app.renderer.media_picker_layout, x, y, &position) ||
        !utf8_byte_offset_for_utf16_position(message_composer_text(p.edit), position, &byte))
        return false;
    message_composer_set_selection(&p.edit, extend ? p.edit.anchor : byte, byte);
    return application_media_picker_edit_changed(false);
}
bool scrollbar_follow(ApplicationMediaPicker& p, const UiScrollbarGeometry& geometry, float y) noexcept {
    const float next = ui_scrollbar_scroll_from_pointer(geometry, y, p.scrollbar_grab);
    return ui_media_picker_scene_scroll(&p.scene, next - p.scene.scroll_dips);
}
// A drag ends once its pane changed: another scope, a new source revision, or no thumb left.
bool scrollbar_stale(const ApplicationMediaPicker& p, const UiScrollbarGeometry& geometry) noexcept {
    return p.scrollbar_scope != p.scope ||
           p.scrollbar_revision != ((static_cast<u64>(p.generation) << 32) | p.source.revision) || !geometry.visible;
}

}

void application_media_picker_drag_tick() noexcept {
    auto* p = g_app.media_picker;
    if (!p || !p->scrollbar_follow_pending) return;
    p->scrollbar_follow_pending = false;
    // A pending follow implies an active drag: revoke_capture clears both together.
    const auto geometry = ui_media_picker_scene_scrollbar(p->scene);
    if (scrollbar_stale(*p, geometry)) {
        revoke_capture(*p);
        return;
    }
    if (scrollbar_follow(*p, geometry, p->scrollbar_pointer_y)) repaint(true);
}

TextInputTarget application_media_picker_edit_target() noexcept {
    const auto* p = g_app.media_picker;
    return p ? TextInputTarget{&g_app.media_picker->edit, &PickerEditInput::operations, p->edit_identity}
             : TextInputTarget{};
}
void application_media_picker_edit_cancel_native_group(const TextInputTarget& target) noexcept {
    const auto* p = g_app.media_picker;
    if (!p || target.operations != &PickerEditInput::operations || target.context != &p->edit ||
        target.identity != p->edit_identity)
        return;
    PickerEditInput::abandon(target);
}

bool application_media_picker_input(UiInputKind kind, u32 key, bool repeated) noexcept {
    auto* p = g_app.media_picker;
    if (p && ui_input_consume_key_tail(&p->held_key, {kind, key, repeated})) return true;
    if (!application_media_picker_active()) return false;
    const bool raw_control = application_control_down();
    const bool alt = application_alt_down();
    const bool control = raw_control && !alt, shift = application_shift_down();
    if (kind == UiInputKind::character) {
        if (!p->focused || control || (alt && !raw_control) || key < 32 || (key >= 127 && key <= 159) ||
            key == 0x2028 || key == 0x2029 || key > 0xffff)
            return true;
        if (!p->edit.history) message_composer_enable_history(&p->edit, 2048);
        if (message_composer_insert_utf16(&p->edit, static_cast<u16>(key),
                                          clock_monotonic_milliseconds()) == MessageComposerResult::changed)
            application_media_picker_edit_changed(true);
        return true;
    }
    if (kind == UiInputKind::key_up) return true;
    if (kind != UiInputKind::key_down) return false;
    if (key == key::escape) {
        p->held_key = key;
        application_media_picker_close();
        return true;
    }
    if (key == key::tab) {
        p->held_key = key;
        focus(*p, false);
        const auto widget = ui_widget_manager_move_focus(&p->scene.widgets, shift);
        if (widget.generation && widget.slot == p->scene.edit.slot) focus(*p, true);
        else g_app.context_focus = &p->scene.widgets;
        repaint();
        // Content focus changes keep the geometry generation, but the scene
        // reconciles selection focus. Preserve explicit Tab navigation after
        // that reconciliation, including Shift+Tab back to the tab strip.
        if (!p->focused && widget.generation) ui_widget_manager_focus(&p->scene.widgets, widget);
        return true;
    }
    if (key == key::enter || (key == key::space && !p->focused)) {
        p->held_key = key;
        if (p->favorites_view && p->phase == UiMediaPickerPhase::failed) {
            application_gif_favorites_set_visible(false);
            application_gif_favorites_open();
            repaint();
        } else if (p->phase == UiMediaPickerPhase::failed) {
            request(*p, p->operation);
            repaint();
        } else if (p->focused) {
            if (p->kind == UiMediaPickerKind::gif && !p->favorites_view)
                request(*p, p->edit.bytes ? MediaCatalogOperation::gif_search
                                          : MediaCatalogOperation::gif_categories);
            else focus_results(*p);
            repaint();
        } else activate(*p, focused_target(*p));
        return true;
    }
    if (!p->focused) {
        if (key == 'F' && !control && !alt) {
            p->held_key = key;
            activate(*p, ui_media_picker_scene_selected_favorite_target(p->scene));
            return true;
        }
        bool changed = false;
        if (key == key::left || key == key::right || key == key::up || key == key::down)
            changed = ui_media_picker_scene_move_selection(&p->scene,
                                                           key == key::left    ? -1
                                                           : key == key::right ? 1
                                                                             : 0,
                                                           key == key::up     ? -1
                                                           : key == key::down ? 1
                                                                            : 0);
        else if (key == key::page_up || key == key::page_down)
            changed = ui_media_picker_scene_page_selection(&p->scene, key == key::page_up);
        else if (key == key::home || key == key::end)
            changed = control ? ui_media_picker_scene_edge_selection(&p->scene, key == key::end)
                              : ui_media_picker_scene_row_edge_selection(&p->scene, key == key::end);
        if (changed) {
            focus_selected(*p);
            repaint();
        }
        return true;
    }
    if (!p->edit.history) message_composer_enable_history(&p->edit, 2048);
    const u32 revision = p->edit.text_revision;
    MessageComposerResult result = MessageComposerResult::unchanged;
    if (control && key == 'V') {
        result = message_composer_paste_line(&p->edit, kMediaCatalogMaximumQueryBytes,
                                             text_input_single_line_forbidden, false);
    } else if (key == key::down) {
        focus_results(*p);
        repaint();
        return true;
    } else {
        if (key == key::backspace) p->held_key = key;
        message_composer_edit_key(&p->edit, key, control, shift, &result);
    }
    if (result == MessageComposerResult::changed)
        application_media_picker_edit_changed(revision != p->edit.text_revision);
    return true;
}

namespace {

// The pointer left the picker's widgets: a repaint only when one of them was hovered (each move outside the panel
// comes here).
void unhover(ApplicationMediaPicker& p) noexcept {
    if (!ui_widget_handle_equal(p.scene.widgets.hovered, ui_widget_invalid_handle()) &&
        ui_widget_manager_hover(&p.scene.widgets, ui_widget_invalid_handle()))
        repaint(true);
}

// Inline results take the pointer only over their panel (the composer keeps
// hover highlights a result and drops the keyboard selection, a click sends it
// or pages the strip, and the wheel scrolls the GIF strip sideways (vertical
// wheel motion becomes horizontal scrolling).
bool inline_pointer(ApplicationMediaPicker& p, const WindowEvent& event) noexcept {
    if (!shown(&p) || !ui_media_picker_scene_current(p.scene)) return false;
    if (event.type == EventType::pointer_leave) {
        unhover(p);
        return false;
    }
    if (!application_pointer_event(event)) return false;
    UiPoint point{};
    if (!client_event_dip(event, &point)) return false;
    const float x = point.x, y = point.y;
    const bool inside = ui_rect_contains(ui_rect_intersection(p.scene.panel, p.scene.viewport), x, y);
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        if (!inside) return false;
        application_set_cursor(ui_media_picker_scene_cursor(p.scene, x, y));
        return true;
    }
    if (event.type == EventType::pointer_move) {
        if (!inside) {
            unhover(p);
            return p.captured;
        }
        if (ui_media_picker_scene_hover(&p.scene, x, y, clock_monotonic_milliseconds())) {
            if (ui_media_picker_scene_hit_test(p.scene, x, y).action == UiMediaPickerAction::item)
                ui_media_picker_scene_clear_selection(&p.scene);
            repaint(true);
        }
        return true;
    }
    if (input_down(event)) {
        if (!inside) return false;
        revoke_capture(p);
        ui_media_picker_scene_pointer_down(&p.scene, x, y);
        p.captured = true;
        application_capture_pointer();
        application_request_frame();
        return true;
    }
    if (input_release(event)) {
        if (!p.captured && !inside) return false;
        const auto selected = inside ? ui_media_picker_scene_pointer_up(&p.scene, x, y) : UiMediaPickerTarget{};
        revoke_capture(p);
        if (selected.action != UiMediaPickerAction::none) activate(p, selected);
        else application_request_frame();
        return true;
    }
    if (event.type == EventType::wheel) {
        if (!inside) return false;
        const WheelScroll wheel_scroll = application_wheel_scroll();
        const bool horizontal = input_horizontal_wheel(event);
        const float notches = horizontal ? static_cast<float>(event.wheel.dx120) / 120.0f : input_wheel_notches(event);
        // Wheel up scrolls back; tilting right scrolls forward.
        const float delta = (horizontal ? notches : -notches) *
                            (wheel_scroll.page ? ui_rect_width(p.scene.body) : wheel_scroll.lines * kUiScrollLineDips);
        if (p.kind == UiMediaPickerKind::gif && ui_media_picker_scene_scroll(&p.scene, delta))
            repaint(true);
        return true;
    }
    return inside && (event.type == EventType::context_menu || input_other_button(event));
}

}

bool application_media_picker_window_event(const WindowEvent& event) noexcept {
    auto* p = g_app.media_picker;
    if (!p) return false;
    if (window_event_sent(EventType::cancel_input) && event.type == EventType::cancel_input) {
        revoke_capture(*p);
        return false;
    }
    if (input_focus_lost(event)) {
        focus(*p, false);
        revoke_capture(*p);
        p->hover_at = 0;
        ui_widget_manager_hover(&p->scene.widgets, ui_widget_invalid_handle());
        application_request_frame();
        return false;
    }
    if (event.type == EventType::capture_lost && event.focus.other != g_app.window) {
        revoke_capture(*p);
        return false;
    }
    if (p->inline_mode) return inline_pointer(*p, event);
    if (!application_media_picker_active()) return false;
    if (event.type == EventType::pointer_leave) {
        p->hover_at = 0;
        unhover(*p);
        return false;
    }
    if (!application_pointer_event(event) && !p->scrollbar_dragging) return false;
    if (event.type == EventType::context_menu && (event.flags & ev_keyboard) != 0) return true;
    UiPoint point{};
    if (!client_event_dip(event, &point)) return false;
    const float scale = g_app.renderer.dpi ? 96.f / g_app.renderer.dpi : 1;
    const float x = point.x, y = point.y;
    const bool inside = ui_rect_contains(ui_rect_intersection(p->scene.panel, p->scene.viewport), x, y);
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard spans the window: no edge to resize it by, no scrollbar thumb to drag.
    const bool keyboard = p->scene.sheet;
#else
    constexpr bool keyboard = false;
#endif
    const bool resize_hit = !p->reaction_message_id && !p->field_mode && !keyboard &&
                            ui_rect_contains(p->scene.viewport, x, y) &&
                            ui_splitter_hit(p->scene.panel, UiSplitterEdge::left, x, y);
    if (p->resizing) {
        if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
            application_set_cursor(UiCursor::resize_we);
            return true;
        }
        if (event.type == EventType::pointer_move || input_release(event)) {
            const float maximum_width = p->resize_fixed_edge - p->scene.viewport.left -
                                        p->scene.style.metrics.viewport_inset;
            const UiSplitterLimits limits{minimum(p->scene.style.metrics.panel_width, maximum_width),
                                           maximum_width};
            p->preferred_width = ui_splitter_drag_width(
                p->resize_fixed_edge, UiSplitterEdge::left, x - p->resize_pointer_offset, limits);
            if (input_release(event)) revoke_capture(*p);
            // The frame lays the picker out at the newest width (application_media_picker_synchronize), once however
            // many moves arrive before it.
            application_request_frame();
            return true;
        }
    }
    if (input_down(event) && resize_hit) {
        revoke_capture(*p);
        focus(*p, false);
        ui_scroll_host_cancel(&g_app.scroll_host);
        p->resize_fixed_edge = p->scene.panel.right;
        p->resize_pointer_offset = x - p->scene.panel.left;
        p->resizing = p->captured = true;
        p->hover_at = 0;
        application_capture_pointer();
        application_set_cursor(UiCursor::resize_we);
        return true;
    }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query && resize_hit) {
        application_set_cursor(UiCursor::resize_we);
        return true;
    }
    const auto hit = inside ? ui_media_picker_scene_hit_test(p->scene, x, y) : UiMediaPickerTarget{};
    const auto geometry = ui_media_picker_scene_scrollbar(p->scene);
    if (p->scrollbar_dragging) {
        if (scrollbar_stale(*p, geometry)) {
            revoke_capture(*p);
            application_request_frame();
            return true;
        }
        if (event.type == EventType::pointer_move) {
            // Followed once per presented frame (application_media_picker_drag_tick).
            p->scrollbar_pointer_y = y;
            p->scrollbar_follow_pending = true;
            application_request_frame();
            return true;
        }
        if (input_release(event)) {
            const bool changed = scrollbar_follow(*p, geometry, y);
            revoke_capture(*p);
            if (changed) repaint(true);
            else application_request_frame();
            return true;
        }
    }
    const bool primary_press = input_press(event) ||
                               (input_double(event) && hit.action != UiMediaPickerAction::edit);
    if (primary_press && inside && !keyboard && ui_scrollbar_track_hit(geometry, x, y)) {
        focus(*p, false);
        ui_scroll_host_cancel(&g_app.scroll_host);
        p->scrollbar_grab = ui_scrollbar_thumb_hit(geometry, x, y) ? y - geometry.thumb.top
                                                                   : ui_rect_height(geometry.thumb) * .5f;
        p->scrollbar_scope = p->scope;
        p->scrollbar_revision = (static_cast<u64>(p->generation) << 32) | p->source.revision;
        p->scrollbar_dragging = p->captured = true;
        scrollbar_follow(*p, geometry, y);
        application_capture_pointer();
        repaint(true);
        return true;
    }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query && inside) {
        application_set_cursor(ui_media_picker_scene_cursor(p->scene, x, y));
        return true;
    }
    if (event.type == EventType::wheel && inside) {
        const bool rail = ui_rect_contains(p->scene.rail, x, y);
        if (!input_horizontal_wheel(event) && (rail || ui_rect_contains(p->scene.body, x, y))) {
            const WheelScroll wheel_scroll = application_wheel_scroll();
            ui_scroll_host_wheel(&g_app.scroll_host,
                                 {p, p->scope, rail ? rail_scroll_read : body_scroll_read,
                                  rail ? rail_scroll_write : body_scroll_write},
                                 {x, y}, static_cast<i16>(event.wheel.dy120), wheel_scroll.lines, wheel_scroll.page,
                                 application_now_us(), scale);
            application_request_frame();
        }
        return true;
    }
    if (primary_press) {
        if (!inside) {
            const auto control = message_composer_scene_hit_test(g_app.message_composer_scene, x, y);
            // The launcher activates on release. Keep the current picker alive
            // until then so its own same-kind toggle can close it, or a different
            // launcher can switch tabs without a close/reopen cycle.
            if (control == MessageComposerControl::gif || control == MessageComposerControl::sticker ||
                control == MessageComposerControl::emoji)
                return false;
            // The expression keyboard stays under the chat and the composer: its host closes it (or gives way to the
            // soft keyboard) as Discord's does.
            if (!keyboard) application_media_picker_close();
            return false;
        }
        application_focus_window();
        revoke_capture(*p);
        if (hit.action == UiMediaPickerAction::edit) {
            focus(*p, true);
            edit_pointer(*p, x, y, input_shift(event));
            p->dragging = true;
        } else {
            focus(*p, false);
            if (hit.action != UiMediaPickerAction::none) {
                const auto widget = ui_widget_manager_hit_test(p->scene.widgets, x, y);
                ui_widget_manager_focus(&p->scene.widgets, widget);
                ui_media_picker_scene_pointer_down(&p->scene, x, y);
            }
            g_app.context_focus = &p->scene.widgets;
            application_request_frame();
        }
        p->captured = true;
        application_capture_pointer();
        return true;
    }
    if (event.type == EventType::pointer_move && p->dragging) {
        edit_pointer(*p, x, y, true);
        return true;
    }
    // A finger that moves over the expression keyboard drags its grid (its host's pan) and hovers nothing: a hover
    // settles the grid's scroll pose with a layout (ui_media_picker_scene_hover), so each move of a drag laid the grid
    // out again.
    if (event.type == EventType::pointer_move && keyboard) return inside || p->captured;
    if (event.type == EventType::pointer_move) {
        if (inside) {
            if (ui_media_picker_scene_hover(&p->scene, x, y, clock_monotonic_milliseconds())) {
                p->hover_at = hit.action == UiMediaPickerAction::item ||
                                      hit.action == UiMediaPickerAction::category ||
                                      hit.action == UiMediaPickerAction::section ||
                                      hit.action == UiMediaPickerAction::section_jump
                                  ? deadline_after(clock_monotonic_milliseconds(), 500)
                                  : 0;
                repaint(true);
            }
        } else {
            p->hover_at = 0;
            unhover(*p);
        }
        return inside || p->captured;
    }
    if (input_release(event) && (p->captured || inside)) {
        const bool drag = p->dragging;
        const auto selected =
            !drag && inside ? ui_media_picker_scene_pointer_up(&p->scene, x, y) : UiMediaPickerTarget{};
        revoke_capture(*p);
        if (selected.action != UiMediaPickerAction::none) activate(*p, selected);
        return true;
    }
    if (input_double(event) && hit.action == UiMediaPickerAction::edit) {
        focus(*p, true);
        edit_pointer(*p, x, y, false);
        message_composer_select_word(&p->edit, p->edit.caret);
        application_media_picker_edit_changed(false);
        return true;
    }
    return inside && (event.type == EventType::context_menu || input_other_button(event) || input_double(event));
}

#if defined(MAICORD_TOUCH_SHELL)
UiScrollBinding application_media_picker_scroll_list(float x, float y) noexcept {
    auto* p = g_app.media_picker;
    if (!p || !p->scene.active) return {};
    // The expression keyboard's category bar scrolls sideways (its host); its grid scrolls here.
    const bool rail = !p->scene.sheet && ui_rect_contains(p->scene.rail, x, y);
    if (!rail && !ui_rect_contains(p->scene.body, x, y)) return {};
    return {p, p->scope, rail ? rail_scroll_read : body_scroll_read, rail ? rail_scroll_write : body_scroll_write};
}

void application_media_picker_fling(double landing) noexcept {
    auto* p = g_app.media_picker;
    if (!p || !p->scene.active || p->kind != UiMediaPickerKind::emoji || !p->source.resolve) return;
    auto& landing_media = g_app.picker_landing_media;
    constexpr u32 kCapacity = sizeof(landing_media) / sizeof(landing_media[0]);
    u32 items[kCapacity];
    const u32 count = ui_media_picker_scene_items_at(p->scene, static_cast<float>(landing), items, kCapacity);
#if defined(__ANDROID__)
    // Copies: a resolved item's glyph may point into storage the next resolve reuses.
    char storage[kCapacity][48];
    Utf8View glyphs[kCapacity];
    u32 glyph_count = 0;
#endif
    g_app.picker_landing_media_count = 0;
    for (u32 i = 0; i < count; ++i) {
        UiMediaPickerItem item{};
        if (!p->source.resolve(p->source.context, items[i], &item) || item.kind != UiMediaPickerItemKind::emoji)
            continue;
        // Flags and custom emoji are pictures the media pump fetches; Unicode emoji are glyphs the text decodes.
        if (item.regional_flag || item.asset_id) {
            const bool animated = (item.asset_flags & custom_emoji_animated) != 0;
            const MediaAssetKey key = item.regional_flag
                                          ? media_asset_regional_flag(static_cast<u16>(item.regional_flag))
                                          : media_asset_custom_emoji(item.asset_id, animated);
            if (media_asset_key_valid(key)) landing_media[g_app.picker_landing_media_count++] = key;
            continue;
        }
#if defined(__ANDROID__)
        if (item.glyph.bytes && item.glyph.bytes <= sizeof(storage[0])) {
            copy_bytes(storage[glyph_count], item.glyph.data, item.glyph.bytes);
            glyphs[glyph_count] = {storage[glyph_count], item.glyph.bytes};
            ++glyph_count;
        }
#endif
    }
#if defined(__ANDROID__)
    renderer_prefetch_color_emoji(&g_app.renderer, {glyphs, glyph_count},
                                  ui_media_picker_scene_grid_emoji_style(p->scene), p->scene.cell_width,
                                  p->scene.cell_height);
#endif
    if (g_app.picker_landing_media_count) {
        g_app.message_media.scan_pending = true;
        application_request_frame();
    }
}
#endif

}
