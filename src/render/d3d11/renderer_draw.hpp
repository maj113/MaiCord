#pragma once

#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"

namespace maicord {

bool d3d11_renderer_draw_stream(D3D11Renderer* renderer, const Theme& theme, bool upload_paint,
                                bool upload_media, const RECT* damage,
                                u64 effect_time_ms = ~0ull) noexcept;

// Whether the server banner draws (renderer_layout.cpp): under its list inset on the desktop, above the server header
// on touch (ui_guild_banner_geometry).
inline bool renderer_guild_banner_drawn(const D3D11Renderer& renderer) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (renderer.ui_scene && (renderer.ui_scene->layout_flags & ui_shell_layout_touch)) return true;
#endif
    return renderer.shell_navigation_scene->banner_inset > 0;
}

} // namespace maicord
