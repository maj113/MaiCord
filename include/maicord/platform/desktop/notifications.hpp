#pragma once
#include "maicord/core/slice.hpp"
#include "maicord/platform/window/window.hpp"

#include "maicord/sys/com.hpp"
#if defined(__ANDROID__)
#include "maicord/sys/android/jni.hpp"
#endif

namespace maicord {
inline constexpr u32 kDesktopNotificationXmlBytes = 4096;
inline constexpr u32 kDesktopNotificationActivationCapacity = 8;
enum class DesktopNotificationError : u8 { none, invalid_input, capacity, memory, apartment, identity, transport, closed };
struct DesktopNotificationResult {
    DesktopNotificationError error{};
    u32 native_error{};
    bool ok() const noexcept { return error == DesktopNotificationError::none; }
};
struct DesktopNotificationActivation { u64 profile_id{}, channel_id{}, message_id{}; };
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
// Android's notification channel of a notification: the user sets each one's sound, importance and visibility. A
// message, mention or direct message joins its conversation's notification; a reaction to the user's message and a
// friend request (or its accept) each show alone. A friend request's target names no channel: its message_id is the
// user, and its tap opens the friends list.
enum class DesktopNotificationKind : u8 { message, mention, direct, reaction, friend_request };
#endif
struct DesktopNotificationPayload {
    DesktopNotificationActivation target;
    Utf8View title, body;
    // URI of an already-written local file for this account. The caller keeps the
    // file until OS history no longer needs it. No download or media cache is created.
    Utf8View avatar_file_uri;
    bool silent{};
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
    // Android posts one MessagingStyle notification per conversation: its name ("Server #channel", a group's name;
    // empty for a direct message) and the message's channel.
    Utf8View conversation;
    // The conversation's picture: a file URI of the server's or group's icon, else the initials drawn in its place (a
    // server's acronym); both empty in a direct message, whose picture is the author's avatar, and in a group without
    // an icon, which shows its members.
    Utf8View conversation_icon_uri, conversation_initials;
    DesktopNotificationKind kind{};
#endif
};
struct DesktopNotificationXml { char bytes[kDesktopNotificationXmlBytes]; u32 count{}; };
struct DesktopNotificationConfig {
    ConstSlice<wchar_t> app_id;
    GUID activator_id{};
    // Posted when an activation or history request is queued for the UI thread (wake_notifications).
    Waker wake{};
};
struct DesktopNotifications { void* runtime{}; };
// deferred: nothing shown yet, the system waits for the user (Android's notification permission); the platform's wake
// comes with the answer, and the caller shows the notification again then.
enum class DesktopNotificationShowState : u8 { submitted, failed, retry_required, deferred };
struct DesktopNotificationShowResult {
    DesktopNotificationShowState state{DesktopNotificationShowState::failed};
    DesktopNotificationResult result{DesktopNotificationError::closed,0};
};
// Pure conversion: rejects invalid UTF-8/XML controls and overflow.
// Policy must redact spoilers/NUL and select eligible messages before this call.
DesktopNotificationResult desktop_notification_xml(const DesktopNotificationPayload&, DesktopNotificationXml*) noexcept;
bool desktop_notification_activation_parse(ConstSlice<wchar_t>, DesktopNotificationActivation*) noexcept;
bool desktop_notification_activation_format(DesktopNotificationActivation, Slice<wchar_t>, u32*) noexcept;
bool desktop_notification_hex_id(u64, Slice<wchar_t>) noexcept;
// Call on the UI thread. Register early, before account/renderer startup, so a cold
// COM launch can answer Windows. No worker, timer or polling loop is created.
DesktopNotificationResult desktop_notifications_initialize(DesktopNotifications*, const DesktopNotificationConfig&) noexcept;
// Pure result classification; recoverable disconnection is not submission.
DesktopNotificationShowState desktop_notification_show_state(DesktopNotificationResult) noexcept;
// Makes zero or one IToastNotifier::Show call, including on every failure path.
// A recoverable disconnect drops the cached broker/snapshot refs and returns retry;
// the caller revalidates the copied intent on a later loop turn (at most 2 attempts).
// Submitted does not prove a displayed banner.
DesktopNotificationShowResult desktop_notifications_show_once(DesktopNotifications*, const DesktopNotificationPayload&) noexcept;
DesktopNotificationResult desktop_notifications_remove_message(DesktopNotifications*, DesktopNotificationActivation) noexcept;
// Windows groups a toast by its channel: one call withdraws the channel's toasts.
DesktopNotificationResult desktop_notifications_remove_channel(DesktopNotifications*, u64 profile, u64 channel) noexcept;
// Windows: every toast of the app (one profile notifies at a time).
DesktopNotificationResult desktop_notifications_remove_profile(DesktopNotifications*, u64 profile) noexcept;
// OS NotificationSetting enum value; Enabled does not promise a visible banner.
DesktopNotificationResult desktop_notifications_setting(DesktopNotifications*, u32*) noexcept;
DesktopNotificationResult desktop_notifications_set_wake(DesktopNotifications*, const Waker& wake) noexcept;
bool desktop_notifications_take_activation(DesktopNotifications*, DesktopNotificationActivation*) noexcept;
void desktop_notifications_discard_activations(DesktopNotifications*) noexcept;
// Call on the same UI thread. Clears the wake target/queue, revokes the factory and
// balances its COM apartment initialization. An outstanding COM callback keeps its own
// inert state alive.
void desktop_notifications_release(DesktopNotifications*) noexcept;
#if defined(__ANDROID__)
// The activity's onRequestPermissionsResult (MainActivity.onPermissionsResult): the deferred notification is shown or,
// when the user refused, dropped at the wake this posts.
void desktop_notifications_permission_answered() noexcept;
// The notification permission's request at once, for a switch the user turned on with the activity in front: true while
// the request waits for the answer (desktop_notifications_android_asking); false when the permission is granted, the
// activity is not in front or the request could not start.
bool desktop_notifications_android_ask() noexcept;
bool desktop_notifications_android_asking() noexcept;
// The broadcasts of a notification's Reply and Mark as Read (android/java/.../Broadcasts.java): the intent's longs
// "profile", "channel" and "message" name the message (desktop_notifications_android_target reads them), RemoteInput's
// result "reply" holds the reply's text.
inline constexpr char kDesktopNotificationReply[] = "io.github.maj113.MaiCord.REPLY";
inline constexpr char kDesktopNotificationRead[] = "io.github.maj113.MaiCord.READ";
DesktopNotificationActivation desktop_notifications_android_target(jobject intent) noexcept;
// The intents MainActivity.onOpen brings that are not a notification's (a share, a link): given to `route` on the main
// thread, as they arrive. Set before the activity's first onOpen (inside its onCreate).
void desktop_notifications_android_route(void (*route)(jobject intent) noexcept) noexcept;
// The system's settings page of one conversation's notifications (sound, vibration, priority, bubble): its own channel,
// made from its kind's channel the first time. The activity starts it: true when it did.
bool desktop_notifications_android_conversation_settings(u64 profile, u64 channel,
                                                         DesktopNotificationKind kind) noexcept;
#endif
}
