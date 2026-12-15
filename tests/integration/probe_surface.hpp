#pragma once
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_user.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "../../tools/perf/probe_window.hpp"

namespace maicord {
// The surface a probe's own window needs: its handle, client size (at least one pixel each way) and DPI, the way the
// application's window service reports them (renderer_window_surface).
inline GpuSurfaceDesc probe_window_surface(HWND window) noexcept {
    RECT client{};
    GetClientRect(window, &client);
    const u32 dpi = GetDpiForWindow(window);
    return GpuSurfaceDesc{window, static_cast<u32>(maximum<LONG>(1, client.right - client.left)),
                          static_cast<u32>(maximum<LONG>(1, client.bottom - client.top)), dpi == 0 ? 96 : dpi};
}
// A probe's own window of `width` x `height` client pixels, made but not shown (probe_window::show shows it without
// activating it). Null when its class or the window cannot be made.
inline HWND probe_open_window(const wchar_t* class_name, u32 width, u32 height,
                              WNDPROC procedure = DefWindowProcW) noexcept {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = procedure;
    type.hInstance = instance;
    type.lpszClassName = class_name;
    constexpr DWORD kStyle = WS_EX_NOREDIRECTIONBITMAP | probe_window::kExtendedStyle;
    RECT bounds{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (!RegisterClassW(&type) || !AdjustWindowRectEx(&bounds, WS_OVERLAPPEDWINDOW, FALSE, kStyle))
        return nullptr;
    return CreateWindowExW(kStyle, class_name, class_name, WS_OVERLAPPEDWINDOW, 32, 32, bounds.right - bounds.left,
                           bounds.bottom - bounds.top, nullptr, nullptr, instance, nullptr);
}
} // namespace maicord
