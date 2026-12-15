#include "maicord/protocol/gateway/presence.hpp"
#include "maicord/protocol/user/self_status_settings.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/core/memory.hpp"
#include "gateway/self_status_owner.hpp"

namespace maicord {
void test_gateway_self_status(void (*check)(bool, const char*) noexcept) noexcept {
    u8 wire[512]{};
    auto result = gateway_write_presence_update({0, GatewayUserStatus::invisible, false, false}, nullptr, nullptr,
                                                {wire, sizeof(wire)});
    check(result.ok() && utf8_equal({reinterpret_cast<const char*>(wire), result.bytes},
        utf8_literal("{\"op\":3,\"d\":{\"status\":\"invisible\",\"since\":0,\"activities\":[],\"afk\":false}}")),
        "self status: opcode3 Invisible is explicit desired status rather than Offline presence");

    constexpr u8 original_group[] = {
        10,10,10,6,'o','n','l','i','n','e',72,1, // status with unknown wrapper field9
        18,3,10,1,'X',                         // opaque custom status
        26,2,8,1,                             // game visibility
        33,1,0,0,0,0,0,0,0,                   // expiry
        42,4,8,123,72,2,                      // creation with unknown wrapper field9
        232,1,3};                             // unknown group field29
    u8 proto[128]{8,1,90,static_cast<u8>(sizeof(original_group))};
    copy_bytes(proto + 4, original_group, sizeof(original_group));
    u8 group[512]{};
    // Settings arrive as base64; encode raw protobuf fixtures first.
    const auto decode_raw = [](ConstSlice<u8> raw, Slice<u8> output, SelfStatusSettingsProjection* out) noexcept {
        char text[256]{};
        const auto base = base64_encode(raw, {text, sizeof(text)});
        return base.ok() ? self_status_settings_decode_base64({text, base.bytes}, output, out)
                         : SelfStatusSettingsError::input;
    };
    SelfStatusSettingsProjection projection{};
    check(decode_raw({proto, 4 + sizeof(original_group)}, {group, sizeof(group)}, &projection) ==
              SelfStatusSettingsError::none && projection.present && projection.known &&
              projection.status == GatewayUserStatus::online && projection.expires_at_ms == 1 &&
              projection.created_at_ms == 123 && projection.group_bytes == sizeof(original_group) &&
              bytes_equal(group, original_group, sizeof(original_group)),
          "self status: real settings field11 extracts status/expiry/creation and retains opaque siblings");
    u8 changed[512]{};
    const auto written = self_status_settings_write_status({group, projection.group_bytes}, GatewayUserStatus::invisible,
                                                           1'234'567, {changed, sizeof(changed)});
    SelfStatusSettingsProjection updated{};
    check(written.ok() && self_status_settings_project({changed, written.bytes}, &updated) && updated.known &&
              updated.status == GatewayUserStatus::invisible && updated.expires_at_ms == 0 &&
              updated.created_at_ms == 1'234'567,
          "self status: the rewritten group changes the status and createdAt and clears the expiry, as desktop does");
    const auto contains = [&](const u8* data, u32 count) noexcept {
        for (u32 i = 0; i + count <= updated.group_bytes; ++i)
            if (bytes_equal(changed + i, data, count)) return true;
        return false;
    };
    const u8 custom[]{18,3,10,1,'X'}, visible[]{26,2,8,1}, opaque[]{232,1,3}, wrapper_unknown[]{72,1};
    check(contains(custom, sizeof(custom)) && contains(visible, sizeof(visible)) && contains(opaque, sizeof(opaque)) &&
              contains(wrapper_unknown, sizeof(wrapper_unknown)),
          "self status: replacement group retains custom status/game visibility/unknown group and wrapper fields");
    const u8 missing[]{8,1}, empty[]{90,0}, invalid[]{90,2,10,5};
    check(decode_raw({missing, sizeof(missing)}, {group, sizeof(group)}, &projection) ==
              SelfStatusSettingsError::none && !projection.present && !projection.known &&
          decode_raw({empty, sizeof(empty)}, {group, sizeof(group)}, &projection) ==
              SelfStatusSettingsError::none && projection.present && !projection.known,
          "self status: missing and empty authoritative group remain unknown rather than fabricated Online");
    group[0] = 88; const auto prior = projection;
    check(decode_raw({invalid, sizeof(invalid)}, {group, sizeof(group)}, &projection) ==
              SelfStatusSettingsError::protobuf && group[0] == 88 && projection.present == prior.present &&
          self_status_settings_decode_base64(utf8_literal("*AAA"), {group, sizeof(group)}, &projection) ==
              SelfStatusSettingsError::base64,
          "self status: malformed protobuf/base64 cannot replace previous projection or opaque group");
    check(decode_raw({proto, 4 + sizeof(original_group)}, {group, 1}, &projection) ==
              SelfStatusSettingsError::capacity && group[0] == 88,
          "self status: bounded extraction reports capacity before copying any partial group");

    GatewaySelfStatusOwner owner{};
    check(gateway_self_status_initialize(&owner, 7, {0, GatewayUserStatus::online, false, false}) &&
              !owner.authoritative && gateway_self_status_bind(&owner, 9),
          "self status: Identify seed never masquerades as saved desired status");
    // Saved settings without a status (Userdoccers: "unknown" by default) confirm nothing, but the user's
    // choice is still written from an empty group.
    u8 chosen_group[64]{};
    const auto chosen = self_status_settings_write_status({group, 0}, GatewayUserStatus::dnd, 5,
                                                          {chosen_group, sizeof(chosen_group)});
    SelfStatusSettingsProjection saved{};
    check(chosen.ok() && self_status_settings_project({chosen_group, chosen.bytes}, &saved) && saved.known &&
              saved.status == GatewayUserStatus::dnd,
          "self status: an unknown saved status still takes and saves the user's choice");
    gateway_self_status_observe(&owner, GatewayUserStatus::idle);
    check(owner.authoritative && owner.desired.status == GatewayUserStatus::idle && !gateway_self_status_bind(&owner, 10),
          "self status: the observed status is the session's, for its own user only");
    const u64 original_revision = owner.revision;
    gateway_self_status_observe(&owner, GatewayUserStatus::idle);
    check(owner.revision == original_revision, "self status: an unchanged status coalesces");
    gateway_self_status_admit(&owner, owner.revision, 100);
    gateway_self_status_observe(&owner, GatewayUserStatus::dnd);
    gateway_self_status_complete(&owner);
    check(gateway_self_status_pending(owner) && owner.desired.status == GatewayUserStatus::dnd &&
              owner.transmitted_revision != owner.revision,
          "self status: old inFlight completion cannot consume newer desired choice");
    for (u32 i = 1; i < 5; ++i) gateway_self_status_admit(&owner, owner.revision, 100 + i);
    check(gateway_self_status_deadline(&owner, 20'099) == 20'100,
          "self status: sixth presence frame waits for exact oldest send plus20seconds");
    gateway_self_status_reset_connection(&owner);
    check(gateway_self_status_pending(owner) && gateway_self_status_deadline(&owner, 20'099) == 20'100 &&
              gateway_self_status_deadline(&owner, 20'100) == 0,
          "self status: reconnect reapplies latest desired state without resetting presence rate window");

    // A RESUME of an account image's session: the status that session published, which nothing sends again.
    GatewaySelfStatusOwner resumed{};
    check(gateway_self_status_initialize(&resumed, 7, {0, GatewayUserStatus::online, false, false}) &&
              gateway_self_status_resume(&resumed, 9, GatewayUserStatus::dnd) && resumed.self_user_id == 9 &&
              resumed.authoritative && resumed.desired.status == GatewayUserStatus::dnd &&
              !gateway_self_status_pending(resumed),
          "self status: a resumed session keeps the status it published");
    GatewaySelfStatusOwner other{};
    check(gateway_self_status_initialize(&other, 7, {0, GatewayUserStatus::online, false, false}) &&
              gateway_self_status_bind(&other, 10) && !gateway_self_status_resume(&other, 9, GatewayUserStatus::idle) &&
              !other.authoritative && other.self_user_id == 10,
          "self status: a resumed status binds its own user only");
}
} // namespace maicord
