#include "navigation_gaps_ui_probe.hpp"
#include "probe_present.hpp"
#include "../../src/render/d3d11/renderer_interaction_state.hpp"
#include "../support/ui_scene_fixtures.hpp"
#include "maicord/core/log.hpp"

namespace maicord {
namespace {
bool fail(u32 stage) noexcept {
    log_u64(LogLevel::error, "probe", "navigation_gaps_stage", stage);
    return false;
}
bool present(D3D11Renderer& renderer, bool (*sync)() noexcept) noexcept {
    renderer.retained_presentation.valid = false;
    return sync() && probe_present(&renderer, kDefaultTheme);
}
} // namespace

bool navigation_gaps_ui_probe(D3D11Renderer& renderer, NavigationView* view, const ChatStateStore& state,
                              bool (*sync)() noexcept, bool (*capture)(const wchar_t*) noexcept) noexcept {
    if (!view || !sync || !renderer.message_scene)
        return fail(1);
    // Unread bar and jump bar over the live message scene.
    static UiUnreadBannerScene banner;
    banner = {};
    char label[kUiUnreadBannerLabelBytes];
    const u32 label_bytes = ui_unread_banner_format_label(12, false, utf8_literal("3:04 PM"), {label, sizeof(label)});
    const UiUnreadBannerView unread{state.selected_channel_id ? state.selected_channel_id : 1, 1, 12, false, true, true};
    const auto& messages = *renderer.message_scene;
    if (!ui_unread_banner_update(&banner, unread, {label, label_bytes}, messages.viewport,
                                 {&messages.widgets, messages.root}, 1000, false))
        return fail(2);
    renderer.unread_banner_scene = &banner;
    const bool banner_drawn =
        present(renderer, sync) && (d3d11_renderer_surfaces(renderer) & d3d11_surface_unread_banner);
    log_u64(LogLevel::info, "probe", "navigation_unread_banner_visible", banner_drawn);
    if (!banner_drawn || (capture && !capture(L"navigation-unread-banner.bmp")))
        return fail(3);
    renderer.unread_banner_scene = nullptr;
    return present(renderer, sync) || fail(4);
}

} // namespace maicord
