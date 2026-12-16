// The second half of a turn of the application's loop (main.cpp), after the wait of loop_wait.inc
// returned `waited`: the work it starts, the turn's ticks and the frame. `break` ends the loop.
    MAICORD_PERF_MARK("loop_wait");
    if (waited.failed) {
        log_u64(LogLevel::error, "app", "message_wait_native_error", thread_last_error());
        exit_code = 5;
        break;
    }
#if defined(MAICORD_PERF_PROBE)
    perf::probe_observe_wait(timeout, waited.timed_out,
                             frame_handle_index != 0xFFFFFFFFu && wait_ready(waited, frame_handle_index),
                             waited.window_input, waited.ready_mask != 0);
#endif
    // SIGTERM, SIGINT or SIGHUP (Linux): leave the way Quit does, so the normal exit below saves what a close saves.
    // Read only when this wait saw the descriptor ready: a signal after it keeps it readable for the next wait.
    if (quit_handle && wait_ready(waited, quit_handle_index) && application_platform_quit_requested() &&
        g_app.window) {
        application_desktop_request_quit();
        window_request_close(g_app.window);
    }
    u64 restart_now_ms = clock_monotonic_milliseconds();
    // A watched folder is read only when this wait saw its notification set (the notification stays set until then).
    for (u32 i = dev_handle_index; i < quit_handle_index; ++i) {
        if (!wait_ready(waited, i)) continue;
        application_catalog_dev_signaled(wait_handles[i]);
        application_custom_theme_watch_signaled(wait_handles[i]);
    }
    application_preferences_poll();
    application_custom_theme_poll();
    application_plugins_poll();
    poll_catalog();
    application_packages_poll();
    application_downloads_pump();
    // The update worker sets its event with each change of the view. The event stays set until a wait returns it.
    if (updates_handle && wait_ready(waited, updates_handle_index) && application_updates_poll() && g_app.window) {
        // An update restart closes for real, never to the tray.
        application_desktop_request_quit();
        window_request_close(g_app.window);
    }
    u64 restart_now_us = application_now_us();
    const bool video_signal = video_handle && wait_ready(waited, video_handle_index);
    if (video_signal) application_call_video_signaled();
    const bool account_signal = account_handle_count != 0 && (waited.ready_mask & ((u64{1} << account_handle_count) - 1)) != 0;
    bool frame_signal = retained_frame_permit || (frame_handle_index != 0xFFFFFFFFu &&
                                                  wait_ready(waited, frame_handle_index));
    if (!frame_signal && frame_handle_index != 0xFFFFFFFFu) {
        // The Windows wait returns only the lowest ready handle. Drain a simultaneous
        // display signal even when an earlier account handle or queued
        // window message won the primary wait.
        frame_signal = gpu_frame_try_acquire(&g_app.renderer.graphics.surface);
    } else if (!frame_signal && frame_clock_available &&
               (video_signal ||
                (waited.timed_out && application_visual_frame_requested(restart_now_ms, restart_now_us)))) {
        // A new call picture, or a timer that just made a visual deadline
        // due, uses a free display slot in this turn instead of waking
        // again for it.
        frame_signal = gpu_frame_try_acquire(&g_app.renderer.graphics.surface);
    }
    const bool frame_timeout = frame_handle_index != 0xFFFFFFFFu && !frame_signal &&
                               restart_now_us >= g_app.frame_clock_watchdog_at_us;
    if (frame_signal) {
        g_app.frame_clock_timer_fallback = false;
        g_app.frame_clock_watchdog_at_us = restart_now_us + kFrameClockWatchdogUs;
    } else if (frame_timeout) {
        if (!g_app.frame_clock_timer_fallback) {
            saturating_increment(g_app.frame_clock_timeouts);
            if (failure_log_due(g_app.frame_clock_timeouts))
                log_u64(LogLevel::warning, "render", "frame_clock_timeout_fallback", g_app.frame_clock_timeouts);
        }
        g_app.frame_clock_timer_fallback = true;
        g_app.frame_clock_watchdog_at_us = restart_now_us + kFrameClockFallbackUs;
    }
    bool begin_frame = frame_signal || frame_timeout;
    if (begin_frame) {
        // A timeout is the same bounded fallback Chromium uses when the
        // compositor clock stops producing usable signals (occlusion,
        // display removal, or a driver failure). Present(1) still keeps the
        // synthetic tick from tearing.
        renderer_accept_begin_frame(&g_app.renderer);
    }
    // Input precedes this frame's scroll sample. A paint event only records damage here; independent codec
    // completions must not consume display slots from inside event dispatch with an old scroll position.
    const WindowPumpHooks pump_hooks{pump_before_event, pump_key_prefilter, pump_after_event, nullptr};
    const WindowPumpResult pumped = window_pump(256, 2'000, pump_hooks);
    const bool dispatched_messages = pumped.dispatched != 0;
    if (pumped.before_failed || pumped.quit) {
        exit_code = pumped.before_failed ? 6 : pumped.exit_code;
        break;
    }
    // Input that asked for the first frame since the display clock went quiet takes a free display slot in this turn,
    // as a timer that made a visual deadline due does above: the next turn would only wait for that slot and find it
    // free (DXGI's waitable stays set between frames), then present the same state.
    if (!begin_frame && dispatched_messages && frame_handle_index == 0xFFFFFFFFu && g_app.frame_pending &&
        application_window_shown() && g_app.renderer_ready && !g_app.renderer.live_resize &&
        gpu_frame_clock_waitable(&g_app.renderer.graphics.surface) &&
        !application_frame_retry_waiting(clock_monotonic_milliseconds()) &&
        gpu_frame_try_acquire(&g_app.renderer.graphics.surface)) {
        g_app.frame_clock_timer_fallback = false;
        g_app.frame_clock_watchdog_at_us = application_now_us() + kFrameClockWatchdogUs;
        renderer_accept_begin_frame(&g_app.renderer);
        begin_frame = true;
    }
    MAICORD_PERF_MARK("loop_dispatch");
    // A theme glide steps on display frames, like smooth scrolling (see application_visual_frame_requested).
    application_theme_schedule_tick(clock_monotonic_milliseconds(), begin_frame || !frame_clock_available);
    if (!application_synchronize_theme_consumers()) {
        log_write(LogLevel::error, "theme", "theme_layout_refresh_failed");
        exit_code = 6;
        break;
    }
    // Event dispatch can spend seconds in the system's sizing modal loop. Work below must sample the resumed
    // clock, not the pre-drag time.
    restart_now_ms = clock_monotonic_milliseconds();
    restart_now_us = application_now_us();
    application_account_logout_pump();
    application_account_switch_pump();
    const bool logout_blocked = application_account_logout_blocked();
    if (!logout_blocked && (!application_pump_attachments() || !application_forum_attachments_pump() ||
                            !application_voice_message_pump())) {
        log_write(LogLevel::error, "attachment", "attachment_pump_failed");
        exit_code = 6;
        break;
    }
    const u64 browser_deadline = application_login_browser_deadline();
    if (!logout_blocked && (account_signal || browser_deadline && restart_now_ms >= browser_deadline) &&
        !application_login_pump()) {
        log_write(LogLevel::error, "auth", "login_pump_failed");
        exit_code = 7;
        break;
    }
    if (!logout_blocked) application_account_reconnect_tick(restart_now_ms);
    // Background voice keybinds: the turn of their 20 ms wake samples the chords here. Only a chord that ran its
    // action makes account work.
    const bool keybind_action = !logout_blocked && application_shortcuts_pump();
    application_voice_save_tick();
    const bool account_work =
        !logout_blocked && (account_signal || keybind_action ||
                            (draft_handle && wait_ready(waited, draft_handle_index)) ||
                            application_nonvisual_wake_due(restart_now_ms) ||
                            application_notifications_gateway_pending(&g_app));
    if (account_work) application_pump_account();
    MAICORD_PERF_MARK("loop_account");
    // A rejected scroll projection is a presentation failure, not a reason
    // to quit: the scroll keeps its position and the next frame rebuilds
    // the projection (presentation recovery relayouts persistent failures).
    if (application_smooth_scroll_active() && (begin_frame || !frame_clock_available) &&
        !tick_smooth_scrolls(application_now_us())) {
        application_record_presentation_failure("smooth_scroll_tick_failed");
        application_repaint();
    }
    // One bounded notification/history continuation after native dispatch.
    // Its wake schedules the next outer iteration, never recursive draining.
    if (!logout_blocked) application_notifications_drain(&g_app);
    if (!logout_blocked && g_app.account_ui &&
        (dispatched_messages || account_work || application_smooth_scroll_active())) {
        const u32 revision = g_app.account_ui->chat_state.channel_mutations;
        if (!application_read_state_observe())
            log_write(LogLevel::warning, "read", "visible_ack_not_admitted");
        if (revision != g_app.account_ui->chat_state.channel_mutations) {
            refresh_account_text();
            application_request_frame();
        }
    }
    // Smooth scrolling and a theme glide need a display-clock tick even
    // when this step rounds to the same pixel or colour. Media does not:
    // its completion will invalidate the real damage. Retain the slot
    // instead of presenting once for the pending decode and again for the
    // resulting video frame.
    if (begin_frame && g_app.renderer.begin_frame_permit && g_app.window &&
        (application_smooth_scroll_active() || application_theme_transition_active()))
        application_request_frame();
    // Procedural text/profile effects need a draw even when no media
    // worker publishes pixels. Consume their slot instead of retaining it
    // and immediately waking again on the same overdue effect deadline.
    const bool pre_procedural_damage = g_app.frame_pending;
    const bool effect_due = application_effect_frame_due(restart_now_ms);
    if ((begin_frame || !frame_clock_available) && effect_due) application_request_frame();
    const bool background_requested = application_background_request_frame_if_due(
        restart_now_ms, begin_frame || !frame_clock_available);
    const bool surface_requested = application_surface_motion_request_frame_if_due(
        restart_now_ms, begin_frame || !frame_clock_available);
    // One media drain per turn, after scroll has selected the viewport.
    // Pure animation ticks do not run the REST/Gateway projection pump.
    if (!logout_blocked &&
        (account_work || begin_frame || g_app.frame_pending ||
         (!frame_clock_available &&
          (application_animation_frame_due(restart_now_us) ||
           deadline_due(restart_now_ms, application_video_next_wake()))))) {
        bool repaint = false, video_repaint = false;
        // A video overlay phase needs no static-media visibility scan.
        // Real completions, viewport changes and animation deadlines keep
        // the normal drain path; this tick only reprojects selected video.
        const u64 video_wake = application_video_next_wake();
        const bool media_animation_due = application_animation_frame_due(restart_now_us);
        const bool scrolling = application_smooth_scroll_active();
        const BackgroundFrameWork work{
            background_requested, pre_procedural_damage, account_work, dispatched_messages,
            media_animation_due, video_wake != 0 && restart_now_ms >= video_wake, scrolling,
            effect_due || surface_requested, g_app.message_media.scan_pending};
        const bool background_only = background_frame_reuses_static_media(work);
        const bool video_overlay_only = !account_work && !g_app.frame_pending && video_wake != 0 &&
                                        restart_now_ms >= video_wake && !media_animation_due &&
                                        !scrolling;
        // Shader-only background frames reuse resident media. A completion
        // arriving after this turn's wait remains signaled for the next
        // account-priority turn; no mailbox result is acknowledged here.
        // Media is presentation: a failure here degrades pictures, never
        // the account session (each refused asset backs off on its own).
        if (!video_overlay_only && !background_only &&
            !application_pump_visible_static_media(&repaint, frame_reuses_media_scan(work)))
            application_record_presentation_failure("static_media_pump_failed");
        if (!application_video_pump(&video_repaint)) application_record_presentation_failure("video_pump_failed");
        application_received_attachment_pump();
        application_search_content_pump();
        // Pictures note their own damage; a video fade steps on display frames (D3D11Renderer::keep_idle_permit).
        if (repaint || video_repaint)
            g_app.renderer.keep_idle_permit =
                !video_repaint && (g_app.renderer.keep_idle_permit || !g_app.frame_pending);
        g_app.frame_pending = g_app.frame_pending || repaint || video_repaint;
    }
    if (const char* failed =
            !application_login_tick_backup_acknowledgement(restart_now_ms) ? "backup_acknowledgement_refresh_failed"
            : !application_login_tick_auth_cooldown(restart_now_ms)        ? "auth_cooldown_refresh_failed"
            : !application_login_tick_recovery(restart_now_ms)             ? "recovery_cooldown_refresh_failed"
            : !application_login_tick_phone(restart_now_ms)                ? "phone_cooldown_refresh_failed"
            : !application_login_tick_reset(restart_now_ms)                ? "reset_cooldown_refresh_failed"
            : !application_login_tick_captcha(restart_now_ms)              ? "captcha_deadline_refresh_failed"
                                                                           : nullptr) {
        log_write(LogLevel::error, "ui", failed);
        exit_code = 6;
        break;
    }
    if (!logout_blocked) application_login_tick_caret(restart_now_ms);
    application_text_form_tick(restart_now_ms);
    maintain_renderer_caches(restart_now_ms);
    if (!logout_blocked) {
        application_forum_form_tick(restart_now_ms);
        application_friends_tick(restart_now_ms);
        application_search_tick(restart_now_ms);
        application_voice_invite_tick(restart_now_ms);
        application_toast_tick(restart_now_ms);
        application_dm_profile_tick(restart_now_ms);
        application_inbox_trim();
#if defined(MAICORD_TOUCH_SHELL)
        application_for_later_tick(clock_unix_milliseconds());
#endif
        const u64 poll_wake = application_poll_next_wake();
        if (poll_wake && restart_now_ms >= poll_wake) {
            application_poll_synchronize();
            if (!refresh_account_text(true)) log_write(LogLevel::warning, "poll", "expiry_refresh_failed");
        }
        application_media_picker_tick(application_motion_now_ms());
        application_channel_overview_tick(restart_now_ms);
        application_account_settings_test_open();
        if (!application_tooltip_synchronize(restart_now_ms))
            log_write(LogLevel::warning, "ui", "tooltip_synchronize_failed");
        application_notification_controls_tick(restart_now_ms);
        application_custom_status_tick();
        application_activity_tick(restart_now_ms);
        application_streamer_mode_synchronize();
        application_notice_synchronize(application_motion_now_ms());
        application_tick_message_composer_caret(restart_now_ms);
        application_composer_spellcheck_tick(restart_now_ms);
        application_message_interaction_tick(restart_now_ms);
    }
#if !defined(MAICORD_ISOLATED_MAIN)
    if (!logout_blocked && g_app.login.remote_restart_at_ms != 0 &&
        restart_now_ms >= g_app.login.remote_restart_at_ms && g_app.login.visible &&
        !g_app.login.remote_active && !login_browser_mode(g_app.login.status)) {
        g_app.login.remote_restart_at_ms = 0;
        if (!application_login_begin_remote_auth())
            log_write(LogLevel::error, "auth", "remote_auth_restart_failed");
    }
#endif
    application_memory_summary_tick(restart_now_ms);
    // Relative timestamps are visual: a minimized window refreshes them on restore.
    if (!window_hidden && !application_refresh_relative_timestamps_if_due()) {
        log_write(LogLevel::error, "ui", "relative_timestamp_refresh_failed");
        exit_code = 6;
        break;
    }
    MAICORD_PERF_MARK("loop_before_present");
    // The login form and the main layout have different minimums: the compositor gets the current one with the frame.
    application_window_refresh_minimum_size();
    application_window_refresh_idle_inhibit();
    application_present_pending_frame();
#if !defined(MAICORD_ISOLATED_MAIN)
    if (!remote_auth_started && g_app.first_present_recorded) {
        remote_auth_started = true;
        start_remote_auth();
    }
#endif
#if defined(MAICORD_STARTUP_PROBE)
    application_startup_probe_finish();
#endif
    // Shell integration (taskbar button state, notification-area icon)
    // follows the frame: its first COM activation and Shell_NotifyIcon
    // round trips would otherwise delay the first image.
#if !defined(MAICORD_STARTUP_PROBE)
    if (!logout_blocked) application_taskbar_attention_tick(restart_now_ms);
#endif
#if !defined(MAICORD_ISOLATED_MAIN) && !defined(MAICORD_STARTUP_PROBE)
    application_desktop_tick(restart_now_ms);
    if (!updates_started) {
        updates_started = true;
        start_updates();
    }
    application_updates_tick(restart_now_ms);
#endif
#if defined(MAICORD_PERF_PROBE)
    if (perf::probe_step(&exit_code)) break;
#endif
    application_update_frame_rate();
