// The wake and the activation queue of the notifications of Linux and Android, included inside namespace maicord by
// linux/notifications.cpp and android/notifications.cpp after their Runtime (wake, activations, activation_count) and
// runtime_of.

DesktopNotificationResult desktop_notifications_set_wake(DesktopNotifications* notifications,
                                                         const Waker& wake) noexcept {
    Runtime* runtime = runtime_of(notifications);
    if (!runtime) return {DesktopNotificationError::closed, 0};
    runtime->wake = wake;
    return {};
}

bool desktop_notifications_take_activation(DesktopNotifications* notifications,
                                           DesktopNotificationActivation* activation) noexcept {
    Runtime* runtime = runtime_of(notifications);
    if (!runtime || !runtime->activation_count) return false;
    *activation = runtime->activations[0];
    for (u32 i = 1; i < runtime->activation_count; ++i)
        runtime->activations[i - 1] = runtime->activations[i];
    --runtime->activation_count;
    return true;
}

void desktop_notifications_discard_activations(DesktopNotifications* notifications) noexcept {
    if (Runtime* runtime = runtime_of(notifications)) runtime->activation_count = 0;
}
