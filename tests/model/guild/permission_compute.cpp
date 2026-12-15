#include "maicord/model/guild/permission_compute.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace permission_compute_test {

constexpr u64 kGuild = 100, kOwner = 1, kSelf = 7, kOther = 8;
constexpr u64 kRoleModerator = 10, kRoleAdmin = 11, kRoleBanner = 12;
constexpr PermissionSet kEveryone = kPermissionViewChannel | kPermissionSendMessages | kPermissionReadMessageHistory |
                                    kPermissionChangeNickname;

RoleRecord role(u64 id, PermissionSet permissions, u32 position = 1) noexcept {
    RoleRecord value{};
    value.id = id;
    value.guild_id = kGuild;
    value.permissions = permissions;
    value.position = position;
    return value;
}

void test_vectors() noexcept {
    const RoleRecord roles[] = {
        role(kGuild, kEveryone, 0),
        role(kRoleModerator, kPermissionManageMessages | kPermissionKickMembers, 5),
        role(kRoleAdmin, kPermissionAdministrator, 9),
        role(kRoleBanner, kPermissionBanMembers | kPermissionAttachFiles, 3),
    };
    const PermissionOverwriteRecord overwrites[] = {
        {kGuild, 0, kPermissionSendMessages, 0},
        {kRoleModerator, kPermissionSendMessages, kPermissionReadMessageHistory | kPermissionAttachFiles, 0},
        {kRoleBanner, kPermissionAttachFiles, 0, 0},
        {kSelf, kPermissionReadMessageHistory, kPermissionManageMessages, 1},
        {kOther, kPermissionAdministrator, 0, 0}, // a role overwrite for an ID nobody holds
    };
    const PermissionGuild guild{kGuild, kOwner, {roles, 4}, false};
    const PermissionOptions plain{};
    const ConstSlice<PermissionOverwriteRecord> channel{overwrites, 5};

    const PermissionMember owner{kOwner, {}, 0};
    check(permission_compute(guild, owner, {}, plain) == kPermissionAll &&
              permission_compute(guild, owner, channel, plain) == kPermissionAll,
          "permission compute: the owner holds every bit at guild and channel level");

    const u64 admin_roles[] = {kRoleAdmin};
    const PermissionMember admin{kOther, {admin_roles, 1}, 0};
    check(permission_compute(guild, admin, channel, plain) == kPermissionAll,
          "permission compute: administrator ignores every channel overwrite");

    const PermissionMember plain_member{kOther, {}, 0};
    check(permission_compute_base(guild, plain_member) == kEveryone &&
              permission_compute(guild, plain_member, channel, plain) == (kEveryone & ~kPermissionSendMessages),
          "permission compute: everyone role and everyone overwrite apply without roles");

    const u64 moderator_roles[] = {kRoleModerator, 999'999};
    const PermissionMember self{kSelf, {moderator_roles, 2}, 0};
    const PermissionSet base = kEveryone | kPermissionManageMessages | kPermissionKickMembers;
    check(permission_compute_base(guild, self) == base,
          "permission compute: base is the union of everyone and assigned roles; unknown IDs are ignored");
    const PermissionSet expected = (base & ~kPermissionManageMessages) | kPermissionSendMessages |
                                   kPermissionReadMessageHistory;
    check(permission_compute(guild, self, channel, plain) == expected,
          "permission compute: everyone deny, then role allow, then member allow/deny in service order");

    const u64 both_roles[] = {kRoleModerator, kRoleBanner};
    const PermissionMember both{kOther, {both_roles, 2}, 0};
    check((permission_compute(guild, both, channel, plain) & kPermissionAttachFiles) != 0,
          "permission compute: role allow aggregate wins over another role's deny");

    const u64 now = 1'000'000;
    const PermissionMember timed{kSelf, {moderator_roles, 2}, now + 60};
    const PermissionMember expired{kSelf, {moderator_roles, 2}, now};
    check(permission_compute(guild, timed, channel, {now, false}) ==
                  (expected & kPermissionTimeoutAllowedMask) &&
              permission_compute(guild, timed, {}, {now, false}) == (base & kPermissionTimeoutAllowedMask) &&
              permission_compute(guild, timed, channel, plain) == expected &&
              permission_compute(guild, expired, channel, {now, false}) == expected,
          "permission compute: an active timeout keeps only view and history at guild and channel level; "
          "expired or clockless timeouts are not masked");
    const PermissionMember timed_admin{kOther, {admin_roles, 1}, now + 60};
    check(permission_compute(guild, timed_admin, channel, {now, false}) == kPermissionAll,
          "permission compute: administrators are never timeout-masked");
    const PermissionOverwriteRecord admin_allow[] = {
        {kSelf, kPermissionAdministrator | kPermissionManageMessages, 0, 1},
    };
    check(permission_compute_from_base(base, guild, timed, {admin_allow, 1}, {now, false}) ==
              (base | kPermissionAdministrator),
          "permission base: an administrator overwrite prevents the timeout mask without expansion to every bit");
    const PermissionMember quarantined{kSelf, {moderator_roles, 2}, 0, true};
    const PermissionMember quarantined_timed{kSelf, {moderator_roles, 2}, now + 60, true};
    const PermissionMember quarantined_owner{kOwner, {}, now + 60, true};
    const PermissionMember quarantined_admin{kOther, {admin_roles, 1}, now + 60, true};
    const PermissionOverwriteRecord denied_history[] = {{kSelf, kPermissionSendMessages,
                                                        kPermissionReadMessageHistory, 1}};
    check(permission_compute(guild, quarantined, {}, plain) == kPermissionQuarantineAllowedMask &&
              permission_compute(guild, quarantined, channel, plain) == kPermissionQuarantineAllowedMask &&
              permission_compute(guild, quarantined, {denied_history, 1}, plain) ==
                  (kPermissionViewChannel | kPermissionChangeNickname) &&
              permission_compute(guild, quarantined_timed, channel, {now, false}) ==
                  kPermissionTimeoutAllowedMask &&
              permission_compute(guild, quarantined_owner, channel, {now, false}) == kPermissionAll &&
              permission_compute(guild, quarantined_admin, channel, {now, false}) == kPermissionAll,
          "permission compute: clockless quarantine restricts after overwrites, retains nickname without "
          "granting denied permissions, composes with timeout and exempts owners and administrators");

    const PermissionGuild strict{kGuild, kOwner, {roles, 4}, true};
    check(permission_compute(strict, owner, {}, {0, true}) == (kPermissionAll & ~kPermissionElevatedMask) &&
              permission_compute(strict, self, {}, {0, true}) ==
                  (base & ~(kPermissionKickMembers | kPermissionManageMessages)) &&
              permission_compute(strict, self, {}, {0, false}) == base &&
              permission_compute(guild, self, {}, {0, true}) == base,
          "permission compute: the two-factor gate strips elevated bits for everyone including the owner, "
          "only when the guild requires it and the member lacks it");
    // The documented set (Discord developer docs "*" permissions): eleven bits, with webhook, expression and
    // creator-analytics management gated and timeouts (MODERATE_MEMBERS) not.
    check(__builtin_popcountll(kPermissionElevatedMask) == 11 &&
              (kPermissionElevatedMask & (kPermissionManageWebhooks | kPermissionManageExpressions |
                                          kPermissionViewCreatorMonetizationAnalytics)) ==
                  (kPermissionManageWebhooks | kPermissionManageExpressions |
                   kPermissionViewCreatorMonetizationAnalytics) &&
              !(kPermissionElevatedMask & kPermissionModerateMembers) &&
              (permission_compute(strict, owner, {}, {0, true}) & kPermissionModerateMembers),
          "permission compute: the two-factor gate matches the documented set and keeps timeout moderation");
    check(permission_has(kPermissionAdministrator, kPermissionBanMembers) &&
              !permission_has(kPermissionKickMembers, kPermissionKickMembers | kPermissionBanMembers) &&
              !(kPermissionKnownMask & (1ull << 47)) && (kPermissionKnownMask & kPermissionManageOfficialMessages),
          "permission bits: administrator implies everything; known mask skips the unassigned bit");
}

} // namespace permission_compute_test
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_permission_compute_entry) {
    using namespace maicord::permission_compute_test;
    test_vectors();
    ::maicord::test_exit(maicord::g_failures, "permission compute");
}
