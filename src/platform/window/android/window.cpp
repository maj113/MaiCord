// The window service on Android: the one window is the activity's, which the system sizes and shows. What the
// desktop backends do to their windows (titles, icons, sizes, placement, the frame) has nothing to act on here.
#include "backend.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/window/dropped_files.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/window/global_keys.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord::android_window {

State g;

namespace {

struct WindowObjectStorage {
    u8 unused;
};
WindowObjectStorage g_object;

// One dp is one DIP: the layout and the hit test convert with the same dpi, so a DIP rectangle laid out in pixels comes
// back as the same DIPs.
static_assert(android_dpi(160) == 96 && android_dpi(420) == 252 && android_dpi(440) == 264 &&
              android_dpi(450) == 270 && android_dpi(480) == 288 && android_dpi(560) == 336 &&
              android_dpi(640) == 384);
static_assert(android_dpi(420) * 120 % 96 == 0 && android_dpi(420) * 120 / 96 == 315);

WindowEvent state_event(u32 changed) noexcept {
    WindowEvent event{};
    event.type = EventType::state_changed;
    event.time_ms = now_ms32();
    event.window_state.changed = changed;
    // A new size is part of the state too, as the desktop backends report it: the shell reads the size then.
    event.window_state.state = window_state(nullptr) | (changed & state_geometry);
    return event;
}

// Queues an event for the next pump and wakes the loop; before the window exists there is no one to tell.
void post_event(const WindowEvent& event) noexcept {
    if (!g.created) return;
    ring_add(event.type, event.time_ms) = event;
    loop_wake();
}

// PlatformSettings::system_idle_ms, as extras_system_idle_ms gives it on Wayland: unknown without a watch, 0 while the
// activity is visible, the watch's timeout plus the time since the stop while it is stopped.
u32 idle_ms() noexcept {
    if (!g.idle_timeout_ms) return kSystemIdleUnknown;
    if (g.visible) return 0;
    const u64 total = g.idle_timeout_ms + (clock_monotonic_milliseconds() - g.hidden_ms);
    return total >= kSystemIdleUnknown ? kSystemIdleUnknown - 1 : static_cast<u32>(total);
}

// A window flag the client wants (FLAG_KEEP_SCREEN_ON, FLAG_SECURE): set on the activity's window now and on the
// window of each later activity.
void set_window_flag(u32 flag, bool on) noexcept {
    g.window_flags = on ? g.window_flags | flag : g.window_flags & ~flag;
    if (g.activity) ANativeActivity_setWindowFlags(g.activity, on ? flag : 0, on ? 0 : flag);
}

// The activity, its window or the focus went (a callback outside the loop's turn): a capture ends with it, so the next
// activity starts without one.
void drop_capture() noexcept {
    if (!g.captured) return;
    window_release_capture(nullptr);
    loop_wake();
}

} // namespace

void read_configuration(AAssetManager* assets) noexcept {
    AConfiguration_fromAssetManager(g.configuration, assets);
    const u32 dpi = android_dpi(AConfiguration_getDensity(g.configuration));
    g.metrics.dpi = dpi;
    g.metrics.scale_120 = (dpi * 120 + 48) / 96;
    g.dark = AConfiguration_getUiModeNight(g.configuration) == kConfigurationUiModeNightYes;
}

} // namespace maicord::android_window

namespace maicord {

using namespace android_window;

namespace {

// The first start of the backend, with or without an activity: the configuration and the size the window will have.
void start_backend(u32 width_px, u32 height_px) noexcept {
    if (!g.configuration) {
        g.configuration = AConfiguration_new();
        wayland::post_queue_init(&g.post);
        __atomic_store_n(&g.post_ready, 1u, __ATOMIC_RELEASE);
    }
    read_configuration(g.assets);
    g.metrics.width_px = width_px;
    g.metrics.height_px = height_px;
}

} // namespace

void window_android_start(ANativeActivity* activity, u32 width_px, u32 height_px) noexcept {
    g.activity = activity;
    if (!activity) {
        drop_capture();
        return;
    }
    g.assets = activity->assetManager;
    // A new activity for the running client: what changed while it had none comes as events, and its window gets
    // the client's flags.
    if (g.created) {
        window_android_configuration_changed();
        if (g.window_flags) ANativeActivity_setWindowFlags(activity, g.window_flags, 0);
        return;
    }
    start_backend(width_px, height_px);
}

void window_android_start_without_activity(AAssetManager* assets, u32 width_px, u32 height_px) noexcept {
    g.assets = assets;
    start_backend(width_px, height_px);
}

void window_android_set_native_window(ANativeWindow* window) noexcept {
    if (window != g.native) frame_window_changed();
    g.native = window;
    if (!window) {
        drop_capture();
        return;
    }
    const u32 width = static_cast<u32>(ANativeWindow_getWidth(window));
    const u32 height = static_cast<u32>(ANativeWindow_getHeight(window));
    if (width == g.metrics.width_px && height == g.metrics.height_px) return;
    g.metrics.width_px = width;
    g.metrics.height_px = height;
    post_event(state_event(state_geometry));
}

// A stop or start also changes the user's idle state (window_wayland_idle_changes).
void window_android_set_visible(bool visible) noexcept {
    if (visible == g.visible) return;
    if (!visible) drop_capture();
    g.visible = visible;
    g.hidden_ms = visible ? 0 : clock_monotonic_milliseconds();
    ++g.idle_changes;
    post_event(state_event(state_visible | state_minimized));
}

void window_android_set_focus(bool focused) noexcept {
    if (focused == g.focused) return;
    g.focused = focused;
    if (!focused) drop_capture();
    WindowEvent event{};
    event.type = EventType::activation_changed;
    event.time_ms = now_ms32();
    event.focus.gained = focused;
    post_event(event);
    // The focus goes to the sink at once: right after this callback the system asks the focused view for its input
    // connection, and the text field must hold the window's text input by then (after a hot start the queued event
    // came seconds later, and the keyboard had no connection until it did).
    event.type = EventType::focus_changed;
    if (g.created) {
        dispatch(event);
        loop_wake();
    }
}

// A new density (Display size) changes the activity's override configuration, for which its resources get a new
// ResourcesImpl with a new AssetManager (ResourcesManager.updateResourcesForActivity): the AssetManager NativeActivity
// was made with keeps the configuration of the activity's start, so the resources' own is read.
void window_android_configuration_changed() noexcept {
    const u32 dpi = g.metrics.dpi;
    const bool dark = g.dark;
    {
        JniScope jni;
        const jobject resources = jni.call<jobject>(jni_activity(), "android/content/Context", "getResources",
                                                    "()Landroid/content/res/Resources;");
        const jobject assets = jni.call<jobject>(resources, "android/content/res/Resources", "getAssets",
                                                 "()Landroid/content/res/AssetManager;");
        read_configuration(assets ? AAssetManager_fromJava(jni.env, assets) : g.assets);
    }
    if (g.metrics.dpi != dpi) {
        LogEvent("density").field("dpi", u64{g.metrics.dpi}).write(LogLevel::info, "window");
        WindowEvent event{};
        event.type = EventType::scale_changed;
        event.time_ms = now_ms32();
        event.resize = {g.metrics.width_px, g.metrics.height_px, g.metrics.scale_120};
        post_event(event);
    }
    if (g.dark != dark) {
        WindowEvent event{};
        event.type = EventType::settings_changed;
        event.time_ms = now_ms32();
        event.settings.areas = settings_scheme;
        post_event(event);
    }
}

void window_android_set_animations(bool on) noexcept {
    if (g.animations_off == !on) return;
    g.animations_off = !on;
    LogEvent("device_animations").field("on", u64{on}).write(LogLevel::info, "window");
    WindowEvent event{};
    event.type = EventType::settings_changed;
    event.time_ms = now_ms32();
    event.settings.areas = settings_motion;
    post_event(event);
}

void window_android_set_explore_listener(ExploreListener listener) noexcept { g.explore = listener; }

bool window_native_caption_buttons() noexcept { return false; }

bool window_create(const WindowCreateInfo&, WindowSink sink, Window* out) noexcept {
    if (g.created || !g.configuration) return false;
    g.sink = sink;
    g.created = true;
    *out = reinterpret_cast<Window>(&g_object);
    return true;
}

void window_destroy(Window) noexcept {
    g.created = false;
    g.sink = nullptr;
}

// What the GPU surface is made on: the activity's window, or null while it has none.
NativeWindow window_surface_native(Window) noexcept { return g.native; }

// The activity is shown and hidden by the system (onStart, onStop), not by the app.
void window_show(Window, ShowMode) noexcept {}
void window_set_title(Window, Utf8View) noexcept {}
void window_set_icon(Window, const IconImage*, u32) noexcept {}
void window_minimize(Window) noexcept {}
void window_toggle_maximize(Window) noexcept {}
void window_show_system_menu(Window, float, float) noexcept {}
void window_request_attention(Window, Attention) noexcept {}
void window_set_drop_target(Window, bool) noexcept {}
void window_invalidate(Window) noexcept {}
void window_set_min_size(Window, u32, u32) noexcept {}
void window_set_cursor(Window, UiCursor) noexcept {}
void window_request_cursor_refresh(Window) noexcept {}

// The window gets every sample of a touch from its down to its up, and the mouse's while a button is held, so the
// capture is never refused: it holds from the press that takes it to its release, which reports it lost to the sink
// at once, as the desktop backends do (Wayland's implicit grab, pointer.cpp).
void window_capture_pointer(Window) noexcept { g.captured = true; }

void window_release_capture(Window) noexcept {
    if (!g.captured) return;
    g.captured = false;
    WindowEvent event{};
    event.type = EventType::capture_lost;
    event.time_ms = now_ms32();
    dispatch(event);
}

// The activity's own close (finishing it) is the system's: a close request is answered like the desktop's.
void window_request_close(Window) noexcept {
    WindowEvent event{};
    event.type = EventType::close_requested;
    event.time_ms = now_ms32();
    post_event(event);
}

// The activity fills the screen: full screen is the only state, and the shell's caption bar stays hidden.
bool window_set_fullscreen(Window, bool fullscreen) noexcept { return fullscreen; }

// Streamer Mode hides the window from screenshots, recordings and casts: FLAG_SECURE.
bool window_set_capture_excluded(Window, bool excluded) noexcept {
    set_window_flag(kWindowFlagSecure, excluded);
    return true;
}

u32 window_state(Window) noexcept {
    return (g.visible ? static_cast<u32>(state_visible) : static_cast<u32>(state_minimized)) | state_fullscreen;
}

u32 window_resize_border(Window, u32) noexcept { return 0; }

bool window_frame_inset(Window, u32* pixels) noexcept {
    *pixels = 0;
    return true;
}

bool window_placement(Window, WindowPlacement*) noexcept { return false; }

// A touch screen has no pointer between contacts.
bool window_pointer_position(Window, float*, float*) noexcept { return false; }

bool window_pointer_captured(Window) noexcept { return g.captured; }

bool window_focus(Window) noexcept { return g.focused; }

u8 window_modifiers() noexcept { return g.modifiers; }

bool window_key_down(Key key_code) noexcept {
    return ((key_code == key::shift || key_code == key::left_shift) && (g.modifiers & mod_shift)) ||
           ((key_code == key::ctrl || key_code == key::left_ctrl) && (g.modifiers & mod_ctrl)) ||
           ((key_code == key::alt || key_code == key::left_alt) && (g.modifiers & mod_alt));
}

bool window_toggle_state(Key key_code) noexcept {
    return (key_code == key::caps_lock && (g.modifiers & mod_caps)) ||
           (key_code == key::num_lock && (g.modifiers & mod_num));
}

bool window_layout_types_text(Key key_code, u8 modifiers) noexcept {
    return (modifiers & (mod_ctrl | mod_alt | mod_super)) == 0 &&
           ((key_code >= 'A' && key_code <= 'Z') || (key_code >= '0' && key_code <= '9') || key_code == key::space);
}

bool global_key_down(Key key_code) noexcept { return window_key_down(key_code); }

WindowMetrics window_metrics(Window) noexcept { return g.metrics; }

u32 window_display_count() noexcept { return 1; }

// Nothing is dropped on the activity's window yet (drag and drop between apps comes with the adapter): no drop_files
// event carries a list, so none is ever read or released.
u32 dropped_files_path(const DroppedFiles*, u32, const Slice<wchar_t>&) noexcept { return 0; }

void dropped_files_release(DroppedFiles*) noexcept {}

bool window_inject(Window, const WindowEvent& event, WindowEventResult* result) noexcept {
    if (result) *result = {};
    if (!g.sink) return false;
    WindowEvent synthetic = event;
    synthetic.flags |= ev_synthetic;
    WindowEventResult local{};
    g.sink(synthetic, result ? result : &local);
    return true;
}

// Before a window exists the log is all there is (logcat).
void window_fatal_message(Utf8View, Utf8View text) noexcept {
    char line[256];
    const u32 bytes = text.bytes < sizeof(line) - 1 ? text.bytes : static_cast<u32>(sizeof(line) - 1);
    copy_bytes(line, text.data, bytes);
    line[bytes] = 0;
    log_write(LogLevel::error, "window", line);
}

// Android's ViewConfiguration values (double tap 300 ms within 100 dp), the caret's 500 ms blink and the device's
// animations (window_android_set_animations).
PlatformSettings platform_settings_read() noexcept {
    PlatformSettings settings{};
    settings.double_click_ms = 300;
    settings.double_click_dx_px = settings.double_click_dy_px = 100 * g.metrics.dpi / 96;
    settings.caret_blink_ms = 500;
    settings.wheel_lines = 3;
    settings.client_area_animation = !g.animations_off;
    settings.dark_scheme = g.dark;
    settings.system_idle_ms = idle_ms();
    return settings;
}

// The text store's input method is the adapter's input connection (src/app/android/adapter.cpp), which asks for the
// soft keyboard itself: these only let the store hold the window's text input.
bool window_wayland_text_input_available(Window window) noexcept { return window && g.activity; }

bool window_wayland_text_input_enable(Window window, const TextInputRequest&) noexcept {
    return window_wayland_text_input_available(window);
}

void window_wayland_text_input_disable(Window) noexcept {}

// A call or a video keeps the screen on: FLAG_KEEP_SCREEN_ON.
bool window_wayland_set_idle_inhibit(Window, bool inhibit) noexcept {
    set_window_flag(kWindowFlagKeepScreenOn, inhibit);
    return true;
}

// The user's idle time as Wayland's idle notification gives it (maicord/platform/window/wayland.hpp): the user has left
// MaiCord once its activity stops, so a stopped activity is idle for at least the timeout from its stop and a visible
// one is active.
bool window_wayland_watch_idle(Window, u32 timeout_ms) noexcept {
    g.idle_timeout_ms = timeout_ms;
    ++g.idle_changes;
    return true;
}

u32 window_wayland_idle_changes() noexcept { return g.idle_changes; }

// The desktop's integration protocols with no Android counterpart: the bell, activation tokens and global shortcuts
// answer that they are unavailable.
bool window_wayland_system_bell() noexcept { return false; }

bool window_wayland_activate(const char*) noexcept { return false; }

bool window_wayland_global_shortcut(Key, u8, const char*) noexcept { return false; }

void window_wayland_global_shortcut_clear() noexcept {}

} // namespace maicord
