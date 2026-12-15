#pragma once

#include "maicord/core/utf.hpp"

namespace maicord {

enum class GatewayCommandError : u8 {
    none,
    invalid_input,
    invalid_utf8,
    value_too_large,
    output_too_small,
};

using GatewayCommandWriteResult = ByteResult<GatewayCommandError>;

struct GatewayResume {
    Utf8View token;
    Utf8View session_id;
    u64 sequence;
};

inline constexpr u32 kGatewayMemberSubscriptionMaximumRanges = 5;
struct GatewayMemberSubscriptionRange {
    u32 first;
    u32 last;
};

// The five most recent channels of a guild stay subscribed and are all written
// in every frame, most recent first.
inline constexpr u32 kGatewayGuildSubscriptionMaximumChannels = 5;
inline constexpr u32 kGatewayGuildSubscriptionMaximumMembers = 50;
struct GatewayChannelSubscription {
    u64 channel_id;
    GatewayMemberSubscriptionRange ranges[kGatewayMemberSubscriptionMaximumRanges];
    u32 range_count;
};

struct GatewayGuildSubscription {
    u64 guild_id;
    u64 channel_id;
    bool typing;
    bool activities;
    bool threads;
    // 1 to 5 ascending ranges of at most 100 rows (member_list_subscription_viewport), unless omit_channel_ranges.
    // With the account image, channel_id 0 (and no ranges) withdraws the guild's ranges: an empty channels map.
    GatewayMemberSubscriptionRange ranges[kGatewayMemberSubscriptionMaximumRanges];
    u32 range_count;
    // A present field replaces the thread interest stored for the guild; zero writes an empty [].
    u64 thread_id;
    // Set only by the worker's thread owner (gateway_subscription_thread_owner_prepare): another guild, and then
    // thread_member_lists_present is true.
    u64 clear_thread_guild_id;
    bool thread_member_lists_present;
    // Thread-only and members-only frames omit channels: channel_id, range_count and channel_count are zero.
    bool omit_channel_ranges;
    // Releasing interest keeps the guild's existing feature flags.
    bool omit_features;
    // The guild's other remembered channels after channel_id, most recent
    // first; each keeps at least one range.
    GatewayChannelSubscription channels[kGatewayGuildSubscriptionMaximumChannels - 1];
    u32 channel_count;
    // A present list replaces the users the client follows in the guild (their presence and member updates
    // arrive without a member list range); empty unsubscribes. At most 50, the client's own bound.
    bool members_present;
    u32 member_count;
    u64 members[kGatewayGuildSubscriptionMaximumMembers];
};

// The desktop client's capabilities with channel obfuscation off (1734653). It includes AUTH_TOKEN_REFRESH (bit 8):
// READY may carry a replacement token, which the client adopts for the Gateway, REST and its saved profile.
inline constexpr u32 kGatewayUserCapabilitiesDefault = 1'734'653;
inline constexpr u32 kGatewayUserMaximumCommandBytes = 4'096;

inline constexpr u32 kGatewayGuildMemberRequestMaximum = 100;
inline constexpr u32 kGatewayGuildMemberQueryMaximumBytes = 100;
// channel_id scopes queued UI interest; it is not sent in opcode 8.
struct GatewayGuildMemberRequest {
    u64 guild_id;
    u64 channel_id;
    u64 nonce;
    u64 user_ids[kGatewayGuildMemberRequestMaximum];
    u32 user_count;
    // A name search instead (user_count zero, limit 1-100): opcode 8 carries
    // "query" (UTF-8, possibly empty) and "limit" in place of user_ids.
    u32 limit;
    u32 query_bytes;
    char query[kGatewayGuildMemberQueryMaximumBytes];
};
constexpr bool gateway_guild_member_request_is_query(const GatewayGuildMemberRequest& request) noexcept {
    return request.user_count == 0 && request.limit != 0;
}
bool gateway_guild_member_request_valid(const GatewayGuildMemberRequest&) noexcept;
GatewayCommandWriteResult gateway_write_guild_member_request(const GatewayGuildMemberRequest&,
                                                             Slice<u8> output) noexcept;
inline constexpr u32 kGatewayUserMaximumTokenBytes = 2 * 1024;
inline constexpr u32 kGatewayUserMaximumOperatingSystemBytes = 32;
inline constexpr u32 kGatewayUserMaximumBrowserBytes = 64;
inline constexpr u32 kGatewayUserMaximumLocaleBytes = 32;
inline constexpr u32 kGatewayUserMaximumUserAgentBytes = 512;
inline constexpr u32 kGatewayUserMaximumVersionBytes = 64;
inline constexpr u32 kGatewayUserMaximumReleaseChannelBytes = 32;
inline constexpr u32 kGatewayUserMaximumArchitectureBytes = 16;
inline constexpr u32 kGatewayUserLaunchIdBytes = 36;
// The Linux desktop client's window_manager and distro text, and its runtime_environment and display_server.
inline constexpr u32 kGatewayUserMaximumHostBytes = 256;
inline constexpr u32 kGatewayUserMaximumRuntimeBytes = 32;
#if defined(__ANDROID__)
// The Android client's device and device_model_name: system property values (PROP_VALUE_MAX less its terminator).
inline constexpr u32 kGatewayUserMaximumDeviceBytes = 91;
#endif

enum class GatewayUserStatus : u8 {
    online,
    idle,
    dnd,
    invisible,
    // Presence only: the desktop client's status before its first session of the launch is open.
    unknown,
};
// Gateway/settings wire name; empty for an unknown value.
constexpr Utf8View gateway_user_status_name(GatewayUserStatus status) noexcept {
    switch (status) {
    case GatewayUserStatus::online: return utf8_literal("online");
    case GatewayUserStatus::idle: return utf8_literal("idle");
    case GatewayUserStatus::dnd: return utf8_literal("dnd");
    case GatewayUserStatus::invisible: return utf8_literal("invisible");
    case GatewayUserStatus::unknown: return utf8_literal("unknown");
    default: return {};
    }
}

// The client properties a user session reports, in the order the desktop
// client sends them (linux_desktop selects the Linux client's; Android writes the Android client's object). Identify
// and the X-Super-Properties header carry the same object.
inline constexpr u32 kGatewayUserMaximumAppStateBytes = 16;
struct GatewayUserProperties {
    Utf8View operating_system;
    Utf8View browser;
    Utf8View release_channel;
    Utf8View client_version;
    Utf8View os_version;
    Utf8View os_arch;
    Utf8View app_arch;
    Utf8View system_locale;
    Utf8View client_launch_id;
    Utf8View browser_user_agent;
    Utf8View browser_version;
    Utf8View os_sdk_version;
#if defined(__ANDROID__)
    // The Android client's number is its versionCode times 10^8.
    u64 client_build_number;
#else
    u32 client_build_number;
#endif
    // The desktop host's native build; zero omits it.
    u32 native_build_number;
    // Per-launch UUID; empty omits it.
    Utf8View launch_signature;
    // Added at request time after launch_signature: the heartbeat session, then the
    // app state; an empty value is omitted. A normal identify always carries the
    // heartbeat session, as null while there is none.
    Utf8View client_heartbeat_session_id;
    Utf8View client_app_state;
    // The Linux desktop client's object: os_sdk_version is not sent, and window_manager, distro, runtime_environment
    // and display_server follow browser_version (an empty one is omitted).
    bool linux_desktop;
    Utf8View window_manager;
    Utf8View distro;
    Utf8View runtime_environment;
    Utf8View display_server;
    // Windows only: the build's update revision (UBR), after browser_version; empty omits it.
    Utf8View os_build_revision;
#if defined(__ANDROID__)
    // The Android client's device (Build.DEVICE), device_model_name (Build.MODEL) and device_vendor_id (a random UUID
    // the install keeps). Its object has no os_arch, app_arch or native_build_number, and an empty browser_user_agent
    // and browser_version.
    Utf8View device;
    Utf8View device_model_name;
    Utf8View device_vendor_id;
#endif
};

// Writes the properties object, or with a null output measures it. Every
// required string must be non-empty, valid UTF-8 and within its limit (host
// strings from the system). A short output gets output_too_small and no bytes.
GatewayCommandWriteResult gateway_write_user_properties(const GatewayUserProperties& properties,
                                                        const Slice<u8>& output) noexcept;

// Normal-user Gateway v9 fresh-session Identify. It has no application intents/shard
// tuple and claims no cached versions. Use the same client compatibility
// properties as REST; client_build_number describes that protocol profile,
// independently of MaiCord's binary version.
//
// The desktop page fast-connects only when it loads with a stored token: that
// launch's first identify carries token, capabilities, the reduced properties
// (no launch signature, heartbeat session or app state; the page's
// own client_launch_id) with is_fast_connect:true, and client_state; no presence,
// compress or QoS token. Every other identify (after an interactive sign-in, a
// re-identify) is the normal one: the full properties with the current
// client_app_state (replacing the request-time one in place), is_fast_connect:false
// and gateway_connect_reasons (empty writes "COLD_START"), then the presence,
// compress:false, client_state and the base64 qos_token (empty omits it).
// Both kinds end the properties with the installation_id once the client has
// one (empty omits it): after is_fast_connect, or after gateway_connect_reasons.
inline constexpr u32 kGatewayUserMaximumConnectReasonsBytes = 256;
inline constexpr u32 kGatewayUserMaximumInstallationIdBytes = 64;
struct GatewayUserIdentify {
    Utf8View token;
    GatewayUserProperties properties;
    u64 since_ms;
    GatewayUserStatus status;
    bool has_since;
    bool afk;
    Utf8View client_app_state;
    bool fast_connect;
    Utf8View connect_reasons;
    Utf8View qos_token;
    Utf8View installation_id;
};

GatewayCommandWriteResult gateway_write_user_identify(const GatewayUserIdentify& identify,
                                                      const Slice<u8>& output) noexcept;
GatewayCommandWriteResult gateway_write_resume(const GatewayResume& resume, Slice<u8> output) noexcept;
// Opcode 41, the analytics heartbeat session: {"op":41,"d":{"initialization_timestamp":ms,
// "session_id":uuid,"client_launch_id":uuid}}. Both IDs must be UUIDs.
GatewayCommandWriteResult gateway_write_time_spent_session(u64 initialization_ms, Utf8View session_id,
                                                           Utf8View client_launch_id,
                                                           Slice<u8> output) noexcept;
// Opcode 37. The writer takes the frames that its producers build (the thread member list frame, the member list
// channel memory, the followed users, then the worker's thread owner and shaping) as valid: a nonzero guild,
// distinct nonzero channels and members, at most 5 channels of 1 to 5 ascending ranges, at most 50 members, and at
// least one field to write. Only the output size is checked.
GatewayCommandWriteResult gateway_write_guild_subscriptions_bulk(
    const GatewayGuildSubscription& subscription, Slice<u8> output) noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The rows of one member list range block, as the official client subscribes them (MINIMUM_RANGE).
inline constexpr u32 kGatewayParkedRows = 100;
// A member list the background parks: Discord's clients never drop a channel's member list (a channel with no range
// closes the Gateway with 4002, and an empty channels map leaves the ranges in place), and a later range list replaces
// a channel's ranges. So each of the guild's channels whose list this is gets the one block that starts at
// first_row, a multiple of 100 well past the list's last row: no row there changes. No channel: none is parked.
struct GatewayParkedList {
    u64 guild_id;
    u32 first_row;
    u32 channel_count;
    u64 channel_ids[kGatewayGuildSubscriptionMaximumChannels];
};
// Opcode 37 that empties the subscriptions of `count` distinct nonzero guilds, in the shape Discord's client sends for
// the guilds it stops following when the user goes idle (GuildSubscriptions.get after clearWithoutFlushing): no
// typing, threads, activities, followed members, member updates or thread member lists, and no member list ranges but
// the parked list's block (GatewayParkedList) for its channels.
GatewayCommandWriteResult gateway_write_guild_subscriptions_clear(const u64* guild_ids, u32 count,
                                                                  const GatewayParkedList& parked,
                                                                  Slice<u8> output) noexcept;
#endif

} // namespace maicord
