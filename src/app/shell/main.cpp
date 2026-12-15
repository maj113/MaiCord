#include "../account/application_account_reconnect.hpp"
#include "../account/activity.hpp"
#include "maicord/text/layout/visibility.hpp"
#include "../chat/messages/feedback.hpp"
#include "../media/downloads.hpp"
#include "../chat/search/content.hpp"
#include "../chat/inbox.hpp"
#include "../chat/for_later.hpp"
#include "maicord/app/account/account_host.hpp"
#include "maicord/app/media/animation_visual_runtime.hpp"
#include "maicord/app/chat/messages/view_runtime.hpp"
#include "maicord/app/shell/background_frame_policy.hpp"
#include "maicord/app/gateway/wake_coalescing.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/os_text.hpp"
#include "maicord/core/time.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "maicord/ui/text/secure_text_store.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/platform/window/pump.hpp"
#include "../account/account_ui_runtime.hpp"

#include "state.hpp"
#include "../guild/channel_overview.hpp"
#include "../guild/settings/settings.hpp"
#include "../update/updates.hpp"
#include "maicord/core/deadline.hpp"
#include "../plugins/catalog_service.hpp"
#include "../account/friends.hpp"
#include "../chat/composer/text_form.hpp"
#include "../chat/threads/forum_form.hpp"
#include "../chat/composer/text_input.hpp"
#include "../chat/composer/attachments.hpp"
#include "../chat/threads/forum_attachments.hpp"
#include "../chat/threads/forum_preview.hpp"
#include "../chat/composer/preview.hpp"
#include "../account/application_account_module.hpp"
#include "../account/application_account_logout.hpp"
#include "../account/application_account_switch.hpp"
#include "../account/account_presentation.hpp"
#include "../account/account_pump.hpp"
#include "content_input.hpp"
#include "frame_presentation.hpp"
#include "../chat/composer/composer.hpp"
#include "../account/login/auth.hpp"
#include "../account/login/captcha_auth.hpp"
#include "../account/login/input.hpp"
#include "../account/login/ui.hpp"
#include "scheduler.hpp"
#include "shortcuts.hpp"
#include "../voice/call.hpp"
#include "shutdown_metrics.hpp"
#include "../settings/settings.hpp"
#include "../settings/custom_theme.hpp"
#include "../settings/streamer_mode.hpp"
#include "../settings/account_settings.hpp"
#include "../plugins/pipeline_host.hpp"
#include "../packages/packages.hpp"
#include "scrolling.hpp"
#include "../chat/read_state.hpp"
#if defined(__ANDROID__)
#include "../android/android.hpp"
#endif
#include "ui_runtime.hpp"
#include "window.hpp"
#include "run.hpp"
#include "window_state.hpp"
#include "../notifications/notifications.hpp"
#include "../media/video.hpp"
#include "tooltip.hpp"
#include "notice.hpp"
#include "toast.hpp"
#include "../account/dm_profile.hpp"
#include "../notifications/taskbar_attention.hpp"
#include "../chat/composer/spellcheck.hpp"
#include "../notifications/desktop.hpp"
#include "../notifications/controls.hpp"
#include "../account/custom_status.hpp"
#include "../chat/search/search.hpp"
#include "../chat/polls/poll.hpp"
#include "../media/picker.hpp"
#include "background.hpp"
#include "load_trace.hpp"
#include "perf_mark.hpp"
#include "memory_summary.hpp"
#include "startup_record.hpp"
#include "../voice/voice.hpp"
#include "../voice/application_voice_message.hpp"
#if defined(MAICORD_TEST_HOOKS) && defined(_WIN32)
#include "maicord/platform/net/test_server.hpp"
#endif

#if defined(MAICORD_PERF_PROBE)
#include "../../../tools/perf/perf_probe.hpp"
#define MAICORD_ISOLATED_MAIN 1
#endif

namespace maicord {
namespace {

using namespace app_detail;

void drain_deferred_text_services() noexcept {
    static bool failed = false;
    const bool next_failed = !secure_text_store_process_deferred();
    if (next_failed && !failed) log_write(LogLevel::warning, "ui", "deferred_text_store_update_failed");
    failed = next_failed;
}

// Whether the waitable at `index` of the wait set is the one that ended the wait.
inline bool wait_ready(const WindowWaitResult& waited, u32 index) noexcept {
    return ((waited.ready_mask >> index) & 1) != 0;
}

// Before each event: the theme's consumers follow a theme change before any input meets them.
bool pump_before_event(void*) noexcept {
    if (application_synchronize_theme_consumers()) return true;
    log_write(LogLevel::error, "theme", "theme_layout_refresh_failed");
    return false;
}

bool pump_key_prefilter(void*, const WindowEvent& event) noexcept {
    if (application_account_logout_blocked()) return application_text_form_filter(event);
    return (g_app.text_form && application_forum_form_active() && application_text_form_filter(event)) ||
           application_forum_form_filter(event) || application_composer_text_input_filter(event) ||
           application_text_form_filter(event) ||
           (!g_app.text_form && g_app.login.visible &&
            secure_text_store_filter_key(&g_app.login.text_store, event));
}

// After each event, IME-consumed input included.
void pump_after_event(void*) noexcept {
    drain_deferred_text_services();
    application_downloads_pump();
}

// The loop's per-turn work that is not on the usual path, kept out of line: link-time inlining would otherwise
// fold the catalog service (its dev-folder scan, consent and sideload) and the renderer's cache trims into the
// loop's own frame and code. The catalog wrappers compile for size, as the catalog service's sources do: inlined
// here, its code would otherwise take this unit's -O3.
__declspec(noinline) __attribute__((minsize)) void poll_catalog() noexcept { application_catalog_poll(); }
__declspec(noinline) __attribute__((minsize)) u32 catalog_wait_timeout(u64 now_ms) noexcept {
    return application_catalog_wait_timeout(now_ms);
}
// Media atlas recency clock and idle trims (one wake per upload burst).
__declspec(noinline) void maintain_renderer_caches(u64 now_ms) noexcept {
    // A hidden window (minimized, in the notification area, a stopped activity) shows nothing: after a while its
    // animation frames go (on Android its previews too; renderer_set_shown), and with them the decoders of looping
    // videos (a DXVA decoder of a 496 x 288 GIF holds about 4 MB of private and 4 MB of GPU memory; c2.qti.avc.decoder
    // four 3 MiB input buffers).
    renderer_set_shown(&g_app.renderer, application_window_shown(), now_ms);
    const bool released = g_app.renderer.hidden_media_released;
    renderer_media_maintain(&g_app.renderer, now_ms);
    if (!released && g_app.renderer.hidden_media_released && g_app.account.instance)
        account_module_media_release_videos(g_app.account.instance);
    if (renderer_glyph_atlas_take_stale(&g_app.renderer)) {
        // An idle trim moved glyph rows: retained quads must be built again.
        refresh_account_text(true);
        application_repaint();
    }
}

// Once, at startup: compiled for size with the setup it inlines.
__attribute__((minsize)) bool initialize_ui_runtime() noexcept {
    u64 stage = 1;
    if (!animation_visual_runtime_initialize(&g_app.animations)) goto failed;
    application_preferences_apply();
    MAICORD_PERF_MARK("ui_animations");
    ++stage;
    if (!message_composer_initialize_owned(&g_app.message_composer)) goto failed;
    MAICORD_PERF_MARK("ui_composer");
    ++stage;
    if (!ui_scene_initialize_bootstrap(&g_app.shell_scene)) goto failed;
    MAICORD_PERF_MARK("ui_bootstrap_scene");
    ++stage;
    if (!application_initialize_shell_scenes(g_app)) goto failed;
    MAICORD_PERF_MARK("ui_shell_scenes");
    ++stage;
    if (!application_initialize_message_scene(g_app)) goto failed;
    MAICORD_PERF_MARK("ui_message_scene");
    ++stage;
    if (!message_composer_scene_initialize_owned(&g_app.message_composer_scene)) goto failed;
    MAICORD_PERF_MARK("ui_composer_scene");
    ++stage;
    if (!synchronize_shell_layout()) goto failed;
    MAICORD_PERF_MARK("ui_shell_layout");
    ++stage;
    if (!application_initialize_login_ui()) goto failed;
    MAICORD_PERF_MARK("ui_login");
    ++stage;
    // A prestarted saved account attaches next and replaces the sign-in form
    // with the restoring view; skip shaping the form it would discard.
    if (!application_account_prestart_pending() && !application_synchronize_login_view()) goto failed;
    return true;

failed:
    log_u64(LogLevel::error, "ui", "ui_runtime_initialization_failed", stage);
    return false;
}

// Once per process, before the notification owner's lifetime starts. Returns the exit code of a refused start,
// else 0. Like the two functions after it, compiled for size with the setup it inlines: the loop between them is
// the only part of the run that repeats.
__attribute__((minsize)) int start_process() noexcept {
    g_app.clock = clock_initialize();
    g_app.process_start = clock_now();
    MAICORD_PERF_MARK("application_run");
    // GPU driver initialization is the longest startup step; overlap it with
    // the window and model setup below. A window system whose GPU device needs its connection (Wayland) is
    // connected first. Android starts it earlier, first in the activity's entry (android/entry.cpp).
#if !defined(__ANDROID__)
    application_platform_window_prepare();
    renderer_prestart();
#endif
    MAICORD_PERF_MARK("renderer_prestart");
    // No theme is published yet, so the panes start at the default theme's widths. The publication of another
    // theme moves them to its widths (theme_publication.cpp).
    g_app.channel_pane_width = kUiThemeMetricsDefault.shell_sidebar_width;
    g_app.member_pane_width = kUiThemeMetricsDefault.shell_member_width;
    log_open();
    application_log_start_record();
#if defined(MAICORD_TEST_HOOKS) && defined(_WIN32)
    // A client pointed at the fake Discord (platform/net/test_server.hpp) that is not fully pointed would reach the real
    // one: it does not start.
    if (const char* refusal = test_hooks_startup_refusal()) {
        log_write(LogLevel::error, "test_hooks", refusal);
        renderer_prestart_cancel();
        log_close();
        return 3;
    }
#endif
    MAICORD_PERF_MARK("log_open");
    application_preferences_initialize();
    MAICORD_PERF_MARK("preferences");
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    if (!application_notifications_initialize(&g_app))
        log_write(LogLevel::warning, "notifications", "early_activation_unavailable");
#endif
    return 0;
}

// Once per process: the account prestart, the window, the renderer and the UI, up to the loop. Returns the exit code
// of a failed start, having stopped the workers it started and closed the log, else 0: the process ends then, and its
// memory and window go with it.
__attribute__((minsize)) int start_interface() noexcept {
    log_write(LogLevel::info, "startup", "process_entry");
    // Connect first: the saved account's DNS/TCP/TLS/Gateway handshake runs on
    // its workers while the window, D3D11 device and UI are created below.
    application_account_prestart();
    MAICORD_PERF_MARK("account_prestart");
    const MessageViewRuntimeResult message_view_initialized = message_view_runtime_initialize(
        &g_app.message_view, ui_extent_units(kUiBootstrapMessageRowHeight), 1, true);
    if (!message_view_initialized.ok()) {
        log_u64(LogLevel::error, "model", "message_view_runtime_initialization_failed",
                static_cast<u64>(message_view_initialized.error));
        renderer_prestart_cancel();
        window_fatal_message(utf8_literal("MaiCord"), utf8_literal("MaiCord could not initialize message state."));
        application_account_prestart_cancel();
        log_close();
        return 2;
    }
    MAICORD_PERF_MARK("message_view");
    if (!application_create_main_window()) {
        renderer_prestart_cancel();
        window_fatal_message(utf8_literal("MaiCord"), utf8_literal("MaiCord could not create its main window."));
        application_account_prestart_cancel();
        log_close();
        return 2;
    }
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    application_notifications_attach_window(&g_app);
    application_desktop_window_created();
#endif
    application_trace_load_stage("window_created");
    application_log_start_display(g_app.window);
    MAICORD_PERF_MARK("window_created");
    // Text services attach to the window, not the renderer: activate them while
    // the prestart worker is still creating the GPU device (the main thread
    // would otherwise wait idle). A failure is retried, and reported, by
    // initialize_ui_runtime.
    application_initialize_login_ui();
    MAICORD_PERF_MARK("login_text_services");
    // The saved theme loads on this thread during the same wait, with no worker; the loop applies it.
    if (!application_custom_theme_initialize())
        log_write(LogLevel::warning, "theme", "saved_theme_load_unavailable");

    // Rendered content hides default-ignorable code points, as a browser does.
    text_set_browser_invisibles(true);
    if (!renderer_initialize(&g_app.renderer, renderer_window_surface(g_app.window))) {
        renderer_prestart_cancel();
        window_fatal_message(MAICORD_OS_TEXT("Direct3D 11 unavailable", "OpenGL ES 3.1 unavailable"),
                             MAICORD_OS_TEXT3("MaiCord requires a Direct3D 11 GPU with Tiled Resources Tier 1 or "
                                              "higher and a WDDM 2.0 or newer graphics driver. Updating the graphics "
                                              "driver may fix this.",
                                              "MaiCord requires OpenGL ES 3.1 on EGL 1.5 with image copy. Updating "
                                              "Mesa or the graphics driver may fix this.",
                                              "MaiCord requires OpenGL ES 3.1 with image copy, which this device's "
                                              "graphics driver doesn't offer."));
        application_release_login_ui();
        application_account_prestart_cancel();
        log_close();
        return 3;
    }
    g_app.renderer_ready = true;
    // Accessibility's Zoom level scales the window's DPI the interface is laid out at.
    renderer_set_dpi(&g_app.renderer, application_zoomed_dpi(g_app.renderer.dpi));
    g_app.renderer.zoom_lens = &g_app.image_zoom.lens;
    application_trace_load_stage("renderer_ready");
    application_log_start_gpu(g_app.renderer.graphics.device);
    MAICORD_PERF_MARK("renderer_ready");
    if (!initialize_ui_runtime()) {
        application_release_login_ui();
        message_composer_release(&g_app.message_composer);
        renderer_shutdown(&g_app.renderer);
        application_account_prestart_cancel();
        log_close();
        return 4;
    }
    MAICORD_PERF_MARK("ui_runtime");
#if defined(__ANDROID__)
    // The device's font size publishes the theme before the saved session attaches and its text is laid out:
    // published in the first loop turn, it laid the whole interface out a second time before the first frame.
    application_android_system_settings_turn();
    (void)application_synchronize_theme_consumers();
#endif
    application_trace_load_stage("ui_ready");
    MAICORD_PERF_MARK("ui_ready");
    application_account_attach_if_present();
    MAICORD_PERF_MARK("account_attach");
#if defined(MAICORD_PERF_PROBE) || defined(MAICORD_STARTUP_PROBE)
    application_platform_window_show(ShowMode::show);
#else
    application_platform_window_show(application_desktop_initial_show());
#endif
    application_trace_load_stage("window_shown");
    MAICORD_PERF_MARK("window_shown");
    application_request_frame();
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    application_catalog_initialize_default();
#endif
    return 0;
}

#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
// Once, after the frame of the first loop turn. The first frame shows no update state: the caption badge stays
// hidden until the worker publishes a check. So the updater's files, key import and thread follow that frame, and
// on Android the removal of the last process's shared pictures.
__declspec(noinline) __attribute__((minsize)) void start_updates() noexcept {
    application_updates_initialize(application_update_build_config(), application_update_build_commit());
    application_log_start_install();
#if defined(__ANDROID__)
    application_android_share_files_clear();
#endif
    // The first present of this turn came before the worker existed, so it could not ask for the first check.
    if (g_app.first_present_recorded) application_updates_ready();
}
#endif

#if !defined(MAICORD_ISOLATED_MAIN)
// Once, after the first presented frame: the QR sign-in (its owner, the login module and its thread) follows the
// sign-in screen's first image instead of delaying it. That frame shows the QR area before its start state.
__declspec(noinline) __attribute__((minsize)) void start_remote_auth() noexcept {
    if (!application_account_logout_blocked() && !g_app.account.instance && g_app.login.visible &&
        !login_browser_mode(g_app.login.status) && !application_login_begin_remote_auth())
        log_write(LogLevel::error, "auth", "remote_auth_initial_start_failed");
}
#endif

// Once, after the loop: stops the account, the workers and the shell integration, and saves what the session keeps.
// The memory of the owners goes with the process.
__attribute__((minsize)) void stop_application(int exit_code) noexcept {
    g_app.frame_loop_active = false;
    drain_deferred_text_services();
    application_media_picker_close();
    application_preferences_shutdown();
    // After Restart to update, a normal exit swaps in the update this process verified.
    application_updates_release(exit_code == 0);
    application_catalog_release();
    application_notifications_prepare_shutdown(&g_app);
    application_taskbar_attention_release();
    application_composer_spellcheck_release();
    application_desktop_release();
    application_stop_account();
    application_account_logout_release();
    application_notifications_release(&g_app);
    application_voice_message_release();
    application_release_attachments();
    application_forum_attachments_release();
    application_forum_preview_release();
    application_composer_preview_release();
    g_app.renderer_ready = false;
    application_persist_drafts_on_exit();
    application_release_account_ui(g_app);
    application_release_login_ui();
    application_release_widget_storage(g_app);
    application_packages_release();
    if (!application_custom_theme_release(kAccountStopTimeoutMs))
        log_write(LogLevel::warning, "theme", "theme_worker_shutdown_pending");
    message_composer_release(&g_app.message_composer);
    renderer_shutdown(&g_app.renderer);
    clipboard_attachment_shutdown();
    // After Restart to update: start the (now updated) executable once this
    // instance has released its window and profile.
    application_updates_relaunch();
    log_write(LogLevel::info, "shutdown", "normal_exit");
    log_close();
#if defined(MAICORD_PERF_PROBE)
    perf::startup_trace_report();
    perf::probe_finish(exit_code);
#endif
}

constexpr u64 kFrameClockWatchdogUs = 100'000;
constexpr u64 kFrameClockFallbackUs = 16'000;

}

int application_run() noexcept {
    if (const int refused = start_process()) return refused;
    struct NotificationLifetime {
        ~NotificationLifetime() { application_notifications_release(&g_app); }
    } notification_lifetime;
    if (const int failed = start_interface()) return failed;
    int exit_code = 0;
    application_trace_load_stage("loop_entered");
    MAICORD_PERF_MARK("loop_entered");
    g_app.frame_loop_active = true;
#if !defined(MAICORD_ISOLATED_MAIN)
    bool remote_auth_started = false;
#endif
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    bool updates_started = false;
#endif
    for (;;) {
#include "loop_wait.inc"
        const WindowWaitResult waited = window_wait(wait_handles, wait_handle_count, timeout, tolerance);
#include "loop_turn.inc"
    }
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    // The first turn ended the loop before its tail. The updater starts here as it did before the loop: the install
    // record and the removal of old update files still happen, and stop_application stops it again.
    if (!updates_started) start_updates();
#endif

    stop_application(exit_code);
    return exit_code;
}

#if defined(__ANDROID__)
namespace {

int g_exit_code;
#if !defined(MAICORD_ISOLATED_MAIN)
bool g_remote_auth_started;
#endif
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
bool g_updates_started;
#endif
Waitable g_wait_handles[kAccountHostNotificationHandleCapacity + 19];
u32 g_wait_count, g_wait_timeout;

// The pumps and the next wait, which the looper watches until application_turn.
void prepare_wait() noexcept {
#include "loop_wait.inc"
    static_cast<void>(draft_handle);
    static_cast<void>(updates_handle);
    static_cast<void>(quit_handle);
    static_cast<void>(dev_handle_index);
    static_cast<void>(video_handle);
    static_cast<void>(tolerance);
    for (u32 i = 0; i < wait_handle_count; ++i) g_wait_handles[i] = wait_handles[i];
    g_wait_count = wait_handle_count;
    g_wait_timeout = timeout;
}

}

int application_start() noexcept {
    if (const int refused = start_process()) return refused;
    if (const int failed = start_interface()) {
        application_notifications_release(&g_app);
        return failed;
    }
    application_trace_load_stage("loop_entered");
    MAICORD_PERF_MARK("loop_entered");
    g_app.frame_loop_active = true;
    prepare_wait();
    return 0;
}

ApplicationWait application_wait() noexcept { return {g_wait_handles, g_wait_count, g_wait_timeout}; }

// One turn of application_run's loop: window_wait does not sleep on Android, so the turn reads what is ready now.
// Then the next wait for the looper.
bool application_turn() noexcept {
    int& exit_code = g_exit_code;
#if !defined(MAICORD_ISOLATED_MAIN)
    bool& remote_auth_started = g_remote_auth_started;
#endif
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    bool& updates_started = g_updates_started;
#endif
    for (;;) {
#include "loop_wait.inc"
        const WindowWaitResult waited = window_wait(wait_handles, wait_handle_count, timeout, tolerance);
#include "loop_turn.inc"
        prepare_wait();
        return true;
    }
    return false;
}

int application_stop() noexcept {
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    if (!g_updates_started) start_updates();
#endif
    stop_application(g_exit_code);
    application_notifications_release(&g_app);
    return g_exit_code;
}
#endif

}
