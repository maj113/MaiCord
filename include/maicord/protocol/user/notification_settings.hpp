#pragma once
#include "maicord/core/json_reader.hpp"
#include "maicord/model/notifications/message_notifications.hpp"
namespace maicord {
inline constexpr u32 kNotificationSettingsMaximumBytes = 128 * 1024;
enum class NotificationSettingsDecodeError : u8 { none, input, json, duplicate, field, capacity, protobuf, base64 };
// override_count overrides kept; dropped malformed overrides and ignored malformed values (counts for the log).
struct NotificationSettingsPacket { u32 override_count, dropped, ignored; u64 version; bool version_known; };
// Expects one USER_GUILD_SETTINGS_UPDATE entry. Output slices are caller
// staging storage and may be dirty after failure; packet stays unpublished.
NotificationSettingsDecodeError decode_notification_settings(const JsonIndexedDocument&, JsonValue,
    Slice<MessageNotificationGuildSetting>, Slice<MessageNotificationOverride>,
    NotificationSettingsPacket*) noexcept;
NotificationSettingsDecodeError decode_notification_thread(const JsonIndexedDocument&, JsonValue,
    u64 fallback_guild_id, MessageNotificationThreadSetting*, u64 fallback_thread_id) noexcept;
// Whole canonical base64 is validated first. Protobuf reads virtual decoded
// bytes with a single cached quartet: no decoded scratch bank or copy.
NotificationSettingsDecodeError decode_notification_global_base64(Utf8View, MessageNotificationGlobal*) noexcept;
} // namespace maicord
