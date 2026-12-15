// platform/desktop/notifications.hpp on Linux: the toasts are org.freedesktop.Notifications messages (or the portal's
// in a sandbox) over platform/dbus/notifications.hpp. The calls keep their Windows meaning: show_once makes at most one
// Notify call, the removals close what is still shown, and a click on a toast becomes an activation the UI thread takes
// after the wake. Everything runs on the UI thread, inside the session bus processing, so nothing here locks. The
// Windows side keeps the history of the Action Center (at most 20 toasts of the app); Linux servers do not expose one,
// so the shown toasts of this process (the last kToasts) are what the removals reach, and a channel keeps at most
// kChannelToasts of them open, as in Electron.
#include "maicord/platform/desktop/notifications.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/platform/dbus/file_chooser.hpp"
#include "maicord/platform/dbus/notifications.hpp"
#include "maicord/platform/window/wayland.hpp"

namespace maicord {
namespace {

constexpr u32 kToasts = 64;
constexpr u32 kTitleBytes = 1024;
constexpr u32 kBodyBytes = 4096;
constexpr u32 kIconBytes = 1024;
constexpr u32 kChannelToasts = 20;

struct Toast {
    u64 cookie; // zero: the slot is free
    DesktopNotificationActivation target;
    u32 id; // the server's, once it said so
    bool close_requested;
};

struct Runtime {
    Toast toasts[kToasts];
    DesktopNotificationActivation activations[kDesktopNotificationActivationCapacity];
    u32 activation_count;
    Waker wake;
    u64 next_cookie;
    bool initialized;
};
Runtime g_runtime{};

Runtime* runtime_of(DesktopNotifications* notifications) noexcept {
    return notifications->runtime == &g_runtime && g_runtime.initialized ? &g_runtime : nullptr;
}

bool same_message(const DesktopNotificationActivation& a, const DesktopNotificationActivation& b) noexcept {
    return a.profile_id == b.profile_id && a.channel_id == b.channel_id && a.message_id == b.message_id;
}

Toast* find(Runtime* runtime, u64 cookie) noexcept {
    for (Toast& toast : runtime->toasts)
        if (cookie && toast.cookie == cookie) return &toast;
    return nullptr;
}

// The slot of a new toast: a free one, else the oldest, whose toast stops being tracked (it stays on screen).
Toast* claim(Runtime* runtime) noexcept {
    Toast* oldest = &runtime->toasts[0];
    for (Toast& toast : runtime->toasts) {
        if (!toast.cookie) return &toast;
        if (toast.cookie < oldest->cookie) oldest = &toast;
    }
    return oldest;
}

// Closes a toast now, or when the server names it.
void close_toast(Toast* toast) noexcept {
    toast->close_requested = true;
    if (toast->id) dbus::notification_close(toast->id);
}

// Closes every toast that `match` accepts. A toast that never got an id is forgotten when it arrives.
template <typename Match> void close_where(Runtime* runtime, Match match) noexcept {
    for (Toast& toast : runtime->toasts)
        if (toast.cookie && match(toast)) close_toast(&toast);
}

void on_event(void* context, const dbus::NotificationEvent& event) noexcept {
    auto* runtime = static_cast<Runtime*>(context);
    Toast* toast = find(runtime, event.cookie);
    if (!toast) return;
    switch (event.kind) {
    case dbus::NotificationEventKind::shown:
        toast->id = event.id;
        if (toast->close_requested) dbus::notification_close(event.id);
        break;
    case dbus::NotificationEventKind::action:
        // The server's activation token for the click lets the compositor give the window the focus.
        window_wayland_activate(event.activation_token);
        if (runtime->activation_count < kDesktopNotificationActivationCapacity)
            runtime->activations[runtime->activation_count++] = toast->target;
        if (runtime->wake.window) window_post(runtime->wake, 0, 0);
        break;
    case dbus::NotificationEventKind::closed:
    case dbus::NotificationEventKind::failed:
        reset_value(toast);
        break;
    }
}

bool text_valid(Utf8View text) noexcept {
    for (u32 i = 0; i < text.bytes; ++i)
        if (!text.data[i]) return false;
    return utf8_validate(text).valid;
}

} // namespace

DesktopNotificationShowState desktop_notification_show_state(DesktopNotificationResult result) noexcept {
    // A bus that is gone is not retried within a turn: the next toast finds the bus again by itself.
    return result.ok() ? DesktopNotificationShowState::submitted : DesktopNotificationShowState::failed;
}

DesktopNotificationResult desktop_notifications_initialize(DesktopNotifications* notifications,
                                                           const DesktopNotificationConfig& config) noexcept {
    reset_value(&g_runtime);
    g_runtime.wake = config.wake;
    g_runtime.initialized = true;
    notifications->runtime = &g_runtime;
    dbus::notifications_set_handler(on_event, &g_runtime);
    return {};
}

DesktopNotificationShowResult desktop_notifications_show_once(DesktopNotifications* notifications,
                                                              const DesktopNotificationPayload& payload) noexcept {
    DesktopNotificationShowResult shown;
    Runtime* runtime = runtime_of(notifications);
    if (!runtime) return shown;
    if (!payload.title.bytes || !text_valid(payload.title) || !text_valid(payload.body)) {
        shown.result = {DesktopNotificationError::invalid_input, 0};
        return shown;
    }
    if (payload.title.bytes >= kTitleBytes || payload.body.bytes >= kBodyBytes) {
        shown.result = {DesktopNotificationError::capacity, 0};
        return shown;
    }
    char title[kTitleBytes], body[kBodyBytes], icon[kIconBytes];
    copy_bytes(title, payload.title.data, payload.title.bytes);
    title[payload.title.bytes] = 0;
    if (payload.body.bytes) copy_bytes(body, payload.body.data, payload.body.bytes);
    body[payload.body.bytes] = 0;
    const Utf8View avatar = payload.avatar_file_uri;
    const bool has_icon = dbus::file_uri_to_path(avatar.data, avatar.bytes, icon, kIconBytes);

    Toast* toast = claim(runtime);
    reset_value(toast);
    toast->cookie = ++runtime->next_cookie;
    toast->target = payload.target;
    dbus::NotificationRequest request{};
    request.summary = title;
    request.body = payload.body.bytes ? body : nullptr;
    request.icon = has_icon ? icon : nullptr;
    request.category = "im.received";
    request.desktop_entry = "io.github.maj113.MaiCord";
    request.default_action = true;
    request.silent = payload.silent;
    request.cookie = toast->cookie;
    if (!dbus::notification_show(request)) {
        reset_value(toast);
        shown.result = {DesktopNotificationError::transport, 0};
        return shown;
    }
    // The 21st toast of a channel closes the channel's oldest.
    Toast* oldest = nullptr;
    u32 open = 0;
    for (Toast& other : runtime->toasts) {
        if (!other.cookie || other.close_requested || other.target.profile_id != payload.target.profile_id ||
            other.target.channel_id != payload.target.channel_id)
            continue;
        ++open;
        if (!oldest || other.cookie < oldest->cookie) oldest = &other;
    }
    if (open > kChannelToasts) close_toast(oldest);
    shown.state = DesktopNotificationShowState::submitted;
    shown.result = {};
    return shown;
}

DesktopNotificationResult desktop_notifications_remove_message(DesktopNotifications* notifications,
                                                               DesktopNotificationActivation target) noexcept {
    Runtime* runtime = runtime_of(notifications);
    if (!runtime) return {DesktopNotificationError::closed, 0};
    close_where(runtime, [&](const Toast& toast) noexcept { return same_message(toast.target, target); });
    return {};
}

DesktopNotificationResult desktop_notifications_remove_channel(DesktopNotifications* notifications, u64 profile,
                                                               u64 channel) noexcept {
    Runtime* runtime = runtime_of(notifications);
    if (!runtime) return {DesktopNotificationError::closed, 0};
    close_where(runtime, [&](const Toast& toast) noexcept {
        return toast.target.profile_id == profile && toast.target.channel_id == channel;
    });
    return {};
}

DesktopNotificationResult desktop_notifications_remove_profile(DesktopNotifications* notifications,
                                                               u64 profile) noexcept {
    Runtime* runtime = runtime_of(notifications);
    if (!runtime) return {DesktopNotificationError::closed, 0};
    close_where(runtime, [&](const Toast& toast) noexcept { return toast.target.profile_id == profile; });
    return {};
}

DesktopNotificationResult desktop_notifications_setting(DesktopNotifications* notifications, u32* setting) noexcept {
    if (!runtime_of(notifications) || !setting) return {DesktopNotificationError::invalid_input, 0};
    // The NotificationSetting values: 0 enabled; 1 disabled for the application, which is what no server is.
    *setting = dbus::notification_backend() == dbus::NotificationBackend::none ? 1 : 0;
    return {};
}

#include "notification_activations.inc"

void desktop_notifications_release(DesktopNotifications* notifications) noexcept {
    if (!runtime_of(notifications)) return;
    dbus::notifications_set_handler(nullptr, nullptr);
    reset_value(&g_runtime);
    notifications->runtime = nullptr;
}

} // namespace maicord
