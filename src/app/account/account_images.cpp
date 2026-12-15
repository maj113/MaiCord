// Only Android and the tests define MAICORD_ACCOUNT_IMAGE. The Linux application library compiles every unit of
// src/app (rules/linux.txt), so without the switch this unit is empty.
#if defined(MAICORD_ACCOUNT_IMAGE)
#include "account_images.hpp"

#include "account_ui_runtime.hpp"
#include "friends.hpp"
#include "../chat/channel_snapshots.hpp"
#include "../chat/private_preview.hpp"
#include "../notifications/notifications.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/app/gateway/chat_state_dispatch.hpp"
#include "maicord/app/gateway/client.hpp"
#include "../shell/state.hpp"
#if defined(__ANDROID__)
#include "../shell/touch_shell.hpp"
#endif

#include "maicord/core/log_event.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/virtual_memory.hpp"

namespace maicord::app_detail {
namespace {

enum Image : u32 { model, pages, kImages };
constexpr AccountImageKind kKinds[kImages] = {AccountImageKind::model, AccountImageKind::pages};

// Read on the pool work until applied, or captured on the UI thread until written: the shell owner's job keeps the
// UI thread off them while it runs.
AccountImage g_images[kImages];
AccountImageError g_errors[kImages];
// The sequence the stores applied last and when (Unix ms).
u64 g_sequence, g_sequence_unix_ms;
// The loaded model offered its session to the Gateway (gateway_user_offer_resume); a pool-work write the apply reads
// after the job.
bool g_offered;
// How long the pool work read and opened the images (µs), for the apply's log line.
u64 g_load_us;
// A RESUMED ended the provisional start (application_account_images_take_resumed).
bool g_resumed;
// The private channels found at READY and their revisions, until READY ends.
struct SweptChannel {
    u64 id;
    u32 revision;
};
SweptChannel* g_sweep;
u32 g_swept;

void release_sweep() noexcept {
    if (g_sweep) pages_release(g_sweep);
    g_sweep = nullptr;
    g_swept = 0;
}

void release_images() noexcept {
    for (AccountImage& image : g_images) account_image_release(&image);
}

u64 layout(u32 image) noexcept { return image == model ? account_model_layout() : account_pages_layout(); }

u32 notification_settings(u8* output) noexcept { return application_notifications_image(&g_app, output); }

AccountModelStores stores(AccountUiRuntime& ui) noexcept {
    return {&ui.chat_state, &ui.user_store, application_friends_relationships(), application_private_previews(),
            notification_settings};
}

u8 shown_page() noexcept {
#if defined(__ANDROID__)
    return static_cast<u8>(application_touch_shell_page());
#else
    return 0;
#endif
}

}

void application_account_images_load(const wchar_t* shell_path, u64 profile_id, u64 now_unix_ms,
                                     const StartupShellKey& key) noexcept {
    const i64 start = clock_now();
    for (u32 i = 0; i < kImages; ++i) {
        account_image_release(&g_images[i]);
        wchar_t path[kAccountProfileMaximumPathCharacters];
        g_errors[i] = account_image_path(shell_path, kKinds[i], path)
                          ? account_image_load(path, kKinds[i], profile_id, layout(i), now_unix_ms, key, &g_images[i])
                          : AccountImageError::absent;
    }
    AccountModelSession session{};
    u64 self_user_id = 0;
    g_offered = g_images[model].data && account_model_session(g_images[model], &session, &self_user_id) &&
                account_model_resumable(session, now_unix_ms);
    if (g_offered) gateway_user_offer_resume(profile_id, self_user_id, session.resume, session.self_status);
    gateway_resume_clear(&session.resume);
    g_load_us = clock_microseconds(g_app.clock, start, clock_now());
}

bool application_account_images_apply() noexcept {
    AccountUiRuntime* ui = g_app.account_ui;
    AccountModelSession session{};
    const i64 start = clock_now();
    const bool applied =
        ui && g_images[model].data && account_model_restore(g_images[model], stores(*ui), &session);
    u8 page = 0;
    const bool paged = ui && g_images[pages].data && application_channel_snapshots_restore_image(g_images[pages], &page);
    if (applied) {
        g_sequence = session.resume.sequence;
        g_sequence_unix_ms = session.sequence_unix_ms;
        // The friends list (and its presences) the image's session had: READY replaces it, a RESUME updates it.
        application_friends_restore(account_model_relationships(g_images[model]));
        // Each conversation's last message, drawn in the first frame; Preload Messages asks again only for those
        // whose last message moved since.
        application_private_preview_restore(account_model_previews(g_images[model]));
        // The notification settings the image's session had: its RESUMED arms the notifications with them, a READY
        // replaces them.
        application_notifications_restore_image(&g_app, g_app.account.status.profile_id,
                                                account_model_notifications(g_images[model]));
    } else if (g_offered && gateway_user_withdraw_resume() && g_app.account.instance) {
        // The Gateway resumed a session whose stores did not come: a fresh session rebuilds them.
        account_module_gateway_refresh(g_app.account.instance);
    }
    g_offered = false;
    gateway_resume_clear(&session.resume);
    // Stores that hold the account take READY as a diff.
    chat_state_apply_ready_as_diff(applied);
#if defined(__ANDROID__)
    const auto shown = static_cast<UiTouchPage>(page);
    if (paged && shown <= UiTouchPage::you &&
        (ui->chat_state.selected_channel_id || (shown != UiTouchPage::chat && shown != UiTouchPage::details)))
        application_touch_shell_open(shown);
#endif
    LogEvent("account_image")
        .field("model", static_cast<u64>(g_errors[model]))
        .field("pages", static_cast<u64>(g_errors[pages]))
        .field("applied", applied ? u64{1} : u64{0})
        .field("paged", paged ? u64{1} : u64{0})
        .field("page", static_cast<u64>(page))
        .field("model_bytes", g_images[model].bytes)
        .field("pages_bytes", g_images[pages].bytes)
        .field("load_us", g_load_us)
        .field("apply_us", clock_microseconds(g_app.clock, start, clock_now()))
        .write(LogLevel::info, "shell");
    release_images();
    return applied;
}

bool application_account_images_capture() noexcept {
    release_images();
    AccountUiRuntime* ui = g_app.account_ui;
    if (!ui) return false;
    AccountModelSession session{};
    GatewayUserSessionSnapshot snapshot{};
    if (g_app.account.instance && account_module_gateway_session(g_app.account.instance, &snapshot) &&
        snapshot.has_resume && g_sequence) {
        session.resume = snapshot.resume;
        session.resume.sequence = g_sequence;
        // A live session was current when captured; else when its last event came.
        session.sequence_unix_ms = g_app.account.status.running ? clock_unix_milliseconds() : g_sequence_unix_ms;
        // The status the Gateway confirmed for this account, which a RESUME keeps.
        const auto self = account_module_self_status_snapshot(g_app.account.instance);
        if (self.authoritative && self.self_user_id == ui->chat_state.self_user_id &&
            self.profile_id == g_app.account.status.profile_id && self.status <= GatewayUserStatus::invisible)
            session.self_status = static_cast<u8>(static_cast<u8>(self.status) + 1);
    }
    gateway_resume_clear(&snapshot.resume);
    const bool captured = account_model_capture(stores(*ui), session, &g_images[model]) &&
                          application_channel_snapshots_image(shown_page(), &g_images[pages]);
    gateway_resume_clear(&session.resume);
    if (!captured) release_images();
    return captured;
}

void application_account_images_save(const wchar_t* shell_path, const StartupShellKey& key) noexcept {
    const u64 now = clock_unix_milliseconds();
    for (u32 i = 0; i < kImages; ++i) {
        wchar_t path[kAccountProfileMaximumPathCharacters];
        if (shell_path && g_images[i].data && account_image_path(shell_path, kKinds[i], path) &&
            !account_image_save(path, &g_images[i], key, kKinds[i], layout(i), now))
            log_write(LogLevel::warning, "shell", "account_image_save_failed");
        account_image_release(&g_images[i]);
    }
}

void application_account_images_observe(const GatewayClientEvent& event) noexcept {
    if ((event.kind == GatewayClientEventKind::ready || event.kind == GatewayClientEventKind::dispatch) &&
        event.has_sequence) {
        g_sequence = event.sequence;
        g_sequence_unix_ms = clock_unix_milliseconds();
    }
    // A RESUMED from the image's session continues the stores the image brought: the start is no longer provisional.
    if (event.kind == GatewayClientEventKind::resumed && g_app.startup_shell_provisional) g_resumed = true;
    AccountUiRuntime* ui = g_app.account_ui;
    if (!ui || !chat_state_ready_as_diff()) return;
    // READY as a diff keeps the private channels it finds (chat_state_dispatch.cpp); every one it lists is applied
    // again, which advances the channel's revision. At the end of READY, those whose revision stayed are gone.
    ChatStateStore& state = ui->chat_state;
    if (event.kind == GatewayClientEventKind::ready) {
        release_sweep();
        u32 count = 0;
        for (const ChannelRecord* c = chat_state_store_first_guild_channel(state, 0); c;
             c = chat_state_store_next_guild_channel(state, *c))
            ++count;
        g_sweep = count ? commit_pages<SweptChannel>(usize{count} * sizeof(SweptChannel)) : nullptr;
        for (const ChannelRecord* c = chat_state_store_first_guild_channel(state, 0); g_sweep && c;
             c = chat_state_store_next_guild_channel(state, *c))
            g_sweep[g_swept++] = {c->id, c->revision};
    } else if (event.kind == GatewayClientEventKind::dispatch &&
               event.dispatch_kind == GatewayClientDispatchKind::ready_state_complete) {
        for (u32 i = 0; i < g_swept; ++i) {
            const ChannelRecord* channel = chat_state_store_find_channel(state, g_sweep[i].id);
            if (channel && channel->revision == g_sweep[i].revision)
                chat_state_store_remove_channel(&state, g_sweep[i].id);
        }
        release_sweep();
    }
}

bool application_account_images_take_resumed() noexcept {
    const bool resumed = g_resumed;
    g_resumed = false;
    return resumed;
}

void application_account_images_release() noexcept {
    release_images();
    release_sweep();
}

}
#endif
