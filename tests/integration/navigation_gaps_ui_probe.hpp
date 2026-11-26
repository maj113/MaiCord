#pragma once
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/shell/navigation_view.hpp"

namespace maicord {
// The unread banner over the live message scene draws as its own renderer surface.
// sync re-runs shell layout and content text; capture is optional.
bool navigation_gaps_ui_probe(D3D11Renderer&, NavigationView*, const ChatStateStore&,
                              bool (*sync)() noexcept, bool (*capture)(const wchar_t*) noexcept) noexcept;
} // namespace maicord
