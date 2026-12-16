#include "maicord/app/gateway/chat_state_dispatch.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/chat_state.hpp"

namespace maicord {
namespace {
struct TopicFixture {
    ChatStateStore state{}; GuildRecord guild{}; ChannelRecord channels[8]{};
    RoleRecord roles[4]{}; PermissionOverwriteRecord overwrites[4]{};
    u16 guild_order[1]{}, channel_order[8]{}; u8 names[2048]{};
    u32 structurals[2048]{}; char payload[4096]{};
    ChannelTopicStore topics{};
    bool apply(Utf8View wire) noexcept {
        GatewayEnvelope envelope{}; bool handled = false;
        GatewayClientEvent event{}; ConstSlice<u8> output{};
        event.kind = GatewayClientEventKind::dispatch;
        if (!gateway_decode_envelope(wire, {structurals, 2048}, 32, &envelope).ok() ||
            !gateway_client_route_state_dispatch(envelope, {structurals, 2048}, 32, {payload, sizeof(payload)}, 1,
                                                 &event, &output, &handled).ok() || !handled)
            return false;
        event.dispatch_payload_bytes = output.count;
        if (!chat_state_apply_gateway_event(&state, event, output, {}).ok()) return false;
        channel_topic_store_apply_gateway_event(&topics, event, output);
        return true;
    }
    bool topic_is(u64 channel, Utf8View expected) const noexcept {
        const Utf8View topic = channel_topic_store_find(topics, 7, channel);
        return topic.bytes == expected.bytes && bytes_equal(topic.data, expected.data, topic.bytes);
    }
};
TopicFixture topic_fixture{};
} // namespace
void test_channel_topics(void (*check)(bool, const char*) noexcept) noexcept {
    auto& f = topic_fixture;
    check(chat_state_store_initialize(&f.state, {&f.guild, 1}, {f.guild_order, 1}, {f.channels, 8}, {f.channel_order, 8},
        {f.names, sizeof(f.names)}) && chat_state_store_bind_permissions(&f.state, {f.roles, 4}, {f.overwrites, 4}),
        "channel topic fixture binds its chat state");
    f.state.self_user_id = 1;
    check(f.apply(utf8_literal(R"({"op":0,"t":"GUILD_CREATE","d":{"id":"7","name":"Guild","owner_id":"1","roles":[{"id":"7","name":"Everyone","permissions":"1024"}],"members":[{"user":{"id":"1"},"roles":[]}],"channels":[{"id":"80","type":0,"name":"general","topic":"Read **the rules** \u2014 <#81>","permission_overwrites":[{"id":"7","type":0,"allow":"0","deny":"0"}]},{"id":"81","type":0,"name":"rules","topic":null,"permission_overwrites":[]},{"id":"82","type":2,"name":"Voice","permission_overwrites":[]},{"id":"83","type":0,"name":"___hidden___","flags":131072,"topic":"___hidden___","permission_overwrites":[]},{"id":"84","type":15,"name":"forum","topic":"Post guidelines","permission_overwrites":[]}],"threads":[{"id":"85","parent_id":"80","type":11,"name":"Thread","topic":"not a channel topic","thread_metadata":{"archived":false}}]}})")),
        "a guild create with channel topics applies");
    const auto* general = chat_state_store_find_channel(f.state, 80);
    check(general && general->overwrite_count == 1 && f.state.overwrite_count == 1,
        "a channel record's permission overwrites still follow its topic");
    check(f.topic_is(80, utf8_literal("Read **the rules** \xE2\x80\x94 <#81>")) && f.topic_is(84, utf8_literal("Post guidelines")) &&
        f.topic_is(81, {}) && f.topic_is(82, {}) && f.topic_is(83, {}) && f.topic_is(85, {}),
        "guild create keeps the text and forum topics and no null, absent, hidden or thread topic");
    check(channel_topic_store_bytes(f.topics) ==
              usize{f.topics.guild_capacity} * sizeof(ChannelTopicGuild) + 2 * 12 + 28 + 15,
        "a stored topic costs 12 bytes plus its text");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"80","guild_id":"7","type":0,"name":"general","topic":"Changed","permission_overwrites":[]}})")) &&
        f.topic_is(80, utf8_literal("Changed")) && f.topic_is(84, utf8_literal("Post guidelines")) &&
        chat_state_store_find_channel(f.state, 80)->overwrite_count == 0,
        "a channel update replaces its topic and its overwrites, leaving the other topics");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"80","guild_id":"7","type":0,"name":"renamed"}})")) &&
        f.topic_is(80, utf8_literal("Changed")), "a channel update without a topic keeps the stored one");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"80","guild_id":"7","type":0,"topic":null}})")) &&
        f.topic_is(80, {}) &&
        f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"81","guild_id":"7","type":0,"topic":"Set"}})")) &&
        f.topic_is(81, utf8_literal("Set")) &&
        f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"81","guild_id":"7","type":0,"topic":""}})")) &&
        f.topic_is(81, {}),
        "a null or empty topic clears it and a new one is stored");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"84","guild_id":"7","type":15,"flags":131072,"topic":"___hidden___"}})")) &&
        f.topic_is(84, {}), "a channel that becomes hidden loses its topic");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_CREATE","d":{"id":"86","guild_id":"7","type":5,"name":"news","topic":"Announcements","permission_overwrites":[]}})")) &&
        f.topic_is(86, utf8_literal("Announcements")) &&
        f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_DELETE","d":{"id":"86","guild_id":"7","type":5}})")) &&
        f.topic_is(86, {}) && f.topics.guild_count == 0,
        "a created channel's topic is stored and its deletion frees the guild's block");
    check(f.apply(utf8_literal(R"({"op":0,"t":"CHANNEL_UPDATE","d":{"id":"80","guild_id":"7","type":0,"topic":"Again"}})")) &&
        f.topics.guild_count == 1 && f.apply(utf8_literal(R"({"op":0,"t":"GUILD_DELETE","d":{"id":"7"}})")) &&
        f.topics.guild_count == 0 && f.topic_is(80, {}), "leaving the guild frees its topics");
    channel_topic_store_clear(&f.topics);
    check(!f.topics.guilds && channel_topic_store_bytes(f.topics) == 0, "clearing frees the store");
}
} // namespace maicord
