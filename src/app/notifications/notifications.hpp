#pragma once
namespace maicord { struct GatewayClientEvent; }
#include "maicord/model/notifications/message_notifications.hpp"
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
#include "maicord/platform/desktop/notifications.hpp"
#endif
namespace maicord { enum class VoiceConnectionSound : u8; enum class MessageMarkdownEntityKind : u8; }
namespace maicord::app_detail {
struct Application;
// A Markdown entity (MessageMarkdownOptions::resolve_entity) by the name notifications show: a user, a channel, a game,
// or a role of the message's server, as in the official client. `context` is a NotificationEntityScope.
struct NotificationEntityScope { Application* app; u64 guild_id; };
Utf8View application_notification_entity(void* context, MessageMarkdownEntityKind kind, u64 id) noexcept;
bool application_notifications_initialize(Application*) noexcept;
void application_notifications_attach_window(Application*) noexcept;
void application_notifications_gateway(Application*, const GatewayClientEvent&, ConstSlice<u8>) noexcept;
void application_notifications_message(void*, const GatewayClientEvent&, ConstSlice<u8>) noexcept;
MessageReadBadge application_notifications_read_badge(void*, const GatewayClientEvent&,
                                                      ConstSlice<u8>) noexcept;
void application_notifications_drain(Application*) noexcept;
bool application_notifications_can_pop(Application*) noexcept;
bool application_notifications_gateway_pending(const Application*) noexcept;
// Absolute GetTickCount64 deadline; zero when idle, disconnected or audio-full.
u64 application_notifications_next_wake(const Application*) noexcept;
void application_notifications_wake(Application*) noexcept;
void application_notifications_selection(Application*) noexcept;
void application_notifications_ack(Application*, u64 channel_id) noexcept;
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
// A notification's Reply (`text` sent to its channel) or Mark as Read (Broadcasts.java on Android), for the active
// account only; the conversation's notification goes either way. False when the send or the read was refused.
bool application_notifications_answer(Application*, DesktopNotificationActivation target, bool reply,
                                      Utf8View text) noexcept;
// The next account stop is a switch's: the account's shown notifications stay (Discord's app keeps them), and a tap
// on one switches back.
void application_notifications_keep_shown(Application*) noexcept;
#endif
#if defined(MAICORD_ACCOUNT_IMAGE)
// The account image's copy of what READY gave the owner (the server-confirmed settings, the global status and the
// admission scopes): a session resumed from the image brings no READY. Writes the bytes to `output` when it is not
// null and returns their count; zero while the owner holds no READY of the active account.
u32 application_notifications_image(const Application*, u8* output) noexcept;
// The image's bytes for `profile`'s next session: the owner holds them unarmed until that session's RESUMED (which
// arms it as a READY would); a READY replaces them. False for bytes of another layout or damaged ones.
bool application_notifications_restore_image(Application*, u64 profile, ConstSlice<u8> image) noexcept;
#endif
void application_notifications_account_stop(Application*) noexcept;
void application_notifications_release(Application*) noexcept;
void application_notifications_prepare_shutdown(Application*) noexcept;
void application_notifications_settings_refresh(Application*) noexcept;
// Voice connection sounds go through the notification sound worker. While they are on, the worker stays on with
// message sounds off. The voice pump sets the switch on each turn.
void application_notifications_voice_sounds(Application*, bool enabled) noexcept;
// Plays a voice connection sound at volume_percent (1..100) of the message alerts' gain. Nothing plays while voice
// sounds are off, while Streamer Mode silences sounds or while the worker is full.
void application_notifications_voice_sound(Application*, VoiceConnectionSound, u32 volume_percent) noexcept;
bool application_notifications_setup(Application*) noexcept;
Utf8View application_notifications_status(const Application*) noexcept;
#if defined(__ANDROID__)
// Android blocks MaiCord's notifications (the permission refused or the app's notifications turned off), as the last
// application_notifications_settings_refresh saw it.
bool application_notifications_blocked(const Application*) noexcept;
// The Enable Notifications switch turned on: asks for the notification permission while it is missing
// (desktop_notifications_android_ask). The answer's wake reads Android's setting again, which redraws the page.
bool application_notifications_ask(Application*) noexcept;
#endif
// Server-confirmed notification settings; null before the first READY.
const MessageNotificationStore* application_notifications_store(const Application*) noexcept;
// The account's notification settings separate unreads from notifications (USE_NEW_NOTIFICATIONS): channels follow
// their unread setting (message_notifications_unreads_mentions_only). A change bumps the store's revision.
bool application_notifications_unread_settings(const Application*) noexcept;
// Replaces one guild's settings (channel 0) or one channel override with a
// local projection until the next USER_GUILD_SETTINGS_UPDATE. Other overrides
// of the guild are kept. Pending previews are dropped like any settings change.
bool application_notifications_project(Application*, u64 guild_id, u64 channel_id,
                                       const MessageNotificationSetting&) noexcept;
}
