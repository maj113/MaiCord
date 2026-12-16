#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
struct StableStorage;
enum class MessageNotificationLevel : u8 { all, mentions, none, inherit };
enum MessageNotificationField : u16 {
    notification_level = 1, notification_muted = 2, notification_mute_end = 4,
    notification_suppress_everyone = 8, notification_suppress_roles = 16,
    notification_mobile_push = 32, notification_flags = 64,
    // Guild rows only: "Hide muted channels" (hide_muted_channels); on the touch shell also the highlight level
    // (notify_highlights) and "Mute New Events" (mute_scheduled_events), which its Notification Settings page shows.
    notification_hide_muted = 128, notification_highlights = 256, notification_mute_events = 512,
};
inline constexpr u16 kMessageNotificationChannelFields = 127;
// end_ms == 0 means indefinite/reset when the end field is present. Missing
// end field preserves the old value; missing mute_config is not null.
struct MessageNotificationSetting {
    u64 mute_end_ms;
    u32 flags;
    u16 fields;
    MessageNotificationLevel level;
    bool muted, suppress_everyone, suppress_roles, mobile_push, hide_muted_channels;
#if defined(MAICORD_TOUCH_SHELL)
    bool mute_scheduled_events;
    // Userdoccers' highlight level: 0 DEFAULT (as ENABLED), 1 DISABLED ("Suppress Highlights"), 2 ENABLED.
    u8 notify_highlights;
#endif
};
struct MessageNotificationGuildSetting { u64 guild_id; MessageNotificationSetting setting; bool incomplete; };
struct MessageNotificationOverride { u64 guild_id, channel_id; MessageNotificationSetting setting; };
struct MessageNotificationThreadSetting { u64 guild_id, thread_id; MessageNotificationSetting setting; };
struct MessageNotificationStore {
    Slice<MessageNotificationGuildSetting> guilds;
    Slice<MessageNotificationOverride> overrides;
    Slice<MessageNotificationThreadSetting> threads;
    StableStorage* banks; // guilds, overrides, threads: backs the slices on demand; null: fully writable
    u32 guild_count, override_count, thread_count, revision;
    bool complete;
};
enum class MessageNotificationApplyError : u8 { none, input, duplicate, capacity };
void message_notifications_initialize(MessageNotificationStore*,
    Slice<MessageNotificationGuildSetting>, Slice<MessageNotificationOverride>,
    Slice<MessageNotificationThreadSetting>, StableStorage* banks = nullptr) noexcept;
// Source slices must be immutable and disjoint from active store memory. All
// admission/reservation completes before publication. Full entries replace
// their override set; partial READY preserves entries omitted from the packet.
// Every entry applies, as the official client applies each USER_GUILD_SETTINGS_UPDATE: an entry's version counts its
// own server's changes only, so no version orders entries of different servers.
MessageNotificationApplyError message_notifications_apply_settings(MessageNotificationStore*,
    ConstSlice<MessageNotificationGuildSetting>, ConstSlice<MessageNotificationOverride>, bool partial) noexcept;
MessageNotificationApplyError message_notifications_upsert_thread(MessageNotificationStore*,
    const MessageNotificationThreadSetting&) noexcept;
void message_notifications_remove_thread(MessageNotificationStore*, u64 thread_id) noexcept;
void message_notifications_remove_guild(MessageNotificationStore*, u64 guild_id) noexcept;
void message_notifications_clear(MessageNotificationStore*) noexcept;
// Existing known scopes keep working when an omitted scope cannot be admitted.
// Unknown IDs mark the implicit default projection incomplete, without evicting
// a known row; callers may recover via a later full READY/settings entry.
void message_notifications_mark_incomplete(MessageNotificationStore*, u64 guild_id) noexcept;
const MessageNotificationGuildSetting* message_notifications_guild(const MessageNotificationStore&, u64) noexcept;
const MessageNotificationOverride* message_notifications_override(const MessageNotificationStore&, u64, u64) noexcept;
const MessageNotificationThreadSetting* message_notifications_thread(const MessageNotificationStore&, u64) noexcept;
bool message_notification_muted(const MessageNotificationSetting&, u64 now_ms) noexcept;
bool message_notifications_guild_muted(const MessageNotificationStore&, u64 guild_id, u64 now_ms) noexcept;
// A channel override (own or category) mute; guild 0 holds direct messages.
bool message_notifications_override_muted(const MessageNotificationStore&, u64 guild_id, u64 channel_id,
                                          u64 now_ms) noexcept;
// Earliest finite mute end still ahead of now across every scope; 0 if none.
u64 message_notifications_next_mute_expiry(const MessageNotificationStore&, u64 now_ms) noexcept;
// The official client's unread setting, which applies under its new notification settings (account flag
// USE_NEW_NOTIFICATIONS), for a server channel that is neither a thread nor a conversation (those show every unread):
// the channel's override flags decide, then its category's, then the server's; without one, a notification level of
// All Messages (channel, category, server, then guild_default) shows every unread and any other level mentions only.
// True when the channel counts as unread only with a mention.
bool message_notifications_unreads_mentions_only(const MessageNotificationStore&, u64 guild_id, u64 channel_id,
                                                 u64 category_id, MessageNotificationLevel guild_default) noexcept;

enum class MessageNotificationStatus : u8 { unknown, online, idle, dnd, invisible, offline };
enum MessageNotificationGlobalField : u8 { notification_quiet = 1, notification_focus_expiry = 2,
    notification_status = 4, notification_status_expiry = 8 };
#if defined(MAICORD_TOUCH_SHELL)
// The account's Reaction Notifications (PreloadedUserSettings notifications.reaction_notifications) plus one, for
// Android's reaction notifications; unknown until the notifications group arrives.
enum class MessageNotificationReactions : u8 { unknown, all, direct_only, never };
#endif
struct MessageNotificationGlobal {
    u64 focus_expires_ms, status_expires_ms;
    u8 fields;
    bool quiet;
    MessageNotificationStatus status;
#if defined(MAICORD_TOUCH_SHELL)
    MessageNotificationReactions reactions;
#endif
};
void message_notifications_apply_global(MessageNotificationGlobal*, const MessageNotificationGlobal&, bool partial) noexcept;

// A set gate bit rejects. A known clear bit (known_gates) differs from an
// unknown gate. Callers need only the gates applicable to the message kind.
enum MessageNotificationGate : u32 {
    notification_gate_blocked = 1u << 0, notification_gate_ignored = 1u << 1,
    notification_gate_spammer = 1u << 2, notification_gate_managed = 1u << 3,
    notification_gate_lurking = 1u << 4, notification_gate_request = 1u << 5,
    notification_gate_own_activity = 1u << 6, notification_gate_active_application = 1u << 7,
    notification_gate_rpc_suppressed = 1u << 8, notification_gate_restricted_hours = 1u << 9,
    notification_gate_required_action = 1u << 10, notification_gate_streamer = 1u << 11,
    notification_gate_overlay = 1u << 12, notification_gate_changelog = 1u << 13,
    notification_gate_age_access = 1u << 14,
    notification_gate_interaction_relationship = 1u << 15,
};
struct MessageNotificationPolicyInput {
    const MessageNotificationStore* settings;
    u64 self_id, author_id, guild_id, channel_id, parent_id, category_id, now_ms;
    MessageNotificationGlobal global;
    u32 message_flags, gates, known_gates;
    u16 message_type;
    u8 channel_type;
    MessageNotificationLevel guild_default;
    bool ready, live, duplicate, identities_known, roles_known, type_known;
    bool guild_default_known, direct_mention, everyone_mention;
    bool role_mention, self_role_mention; // The message mentions a role; one of them is the user's.
    bool focused, selected, sidebar_selected, current_voice_channel;
    bool self_mentionable_system;
};
enum class MessageNotificationReason : u8 { eligible, unknown, not_live, duplicate, silent,
    self, special, dnd, quiet, muted, nothing, not_opted_in, selected, not_mentioned, not_joined };
enum class MessageNotificationScopeMode : u8 { generic, message_thread };
struct MessageNotificationScope {
    MessageNotificationReason reason;
    MessageNotificationLevel level;
    bool suppress_everyone, suppress_roles;
};
// generic resolves the level channel -> immediate parent -> guild/default, with
// mute and opt-in checked on the guild, channel and immediate parent.
// message_thread also requires a joined thread: explicit thread flags set the
// level, otherwise parent -> category -> guild/default, and the category mute applies.
MessageNotificationScope message_notification_scope_resolve(const MessageNotificationPolicyInput&,
    MessageNotificationScopeMode = MessageNotificationScopeMode::message_thread) noexcept;
// Valid known UNKNOWN status projects ONLINE while connected. Missing fields
// remain unknown; finite status/focus expiries only transform known fields.
MessageNotificationGlobal message_notification_effective_global(const MessageNotificationGlobal&,u64 now_ms,
    bool connected) noexcept;
// Admission is independent of desktop/sound device output booleans. Callers
// choose their exact required gate mask.
MessageNotificationReason message_notification_admit(const MessageNotificationPolicyInput&,u32 required_gates) noexcept;
enum class MessageReadBadge : u8 { none, mention, low_importance };
// Read-state automations use relationship, mention and mute facts only. Device
// output, focus, quiet mode, silent messages and popup admission do not apply.
MessageReadBadge message_read_badge(const MessageNotificationPolicyInput&,
                                    bool mention_on_all_messages) noexcept;
} // namespace maicord
