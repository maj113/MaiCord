#include "../../../src/app/gateway/subscription_thread_owner.hpp"
#include "maicord/app/guild/member_list_channel_binding.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "../../support/op37_schema.hpp"

namespace maicord {
namespace thread_subscription_probe {
u8 output[4096];
GatewayGuildSubscription thread(u64 guild, u64 id) noexcept {
    GatewayGuildSubscription result{};
    result.guild_id = guild; result.thread_id = id;
    result.thread_member_lists_present = true; result.omit_channel_ranges = true;
    result.omit_features = true; return result;
}
GatewayGuildSubscription normal(u64 guild, u64 channel) noexcept {
    GatewayGuildSubscription result{};
    result.guild_id = guild; result.channel_id = channel;
    result.range_count = 1; result.ranges[0] = {0, 99}; result.typing = result.activities = result.threads = true;
    return result;
}
bool schema(const u8* frame, u32 bytes) noexcept { return op37_schema_valid(frame, bytes); }
bool schema(Utf8View frame) noexcept { return op37_schema_valid(frame.data, frame.bytes); }
bool exact(const GatewayGuildSubscription& subscription, Utf8View expected) noexcept {
    const auto result = gateway_write_guild_subscriptions_bulk(subscription, {output, sizeof(output)});
    return result.ok() && result.bytes == expected.bytes && bytes_equal(output, expected.data, result.bytes) &&
           schema(output, result.bytes);
}
GatewayGuildSubscription prepared(const GatewaySubscriptionThreadOwner& owner, GatewayGuildSubscription desired) noexcept {
    gateway_subscription_thread_owner_prepare(owner, &desired);
    return desired;
}
}
void test_thread_subscriptions(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace thread_subscription_probe;
    check(exact(normal(7, 70), utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":true,\"activities\":true,\"threads\":true,\"channels\":{\"70\":[[0,99]]}}}}}")),
        "normal member subscription retains exact opcode37 ranges and feature frame");
    check(exact(thread(7, 71), utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"thread_member_lists\":[\"71\"]}}}}")),
        "ordinary thread membership uses exact thread array without channel or parent range fiction");
    check(exact(thread(7, 0), utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"thread_member_lists\":[]}}}}")),
        "thread release writes explicit empty retained interest array");
    auto features = thread(7, 71); features.omit_features = false;
    check(exact(features, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":false,\"activities\":false,\"threads\":false,\"thread_member_lists\":[\"71\"]}}}}")),
        "thread subscription optional feature flags preserve false boolean widths");
    auto compound = thread(8, 81); compound.clear_thread_guild_id = 7;
    check(exact(compound, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"thread_member_lists\":[]},\"8\":{\"thread_member_lists\":[\"81\"]}}}}")),
        "cross guild thread selection atomically writes old empty and latest thread interest");
    auto compound_normal = normal(8, 80); compound_normal.clear_thread_guild_id = 7; compound_normal.thread_member_lists_present = true;
    check(exact(compound_normal, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"thread_member_lists\":[]},\"8\":{\"typing\":true,\"activities\":true,\"threads\":true,\"channels\":{\"80\":[[0,99]]},\"thread_member_lists\":[]}}}}")),
        "cross guild channel selection clears old thread alongside ordinary channel frame");
    check(exact(thread(~0ull, ~0ull), utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"18446744073709551615\":{\"thread_member_lists\":[\"18446744073709551615\"]}}}}")),
        "thread subscription supports maximum decimal snowflake width");
    auto maximum_ranges = normal(~0ull, ~0ull); maximum_ranges.range_count = 5;
    for (u32 i = 0; i < 5; ++i) maximum_ranges.ranges[i] = {i * 100, i * 100 + 99};
    check(exact(maximum_ranges, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"18446744073709551615\":{\"typing\":true,\"activities\":true,\"threads\":true,\"channels\":{\"18446744073709551615\":[[0,99],[100,199],[200,299],[300,399],[400,499]]}}}}}")),
        "five bounded channel ranges retain exact JSON");
    // The last whole 100-row block below 2^32: the widest range endpoints.
    auto maximum_index = normal(~0ull, ~0ull); maximum_index.ranges[0] = {4'294'967'100u, 4'294'967'199u};
    check(exact(maximum_index, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"18446744073709551615\":{\"typing\":true,\"activities\":true,\"threads\":true,\"channels\":{\"18446744073709551615\":[[4294967100,4294967199]]}}}}}")),
        "maximum channel range endpoints cannot overflow preflight byte count");
    auto followed = thread(7, 0); followed.thread_member_lists_present = false;
    followed.members_present = true; followed.member_count = 2; followed.members[0] = 20; followed.members[1] = 31;
    check(exact(followed, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"members\":[\"20\",\"31\"]}}}}")),
        "followed users travel as a members-only op 37 frame of string snowflakes");
    followed.member_count = 0;
    check(exact(followed, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"members\":[]}}}}")),
        "an empty members list unsubscribes the guild's followed users");
    auto beside = normal(7, 70); beside.members_present = true; beside.member_count = 1; beside.members[0] = 20;
    check(exact(beside, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":true,\"activities\":true,\"threads\":true,\"members\":[\"20\"],\"channels\":{\"70\":[[0,99]]}}}}}")),
        "followed users sit between the feature flags and the channel ranges");
    // The app in the background: one frame empties each guild in the shape Discord's client sends when it leaves them.
    const u64 left[] = {7, ~0ull};
    const auto cleared = gateway_write_guild_subscriptions_clear(left, 2, GatewayParkedList{}, {output, sizeof(output)});
    constexpr auto emptied = utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":false,\"threads\":false,\"activities\":false,\"members\":[],\"member_updates\":false,\"channels\":{},\"thread_member_lists\":[]},\"18446744073709551615\":{\"typing\":false,\"threads\":false,\"activities\":false,\"members\":[],\"member_updates\":false,\"channels\":{},\"thread_member_lists\":[]}}}}");
    check(cleared.ok() && cleared.bytes == emptied.bytes && bytes_equal(output, emptied.data, emptied.bytes) &&
              schema(output, cleared.bytes),
        "a background op 37 empties every listed guild in one frame");
    check(!gateway_write_guild_subscriptions_clear(left, 2, GatewayParkedList{}, {output, emptied.bytes - 1}).ok(),
        "a background op 37 that does not fit its buffer is refused");
    check(!schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[[99,0]]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[[100,199],[0,99]]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[[0,99],[0,99]]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[[50,149]]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"channels\":{\"70\":[[0,49]]}}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"members\":[20]}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":true,\"typing\":true}}}}")) &&
              !schema(utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"member_list\":true}}}}")),
        "the op 37 schema refuses a channel without ranges (close 4002), reversed, unordered, overlapping and "
        "unaligned ranges, number snowflakes, repeated and unknown fields");
    // gateway_client_subscribe_guild_members writes every frame into a command buffer without a size check.
    auto largest = maximum_ranges; largest.clear_thread_guild_id = ~0ull - 1; largest.thread_member_lists_present = true;
    largest.typing = largest.activities = largest.threads = false;
    for (u32 i = 0; i < kGatewayMemberSubscriptionMaximumRanges; ++i)
        largest.ranges[i] = {4'294'966'700u + i * 100, 4'294'966'799u + i * 100};
    largest.thread_id = ~0ull; largest.members_present = true; largest.member_count = kGatewayGuildSubscriptionMaximumMembers;
    for (u32 i = 0; i < largest.member_count; ++i) largest.members[i] = ~0ull - i;
    largest.channel_count = kGatewayGuildSubscriptionMaximumChannels - 1;
    for (u32 c = 0; c < largest.channel_count; ++c) {
        largest.channels[c] = {~0ull - 1 - c, {}, kGatewayMemberSubscriptionMaximumRanges};
        for (u32 i = 0; i < kGatewayMemberSubscriptionMaximumRanges; ++i) largest.channels[c].ranges[i] = largest.ranges[i];
    }
    const auto largest_written = gateway_write_guild_subscriptions_bulk(largest, {output, kGatewayUserMaximumCommandBytes});
    check(largest_written.ok() && schema(output, largest_written.bytes), "the largest op 37 frame fits one command");

    GatewaySubscriptionThreadOwner owner{}; GatewayGuildSubscription frame{};
    frame = prepared(owner, thread(7, 71));
    check(!frame.clear_thread_guild_id, "untransmitted desired selection does not claim worker thread ownership");
    gateway_subscription_thread_owner_admit(&owner, frame);
    check(!prepared(owner, thread(8, 81)).clear_thread_guild_id,
        "admitted inflight thread frame has separate pending owner");
    gateway_subscription_thread_owner_complete(&owner, true);
    check(prepared(owner, thread(8, 81)).clear_thread_guild_id == 7,
        "completed transport write commits actual thread guild owner");
    frame = prepared(owner, normal(7, 70));
    check(!frame.thread_member_lists_present && !frame.clear_thread_guild_id,
        "same guild channel-only delta does not invent an absent thread clear field");
    gateway_subscription_thread_owner_admit(&owner, frame); gateway_subscription_thread_owner_complete(&owner, true);
    const u64 superseded = prepared(owner, thread(8, 81)).clear_thread_guild_id;
    frame = prepared(owner, thread(9, 91));
    check(superseded == 7 && frame.guild_id == 9 && frame.clear_thread_guild_id == 7,
        "latest desired supersession preserves old completed guild cleanup");
    check(exact(frame, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"thread_member_lists\":[]},\"9\":{\"thread_member_lists\":[\"91\"]}}}}")),
        "latest wins publishes latest guild plus worker retained old clear");
    gateway_subscription_thread_owner_admit(&owner, prepared(owner, thread(8, 81)));
    const auto latest = thread(9, 91);
    gateway_subscription_thread_owner_complete(&owner, true);
    frame = prepared(owner, latest);
    check(frame.clear_thread_guild_id == 8 && frame.guild_id == 9,
        "completion of inflight old selection cannot erase cleanup required by newer desired guild");
    gateway_subscription_thread_owner_admit(&owner, frame);
    gateway_subscription_thread_owner_complete(&owner, false);
    check(prepared(owner, latest).clear_thread_guild_id == 8,
        "failed send commits no new thread owner and retry retains old cleanup");
    reset_value(&owner);
    frame = prepared(owner, latest);
    check(!frame.clear_thread_guild_id,
        "fresh READY clears completed old-session thread ownership before republishing desired scope");
    gateway_subscription_thread_owner_admit(&owner, frame); gateway_subscription_thread_owner_complete(&owner, true);
    frame = prepared(owner, normal(10, 100));
    check(frame.clear_thread_guild_id == 9 && frame.thread_member_lists_present && !frame.thread_id,
        "channel-only latest selection acquires explicit old thread cleanup from worker owner");
    gateway_subscription_thread_owner_admit(&owner, frame); gateway_subscription_thread_owner_complete(&owner, true);
    check(!prepared(owner, thread(12, 121)).clear_thread_guild_id,
        "completed compound channel selection releases actual thread interest");
    gateway_subscription_thread_owner_admit(&owner, prepared(owner, thread(7, 71)));
    gateway_subscription_thread_owner_complete(&owner, true);
    frame = prepared(owner, thread(7, 0));
    check(!frame.clear_thread_guild_id,
        "same guild explicit release clears current thread field without duplicate guild key");
    gateway_subscription_thread_owner_admit(&owner, frame); gateway_subscription_thread_owner_complete(&owner, true);
    check(!prepared(owner, thread(12, 121)).clear_thread_guild_id,
        "same guild empty thread array releases owner only after completed transport write");
    // The official client writes its guild's remembered channels (up to five,
    // most recent first) in every frame, each with at least one range.
    auto remembered = normal(7, 80);
    remembered.channel_count = 2;
    remembered.channels[0] = {70, {{0, 99}, {100, 199}}, 2};
    remembered.channels[1] = {60, {{0, 99}}, 1};
    check(exact(remembered, utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"7\":{\"typing\":true,\"activities\":true,\"threads\":true,\"channels\":{\"80\":[[0,99]],\"70\":[[0,99],[100,199]],\"60\":[[0,99]]}}}}}")),
        "remembered channels follow the current one with their own ranges");

    MemberListChannelMemory memory{};
    GatewayGuildSubscription memory_frame{};
    const GatewayMemberSubscriptionRange top[1]{{0, 99}};
    const GatewayMemberSubscriptionRange scrolled[2]{{0, 99}, {100, 199}};
    const auto no_empty_ranges = [&]() noexcept {
        const auto written = gateway_write_guild_subscriptions_bulk(memory_frame, {output, sizeof(output)});
        return written.ok() && schema(output, written.bytes);
    };
    check(member_list_channel_memory_subscribe(&memory, 7, 70, top, 1, true, &memory_frame) && memory_frame.channel_id == 70 &&
              !memory_frame.channel_count && !memory_frame.omit_features && no_empty_ranges(),
        "a guild's first channel writes its ranges with the guild's features");
    check(!member_list_channel_memory_subscribe(&memory, 7, 70, top, 1, true, &memory_frame),
        "the same channel and ranges again write nothing, even before its list arrived");
    check(member_list_channel_memory_subscribe(&memory, 7, 80, top, 1, true, &memory_frame) && memory_frame.channel_id == 80 &&
              memory_frame.channel_count == 1 && memory_frame.channels[0].channel_id == 70 && memory_frame.omit_features &&
              no_empty_ranges(),
        "a new channel writes every remembered channel, the newest first, without unsubscribing any");
    check(!member_list_channel_memory_subscribe(&memory, 7, 70, top, 1, false, &memory_frame),
        "switching back to a remembered channel writes nothing; its list kept its rows");
    check(member_list_channel_memory_subscribe(&memory, 7, 70, scrolled, 2, false, &memory_frame) && memory_frame.channel_id == 70 &&
              memory_frame.range_count == 2 && memory_frame.channel_count == 1 && memory_frame.channels[0].channel_id == 80 &&
              no_empty_ranges(),
        "changed ranges write the channel again as the newest");
    bool written = true;
    for (u64 next = 81; next < 85; ++next)
        written &= member_list_channel_memory_subscribe(&memory, 7, next, top, 1, false, &memory_frame);
    check(written, "each new channel writes a frame");
    check(memory_frame.channel_id == 84 && memory_frame.channel_count == 4 && memory_frame.channels[3].channel_id == 70 && no_empty_ranges(),
        "a sixth channel leaves the oldest out of the frame, as the official five-channel memory does");
    check(member_list_channel_memory_subscribe(&memory, 7, 80, top, 1, false, &memory_frame) && memory_frame.channel_id == 80,
        "a channel the memory let go is written as new");
    check(member_list_channel_memory_subscribe(&memory, 7, 82, top, 1, true, &memory_frame) && memory_frame.channel_id == 82 &&
              !member_list_channel_memory_subscribe(&memory, 7, 82, top, 1, true, &memory_frame),
        "a remembered channel whose list MaiCord lost is written once more, then waits");
    member_list_channel_memory_connection(&memory, false, 7);
    check(member_list_channel_memory_subscribe(&memory, 7, 82, top, 1, false, &memory_frame) && !memory_frame.omit_features &&
              memory_frame.channel_count == 4 && no_empty_ranges() &&
              !member_list_channel_memory_subscribe(&memory, 7, 82, top, 1, false, &memory_frame),
        "a resumed connection rewrites the guild's full state once");
    check(member_list_channel_memory_subscribe(&memory, 9, 90, top, 1, false, &memory_frame),
        "another guild writes its own first frame");
    member_list_channel_memory_connection(&memory, true, 9);
    check(member_list_channel_memory_subscribe(&memory, 9, 90, top, 1, true, &memory_frame) && memory_frame.channel_count == 0 &&
              member_list_channel_memory_subscribe(&memory, 7, 82, top, 1, true, &memory_frame) && !memory_frame.channel_count &&
              !memory_frame.omit_features,
        "a fresh session keeps only the guild on screen");

    // The background parks the shown list: each remembered channel of its guild that shows it gets the first block at
    // or past twice the list's rows, where no row changes; the server keeps the other channels' ranges.
    static GuildRecord guilds[2];
    static ChannelRecord channels[4];
    static u16 guild_order[2], channel_order[4];
    static u8 names[256];
    ChatStateStore state{};
    bool stored = chat_state_store_initialize(&state, {guilds, 2}, {guild_order, 2}, {channels, 4}, {channel_order, 4},
                                              {names, sizeof(names)}) &&
                  chat_state_store_upsert_guild(&state, {7, utf8_literal("Seven"), GuildMutationKind::create, 1}).ok() &&
                  chat_state_store_upsert_guild(&state, {9, utf8_literal("Nine"), GuildMutationKind::create, 1}).ok();
    const u64 lists[][3] = {{70, 7, 123}, {80, 7, 123}, {60, 7, 456}, {90, 9, 123}};
    for (const auto& list : lists) {
        ChannelInput input{list[0], list[1], 0, utf8_literal("c"), 0, 0, 0};
        input.member_list_id = list[2];
        input.member_list_id_known = input.name_known = true;
        stored = stored && chat_state_store_upsert_channel(&state, input).ok();
    }
    MemberListChannelMemory shown{};
    GatewayGuildSubscription shown_frame{};
    for (const auto& list : lists)
        stored = stored && member_list_channel_memory_subscribe(&shown, list[1], list[0], top, 1, false, &shown_frame);
    check(stored && member_list_channel_id(state, 80) == 123 && member_list_channel_id(state, 60) == 456,
        "park fixture: two guilds' remembered channels and their lists");
    GatewayParkedList parked{};
    check(member_list_channel_memory_park(shown, state, 7, 123, 95, &parked) && parked.guild_id == 7 &&
              parked.first_row == 200 && parked.channel_count == 2 && parked.channel_ids[0] == 80 &&
              parked.channel_ids[1] == 70,
        "the background parks each channel of the shown list at the first block past twice its 95 rows");
    check(member_list_channel_memory_park(shown, state, 7, 123, 200, &parked) && parked.first_row == 400 &&
              member_list_channel_memory_park(shown, state, 7, 123, 201, &parked) && parked.first_row == 500,
        "a list parks at the whole block at or after twice its rows");
    check(!member_list_channel_memory_park(shown, state, 7, 123, 0, &parked) && !parked.channel_count &&
              !member_list_channel_memory_park(shown, state, 7, 999, 95, &parked) && !parked.channel_count &&
              !member_list_channel_memory_park(shown, state, 8, 123, 95, &parked) && !parked.channel_count,
        "a list of unknown length, or no remembered channel of it, parks nothing");
    check(member_list_channel_memory_park(shown, state, 7, 123, 95, &parked), "park: the shown list");
    const u64 held[] = {9, 7};
    const auto parking = gateway_write_guild_subscriptions_clear(held, 2, parked, {output, sizeof(output)});
    constexpr auto parked_frame = utf8_literal("{\"op\":37,\"d\":{\"subscriptions\":{\"9\":{\"typing\":false,\"threads\":false,\"activities\":false,\"members\":[],\"member_updates\":false,\"channels\":{},\"thread_member_lists\":[]},\"7\":{\"typing\":false,\"threads\":false,\"activities\":false,\"members\":[],\"member_updates\":false,\"channels\":{\"80\":[[200,299]],\"70\":[[200,299]]},\"thread_member_lists\":[]}}}}");
    check(parking.ok() && parking.bytes == parked_frame.bytes && bytes_equal(output, parked_frame.data, parking.bytes) &&
              schema(output, parking.bytes),
        "a background op 37 parks the shown list's channels in their guild and empties the others");
}
} // namespace maicord
