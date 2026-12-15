// Server banners in Gateway guild records (GUILD_CREATE/UPDATE and READY properties): the banner is stored, kept,
// cleared, and a malformed one is dropped without rejecting the guild.
#include "maicord/app/gateway/chat_state_dispatch.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord::guild_banner_test {
constexpr Utf8View kStill = utf8_literal("0123456789abcdef0123456789abcdef");
constexpr Utf8View kAnimated = utf8_literal("a_0123456789abcdef0123456789abcdef");

GatewayClientEvent event;
ConstSlice<u8> payload;
u32 scratch[16384];
char storage[64 * 1024];
GatewayClientDispatchRouteResult route(Utf8View name, Utf8View data) noexcept {
    event = {};
    payload = {};
    GatewayEnvelope envelope{};
    envelope.opcode = 0;
    envelope.has_event_name = true;
    envelope.event_name = {name, 0, false};
    envelope.data = {data, 0, JsonValueKind::object};
    return gateway_client_route_dispatch(envelope, {scratch, 16384}, 64, {storage, sizeof(storage)}, {}, 7, &event,
                                         &payload);
}

void test_gateway() noexcept {
    static GuildRecord guilds[2];
    static ChannelRecord channels[4];
    static u16 guild_order[2], channel_order[4];
    static u8 names[4096];
    static RoleRecord roles[8];
    static PermissionOverwriteRecord overwrites[4];
    static ChatStateStore store;
    store = {};
    u64 ids[8]{};
    const bool bound = chat_state_store_initialize(&store, {guilds, 2}, {guild_order, 2}, {channels, 4},
                                                   {channel_order, 4}, {names, sizeof(names)}) &&
                       chat_state_store_bind_permissions(&store, {roles, 8}, {overwrites, 4});
    store.self_user_id = 7;
    const auto created = route(
        utf8_literal("GUILD_CREATE"),
        utf8_literal(R"({"id":"10","name":"Banner","owner_id":"1","icon":"0123456789abcdef0123456789abcdef",)"
                     R"("banner":"a_0123456789abcdef0123456789abcdef","features":["ANIMATED_BANNER","BANNER"],)"
                     R"("roles":[{"id":"10","name":"@everyone","permissions":"1024"},)"
                     R"({"id":"11","name":"Mods","permissions":"8"}],)"
                     R"("members":[{"user":{"id":"7","username":"me"},"roles":["11"]}],)"
                     R"("channels":[{"id":"20","type":0,"name":"general","position":0}]})"));
    Utf8View banner{}, icon{};
    const bool decoded = created.ok() && event.dispatch_kind == GatewayClientDispatchKind::guild_create &&
                         event.state.guild_banner == 35 &&
                         gateway_client_event_guild_banner(event, payload, &banner) &&
                         utf8_equal(banner, kAnimated) && gateway_client_event_guild_icon(event, payload, &icon) &&
                         utf8_equal(icon, kStill) && (event.state.upload_features & guild_record_animated_banner);
    const auto applied = chat_state_apply_gateway_event(&store, event, payload, {ids, 8});
    const auto* guild = chat_state_store_find_guild(store, 10);
    check(bound && decoded && applied.ok() && guild &&
              utf8_equal(chat_state_store_guild_banner_hash(*guild), kAnimated) &&
              utf8_equal(chat_state_store_guild_icon_hash(*guild), kStill) &&
              (guild->upload_features & guild_record_animated_banner) &&
              chat_state_store_find_role(store, 10, 11) && chat_state_store_find_channel(store, 20),
          "gateway: GUILD_CREATE stores the banner beside the icon; roles and channels after it still parse");
    const auto renamed = route(
        utf8_literal("GUILD_UPDATE"),
        utf8_literal(R"({"id":"10","name":"Renamed","owner_id":"1","icon":null,"features":[],)"
                     R"("roles":[{"id":"10","name":"@everyone","permissions":"1024"}]})"));
    const bool kept_key = renamed.ok() && !event.state.guild_banner &&
                          !gateway_client_event_guild_banner(event, payload, &banner);
    const auto kept = chat_state_apply_gateway_event(&store, event, payload, {ids, 8});
    guild = chat_state_store_find_guild(store, 10);
    check(kept_key && kept.ok() && guild && utf8_equal(chat_state_store_guild_banner_hash(*guild), kAnimated) &&
              !(guild->upload_features & guild_record_animated_banner),
          "gateway: an update without a banner key keeps the stored banner");
    const auto cleared = route(utf8_literal("GUILD_UPDATE"),
                               utf8_literal(R"({"id":"10","name":"Renamed","owner_id":"1","banner":null,)"
                                            R"("roles":[{"id":"10","name":"@everyone","permissions":"1024"}]})"));
    const bool null_decoded = cleared.ok() && event.state.guild_banner == 1 &&
                              gateway_client_event_guild_banner(event, payload, &banner) && !banner.bytes;
    const auto applied_null = chat_state_apply_gateway_event(&store, event, payload, {ids, 8});
    guild = chat_state_store_find_guild(store, 10);
    check(null_decoded && applied_null.ok() && guild && !chat_state_store_guild_banner_hash(*guild).bytes,
          "gateway: a null banner clears it");
    const auto nested = route(
        utf8_literal("GUILD_CREATE"),
        utf8_literal(R"({"id":"12","properties":{"name":"Nested","owner_id":"1",)"
                     R"("banner":"0123456789abcdef0123456789abcdef"},)"
                     R"("roles":[{"id":"12","name":"@everyone","permissions":"0"}],)"
                     R"("members":[{"user":{"id":"7","username":"me"},"roles":[]}],"channels":[]})"));
    const auto applied_nested = chat_state_apply_gateway_event(&store, event, payload, {ids, 8});
    const auto* nested_guild = chat_state_store_find_guild(store, 12);
    check(nested.ok() && applied_nested.ok() && nested_guild &&
              utf8_equal(chat_state_store_guild_banner_hash(*nested_guild), kStill),
          "gateway: a READY-style properties object carries the banner");
    const auto odd = route(utf8_literal("GUILD_UPDATE"),
                           utf8_literal(R"({"id":"12","name":"Nested","owner_id":"1","banner":"not a hash",)"
                                        R"("roles":[{"id":"12","name":"@everyone","permissions":"0"}]})"));
    const auto applied_odd = chat_state_apply_gateway_event(&store, event, payload, {ids, 8});
    nested_guild = chat_state_store_find_guild(store, 12);
    const auto shaped = route(utf8_literal("GUILD_UPDATE"),
                              utf8_literal(R"({"id":"12","name":"Nested","owner_id":"1","banner":{"x":1},)"
                                           R"("roles":[{"id":"12","name":"@everyone","permissions":"0"}]})"));
    check(odd.ok() && applied_odd.ok() && nested_guild && !chat_state_store_guild_banner_hash(*nested_guild).bytes &&
              shaped.ok() && !event.state.guild_banner,
          "gateway: a malformed banner is dropped without rejecting the guild");
    const auto channel = route(utf8_literal("CHANNEL_UPDATE"),
                               utf8_literal(R"({"id":"20","guild_id":"10","type":0,"name":"general","banner":"x"})"));
    check(channel.ok() && !event.state.guild_banner, "gateway: channel records never carry a banner");
}
} // namespace maicord::guild_banner_test

extern "C" __declspec(noreturn) void WINAPI maicord_guild_banner_entry() noexcept {
    maicord::guild_banner_test::test_gateway();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
