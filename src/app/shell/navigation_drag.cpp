#include "navigation_drag.hpp"
#include "maicord/core/memory.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/channel_snapshots.hpp"
#include "../chat/application_channel_memory.hpp"
#include "content_input.hpp"
#include "overlay_input.hpp"
#include "../guild/folders.hpp"
#include "../guild/lifecycle.hpp"
#include "input.hpp"
#include "state.hpp"
#include "tooltip.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/model/guild/channel_reorder.hpp"
#include "maicord/ui/guild/context_policy.hpp"
#include "maicord/ui/shell/navigation_drag.hpp"
#include "../account/account_ui_runtime.hpp"

#include "maicord/platform/window/key.hpp"

namespace maicord::app_detail {
namespace {
struct DragOwner {
    NavigationDrag drag;
    WindowEvent press; // replayed as an ordinary click when no drag happens
    u64 visual_source; // the row ID painted dimmed (folder header row IDs differ from folder IDs)
    u64 guild_id;      // channel drags: the guild whose list is shown
    u64 last_tick_ms;
    bool captured;
};
DragOwner g_drag{};

constexpr u32 kRowCapacity = kGuildRailRowCapacity > kShellNavigationRowCapacity ? kGuildRailRowCapacity
                                                                                  : kShellNavigationRowCapacity;
NavigationDragRow g_rows[kRowCapacity + 1];

bool account_ready() noexcept {
    return g_app.account_ui && !g_app.login.visible && !g_app.popup_scene.active && !g_app.text_form;
}
NavigationDragRowKind guild_kind(const GuildViewRow& row) noexcept {
    if (row.unavailable || row.folder_role == GuildFolderRole::conversation)
        return NavigationDragRowKind::none;
    if (row.folder_role == GuildFolderRole::header)
        return application_guild_folders_folder_id(row) ? NavigationDragRowKind::folder : NavigationDragRowKind::none;
    return row.folder_role == GuildFolderRole::member ? NavigationDragRowKind::nested_guild
                                                      : NavigationDragRowKind::guild;
}
u64 guild_item_id(const GuildViewRow& row) noexcept {
    return row.folder_role == GuildFolderRole::header ? application_guild_folders_folder_id(row) : row.id;
}
// Rearranging channels needs Manage Channels on the server; a category the
// move touches needs it there as well.
bool manage_channels(u64 guild_id) noexcept {
    return guild_id && guild_context_can_create_channel(g_app.account_ui->chat_state, guild_id, 0);
}
NavigationDragRowKind channel_kind(const ChannelViewRow& row, u64 guild_id) noexcept {
    const auto* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, row.id);
    if (!channel || channel->guild_id != guild_id || row.locked) return NavigationDragRowKind::none;
    // Home: the pinned conversations move among themselves.
    if (!guild_id) {
        const ConstSlice<u64> pinned = application_channel_memory_pinned();
        return channel_memory_pin_index(pinned, row.id) < pinned.count ? NavigationDragRowKind::conversation
                                                                       : NavigationDragRowKind::none;
    }
    switch (channel_sort_group(row.type)) {
    case ChannelSortGroup::text: return NavigationDragRowKind::text;
    case ChannelSortGroup::voice: return NavigationDragRowKind::voice;
    case ChannelSortGroup::category:
        return guild_context_can_create_channel(g_app.account_ui->chat_state, 0, row.id)
                   ? NavigationDragRowKind::category
                   : NavigationDragRowKind::none;
    default: return NavigationDragRowKind::none;
    }
}
ChannelReorderDrop reorder_drop(NavigationDropKind drop) noexcept {
    return drop == NavigationDropKind::into     ? ChannelReorderDrop::into
           : drop == NavigationDropKind::before ? ChannelReorderDrop::before
                                                : ChannelReorderDrop::after;
}
// The rail's rows in its own axes (guild_rail_drag_axes): along the top the drop geometry reads x as y.
u32 guild_rows() noexcept {
    const auto& scene = g_app.guild_rail_scene;
    u32 count = 0;
    for (u32 i = 0; i < scene.count && count < kRowCapacity; ++i) {
        const auto& row = scene.rows[i];
        const auto* layout = guild_rail_scene_layout_node(scene, row);
        if (!layout || row.reveal <= 0) continue;
        g_rows[count++] = {guild_item_id(row.view), guild_rail_drag_axes(scene, layout->rectangle),
                           guild_kind(row.view)};
    }
    return count;
}
u32 channel_rows() noexcept {
    const auto& scene = g_app.shell_navigation_scene;
    u32 count = 0;
    for (u32 i = 0; i < scene.count && count < kRowCapacity; ++i) {
        const auto& row = scene.rows[i];
        const auto* layout = shell_navigation_scene_layout_node(scene, row);
        if (!layout) continue;
        g_rows[count++] = {row.view.id, layout->rectangle, channel_kind(row.view, g_drag.guild_id)};
    }
    return count;
}
void publish(const NavigationDragVisual& visual) noexcept {
    NavigationDragVisual painted = visual;
    painted.source_id = g_drag.visual_source;
    if (g_drag.drag.list == NavigationDragList::guilds) g_app.guild_rail_scene.drag = painted;
    else g_app.shell_navigation_scene.drag = painted;
    application_repaint();
}
void clear_visuals() noexcept {
    reset_value(&g_app.guild_rail_scene.drag);
    reset_value(&g_app.shell_navigation_scene.drag);
    application_repaint();
}
void retarget() noexcept {
    if (!navigation_drag_dragging(g_drag.drag) || !g_app.account_ui) return;
    const float y = g_drag.drag.pointer.y;
    NavigationDragTarget target{};
    if (g_drag.drag.list == NavigationDragList::guilds) {
        const auto& rail = g_app.guild_rail_scene;
        const u32 count = guild_rows();
        target = navigation_drag_guild_target(g_drag.drag, {g_rows, count},
                                              guild_rail_scene_horizontal(rail) ? g_drag.drag.pointer.x : y,
                                              kGuildRailRowGapDips);
        target.indicator = guild_rail_drag_axes(rail, target.indicator);
    } else {
        const u32 count = channel_rows();
        target = navigation_drag_channel_target(g_drag.drag, {g_rows, count}, y);
        // Only drops the server accepts get an indicator; pinned conversations stay on this computer.
        if (target.drop != NavigationDropKind::none && g_drag.guild_id &&
            !channel_reorder_valid(g_app.account_ui->chat_state, g_drag.drag.source_id, target.id,
                                   reorder_drop(target.drop)))
            reset_value(&target);
    }
    publish(navigation_drag_update_target(&g_drag.drag, target));
}
void end_capture() noexcept {
    if (g_drag.captured) {
        g_drag.captured = false;
        application_release_capture();
    }
}
void commit(const NavigationDragTarget& target, NavigationDragList list, u64 source, NavigationDragRowKind kind,
            u64 guild_id) noexcept {
    if (!g_app.account_ui) return;
    if (list == NavigationDragList::guilds) {
        const auto drop = target.drop == NavigationDropKind::combine ? GuildFolderDrop::combine
                          : target.drop == NavigationDropKind::before ? GuildFolderDrop::before
                                                                      : GuildFolderDrop::after;
        const auto result = application_guild_folders_move({source, kind == NavigationDragRowKind::folder},
                                                           {target.id, target.kind == NavigationDragRowKind::folder},
                                                           drop);
        if (result != GuildFolderEditError::none && result != GuildFolderEditError::unchanged)
            log_u64(LogLevel::info, "navigation_drag", "guild_move_refused", static_cast<u64>(result));
        return;
    }
    if (!guild_id) {
        application_channel_memory_move_pin(source, target.id, target.drop == NavigationDropKind::after);
        return;
    }
    if (!manage_channels(guild_id)) return;
    static GuildAdminPosition positions[kGuildAdminMaximumPositions];
    const u32 count = channel_reorder_plan(g_app.account_ui->chat_state, source, target.id, reorder_drop(target.drop),
                                           {positions, kGuildAdminMaximumPositions});
    if (count == ~0u) {
        log_write(LogLevel::info, "navigation_drag", "channel_move_refused");
        return;
    }
    if (count) application_guild_lifecycle_reorder_channels(guild_id, {positions, count});
}
void cancel() noexcept {
    if (g_drag.drag.phase == NavigationDragPhase::idle) return;
    const bool dragging = navigation_drag_dragging(g_drag.drag);
    end_capture();
    reset_value(&g_drag);
    if (dragging) clear_visuals();
}
}

// A mouse drag: the touch shell's lists do not reorder.
bool application_navigation_drag_press(const WindowEvent& event) noexcept {
    if (kUiTouchShell || !account_ready() || g_drag.drag.phase != NavigationDragPhase::idle) return false;
    const float x = client_dip_x(event), y = client_dip_y(event);
    u64 preload = 0;
    const UiPoint point{x, y};
    const auto rail = guild_rail_scene_hit_test(g_app.guild_rail_scene, x, y);
    if (rail.id && ui_rect_contains(g_app.guild_rail_scene.viewport, x, y)) {
        const auto* row = guild_rail_scene_resolve(g_app.guild_rail_scene, rail.widget);
        const auto kind = row ? guild_kind(row->view) : NavigationDragRowKind::none;
        if (kind == NavigationDragRowKind::none) return false;
        navigation_drag_press(&g_drag.drag, NavigationDragList::guilds, guild_item_id(row->view), kind, point);
        g_drag.visual_source = row->view.id;
    } else {
        const auto& state = g_app.account_ui->chat_state;
        if ((!state.home_selected && !manage_channels(state.selected_guild_id)) ||
            !ui_rect_contains(g_app.shell_navigation_scene.viewport, x, y))
            return false;
        const auto hit = shell_navigation_scene_hit_test(g_app.shell_navigation_scene, x, y);
        const auto* row = hit.id ? shell_navigation_scene_resolve(g_app.shell_navigation_scene, hit.widget) : nullptr;
        // Presses on a voice row's connected users keep their own behaviour.
        if (!row) return false;
        if (const auto* layout = shell_navigation_scene_layout_node(g_app.shell_navigation_scene, *row);
            !layout || (row->view.voice_count && y >= layout->rectangle.top + shell_navigation_voice_top(row->view)))
            return false;
        g_drag.guild_id = state.home_selected ? 0 : state.selected_guild_id;
        const auto kind = channel_kind(row->view, g_drag.guild_id);
        if (kind == NavigationDragRowKind::none) return false;
        navigation_drag_press(&g_drag.drag, NavigationDragList::channels, row->view.id, kind, point);
        g_drag.visual_source = row->view.id;
        preload = row->view.selectable ? row->view.id : 0;
    }
    if (g_drag.drag.phase != NavigationDragPhase::armed) {
        reset_value(&g_drag);
        return false;
    }
    g_drag.press = event;
    // Opening waits for the release: the press starts the page the click will show.
    application_channel_prefetch_press(preload);
    return true;
}

bool application_navigation_drag_window_event(const WindowEvent& event) noexcept {
    if (kUiTouchShell || g_drag.drag.phase == NavigationDragPhase::idle) return false;
    switch (event.type) {
    case EventType::pointer_move: {
        if (!input_held(event)) {
            // The button came up outside the window: no click, no drop.
            cancel();
            return false;
        }
        const UiPoint point{client_dip_x(event), client_dip_y(event)};
        if (navigation_drag_move(&g_drag.drag, point)) {
            application_capture_pointer();
            g_drag.captured = true;
            g_drag.last_tick_ms = clock_monotonic_milliseconds();
            application_tooltip_clear();
        }
        if (!navigation_drag_dragging(g_drag.drag)) return false;
        retarget();
        return true;
    }
    case EventType::pointer_up: {
        if (!input_release(event)) return false;
        if (!navigation_drag_dragging(g_drag.drag)) {
            const WindowEvent press = g_drag.press;
            reset_value(&g_drag);
            activate_navigation_press(press);
            return true;
        }
        g_drag.drag.pointer = {client_dip_x(event), client_dip_y(event)};
        retarget();
        const auto list = g_drag.drag.list;
        const auto kind = g_drag.drag.source_kind;
        const u64 source = g_drag.drag.source_id, guild = g_drag.guild_id;
        NavigationDragTarget target{};
        const bool dropped = navigation_drag_release(&g_drag.drag, &target);
        end_capture();
        reset_value(&g_drag);
        clear_visuals();
        if (dropped) commit(target, list, source, kind, guild);
        return true;
    }
    case EventType::key_down:
        if (!input_plain_key_down(event)) return false;
        if (event.key.key == key::escape && navigation_drag_dragging(g_drag.drag)) {
            cancel();
            return true;
        }
        return navigation_drag_dragging(g_drag.drag);
    case EventType::pointer_down:
        if (!input_press(event, PointerButton::right)) return false;
        if (navigation_drag_dragging(g_drag.drag)) {
            cancel();
            return true;
        }
        return false;
    case EventType::capture_lost:
        if (g_drag.captured && event.focus.other != g_app.window) {
            g_drag.captured = false;
            cancel();
        }
        return false;
    case EventType::focus_changed:
        if (!event.focus.gained) cancel();
        return false;
    default: return false;
    }
}

void application_navigation_drag_tick(u64 now_ms) noexcept {
    if (kUiTouchShell || !navigation_drag_dragging(g_drag.drag)) return;
    if (!account_ready()) {
        cancel();
        return;
    }
    const u64 elapsed = now_ms > g_drag.last_tick_ms ? now_ms - g_drag.last_tick_ms : 0;
    g_drag.last_tick_ms = now_ms;
    const bool guilds = g_drag.drag.list == NavigationDragList::guilds;
    const auto& rail = g_app.guild_rail_scene;
    const bool sideways = guilds && guild_rail_scene_horizontal(rail);
    const UiRect viewport = guilds ? guild_rail_drag_axes(rail, rail.viewport) : g_app.shell_navigation_scene.viewport;
    const float delta =
        navigation_drag_autoscroll(viewport, sideways ? g_drag.drag.pointer.x : g_drag.drag.pointer.y, elapsed);
    if (delta == 0) return;
    bool changed = false;
    auto& view = g_app.account_ui->navigation_view;
    if (guilds) {
        const auto result = guild_rail_scene_scroll(&g_app.guild_rail_scene, &view, delta);
        changed = result.ok() && result.changed;
    } else {
        const auto result = shell_navigation_scene_scroll(&g_app.shell_navigation_scene, &view, delta);
        changed = result.ok() && result.changed;
    }
    if (changed) {
        refresh_account_text(true);
        retarget();
    }
    application_request_frame();
}
}
