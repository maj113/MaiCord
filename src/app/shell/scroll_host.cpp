#include "../chat/composer/commands.hpp"
#include "content_point.hpp"
#include "input.hpp"
#include "cursor.hpp"
#include "overlay_input.hpp"
#include "window_events.hpp"
#include "scrolling.hpp"
#include "../account/profile.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/messages/history.hpp"
#include "../chat/messages/interaction.hpp"
#include "state.hpp"
#include "retained_projection.hpp"
#include "../settings/settings.hpp"
#include "../settings/theme_editor.hpp"
#include "../chat/messages/pinned_messages.hpp"
#include "../chat/threads/browser.hpp"
#include "content_page.hpp"
#include "../chat/inbox.hpp"
#include "maicord/core/log.hpp"
#include "maicord/ui/layout/scroll_host.hpp"
#include "maicord/ui/chat/inbox_scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "../chat/messages/forward.hpp"
#endif

namespace maicord::app_detail {
namespace {
enum Surface : u64 {
    messages,
    members,
    guilds,
    channels,
    composer,
    command_categories,
    suggestions,
    reaction_users,
    reaction_types,
    profile_details,
    profile_peers,
    pinned_messages,
    thread_browser,
    inbox,
    dm_profile,
    content_pane
};
// The surfaces the scroll steps since the last refresh moved, a bit each (write_surface).
u64 g_moved_surfaces;
// A moved message viewport takes the scroll-only account refresh; a step of a
// continuing animation may move message glyphs by whole pixels. Steps that
// moved the member list alone keep the shell before its rows.
bool refresh_scrolled_projection(bool messages_changed, bool scroll_moving = false) noexcept {
    const bool members_only = g_moved_surfaces == u64{1} << members;
    g_moved_surfaces = 0;
    if (messages_changed) return refresh_account_scroll(scroll_moving) && application_request_frame();
    return members_only ? refresh_account_member_scroll() && application_request_frame()
                        : refresh_retained_projection(false);
}
// The surface a scroll moved, else the messages' projection.
bool refresh_scrolled_surface(bool messages_changed, bool scroll_moving = false) noexcept {
    if (g_app.reaction_viewer.active) return refresh_account_frame();
    if (application_thread_browser_active()) return application_thread_browser_refresh_after_scroll();
    if (application_content_page_active()) return application_content_page_refresh();
    return refresh_scrolled_projection(messages_changed, scroll_moving);
}
inline bool finish_immediate_scroll(bool messages_changed) noexcept {
    return !g_app.scroll_host.immediate || refresh_scrolled_surface(messages_changed);
}

// Virtualized surfaces describe their full range, not just materialized rows.
// There is no wheel policy or animation state in these adapters.
bool read_surface(void*, u64 key, UiScrollRange* range) noexcept {
    if (!g_app.account_ui || g_app.login.visible) return false;
    const bool profile = g_app.profile && g_app.profile->scene.active;
    if (profile && key != profile_details && key != profile_peers) return false;
    if (key == profile_details || key == profile_peers) {
        if (!profile) return false;
        const auto binding = profile_scene_scroll_binding(&g_app.profile->scene, key == profile_peers);
        return binding.read(binding.context, binding.key, range);
    }
    if (key == dm_profile) {
        auto* panel = g_app.renderer.dm_profile_panel;
        if (!panel || !panel->active || g_app.popup_scene.active || g_app.reaction_viewer.active)
            return false;
        const auto binding = profile_scene_scroll_binding(panel);
        return binding.read(binding.context, binding.key, range);
    }
    if (application_thread_browser_read_blocked() &&
        (key == messages || key == members || key == composer || key == pinned_messages))
        return false;
    if (key <= composer && (g_app.reaction_viewer.active || g_app.popup_scene.active)) return false;
    switch (key) {
    case inbox: return application_inbox_scroll_range(range);
    // The thread browser's surface serves a content page too: the two take the same panel, never at once.
    case thread_browser:
        return application_thread_browser_scroll_range(range) || application_content_page_scroll_range(range);
    case content_pane: return application_content_page_pane_range(range);
    case pinned_messages:
        if (g_app.popup_scene.active || g_app.reaction_viewer.active ||
            g_app.image_viewer.scene.active || application_settings_active() || g_app.text_form)
            return false;
        return application_pinned_messages_scroll_range(range);
    case composer: {
        const auto& scene = g_app.message_composer_scene;
        const auto& edit = g_app.renderer.composer_layout;
        const auto* node = message_composer_scene_layout_node(scene, MessageComposerControl::edit);
        if (!scene.active || !scene.model || !edit.active || !node || g_app.image_viewer.scene.active ||
            edit.layout_height <= edit.height)
            return false;
        *range = {node->content_rectangle,
                  edit.scroll_y,
                  edit.layout_height - edit.height,
                  edit.caret.height > 0 ? edit.caret.height : edit.em_size,
                  1,
                  0,
                  scene.model->document_identity};
        return true;
    }
    case messages: {
        const auto& scene = g_app.message_scene;
        const auto& timeline = g_app.message_view.timeline;
        if (!scene.active || !timeline.list) return false;
        *range = {scene.viewport,
                  static_cast<double>(timeline.scroll_units),
                  static_cast<double>(timeline.list->total_units > timeline.viewport_units
                                          ? timeline.list->total_units - timeline.viewport_units
                                          : 0),
                  static_cast<double>(ui_extent_units(kUiBootstrapMessageRowHeight)),
                  static_cast<double>(ui_extent_units(1.0f)),
                  timeline.scroll_origin_units,
                  timeline.reset_generation};
        return true;
    }
    case members:
        if (!g_app.member_list_scene.active) return false;
        *range = {g_app.member_list_scene.viewport, g_app.member_list_scene.scroll_dips,
                  maximum(0.0f, g_app.member_list_scene.content_height -
                                    ui_rect_height(g_app.member_list_scene.viewport)),
                  member_list_scene_row_height(g_app.member_list_scene), 1};
        return true;
    case guilds:
        if (!g_app.guild_rail_scene.active) return false;
        *range = {g_app.guild_rail_scene.viewport, g_app.guild_rail_scene.scroll_dips,
                  maximum(0.0f, g_app.guild_rail_scene.content_height -
                                    guild_rail_scene_viewport_extent(g_app.guild_rail_scene)),
                  32, 1};
        return true;
    case channels:
        if (!g_app.shell_navigation_scene.active) return false;
        *range = {g_app.shell_navigation_scene.viewport, g_app.shell_navigation_scene.scroll_dips,
                  maximum(0.0f, g_app.shell_navigation_scene.content_height -
                                    ui_rect_height(g_app.shell_navigation_scene.viewport)),
                  32, 1};
        return true;
    case command_categories: return application_commands_scroll_range(true, range);
    case suggestions:
        if (g_app.popup_owner_kind == PopupOwnerKind::commands)
            return application_commands_scroll_range(false, range);
        if (!g_app.popup_scene.active || (g_app.popup_owner_kind != PopupOwnerKind::autocomplete &&
                                          g_app.popup_scene.kind != PopupKind::context_menu &&
                                          g_app.popup_scene.kind != PopupKind::popover))
            return false;
        *range = {g_app.popup_scene.rectangle, g_app.popup_scene.scroll_offset,
                  g_app.popup_scene.scroll_max, popup_scene_scroll_step(g_app.popup_scene), 1};
        return true;
    case reaction_users:
    case reaction_types: {
        const auto& viewer = g_app.reaction_viewer;
        if (!viewer.active) return false;
        const bool users = key == reaction_users;
#if defined(MAICORD_TOUCH_SHELL)
        // The touch sheet: its users scroll under a finger, its tabs sideways (the touch shell's own pan).
        if (viewer.touch) {
            *range = {viewer.body, viewer.user_scroll, reaction_viewer_scroll_maximum(viewer, true),
                      kReactionViewerTouchRowHeight, 1};
            return users;
        }
#endif
        UiRect viewport = viewer.body;
        const float split = viewer.panel.left + (ui_rect_width(viewer.panel) < 400 ? 112.0f : 138.0f);
        if (users) viewport.left = split;
        else viewport.right = split;
        *range = {viewport, users ? viewer.user_scroll : viewer.aggregate_scroll,
                  reaction_viewer_scroll_maximum(viewer, users),
                  users ? kReactionViewerUserRowHeight : kReactionViewerAggregateRowHeight, 1};
        return true;
    }
    default: return false;
    }
}

// Scrolls a panel with its own range accessors; reports whether the position moved.
bool scroll_panel(bool (*scroll_to)(double) noexcept, bool (*read_range)(UiScrollRange*) noexcept, double offset,
                  double before, bool* changed) noexcept {
    UiScrollRange after;
    if (!scroll_to(offset) || !read_range(&after)) return false;
    *changed = before != after.offset;
    return true;
}

bool move_surface(u64 key, double offset, bool* changed) noexcept {
    UiScrollRange before;
    if (!read_surface(nullptr, key, &before)) return false;
    *changed = false;
    switch (key) {
    case inbox:
        return scroll_panel(application_inbox_scroll_to, application_inbox_scroll_range, offset, before.offset,
                            changed);
    case thread_browser:
        return application_thread_browser_active()
                   ? scroll_panel(application_thread_browser_scroll_to, application_thread_browser_scroll_range,
                                  offset, before.offset, changed)
                   : scroll_panel(application_content_page_scroll_to, application_content_page_scroll_range,
                                  offset, before.offset, changed);
    case content_pane:
        return scroll_panel(application_content_page_pane_scroll_to, application_content_page_pane_range, offset,
                            before.offset, changed);
    case pinned_messages:
        return scroll_panel(application_pinned_messages_scroll_to, application_pinned_messages_scroll_range,
                            offset, before.offset, changed);
    case profile_details:
    case profile_peers: {
        const auto binding = profile_scene_scroll_binding(&g_app.profile->scene, key == profile_peers);
        return binding.write(binding.context, binding.key, offset, changed);
    }
    case dm_profile: {
        const auto binding = profile_scene_scroll_binding(g_app.renderer.dm_profile_panel);
        return binding.write(binding.context, binding.key, offset, changed);
    }
    case composer: {
        auto& edit = g_app.renderer.composer_layout;
        if (!text_edit_layout_scroll(&edit, static_cast<float>(offset - before.offset))) return false;
        *changed = before.offset != edit.scroll_y;
        return true;
    }
    case messages: {
        const i64 next = static_cast<i64>(offset + 0.5);
        const bool ok = scroll_message_view_by(
            next - static_cast<i64>(g_app.message_view.timeline.scroll_units), false);
        *changed = before.offset != g_app.message_view.timeline.scroll_units;
        return ok;
    }
    case members: {
        const auto result =
            member_list_scene_scroll(&g_app.member_list_scene, static_cast<float>(offset - before.offset));
        *changed = result.changed;
        return result.ok();
    }
    case guilds: {
        const auto result =
            guild_rail_scene_scroll(&g_app.guild_rail_scene, &g_app.account_ui->navigation_view,
                                    static_cast<float>(offset - before.offset));
        *changed = result.changed;
        return result.ok();
    }
    case channels: {
        const auto result =
            shell_navigation_scene_scroll(&g_app.shell_navigation_scene, &g_app.account_ui->navigation_view,
                                          static_cast<float>(offset - before.offset));
        *changed = result.changed;
        return result.ok();
    }
    case command_categories: return application_commands_scroll(true, offset, changed);
    case suggestions:
        if (g_app.popup_owner_kind == PopupOwnerKind::commands)
            return application_commands_scroll(false, offset, changed);
        return popup_scene_scroll(&g_app.popup_scene, static_cast<float>(offset - before.offset), changed);
    case reaction_users:
    case reaction_types:
        return reaction_viewer_set_scroll(&g_app.reaction_viewer, key == reaction_users,
                                          static_cast<float>(offset), changed);
    default: return false;
    }
}
bool write_surface(void*, u64 key, double offset, bool* changed) noexcept {
    const bool written = move_surface(key, offset, changed);
    if (*changed) g_moved_surfaces |= u64{1} << key;
    return written;
}
}

void update_scrollbar_hover(float x, float y) noexcept {
    UiRect viewport{};
    static constexpr Surface order[] = {
        inbox,
        profile_peers, profile_details, command_categories,
        suggestions,   reaction_types,  reaction_users,    thread_browser, pinned_messages, composer, guilds,
        channels,      members,         dm_profile,        messages};
    for (const auto surface : order) {
        UiScrollRange range;
        if (read_surface(nullptr, surface, &range) && ui_rect_contains(range.viewport, x, y)) {
            viewport = range.viewport;
            break;
        }
    }
    if (!ui_rect_equal(viewport, g_app.renderer.scrollbar_viewport)) {
        g_app.renderer.scrollbar_viewport = viewport;
        if (g_app.window) application_request_frame();
    }
}

// The bars' hover and drag follow a mouse; the touch shell's bars only show the position.
void track_scrollbar_pointer(const WindowEvent& input) noexcept {
    if constexpr (kUiTouchShell)
        return;
    UiScrollbarPointerEvent event{};
    switch (input.type) {
    case EventType::pointer_move:
        event = UiScrollbarPointerEvent::move;
        break;
    case EventType::pointer_down:
        if (input.button != static_cast<u8>(PointerButton::left)) return;
        event = UiScrollbarPointerEvent::press;
        break;
    case EventType::pointer_up:
        if (input.button != static_cast<u8>(PointerButton::left)) return;
        event = UiScrollbarPointerEvent::release;
        break;
    case EventType::capture_lost:
    case EventType::cancel_input:
        event = UiScrollbarPointerEvent::release;
        break;
    case EventType::pointer_leave:
        event = UiScrollbarPointerEvent::leave;
        break;
    default: return;
    }
    if (!g_app.renderer_ready) return;
    // Content pixels: the event's point, or (a lost drag has none) the cursor, so the bar falls back to
    // hovering where the pointer is.
    POINT point{};
    if (input.type == EventType::capture_lost || input.type == EventType::cancel_input) {
        if (!application_cursor_content(&point)) point = {-1, -1};
    } else if (input.type != EventType::pointer_leave) {
        point = {static_cast<LONG>(input.pointer.x), static_cast<LONG>(input.pointer.y)};
    }
    const float scale = 96.f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
    const float x = static_cast<float>(point.x) * scale, y = static_cast<float>(point.y) * scale;
    // A move without the primary button needs no capture query: it never counts as captured.
    const bool captured =
        (input.type != EventType::pointer_move || input_held(input)) && application_pointer_captured();
    const auto hot = ui_scrollbar_pointer_update(&g_app.scrollbar_pointer, g_app.renderer.paint_stream.scrollbar_tracks,
                                                 event, x, y, captured);
    if (!ui_scrollbar_hot_equal(hot, g_app.renderer.scrollbar_hot)) {
        g_app.renderer.scrollbar_hot = hot;
        application_request_frame();
    }
}

namespace {
inline bool messages_animating() noexcept {
    if (g_app.scroll_host.immediate) return false;
    for (const auto& entry : g_app.scroll_host.entries)
        if (entry.animation.active && entry.binding.read == read_surface && entry.binding.key == messages)
            return true;
    return false;
}
}

bool handle_scroll_wheel(const WindowEvent& event) noexcept {
    const u64 message_scroll_before = g_app.message_view.timeline.scroll_units;
    const double scale = 96.0 / maximum(g_app.renderer.dpi, 1u);
    const UiPoint point = client_wheel_dip(event);
    const WheelScroll wheel_scroll = application_wheel_scroll();
    // The server list along the top scrolls sideways under the wheel, Shift+wheel and a sideways wheel alike (a
    // notch right moves it as a notch down does).
    const bool band = g_app.guild_rail_scene.active && guild_rail_scene_horizontal(g_app.guild_rail_scene) &&
                      ui_rect_contains(g_app.guild_rail_scene.viewport, point.x, point.y);
    const i32 delta = band && input_horizontal_wheel(event) ? -static_cast<i16>(event.wheel.dx120)
                                                            : static_cast<i16>(event.wheel.dy120);
    const u64 now = application_now_us();
    const auto wheel = [&](u64 surface) noexcept {
        return ui_scroll_host_wheel(&g_app.scroll_host, {nullptr, surface, read_surface, write_surface}, point,
                                    delta, wheel_scroll.lines, wheel_scroll.page, now, scale);
    };
    const auto finish = [&](UiScrollDispatch result, const char* failure, bool messages_changed) noexcept {
        if (result == UiScrollDispatch::failed) log_write(LogLevel::error, "ui", failure);
        if (!finish_immediate_scroll(messages_changed))
            log_write(LogLevel::error, "ui", "immediate_scroll_refresh_failed");
    };
    // The inbox popout floats above every pane. Its body takes the same
    // animated wheel policy as the timeline; the rest of the panel absorbs
    // wheel input so nothing scrolls underneath it.
    if (const auto* popout = g_app.renderer.inbox_scene;
        popout && application_inbox_active() && ui_inbox_scene_contains(*popout, point.x, point.y)) {
        finish(wheel(inbox), "inbox_scroll_dispatch_failed", false);
        return true;
    }
    // The browser owns the entire main-content panel, including headers and
    // an empty list. Covered message/member descendants never receive its wheel.
    if (application_thread_browser_read_blocked() &&
        ui_rect_contains(application_thread_browser_viewport(), point.x, point.y) &&
        !g_app.popup_scene.active && !g_app.reaction_viewer.active &&
        !(g_app.profile && g_app.profile->scene.active)) {
        // A content page's inner list takes the wheel while it can still move that way; then the page does.
        UiScrollRange pane;
        const bool inner = application_content_page_pane_range(&pane) &&
                           ui_rect_contains(pane.viewport, point.x, point.y) &&
                           (delta > 0 ? pane.offset > 0 : pane.offset < pane.maximum);
        finish(wheel(inner ? content_pane : thread_browser), "thread_browser_scroll_dispatch_failed", false);
        return true;
    }
    // The pin panel covers timeline/member descendants. Route its virtual
    // body first, including when it has no scroll extent, so wheel input cannot
    // reach a covered retained child underneath it.
    const auto pins = wheel(pinned_messages);
    if (pins != UiScrollDispatch::unhandled) {
        finish(pins, "pinned_scroll_dispatch_failed", false);
        return true;
    }
    const bool content = !g_app.popup_scene.active && !g_app.reaction_viewer.active &&
                         !(g_app.profile && g_app.profile->scene.active) &&
                         !application_thread_browser_read_blocked();
    // The composer upload strip scrolls horizontally under the vertical wheel.
    if (content && g_app.message_composer_scene.active) {
        const auto strip = message_composer_scene_attachment_view(g_app.message_composer_scene, false);
        if (strip.tiles.count && ui_rect_contains(strip.strip, point.x, point.y)) {
            if (message_composer_scene_attachment_scroll(&g_app.message_composer_scene,
                                                         -static_cast<float>(delta) / 120.0f * 96.f) &&
                !refresh_account_frame())
                log_write(LogLevel::error, "ui", "attachment_strip_scroll_refresh_failed");
            return true;
        }
    }
    static constexpr Surface order[] = {profile_peers,     profile_details, reaction_types,     reaction_users,
                                 command_categories, suggestions,
                                 thread_browser, pinned_messages,    composer,       guilds,             channels, members,
                                 dm_profile,     messages};
    for (const auto surface : order) {
        const auto result = wheel(surface);
        if (result != UiScrollDispatch::unhandled) {
            // A wheel toward older messages asks for them itself: at the start, or in a pane its
            // messages don't fill, the timeline cannot move, so no scroll step reaches that check.
            if (surface == messages && delta > 0 && result == UiScrollDispatch::handled)
                request_older_history_if_near_start();
            finish(result, "virtual_scroll_dispatch_failed",
                   g_app.message_view.timeline.scroll_units != message_scroll_before);
            return true;
        }
    }
    if (g_app.profile && g_app.profile->scene.active) return true;
    if (g_app.reaction_viewer.active) return true;
    if (g_app.popup_scene.active) {
        if (!ui_rect_contains(g_app.popup_scene.rectangle, point.x, point.y)) dismiss_popup();
        return true;
    }
    return false;
}

bool reveal_command_row(float top, float bottom, bool rail) noexcept {
    return ui_scroll_host_reveal(&g_app.scroll_host,
                                 {nullptr, rail ? command_categories : suggestions, read_surface, write_surface},
                                 top, bottom, application_now_us(),
                                 96.0 / maximum(g_app.renderer.dpi, 1u)) != UiScrollDispatch::failed;
}

bool queue_profile_scroll(bool right, i32 delta) noexcept {
    const auto surface = right ? profile_peers : profile_details;
    UiScrollRange range;
    if (!read_surface(nullptr, surface, &range)) return false;
    const UiPoint point{range.viewport.left + 1, range.viewport.top + 1};
    return ui_scroll_host_wheel(&g_app.scroll_host, {nullptr, surface, read_surface, write_surface}, point,
                                delta, 1, false, application_now_us(),
                                96.0 / maximum(g_app.renderer.dpi, 1u)) != UiScrollDispatch::failed;
}

bool animate_guild_rail_scroll_from(float before) noexcept {
    auto& rail = g_app.guild_rail_scene;
    if (!g_app.account_ui || !rail.active || g_app.scroll_host.immediate || rail.scroll_dips == before)
        return true;
    const float after = rail.scroll_dips;
    const auto* view = &g_app.account_ui->navigation_view;
    // Restoring keeps the focused guild id; its row refocuses as it materializes.
    if (!guild_rail_scene_update(&rail, view, rail.viewport, before).ok()) return false;
    const auto result = ui_scroll_host_scroll_to(
        &g_app.scroll_host, {nullptr, guilds, read_surface, write_surface}, after, application_now_us(),
        96.0 / maximum(g_app.renderer.dpi, 1u));
    if (result == UiScrollDispatch::handled) return refresh_retained_projection(false);
    return guild_rail_scene_update(&rail, view, rail.viewport, after).ok() &&
           result != UiScrollDispatch::failed;
}

bool animate_popup_scroll_from(float before) noexcept {
    auto& popup = g_app.popup_scene;
    // Command popups scroll their own child viewports, not the menu panel.
    if (!popup.active || g_app.popup_owner_kind == PopupOwnerKind::commands || g_app.scroll_host.immediate ||
        popup.scroll_offset == before)
        return true;
    const float after = popup.scroll_offset;
    bool changed = false;
    if (!popup_scene_scroll(&popup, before - after, &changed)) return true;
    const auto result = ui_scroll_host_scroll_to(
        &g_app.scroll_host, {nullptr, suggestions, read_surface, write_surface}, after, application_now_us(),
        96.0 / maximum(g_app.renderer.dpi, 1u));
    if (result == UiScrollDispatch::handled) return true;
    return popup_scene_scroll(&popup, after - popup.scroll_offset, &changed) && result != UiScrollDispatch::failed;
}

bool tick_smooth_scrolls(u64 now_us) noexcept {
    const u64 message_scroll_before = g_app.message_view.timeline.scroll_units;
    bool changed = false;
    if (!ui_scroll_host_tick(&g_app.scroll_host, now_us, &changed)) return false;
    if (g_app.reaction_viewer.active) {
        const auto more = reaction_viewer_controller_request_more(&g_app.reaction_viewer_controller);
        if (more.ok() && more.changed) {
            changed = true;
            if (!pump_message_history()) return false;
        }
    }
    if (!changed) return true;
    // Each glide step moves content under a still pointer; the next presented
    // frame resolves the cursor again so a hover affordance cannot keep it.
    application_cursor_invalidate();
    if (application_settings_active())
        return application_settings_synchronize() && application_theme_editor_synchronize() &&
               application_request_frame();
    return refresh_scrolled_surface(g_app.message_view.timeline.scroll_units != message_scroll_before,
                                    messages_animating());
}

#if defined(MAICORD_TOUCH_SHELL)
UiScrollBinding application_touch_scroll_list(float x, float y) noexcept {
    if (application_message_forward_active()) return application_message_forward_scroll_list(x, y);
    // The lists a finger can hold, topmost first (handle_scroll_wheel's order); a content page's inner list (the hub's
    // directory) before the page around it.
    static constexpr Surface order[] = {inbox,          profile_peers,   profile_details, reaction_types,  reaction_users,
                                        suggestions,    content_pane,    thread_browser,  pinned_messages, composer,
                                        guilds,         channels,        members,         dm_profile,      messages};
    UiScrollRange range;
    for (const Surface surface : order)
        if (read_surface(nullptr, surface, &range) && ui_rect_contains(range.viewport, x, y))
            return {nullptr, surface, read_surface, write_surface};
    return {};
}

bool application_touch_scroll_refresh(u64 message_units_before, bool moving, bool settle) noexcept {
    const u64 units = g_app.message_view.timeline.scroll_units;
    if (units < message_units_before && !request_older_history_if_near_start()) return false;
    return refresh_scrolled_surface(units != message_units_before || settle, moving);
}

namespace {
bool older_loading() noexcept {
    const MessageHistoryOlder& older = g_app.message_older;
    return g_app.account_ui && older.channel_id == g_app.account_ui->chat_state.selected_channel_id &&
           (older.state == MessageHistoryOlderState::request_required ||
            older.state == MessageHistoryOlderState::awaiting_page ||
            older.state == MessageHistoryOlderState::waiting_retry);
}
}

bool application_touch_scroll_load_before(UiScrollBinding list) noexcept {
    return list.read == read_surface && list.key == messages && request_older_history_if_near_start() &&
           older_loading();
}

bool application_touch_older_loading() noexcept {
    return older_loading() && g_app.message_view.timeline.scroll_units == 0;
}
#endif
}
