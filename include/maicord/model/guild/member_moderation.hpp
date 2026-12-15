#pragma once

#include "maicord/model/guild/permission_compute.hpp"

namespace maicord {
struct GuildMemberStore;

enum ModerationAction : u8 {
    moderation_action_nickname = 1u << 0,
    moderation_action_timeout = 1u << 1,
    moderation_action_end_timeout = 1u << 2,
    moderation_action_kick = 1u << 3,
    moderation_action_ban = 1u << 4,
    // Set by the caller from moderation_can_disconnect and moderation_move_targets: they depend on the member's
    // voice channel.
    moderation_action_disconnect = 1u << 5,
    moderation_action_move = 1u << 6,
};

// Why a held permission cannot be used against this target.
enum class ModerationBlock : u8 {
    none,
    unresolved,      // permissions or the target's roles are not known yet
    target_owner,
    hierarchy,       // the target's highest role is not below ours
    target_admin,    // administrators cannot be timed out
    two_factor,      // guild requires two-factor and this account lacks it
};

// `visible` lists actions backed by a held permission; `allowed` is the
// subset that passes ownership, hierarchy and two-factor gating now.
struct ModerationCapabilities {
    u8 visible;
    u8 allowed;
    ModerationBlock block;
    bool self_target;
    bool target_timed_out;
    // Editing one's own nickname uses the self route.
    bool nickname_self;
};

// Pure resolution over the state and member caches. now_seconds is Unix time.
ModerationCapabilities moderation_capabilities(const ChatStateStore& state,
                                               const GuildMemberStore& members, u64 guild_id,
                                               u64 target_user_id, u64 now_seconds) noexcept;
// Disconnect from voice (a member PATCH with a null channel_id) needs View Channel and Move Members in the
// guild voice or stage channel that the member is in. The role order does not apply to it. As in the
// official client, the menu never offers it on the own row.
bool moderation_can_disconnect(const ChatStateStore& state, u64 guild_id, u64 channel_id,
                               u64 target_user_id) noexcept;
// Move to: the other guild voice and stage channels that the member can be moved to from channel_id, in channel
// list order. Moving needs what Disconnect needs, and View Channel, Connect and Move Members in the new channel
// (Discord API, Modify Guild Member). Fills at most output.count IDs (the first ones) and returns their count.
u32 moderation_move_targets(const ChatStateStore& state, u64 guild_id, u64 channel_id, u64 target_user_id,
                            Slice<u64> output) noexcept;
// Whether the member can be moved from channel_id to target_channel_id (a channel moderation_move_targets can list).
bool moderation_can_move(const ChatStateStore& state, u64 guild_id, u64 channel_id, u64 target_channel_id,
                         u64 target_user_id) noexcept;

inline constexpr u32 kModerationTimeoutChoices[] = {60, 300, 600, 3'600, 86'400, 604'800};
inline constexpr u32 kModerationBanDeleteChoices[] = {0, 3'600, 21'600, 43'200, 86'400, 259'200, 604'800};
// The ban dialog: its "Reason for Ban" options (the last is "Other"), its
// "Delete Message History" labels for kModerationBanDeleteChoices and the
// default, Previous Hour.
inline constexpr u32 kModerationBanReasonCount = 4;
inline constexpr u32 kModerationBanReasonOther = 3;
inline constexpr u32 kModerationBanDeleteDefault = 1;
inline constexpr char kModerationBanReasons[] = "Suspicious or spam account\0" "Compromised or hacked account\0"
                                                "Breaking server rules\0" "Other\0";
inline constexpr char kModerationBanDeleteLabels[] = "Keep All\0" "Previous Hour\0" "Previous 6 Hours\0"
                                                     "Previous 12 Hours\0" "Previous 24 Hours\0" "Previous 3 Days\0"
                                                     "Previous 7 Days\0";
// The reason a ban sends: the typed text under Other once something was
// typed, "other" under Other otherwise, an option's own text, and "" with
// nothing chosen (~0u).
Utf8View moderation_ban_reason(u32 choice, bool typed, Utf8View text) noexcept;

} // namespace maicord
