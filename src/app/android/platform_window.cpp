// The Android half of the main window: the activity's window through the window service, with Choreographer's vsync
// as the frame clock (as the compositor's frame callback is on Wayland), and the system's fonts. The window's events go
// through touch.cpp to the portable event chain (shell/window_dispatch.cpp); the activity's lifecycle is entry.cpp.
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "../shell/window.hpp"
#include "android.hpp"
#include "frame_time.hpp"
#include "maicord/app/account/presence_idle.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/gpu/gles/backend.hpp"
#include "maicord/platform/font/default_fonts.hpp"
#include "maicord/platform/window/android.hpp"
#include "maicord/platform/window/wayland.hpp"
#include "maicord/render/d3d11/renderer.hpp"

namespace maicord::app_detail {
namespace {

u32 g_presents;

// Each vsync callback: the frame permit, and the touch shell's motion posed for the frame's time. While it moves, it
// asks for the next frame, whose present asks for the next callback.
void frame_done(u32) noexcept {
    if (g_app.renderer_ready && gpu_surface_valid(&g_app.renderer.graphics.surface))
        gpu_surface_frame_callback(&g_app.renderer.graphics.surface);
    if (application_touch_shell_frame(static_cast<u64>(window_android_frame_ns()) / 1000))
        application_request_frame();
}

// Before each swap: the next vsync callback. A frame without a window to show it is dropped.
bool frame_request() noexcept {
    if (!window_frame_callback_request(g_app.window)) return false;
    ++g_presents;
    return true;
}

}

u32 application_android_presents() noexcept { return g_presents; }

void application_android_frame_pose() noexcept {
    // The present after this frame asks for the next vsync callback, which steps a motion this starts. Outside a
    // callback the last vsync can be long past: the frame poses at now then (frame_time.hpp).
    application_touch_shell_frame(static_cast<u64>(android_pose_ns(window_android_frame_ns(), clock_now())) / 1000);
}

void application_platform_window_prepare() noexcept {
    // Any non-null display: the GPU device is made on Android's default display, with a config for windows.
    gpu_device_set_native_display(&g_presents);
}

bool application_platform_window_create(Window* out, const char** failure) noexcept {
    if (!window_create({utf8_literal("MaiCord"), utf8_literal("io.github.maj113.MaiCord"), 0, 0, true, nullptr},
                       application_android_window_event, out)) {
        *failure = "create_window_failed";
        return false;
    }
    window_set_frame_listener(*out, frame_done);
    gpu_surface_set_frame_request(frame_request);
    // A stopped activity is the user away (the window service's idle watch): the presence idles, and the session's
    // afk lets the user's other devices take Discord's pushes.
    window_wayland_watch_idle(*out, static_cast<u32>(kPresenceIdleTimeoutMs));
    return true;
}

void application_platform_window_show(ShowMode) noexcept { application_window_set_fullscreen(true); }

// Android has no termination signal for the app to answer: the system stops the activity.
Waitable application_platform_quit_signal() noexcept { return nullptr; }

bool application_platform_quit_requested() noexcept { return false; }

// The text system needs the UI family right after the GPU device wait: it resolves before it.
void application_platform_desktop_fonts() noexcept { default_font_family(DefaultFont::ui); }

}
