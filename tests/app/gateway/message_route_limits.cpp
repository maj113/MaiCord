// Gateway messages whose parts the decoder cannot keep (regression tests): the message still routes and appears in the
// timeline, or the route refuses it whole.
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/chat/message_rich_store.hpp"
#include "../../support/test_check.hpp"
#include "../../support/gateway_message_scratch.hpp"
#include "../../support/message_timeline_fixture.hpp"

namespace maicord::message_route_limits_test {
struct Fixture {
    u64 bulk_ids[kGatewayBulkDeleteMaximumIds];
    u32 structurals[2048];
    char packed[16384];
} fixture{};
bool route(Utf8View json, GatewayClientEvent* event, ConstSlice<u8>* payload) noexcept {
    GatewayEnvelope envelope{};
    return gateway_decode_envelope(json, {fixture.structurals, 2048}, 32, &envelope).ok() &&
           gateway_client_route_dispatch(
               envelope, {fixture.structurals, 2048}, 32, {fixture.packed, sizeof(fixture.packed)},
               {fixture.bulk_ids, kGatewayBulkDeleteMaximumIds}, 42, event, payload, gateway_test_message_scratch())
               .ok();
}
// A message from which a thread was started carries the thread object. A thread name longer than the decoder keeps
// (here 50 three-byte characters, 150 bytes) is dropped with a truncation mark, and the message has no other rich
// data: the timeline with a rich store must still show the message.
void thread_name_message() noexcept {
    static struct : MessageTimelineStorage<4, 1024>, MessageRichStorage<4, 1024> {} f;
    char wire[1024]{};
    u32 used = 0;
    const auto add = [&](const char* part) noexcept {
        while (*part && used + 1 < sizeof(wire)) wire[used++] = *part++;
    };
    add(R"({"op":0,"t":"MESSAGE_CREATE","s":20,"d":{"id":"600","channel_id":"7","author":{"id":"41","username":"a"},)"
        R"("content":"start","timestamp":"2026-10-04T12:00:00Z","flags":32,"thread":{"id":"600","type":11,)"
        R"("guild_id":"9","parent_id":"7","name":")");
    for (u32 i = 0; i < 50; ++i) add("\xE7\xB7\x9A");
    add(R"(","thread_metadata":{"archived":false}}}})");
    GatewayClientEvent event{};
    ConstSlice<u8> payload{};
    u64 ids[1]{};
    const bool ready =
        f.open_store() && f.open_rich() && f.open_timeline(0, 100, 100, true) &&
        message_timeline_bind_rich_store(&f.timeline, &f.rich);
    check(ready && route({wire, used}, &event, &payload) &&
              message_timeline_apply(&f.timeline, event, payload, {ids, 1}).ok() && message_store_find(f.store, 600).ok(),
          "thread name: a message whose thread name the decoder drops still appears in the timeline");
    // A unicode reaction whose name the decoder cannot keep (129 bytes) is refused at the route, not packed without
    // an emoji for the reader to reject.
    used = 0;
    add(R"({"op":0,"t":"MESSAGE_CREATE","s":21,"d":{"id":"601","channel_id":"7","author":{"id":"41","username":"a"},)"
        R"("content":"r","timestamp":"2026-10-04T12:00:00Z","reactions":[{"count":1,"emoji":{"id":null,"name":")");
    for (u32 i = 0; i < 129; ++i) add("a");
    add(R"("}}]}})");
    check(!route({wire, used}, &event, &payload), "reaction: an unkept unicode emoji name refuses the message at the route");
    // A mention with no username or global name is packed with an empty name, as a snapshot mention is.
    used = 0;
    add(R"({"op":0,"t":"MESSAGE_CREATE","s":22,"d":{"id":"602","channel_id":"7","author":{"id":"41","username":"a"},)"
        R"("content":"m","timestamp":"2026-10-04T12:00:00Z","mentions":[{"id":"43"}]}})");
    u64 mention_id = 0;
    Utf8View mention_name{};
    check(route({wire, used}, &event, &payload) && message_timeline_apply(&f.timeline, event, payload, {ids, 1}).ok() &&
              message_store_find(f.store, 602).ok() &&
              gateway_client_event_message_mention_user_at(event, payload, 0, &mention_id, &mention_name) &&
              mention_id == 43 && !mention_name.bytes,
          "mention: a nameless mention routes and its message appears in the timeline");
    // A live message with a poll (the update a cached channel applies, the create the open one applies) decodes with
    // the poll's answer arrays; without them the read fails and the cached channel was dropped.
    used = 0;
    add(R"({"op":0,"t":"MESSAGE_CREATE","s":23,"d":{"id":"603","channel_id":"7","author":{"id":"41","username":"a"},)"
        R"("content":"","timestamp":"2026-10-04T12:00:00Z","poll":{"question":{"text":"Where?"},)"
        R"("answers":[{"answer_id":1,"poll_media":{"text":"Home"}}],"expiry":"2026-10-05T12:00:00Z",)"
        R"("allow_multiselect":false,"layout_type":1}}})");
    check(route({wire, used}, &event, &payload) && message_timeline_apply(&f.timeline, event, payload, {ids, 1}).ok() &&
              message_store_find(f.store, 603).ok(),
          "poll: a live message with a poll appears in the timeline");
}
void run() noexcept { thread_name_message(); }
} // namespace maicord::message_route_limits_test
extern "C" __declspec(noreturn) void WINAPI maicord_message_route_limits_entry() noexcept {
    maicord::message_route_limits_test::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
