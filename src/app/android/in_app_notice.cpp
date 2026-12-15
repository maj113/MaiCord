#include "in_app_notice.hpp"
#include "../account/account_presentation.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "../shell/window_state.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/desktop/notifications.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/widgets/in_app_notice.hpp"

namespace maicord::app_detail {
namespace {

struct NoticeHost {
    UiWidgetManager widgets;
    UiWidget root;
    UiLayoutNode root_layout;
    UiRect viewport;
    UiInAppNoticeScene scene;
    bool ready, failed, owned;
};
NoticeHost g_host{};

bool bind(UiRect viewport) noexcept {
    if (!g_host.ready) {
        if (g_host.failed) return false;
        UiWidgetReference owner{};
        g_host.ready = ui_widget_manager_initialize_fill_root(
                           &g_host.widgets, {&g_host.root, 1}, {&g_host.root_layout, 1}, utf8_literal("Notice"),
                           ui_layout_node_visible | ui_layout_node_allow_overlap | ui_layout_node_clip_children,
                           &owner) &&
                       ui_in_app_notice_bind_text_owner(&g_host.scene, owner);
        g_host.failed = !g_host.ready;
        if (!g_host.ready) return false;
    }
    if (!ui_rect_equal(viewport, g_host.viewport)) {
        if (!ui_widget_manager_layout_rectangle(&g_host.widgets, viewport).ok()) return false;
        g_host.viewport = viewport;
    }
    return true;
}

// The card where it draws: scaled about its centre and moved by the drag.
UiRect posed() noexcept {
    const auto& s = g_host.scene;
    const UiRect c = s.card;
    const float cx = (c.left + c.right) * .5f, cy = (c.top + c.bottom) * .5f, scale = s.scale > 0 ? s.scale : 1;
    return {cx + (c.left - cx) * scale, cy + (c.top - cy) * scale + s.shift, cx + (c.right - cx) * scale,
            cy + (c.bottom - cy) * scale + s.shift};
}

}

void application_in_app_notice_show(const DesktopNotificationPayload& payload, u64 author_id) noexcept {
    UiInAppNoticeEntry e{};
    e.profile_id = payload.target.profile_id;
    e.channel_id = payload.target.channel_id;
    e.message_id = payload.target.message_id;
    e.author_id = author_id;
    e.author_bytes = static_cast<u8>(utf8_copy_truncated(e.author, payload.title));
    e.location_bytes = static_cast<u8>(utf8_copy_truncated(e.location, payload.conversation));
    e.preview_bytes = static_cast<u16>(utf8_copy_truncated(e.preview, payload.body));
    if (ui_in_app_notice_push(&g_host.scene, e)) application_request_frame();
}

void application_in_app_notice_synchronize(u64 now_ms) noexcept {
    auto& s = g_host.scene;
    if (s.phase == UiInAppNoticePhase::idle && !ui_rect_has_area(s.card)) return;
    // Its chat open in front: the card of that conversation goes, as Discord's does.
    if (g_app.account_ui && application_window_focused())
        ui_in_app_notice_drop_channel(&s, g_app.account_ui->chat_state.selected_channel_id);
    const UiRect viewport = g_app.renderer_ready ? application_viewport_dips() : UiRect{};
    if (ui_rect_has_area(viewport) && !bind(viewport)) {
        ui_in_app_notice_clear(&s);
        return;
    }
    const UiRect before = posed();
    const UiInAppNoticeEnvironment environment{
        &application_theme(), g_app.account_ui ? &g_app.account_ui->text_measure_cache : nullptr, viewport,
        application_touch_shell_safe_area(), application_window_shown() && !application_reduced_motion()};
    const u32 revision = s.revision;
    const bool changed = ui_in_app_notice_update(&s, now_ms, environment);
    g_app.renderer.in_app_notice_scene = &s;
    if (!changed) return;
    renderer_set_in_app_notice_bar(&g_app.renderer, s.bar);
    renderer_damage_in_app_notice(&g_app.renderer, before);
    renderer_damage_in_app_notice(&g_app.renderer, posed());
    if (s.revision != revision) application_repaint();
    else application_request_frame();
}

u64 application_in_app_notice_next_wake() noexcept {
    return ui_in_app_notice_next_wake(g_host.scene, clock_monotonic_milliseconds());
}

bool application_in_app_notice_gesture(const UiGestureEvent& gesture, float start_x, float start_y,
                                       u64 now_us) noexcept {
    auto& s = g_host.scene;
    const u64 now_ms = now_us / 1000;
    if (!g_host.owned) {
        const bool first = gesture.kind == UiGestureKind::press || gesture.kind == UiGestureKind::tap ||
                           gesture.kind == UiGestureKind::pan_start || gesture.kind == UiGestureKind::long_press;
        if (!first || !ui_in_app_notice_hit(s, start_x, start_y)) return false;
        g_host.owned = true;
    }
    switch (gesture.kind) {
    case UiGestureKind::press:
        ui_in_app_notice_press(&s, true);
        break;
    case UiGestureKind::tap: {
        g_host.owned = false;
        UiInAppNoticeEntry entry{};
        if (ui_in_app_notice_take(&s, &entry) && entry.profile_id == g_app.account.status.profile_id &&
            !application_navigate_known_message(entry.channel_id, entry.message_id))
            log_write(LogLevel::warning, "notifications", "in_app_navigation_failed");
        break;
    }
    case UiGestureKind::pan_start:
    case UiGestureKind::pan:
        if (gesture.axis == UiGestureAxis::vertical) ui_in_app_notice_drag(&s, gesture.dy, now_ms);
        break;
    case UiGestureKind::pan_end:
        g_host.owned = false;
        ui_in_app_notice_release(&s, gesture.vy, now_ms);
        ui_in_app_notice_press(&s, false);
        break;
    case UiGestureKind::release:
    case UiGestureKind::cancel:
    case UiGestureKind::pinch_end:
        g_host.owned = false;
        ui_in_app_notice_release(&s, 0, now_ms);
        ui_in_app_notice_press(&s, false);
        break;
    default: break;
    }
    application_request_frame();
    return true;
}

}
