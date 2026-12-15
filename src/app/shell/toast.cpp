#include "toast.hpp"
#include "../account/account_presentation.hpp"
#include "window_state.hpp"
#include "maicord/core/time.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "../account/account_ui_runtime.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#if defined(__ANDROID__)
#include "touch_shell.hpp"
#endif

namespace maicord::app_detail {
namespace {
struct ToastHost {
    UiWidgetManager widgets;
    UiWidget root;
    UiLayoutNode root_layout;
    UiRect viewport;
    bool ready, failed;
};
ToastHost g_host{};

bool animate() noexcept {
    return !g_app.renderer.live_resize && g_app.window && application_window_shown();
}
bool bind(UiRect viewport) noexcept {
    if (!g_host.ready) {
        if (g_host.failed) return false;
        UiWidgetReference owner{};
        g_host.ready =
            ui_widget_manager_initialize_fill_root(
                &g_host.widgets, {&g_host.root, 1}, {&g_host.root_layout, 1}, utf8_literal("Toast"),
                ui_layout_node_visible | ui_layout_node_allow_overlap | ui_layout_node_clip_children,
                &owner) &&
            ui_toast_bind_text_owner(&g_app.toasts, owner);
        g_host.failed = !g_host.ready;
        if (!g_host.ready) return false;
    }
    if (!ui_rect_equal(viewport, g_host.viewport)) {
        if (!ui_widget_manager_layout_rectangle(&g_host.widgets, viewport).ok()) return false;
        g_host.viewport = viewport;
    }
    return true;
}
}

void application_toast_synchronize(u64 now_ms) noexcept {
    auto& toasts = g_app.toasts;
    if (!toasts.count && !ui_rect_has_area(toasts.rectangle)) return;
    const UiRect viewport = g_app.renderer_ready ? application_viewport_dips() : UiRect{};
    // A minimized window keeps the queue's time; nothing is placed until it returns.
    if (ui_rect_has_area(viewport) && !bind(viewport)) {
        ui_toast_clear(&toasts);
        return;
    }
    const u32 revision = toasts.revision;
    UiToastEnvironment environment{&application_theme(),
                                   g_app.account_ui ? &g_app.account_ui->text_measure_cache : nullptr,
                                   viewport, animate(), application_reduced_motion()};
#if defined(__ANDROID__)
    environment.touch = true;
    environment.safe = application_touch_shell_safe_area();
    const auto& composer = g_app.message_composer_scene;
    const auto* surface = application_touch_shell_page() == UiTouchPage::chat
                              ? ui_widget_manager_layout_node(composer.widgets, composer.surface)
                              : nullptr;
    environment.floor =
        surface && surface->visible && ui_rect_has_area(surface->rectangle) ? surface->rectangle.top : 0;
#endif
    const bool changed = ui_toast_update(&toasts, now_ms, environment);
    g_app.renderer.toast_scene = &toasts;
    renderer_set_toast_opacity(&g_app.renderer, toasts.progress);
    if (toasts.revision != revision) application_repaint();
    else if (changed) application_request_frame();
}

u64 application_toast_next_wake() noexcept {
    const auto& toasts = g_app.toasts;
    if (!toasts.count && !ui_rect_has_area(toasts.rectangle)) return 0;
    return ui_toast_next_wake(toasts, clock_monotonic_milliseconds(), animate());
}

}
