#include "maicord/app/gateway/thread_members.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/model/guild/member_list.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/stable_storage.hpp"
#include "../../support/test_user_bank.hpp"

namespace maicord {
extern u32 g_stable_storage_reserve_limit; // tests/support/stable_storage_reserve_fake.cpp
namespace thread_probe {
struct Fixture {
    ThreadMemberStore threads;
    u64 banks[2][8];
    GuildMemberStore members;
    GuildMemberRecord member_records[8]; u32 member_order[8];
    UserStore users;
    TestUserBank<16, 8192> user_bank;
    ChatStateStore state;
    GuildRecord guilds[2]; u16 guild_order[2];
    ChannelRecord channels[2]; u16 channel_order[2]; u8 state_names[4096];
    MemberListView projection;
    MemberListRow rows[16]; MemberListSortKey scratch[8];
};
Fixture fixture{};
u32 structurals[4096]; char packet[16384];
u64 full_banks[2][kThreadMemberMaximumIds];
bool initialize() noexcept {
    auto& f = fixture;
    return thread_member_store_initialize(&f.threads, {f.banks[0], 8}, {f.banks[1], 8}) &&
        thread_member_store_select(&f.threads, 7, 70) &&
        guild_member_store_initialize(&f.members, {f.member_records, 8}, {f.member_order, 8}) &&
        f.user_bank.init(&f.users) &&
        chat_state_store_initialize(&f.state, {f.guilds, 2}, {f.guild_order, 2}, {f.channels, 2}, {f.channel_order, 2}, {f.state_names, sizeof(f.state_names)}) &&
        member_list_view_initialize(&f.projection, {f.rows, 16}, {f.scratch, 8});
}
bool decode(Utf8View source, GatewayClientEvent* event, ConstSlice<u8>* payload) noexcept {
    GatewayEnvelope envelope{}; bool handled = false;
    if (!gateway_decode_envelope(source, {structurals, 4096}, 64, &envelope).ok()) return false;
    *event = {}; event->kind = GatewayClientEventKind::dispatch;
    return gateway_client_route_thread_member_dispatch(envelope, {structurals, 4096}, 64, {packet, sizeof(packet)}, 0, event, payload, &handled).ok() && handled;
}
bool apply(GatewayClientEvent event, ConstSlice<u8> payload) noexcept {
    auto& f = fixture;
    return gateway_client_apply_thread_members(event, payload, &f.threads, &f.members, &f.users, f.state);
}
bool project() noexcept {
    auto& f = fixture;
    return member_list_view_thread(&f.projection, f.threads, f.members, f.users, f.state, 7, 70).ok();
}
}
void test_thread_members(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace thread_probe;
    auto& f = fixture; GatewayClientEvent event{}; ConstSlice<u8> payload{};
    check(initialize(), "thread fixtures initialize with independent identity banks");
    check(!thread_member_store_add(&f.threads, 1) && !f.threads.known, "delta does not establish a thread snapshot");
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"1\"},{\"user_id\":\"2\",\"member\":{\"user\":{\"id\":\"2\",\"username\":\"Alpha\"},\"roles\":[],\"nick\":\"Zulu\"},\"presence\":{\"user\":{\"id\":\"2\"},\"status\":\"online\"}}]}}"), &event, &payload) && apply(event, payload), "thread snapshot preserves optional inline hydration and identities");
    check(f.threads.known && f.threads.count == 2 && thread_member_store_contains(f.threads, 1) && f.members.count == 1, "unknown thread identities do not consume profile records");
    check(project() && f.projection.member_count == 2 && f.projection.count == 2 && f.rows[1].user_id == 2, "unknown usernames are retained but skipped in thread projection");
    const u32 old_revision = f.threads.revision;
    check(thread_member_store_snapshot_begin(&f.threads, 7, 70) && thread_member_store_snapshot_append(&f.threads, 9) &&
        thread_member_store_contains(f.threads, 1) && f.threads.revision == old_revision, "staged snapshot is invisible until atomic commit");
    thread_member_store_snapshot_abort(&f.threads);
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBERS_UPDATE\",\"d\":{\"guild_id\":\"7\",\"id\":\"70\",\"member_count\":50,\"added_members\":[{\"user_id\":\"3\"},{\"user_id\":\"3\"}],\"removed_member_ids\":[\"1\",\"3\"]}}"), &event, &payload) && apply(event, payload) && f.threads.count == 1 && !thread_member_store_contains(f.threads, 3), "idempotent additions precede removals; approximate count creates no identities");
    check(!member_list_view_row(f.projection, 1), "thread identity revision invalidates retained rows immediately");
    const u32 users_revision = f.users.revision;
    check(!decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"4\",\"member\":{\"user\":{\"id\":\"5\",\"username\":\"Wrong\"}}}]}}"), &event, &payload) && f.users.revision == users_revision && f.threads.count == 1, "outer and embedded user identity mismatch is rejected without state application");
    check(!decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"id\":\"70\",\"members\":[]}}"), &event, &payload), "snapshot requires thread_id and never uses normal member list identity");
    check(decode(utf8_literal(R"({"op":0,"t":"THREAD_MEMBER_LIST_UPDATE","d":{"guild_id":"7","thread_id":"70","members":[{"user_id":"2","member":{"user":{"id":"2","username":"Alpha"},"roles":[],"flags":"x","communication_disabled_until":5}}]}})"), &event, &payload),
          "a thread member does not read the guild member fields flags and communication_disabled_until");
    check(!decode(utf8_literal(R"({"op":0,"t":"THREAD_MEMBER_LIST_UPDATE","d":{"guild_id":"7","thread_id":"70","members":[{"user_id":"2","member":{"user":{"id":"2","username":"Alpha"},"presence":null}}]}})"), &event, &payload),
          "a thread member rejects a null presence inside its member object");
    check(decode(utf8_literal(R"({"op":0,"t":"THREAD_MEMBER_LIST_UPDATE","d":{"guild_id":"7","thread_id":"70","members":[{"user_id":"2","presence":{"user":{"id":"2"},"status":"idle","activities":[{"type":"x"}]}}]}})"), &event, &payload),
          "a thread member whose activities do not decode keeps its presence without them");
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"71\",\"members\":[{\"user_id\":\"9\"}]}}"), &event, &payload) && apply(event, payload) && f.threads.count == 1, "late unowned snapshot is a validated no-op");
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[]}}"), &event, &payload) && apply(event, payload) && f.threads.known && !f.threads.count && project() && !f.projection.count, "empty snapshot atomically establishes known empty membership");
    thread_member_store_snapshot_begin(&f.threads, 7, 70);
    for (u64 i = 1; i <= 9; ++i) thread_member_store_snapshot_append(&f.threads, i);
    check(thread_member_store_snapshot_commit(&f.threads) && f.threads.count == 8 && f.threads.incomplete, "identity overflow is bounded and explicitly incomplete");
    thread_member_store_remove(&f.threads, 1);
    check(f.threads.incomplete, "removing a retained identity cannot prove overflowed membership complete");
    check(user_store_upsert(&f.users, 6, utf8_literal("Beta"), utf8_literal("Beta")).ok() &&
        guild_member_store_upsert(&f.members, f.state, 7, 6, {}, {}, false, GuildMemberStatus::offline).ok() &&
        user_store_upsert(&f.users, 99, utf8_literal("Unrelated"), utf8_literal("Unrelated")).ok() &&
        guild_member_store_upsert(&f.members, f.state, 7, 99, {}, {}, false, GuildMemberStatus::online).ok() && project(), "thread projection uses cached identities without guild positional membership");
    bool unrelated = false; for (u32 i = 0; i < f.projection.count; ++i) unrelated |= f.rows[i].user_id == 99;
    check(!unrelated && f.projection.incomplete, "thread projection cannot admit unrelated cached guild members");
    thread_member_store_select(&f.threads, 7, 71);
    check(!member_list_view_row(f.projection, 1), "scope generation invalidates retained row after thread selection");
    thread_member_store_select(&f.threads, 7, 70);
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"2\",\"member\":{\"user\":{\"id\":\"2\"}},\"presence\":null},{\"user_id\":\"4\"}],\"presences\":[{\"user\":{\"id\":\"4\",\"username\":\"Aaron\"},\"status\":\"idle\"}]}}"), &event, &payload) && apply(event, payload) && project(), "snapshot nullable inline presence and separate presence user hydration survive typed transport");
    const auto* preserved = guild_member_store_find(f.members, 7, 2);
    const auto* presence_cached = guild_member_store_find(f.members, 7, 4);
    check(preserved && preserved->roles_known && guild_member_store_nickname(*preserved).bytes == 4 &&
        user_store_find(f.users, 4) && presence_cached && presence_cached->status == GuildMemberStatus::idle &&
        !presence_cached->roles_known && f.threads.count == 2 && f.projection.count == 3,
        "absent roles and nickname preserve member data; independent presence hydration supplies a bounded partial profile");
    const u32 old_member_revision = f.members.revision;
    check(!decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"2\",\"presence\":{\"user\":{\"id\":\"3\"},\"status\":\"online\"}}]}}"), &event, &payload) && f.members.revision == old_member_revision,
        "presence embedded user identity mismatch fails before appearance hydration");
    check(project(), "thread projection rebuilds before the stale row test");
    u32 member_row = f.projection.count;
    for (u32 i = 0; i < f.projection.count && member_row == f.projection.count; ++i)
        if (f.rows[i].user_id == 2 && f.rows[i].member_slot < f.members.capacity) member_row = i;
    // The member leaves and another user takes the freed record before the projection rebuilds.
    const bool replaced = member_row < f.projection.count && guild_member_store_remove(&f.members, 7, 2) &&
        user_store_upsert(&f.users, 77, utf8_literal("Gamma"), utf8_literal("Gamma")).ok() &&
        guild_member_store_upsert(&f.members, f.state, 7, 77, {}, {}, false, GuildMemberStatus::online).ok();
    const auto* stale = replaced ? member_list_view_row(f.projection, member_row) : nullptr;
    check(replaced && (!stale || stale->user_id != 2),
        "a retained thread row for a member who left is not served from the reused member record");
    thread_member_store_reset_snapshot(&f.threads);
    check(!f.threads.known && thread_member_store_owns(f.threads, 7, 70), "fresh connection reset withdraws snapshot but preserves selected desired scope");
    check(user_store_upsert(&f.users, 50, utf8_literal("Named"), utf8_literal("Named")).ok() &&
        decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"50\"}]}}"), &event, &payload) && apply(event, payload) && project() &&
        !guild_member_store_find(f.members, 7, 50) && f.projection.count == 2 && f.rows[1].member_slot == ~0u &&
        member_list_view_row(f.projection, 1), "cached username alone renders thread membership without fabricating a full guild profile");
    check(decode(utf8_literal("{\"op\":0,\"t\":\"THREAD_MEMBER_LIST_UPDATE\",\"d\":{\"guild_id\":\"7\",\"thread_id\":\"70\",\"members\":[{\"user_id\":\"2\"},{\"user_id\":\"50\"}]}}"), &event, &payload) && apply(event, payload), "two known thread usernames ready for compact projection capacity check");
    f.projection.member_scratch.count = 1;
    f.projection.source_thread_revision = 0;
    check(project() && f.projection.incomplete && f.projection.member_count == 2 && f.projection.count == 2,
        "compact projection capacity reports incomplete while independent identity store retains every member");
    ThreadMemberStore full{};
    check(thread_member_store_initialize(&full, {full_banks[0], kThreadMemberMaximumIds}, {full_banks[1], kThreadMemberMaximumIds}) &&
        thread_member_store_select(&full, 7, 70) && thread_member_store_snapshot_begin(&full, 7, 70),
        "maximum thread membership staging initializes without filling caller banks");
    bool reverse_ok = true;
    for (u64 id = kThreadMemberMaximumIds; id; --id) reverse_ok &= thread_member_store_snapshot_append(&full, id);
    check(reverse_ok && thread_member_store_snapshot_commit(&full) && full.count == kThreadMemberMaximumIds && !full.incomplete &&
        thread_member_store_contains(full, 1) && thread_member_store_contains(full, kThreadMemberMaximumIds),
        "reverse maximum snapshot sorts once and retains every distinct identity");
    u64 tiny_banks[2][3]{}; ThreadMemberStore tiny{};
    check(thread_member_store_initialize(&tiny, {tiny_banks[0], 3}, {tiny_banks[1], 3}) &&
        thread_member_store_select(&tiny, 7, 70) && thread_member_store_snapshot_begin(&tiny, 7, 70),
        "tiny identity capacity ready for duplicate compaction");
    thread_member_store_snapshot_append(&tiny, 2);
    thread_member_store_snapshot_append(&tiny, 2);
    check(thread_member_store_snapshot_commit(&tiny) && tiny.count == 1 && !tiny.incomplete,
        "duplicates before staging fills compact at commit without false incompleteness");
    thread_member_store_snapshot_begin(&tiny, 7, 70);
    const u64 duplicate_sequence[] = {2, 2, 2, 1, 1, 3, 3, 2, 1, 3};
    bool duplicates_ok = true;
    for (const u64 id : duplicate_sequence) duplicates_ok &= thread_member_store_snapshot_append(&tiny, id);
    check(duplicates_ok && thread_member_store_snapshot_commit(&tiny) && tiny.count == 3 && !tiny.incomplete &&
        thread_member_store_contains(tiny, 1) && thread_member_store_contains(tiny, 2) && thread_member_store_contains(tiny, 3),
        "duplicates across full staging compact before true identity capacity is diagnosed");
    thread_member_store_snapshot_begin(&tiny, 7, 70);
    for (const u64 id : duplicate_sequence) thread_member_store_snapshot_append(&tiny, id);
    thread_member_store_snapshot_append(&tiny, 4);
    check(thread_member_store_snapshot_commit(&tiny) && tiny.count == 3 && tiny.incomplete,
        "distinct identity beyond compacted capacity marks snapshot incomplete");
    StableStorage lazy_banks[2]{}; ThreadMemberStore lazy{};
    check(stable_storage_initialize(&lazy_banks[0], 3, 0, sizeof(u64), alignof(u64)) &&
        stable_storage_initialize(&lazy_banks[1], 3, 0, sizeof(u64), alignof(u64)) &&
        thread_member_store_initialize(&lazy, {stable_storage_data<u64>(lazy_banks[0]), 3},
            {stable_storage_data<u64>(lazy_banks[1]), 3}, lazy_banks) && thread_member_store_select(&lazy, 7, 70) &&
        thread_member_store_snapshot_begin(&lazy, 7, 70) && thread_member_store_snapshot_append(&lazy, 1) &&
        thread_member_store_snapshot_commit(&lazy) && lazy_banks[0].capacity == 1 && lazy_banks[1].capacity == 1,
        "lazy identity banks back only the active identity");
    g_stable_storage_reserve_limit = 2;
    check(thread_member_store_snapshot_begin(&lazy, 7, 70) &&
        thread_member_store_snapshot_append(&lazy, 9) && thread_member_store_snapshot_append(&lazy, 8) &&
        !thread_member_store_snapshot_append(&lazy, 7) && !thread_member_store_snapshot_commit(&lazy) &&
        lazy_banks[0].capacity == 2 && lazy.count == 1 && thread_member_store_contains(lazy, 1),
        "staging reserve failure aborts atomically and retains previous active identities");
    g_stable_storage_reserve_limit = ~0u;
    thread_member_store_snapshot_begin(&lazy, 7, 70);
    thread_member_store_snapshot_append(&lazy, 9);
    thread_member_store_snapshot_append(&lazy, 8);
    check(thread_member_store_snapshot_commit(&lazy) && lazy.count == 2 && !lazy.incomplete,
        "a snapshot after a reserve failure commits once the reserve succeeds");
    g_stable_storage_reserve_limit = 2;
    check(!thread_member_store_add(&lazy, 7) && lazy.count == 2 && lazy.incomplete && lazy_banks[1].capacity == 2,
        "delta reserve failure retains active identities and explicitly diagnoses incomplete membership");
    g_stable_storage_reserve_limit = ~0u;
    check(thread_member_store_add(&lazy, 7) && lazy.count == 3 && lazy_banks[0].capacity == 3 &&
        lazy_banks[1].capacity == 3, "successful delta growth reserves both-bank backing before inserting new highest index");
    for (auto& bank : lazy_banks) stable_storage_release(&bank);
    check(thread_member_store_select(&f.threads,7,70)&&
        thread_member_store_snapshot_begin(&f.threads,7,70)&&
        thread_member_store_snapshot_append(&f.threads,2)&&thread_member_store_snapshot_commit(&f.threads),
        "direct notification-tail participant fixture establishes original identity");
    GatewayEnvelope full_envelope{};GatewayClientEvent full_event{},ordinary_event{};ConstSlice<u8> full_payload{},ordinary_payload{};
    const auto full_delta=utf8_literal(R"({"op":0,"t":"THREAD_MEMBERS_UPDATE","d":{"guild_id":"7","id":"70","added_members":[{"user_id":"1","flags":2}],"removed_member_ids":["2"]}})");
    const bool full_routed=gateway_decode_envelope(full_delta,{structurals,4096},64,&full_envelope).ok()&&
        gateway_client_route_dispatch(full_envelope,{structurals,4096},64,{packet,sizeof(packet)},{},1,&full_event,&full_payload).ok()&&
        full_event.notification_payload_bytes&&gateway_client_notification_trim(full_event,full_payload,&ordinary_event,&ordinary_payload);
    check(full_routed&&apply(full_event,full_payload)&&f.threads.count==1&&thread_member_store_contains(f.threads,1)&&
        !thread_member_store_contains(f.threads,2),
        "direct thread participant admission preserves add-remove body while validating separate self policy tail");
    if(full_routed) {
        ThreadMemberStore ordinary_threads{};u64 ordinary_banks[2][8]{};
        const bool baseline=thread_member_store_initialize(&ordinary_threads,{ordinary_banks[0],8},{ordinary_banks[1],8})&&
            thread_member_store_select(&ordinary_threads,7,70)&&thread_member_store_snapshot_begin(&ordinary_threads,7,70)&&
            thread_member_store_snapshot_append(&ordinary_threads,2)&&thread_member_store_snapshot_commit(&ordinary_threads);
        check(baseline&&gateway_client_apply_thread_members(ordinary_event,ordinary_payload,&ordinary_threads,&f.members,&f.users,f.state)&&
            ordinary_threads.count==f.threads.count&&thread_member_store_contains(ordinary_threads,1)&&
            !thread_member_store_contains(ordinary_threads,2),
            "full routed thread and normalized ordinary participant event produce identical membership");
    }
}
} // namespace maicord
