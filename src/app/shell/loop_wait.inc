    drain_deferred_text_services();
    application_downloads_pump();
    application_account_logout_pump();
    application_account_switch_pump();
    // The pumps above are the last step before the wait that changes the logout block.
    const bool wait_blocked = application_account_logout_blocked();
    Waitable wait_handles[kAccountHostNotificationHandleCapacity + 19];
    const u32 account_handle_count =
        wait_blocked ? 0 : account_host_notification_handles(&g_app.account, wait_handles);
    u32 wait_handle_count = account_handle_count;
    const auto push_handle = [&](Waitable handle) noexcept {
        if (handle) wait_handles[wait_handle_count++] = handle;
    };
    if (!wait_blocked) {
        push_handle(application_attachment_notification());
        push_handle(application_forum_attachments_notification());
        push_handle(application_guild_settings_notification());
    }
    const u32 draft_handle_index = wait_handle_count;
    if (!wait_blocked) push_handle(application_draft_save_notification());
    const bool draft_handle = wait_handle_count != draft_handle_index;
    push_handle(application_preferences_notification());
    push_handle(application_custom_theme_notification());
    push_handle(application_downloads_notification());
    push_handle(application_account_logout_notification());
    push_handle(application_account_switch_notification());
    const u32 updates_handle_index = wait_handle_count;
    push_handle(application_updates_notification());
    const bool updates_handle = wait_handle_count != updates_handle_index;
    push_handle(application_catalog_notification());
    push_handle(application_catalog_http_notification());
    push_handle(application_packages_notification());
    // The watched folders' notifications end at quit_handle_index (loop_turn.inc passes those the wait saw set).
    const u32 dev_handle_index = wait_handle_count;
    push_handle(application_catalog_dev_notification(0));
    push_handle(application_catalog_dev_notification(1));
    push_handle(application_custom_theme_watch_notification());
    const u32 quit_handle_index = wait_handle_count;
    push_handle(application_platform_quit_signal());
    const u32 video_handle_index = wait_handle_count;
    const bool quit_handle = video_handle_index != quit_handle_index;
    if (!wait_blocked) push_handle(application_call_video_notification());
    const bool video_handle = wait_handle_count != video_handle_index;
    u32 frame_handle_index = 0xFFFFFFFFu;
    const u64 wait_now_ms = clock_monotonic_milliseconds();
    const u64 wait_now_us = application_now_us();
    // A minimized or hidden window has no display slots: DXGI stops
    // signaling and the watchdog would tick a synthetic 16 ms clock for
    // frames nobody sees. Suspend the frame clock and visual timers; the
    // pending damage presents once the window is restored.
    const bool window_hidden = !application_window_shown();
    const bool frame_clock_available = !window_hidden && g_app.renderer_ready &&
                                       !g_app.renderer.live_resize &&
                                       gpu_frame_clock_waitable(&g_app.renderer.graphics.surface);
    u64 visual_wake = kVisualWakeUnknown;
    const bool visual_frame_requested =
        !window_hidden && application_visual_frame_requested(wait_now_ms, wait_now_us, &visual_wake);
    // The waitable object grants an available swap-chain slot, not a
    // requirement to submit an empty frame. Keep an acquired slot while
    // a media worker is producing its next frame, and use it when ready.
    const bool retained_frame_permit =
        frame_clock_available && visual_frame_requested && g_app.renderer.begin_frame_permit;
    if (frame_clock_available && visual_frame_requested && !retained_frame_permit) {
        frame_handle_index = wait_handle_count;
        wait_handles[wait_handle_count++] = gpu_frame_clock_waitable(&g_app.renderer.graphics.surface);
        if (g_app.frame_clock_watchdog_at_us == 0) {
            g_app.frame_clock_watchdog_at_us =
                wait_now_us +
                (g_app.frame_clock_timer_fallback ? kFrameClockFallbackUs : kFrameClockWatchdogUs);
        }
    } else {
        g_app.frame_clock_watchdog_at_us = 0;
        g_app.frame_clock_timer_fallback = false;
    }
    u32 timeout = application_wait_timeout(wait_now_ms, wait_now_us, frame_handle_index != 0xFFFFFFFFu,
                                           window_hidden, visual_wake);
    if (!wait_blocked) {
        timeout = minimum(timeout, application_attachment_wait_timeout(wait_now_ms));
        timeout = minimum(timeout, application_voice_message_wait_timeout(wait_now_ms));
        timeout = minimum(timeout, application_forum_attachments_wait_timeout(wait_now_ms));
    }
    timeout = minimum(timeout, application_plugins_wait_timeout(wait_now_ms));
    timeout = minimum(timeout, catalog_wait_timeout(wait_now_ms));
    timeout = minimum(timeout, application_custom_theme_wait_timeout(wait_now_ms));
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    // The updater's thread runs only while it works: the loop waits for its next check.
    if (const u64 update_wake = application_updates_next_wake())
        timeout = minimum(timeout, wait_milliseconds_until(wait_now_ms, update_wake));
#endif
    if (retained_frame_permit) timeout = 0;
    if (frame_handle_index != 0xFFFFFFFFu) {
        const u64 remaining_us = g_app.frame_clock_watchdog_at_us > wait_now_us
                                     ? g_app.frame_clock_watchdog_at_us - wait_now_us
                                     : 0;
        timeout = minimum(
            timeout, static_cast<u32>(minimum<u64>((remaining_us + 999u) / 1'000u, 0xFFFFFFFEu)));
    }
    // Unfocused or minimized, a timer may slip so the system can batch it with other expirations.
    const WakeContext wake_context = window_hidden                    ? WakeContext::hidden
                                     : application_window_foreground() ? WakeContext::foreground
                                                                       : WakeContext::background;
    const u32 tolerance = frame_handle_index == 0xFFFFFFFFu && !retained_frame_permit
                              ? wake_tolerance_ms(timeout, wake_context)
                              : 0;
