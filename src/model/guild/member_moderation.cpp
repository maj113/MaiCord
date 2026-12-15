#include "maicord/model/guild/member_moderation.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/model/guild/channel_reorder.hpp"
#include "maicord/model/guild/role_policy.hpp"
#include "maicord/model/guild/member_store.hpp"

namespace maicord {

ModerationCapabilities moderation_capabilities(const ChatStateStore& state,
                                               const GuildMemberStore& members, u64 guild_id,
                                               u64 target_user_id, u64 now_seconds) noexcept {
    ModerationCapabilities result{};
    const auto* guild = chat_state_store_find_guild(state, guild_id);
    const u64 self = state.self_user_id;
    if (!guild || guild->unavailable || !self || !target_user_id) {
        result.block = ModerationBlock::unresolved;
        return result;
    }
    result.self_target = target_user_id == self;
    const auto* target = guild_member_store_find(members, guild_id, target_user_id);
    result.target_timed_out = target && target->communication_disabled_known &&
                              target->communication_disabled_until > now_seconds;
    if (!guild->permissions_resolved || !guild->owner_id) {
        result.block = ModerationBlock::unresolved;
        return result;
    }

    // Our own permissions without the two-factor strip, so held-but-gated
    // actions stay visible and explain themselves.
    u64 self_roles[kGuildRoleMaximum];
    const u32 self_count = chat_state_store_self_role_ids(state, guild_id, {self_roles, kGuildRoleMaximum});
    const PermissionGuild scope = chat_state_store_permission_guild(state, guild_id);
    const PermissionMember me{self, {self_roles, self_count}, 0,
                              guild_self_quarantined(guild->settings)};
    const PermissionSet mine = permission_compute(scope, me, {}, {0, false});
    const bool owner = guild->owner_id == self;
    const bool mfa_blocked = chat_state_store_self_mfa_blocked(state, guild_id);

    if (result.self_target) {
        const bool nickname = permission_has(mine, kPermissionChangeNickname) ||
                              permission_has(mine, kPermissionManageNicknames);
        result.visible = result.allowed = nickname ? moderation_action_nickname : 0;
        result.nickname_self = nickname;
        return result;
    }

    if (permission_has(mine, kPermissionManageNicknames)) result.visible |= moderation_action_nickname;
    if (permission_has(mine, kPermissionModerateMembers))
        result.visible |= result.target_timed_out ? moderation_action_timeout | moderation_action_end_timeout
                                                  : moderation_action_timeout;
    if (permission_has(mine, kPermissionKickMembers)) result.visible |= moderation_action_kick;
    if (permission_has(mine, kPermissionBanMembers)) result.visible |= moderation_action_ban;
    if (!result.visible) return result;

    if (target_user_id == guild->owner_id) {
        result.block = ModerationBlock::target_owner;
        return result;
    }
    // Bans need no membership; the hierarchy applies only to current members.
    const bool member_known = target && guild_member_store_role_ids_known(*target);
    if (!owner) {
        if (!member_known) {
            result.block = ModerationBlock::unresolved;
            return result;
        }
        const ConstSlice<u64> target_roles = guild_member_store_role_ids(members, *target);
        const auto* mine_top = chat_state_store_highest_role(state, guild_id, {self_roles, self_count});
        const auto* their_top = chat_state_store_highest_role(state, guild_id, target_roles);
        const bool above = mine_top && (!their_top || role_rank_above(*mine_top, their_top->position,
                                                                             their_top->id));
        if (!above) {
            result.block = ModerationBlock::hierarchy;
            return result;
        }
    }
    u8 allowed = result.visible;
    if (member_known) {
        const PermissionMember them{target_user_id, guild_member_store_role_ids(members, *target), 0};
        if (permission_compute_base(scope, them) & kPermissionAdministrator) {
            allowed &= static_cast<u8>(~moderation_action_timeout);
            result.block = ModerationBlock::target_admin;
        }
    } else if (allowed & moderation_action_timeout) {
        allowed &= static_cast<u8>(~moderation_action_timeout);
        result.block = ModerationBlock::unresolved;
    }
    if (mfa_blocked) {
        allowed &= static_cast<u8>(moderation_action_nickname);
        result.block = ModerationBlock::two_factor;
    }
    result.allowed = allowed;
    return result;
}

bool moderation_can_disconnect(const ChatStateStore& state, u64 guild_id, u64 channel_id,
                               u64 target_user_id) noexcept {
    const auto* channel = guild_id && channel_id ? chat_state_store_find_channel(state, channel_id) : nullptr;
    constexpr PermissionSet needed = kPermissionViewChannel | kPermissionMoveMembers;
    return target_user_id && target_user_id != state.self_user_id && channel && channel->guild_id == guild_id &&
           channel_is_voice_chat(channel->type) && channel->permissions_resolved &&
           (channel->effective_permissions & needed) == needed;
}

namespace {
bool move_target(const ChannelRecord& channel, u64 guild_id, u64 channel_id) noexcept {
    constexpr PermissionSet needed = kPermissionViewChannel | kPermissionConnect | kPermissionMoveMembers;
    return channel.guild_id == guild_id && channel.id != channel_id && channel_is_voice_chat(channel.type) &&
           channel.permissions_resolved && (channel.effective_permissions & needed) == needed;
}
} // namespace

u32 moderation_move_targets(const ChatStateStore& state, u64 guild_id, u64 channel_id, u64 target_user_id,
                            Slice<u64> output) noexcept {
    if (!moderation_can_disconnect(state, guild_id, channel_id, target_user_id)) return 0;
    u32 count = 0;
    for (const auto* channel = chat_state_store_first_guild_channel(state, guild_id); channel;
         channel = chat_state_store_next_guild_channel(state, *channel))
        if (move_target(*channel, guild_id, channel_id)) count = channel_list_insert(state, *channel, output, count);
    return count;
}

bool moderation_can_move(const ChatStateStore& state, u64 guild_id, u64 channel_id, u64 target_channel_id,
                         u64 target_user_id) noexcept {
    const auto* target = target_channel_id ? chat_state_store_find_channel(state, target_channel_id) : nullptr;
    return target && move_target(*target, guild_id, channel_id) &&
           moderation_can_disconnect(state, guild_id, channel_id, target_user_id);
}

static_assert(name_list_count(kModerationBanReasons) == kModerationBanReasonCount);
static_assert(name_list_count(kModerationBanDeleteLabels) == sizeof(kModerationBanDeleteChoices) / sizeof(u32));

Utf8View moderation_ban_reason(u32 choice, bool typed, Utf8View text) noexcept {
    if (choice == kModerationBanReasonOther) return typed ? text : utf8_literal("other");
    return choice < kModerationBanReasonCount ? name_list_at(kModerationBanReasons, choice) : Utf8View{"", 0};
}

} // namespace maicord
