#include "gateway/client_internal.hpp"
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/protocol/user/self_status_settings.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/os/wait.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
u32 failures;
void check(bool pass, const char* label) noexcept {
    test_check(&failures, pass, label);
}
Utf8View observation(GatewayUserStatus status, char* output, bool partial = false, bool unrelated = false,
                     bool response = false) noexcept {
    constexpr const char* statuses[] = {"online", "idle", "dnd", "invisible"};
    constexpr u8 lengths[] = {6, 4, 3, 9};
    u8 proto[128]{};
    u32 size = 0;
    if (unrelated) {
        proto[size++] = 8;
        proto[size++] = 1;
    } else {
        const auto n = lengths[static_cast<u8>(status)];
        proto[size++] = 90;
        proto[size++] = static_cast<u8>(n + 9);
        proto[size++] = 10;
        proto[size++] = static_cast<u8>(n + 2);
        proto[size++] = 10;
        proto[size++] = n;
        copy_bytes(proto + size, statuses[static_cast<u8>(status)], n);
        size += n;
        proto[size++] = 18;
        proto[size++] = 3;
        proto[size++] = 10;
        proto[size++] = 1;
        proto[size++] = 'X';
    }
    const auto prefix = response ? utf8_literal("{\"settings\":\"")
                                 : utf8_literal("{\"settings\":{\"type\":1,\"proto\":\"");
    copy_bytes(output, prefix.data, prefix.bytes);
    const auto encoded = base64_encode({proto, size}, {output + prefix.bytes, 256 - prefix.bytes});
    u32 at = prefix.bytes + encoded.bytes;
    const auto suffix = response ? utf8_literal("\"}")
                                 : (partial ? utf8_literal("\"},\"partial\":true}") : utf8_literal("\"},\"partial\":false}"));
    copy_bytes(output + at, suffix.data, suffix.bytes);
    at += suffix.bytes;
    return {output, at};
}
// A user runtime as a READY session leaves it, without a worker or a connection.
bool gateway_self_status_test_create(GatewayClient* client, u64 profile, u64 self) noexcept {
    auto* runtime = commit_pages<GatewayClientRuntime>(kGatewayUserClientRuntimeBytes);
    if (!runtime)
        return false;
    client->runtime = runtime;
    runtime->user =
        reinterpret_cast<GatewayUserRuntime*>(reinterpret_cast<u8*>(runtime) + kGatewayUserRuntimeOffset);
    runtime->user->metadata.profile_id = profile;
    runtime->session.lifecycle.phase = GatewayLifecyclePhase::ready;
    runtime->self_user_id = self;
    gateway_self_status_initialize(&runtime->self_status, profile, {0, GatewayUserStatus::online, false, false});
    gateway_self_status_bind(&runtime->self_status, self);
    client->phase = static_cast<LONG>(GatewayClientPhase::ready);
    return true;
}
// The live session's typed settings dispatch classifier.
bool gateway_self_status_test_observe(GatewayClient* client, Utf8View dispatch) noexcept {
    SelfSettingsJson parsed{};
    return self_settings_json(dispatch, &parsed) &&
           self_settings_dispatch(client, static_cast<GatewayClientRuntime*>(client->runtime), parsed);
}
void gateway_self_status_test_ready(GatewayClient* client, bool ready) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    gateway_self_status_reset_connection(&runtime->self_status);
    runtime->session.lifecycle.phase = ready ? GatewayLifecyclePhase::ready : GatewayLifecyclePhase::awaiting_hello;
    client->phase = static_cast<LONG>(ready ? GatewayClientPhase::ready : GatewayClientPhase::reconnect_wait);
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
}
u32 gateway_self_status_test_group_bytes(const GatewayClient* client) noexcept {
    return static_cast<const GatewayClientRuntime*>(client->runtime)->self_status_group_bytes;
}
void gateway_self_status_test_destroy(GatewayClient* client) noexcept {
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    if (runtime->self_status_group) {
        SecureZeroMemory(runtime->self_status_group, kSelfStatusSettingsMaximumGroupBytes);
        pages_release(runtime->self_status_group);
    }
    SecureZeroMemory(runtime, kGatewayUserClientRuntimeBytes);
    pages_release(runtime);
    reset_value(client);
}
GatewayUserStatus published(const GatewayClient& client) noexcept {
    return gateway_client_self_status_snapshot(&client).status;
}
void run() noexcept {
    GatewayClient client{};
    char json[512]{};
    check(gateway_self_status_test_create(&client, 7, 9),
          "self status runtime: isolated real backend owner creates");
    if (!client.runtime)
        return;
    auto snapshot = gateway_client_self_status_snapshot(&client);
    check(
        !snapshot.authoritative && snapshot.available && gateway_self_status_test_group_bytes(&client) == 0,
        "self status runtime: configuration seed publishes unknown and allocates no opaque settings bank");
    // The status group the settings store holds: the user's choice shows at once.
    u8 idle[128]{}, invisible[128]{};
    const auto idle_bytes = self_status_settings_write_status({}, GatewayUserStatus::idle, 123, {idle, sizeof(idle)});
    check(idle_bytes.ok() && gateway_client_self_status_observe(&client, 7, 9, {idle, idle_bytes.bytes}) &&
              gateway_client_self_status_snapshot(&client).authoritative &&
              published(client) == GatewayUserStatus::idle && gateway_client_self_status_snapshot(&client).pending,
          "self status runtime: the store's status group publishes its status at once");
    const u8 malformed[]{10, 5};
    check(!gateway_client_self_status_observe(&client, 8, 9, {idle, idle_bytes.bytes}) &&
              !gateway_client_self_status_observe(&client, 7, 10, {idle, idle_bytes.bytes}) &&
              !gateway_client_self_status_observe(&client, 7, 9, {malformed, sizeof(malformed)}) &&
              published(client) == GatewayUserStatus::idle,
          "self status runtime: another account or a malformed group changes nothing");
    // A status the server refuses: the store gives the server's group back, and with it the presence.
    const auto invisible_bytes = self_status_settings_write_status({idle, idle_bytes.bytes}, GatewayUserStatus::invisible,
                                                                   124, {invisible, sizeof(invisible)});
    check(invisible_bytes.ok() &&
              gateway_client_self_status_observe(&client, 7, 9, {invisible, invisible_bytes.bytes}) &&
              published(client) == GatewayUserStatus::invisible,
          "self status runtime: a new choice publishes while its save is on its way");
    check(gateway_client_self_status_observe(&client, 7, 9, {idle, idle_bytes.bytes}) &&
              published(client) == GatewayUserStatus::idle,
          "self status runtime: a rejected status reverts the presence to the saved status");
    check(gateway_self_status_test_observe(&client, observation(GatewayUserStatus::dnd, json, true)) &&
              published(client) == GatewayUserStatus::dnd,
          "self status runtime: newer Gateway settings replace the status");
    const auto revision = gateway_client_self_status_snapshot(&client).revision;
    check(gateway_self_status_test_observe(&client, observation(GatewayUserStatus::online, json, true, true)) &&
              gateway_client_self_status_snapshot(&client).revision == revision &&
              published(client) == GatewayUserStatus::dnd,
          "self status runtime: partial unrelated group never destroys saved status");
    const auto ready = gateway_client_self_status_snapshot(&client);
    gateway_self_status_test_ready(&client, false);
    const auto disconnected = gateway_client_self_status_snapshot(&client);
    check(
        !disconnected.available && disconnected.authoritative && disconnected.revision != ready.revision,
        "self status runtime: disconnected controls become unavailable while saved desired state survives");
    gateway_self_status_test_ready(&client, true);
    check(gateway_client_self_status_snapshot(&client).available && published(client) == GatewayUserStatus::dnd,
          "self status runtime: resumed client retains authoritative desired DND");
    check(gateway_self_status_test_observe(
              &client, utf8_literal("{\"settings\":{\"type\":1,\"proto\":\"WgA=\"},\"partial\":true}")) &&
              !gateway_client_self_status_snapshot(&client).authoritative &&
              gateway_client_self_status_snapshot(&client).settings_known,
          "self status runtime: present empty partial group replaces old desired status with unknown");
    check(
        gateway_self_status_test_observe(&client, observation(GatewayUserStatus::invisible, json)) &&
            gateway_client_self_status_snapshot(&client).authoritative && published(client) == GatewayUserStatus::invisible,
        "self status runtime: full saved settings can restore authoritative Invisible after invalidation");
    check(
        gateway_self_status_test_observe(&client, observation(GatewayUserStatus::online, json, false, true)) &&
            !gateway_client_self_status_snapshot(&client).authoritative &&
            gateway_client_self_status_snapshot(&client).settings_known,
        "self status runtime: full READY-style missing status never keeps previous account desired status");
    // No saved status (Userdoccers: "unknown" by default): the user's choice from an empty group makes it known.
    u8 chosen[64]{};
    const auto chosen_bytes = self_status_settings_write_status({}, GatewayUserStatus::dnd, 125, {chosen, sizeof(chosen)});
    check(chosen_bytes.ok() && gateway_client_self_status_observe(&client, 7, 9, {chosen, chosen_bytes.bytes}) &&
              gateway_client_self_status_snapshot(&client).authoritative && published(client) == GatewayUserStatus::dnd,
          "self status runtime: a status chosen while the saved status is unknown becomes the known status");
    gateway_self_status_test_destroy(&client);
    check(!gateway_client_self_status_observe(&client, 7, 9, {chosen, chosen_bytes.bytes}),
          "self status runtime: a retired account takes no late group");
}
} // namespace
// Nothing here sends a request.
RestClientSubmitResult rest_client_submit(RestClient*, const RestClientRequest&) noexcept {
    return {RestClientSubmitError::invalid_input};
}
} // namespace maicord
MAICORD_TEST_ENTRY(maicord_gateway_self_status_runtime_entry) {
    maicord::run();
    maicord::test_exit(maicord::failures, "gateway self status runtime");
}
