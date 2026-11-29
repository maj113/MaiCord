#include "maicord/app/chat/bulk_read_ack_controller.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/stable_storage.hpp"
namespace maicord {
extern u32 g_stable_storage_reserve_limit; // tests/support/stable_storage_reserve_fake.cpp
namespace {
BulkReadAckIntent bulk_slots[4096], bulk_flight[100], bulk_batch[100], bulk_entries[201];
BulkReadAckIntent bulk_entry(u64 id, u64 serial = 1, u64 cursor = 100) noexcept {
    return {id, cursor, serial, 7, 0, 0, false};
}
} // namespace
void test_bulk_read_ack_controller(void (*check)(bool, const char*) noexcept) noexcept {
    BulkReadAckController c{};
    BulkReadAckTicket ticket{};
    u32 count{};
    bulk_read_ack_initialize(&c, {bulk_slots, 4096}, {bulk_flight, 100});
    check(!bulk_read_ack_next_wake(c), "bulk read: caller-owned empty controller has no wake");
    for (u32 i = 0; i < 201; ++i)
        bulk_entries[i] = bulk_entry(1000 + i);
    check(bulk_read_ack_queue(&c, {bulk_entries, 201}) && c.count == 201 &&
              bulk_read_ack_next_wake(c) == 1 && bulk_read_ack_peek(&c, 1, {bulk_batch, 100}, &count) &&
              count == 100 && bulk_read_ack_admit(&c, {bulk_batch, count}, 42, &ticket) &&
              !bulk_read_ack_next_wake(c),
          "bulk read: 201 targets admit one immutable batch of exactly 100");
    const auto immutable = bulk_flight[0];
    auto newer = bulk_entry(1000, 2, 100);
    check(bulk_read_ack_queue(&c, {&newer, 1}) &&
              bytes_equal(&immutable, &bulk_flight[0], sizeof(immutable)) &&
              !bulk_read_ack_complete(&c, {41, ticket.generation}, true, false, 50, 0) && c.inflight &&
              bulk_read_ack_complete(&c, ticket, true, false, 50, 0) && c.count == 102 &&
              c.pending[0].action_serial == 2 && bulk_read_ack_next_wake(c) == 1050,
          "bulk read: same cursor with newer serial survives old completion and success starts 1s floor");
    check(!bulk_read_ack_peek(&c, 1049, {bulk_batch, 100}, &count) &&
              bulk_read_ack_peek(&c, 1050, {bulk_batch, 100}, &count) && count == 100 &&
              bulk_read_ack_admit(&c, {bulk_batch, count}, 43, &ticket),
          "bulk read: exact success spacing admits the second batch");
    bulk_read_ack_floor(&c, 10000);
    check(bulk_read_ack_complete(&c, ticket, false, true, 1100, 3100) &&
              bulk_read_ack_next_wake(c) == 10000,
          "bulk read: retained 429 floor dominates transient retry and all remaining batches");
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        check(bulk_read_ack_peek(&c, 10000 + attempt * 4000, {bulk_batch, 100}, &count) &&
                  bulk_read_ack_admit(&c, {bulk_batch, count}, 44 + attempt, &ticket) &&
                  bulk_read_ack_complete(&c, ticket, false, true, 10000 + attempt * 4000,
                                         14000 + attempt * 4000),
              "bulk read: admitted retries retain original boundaries");
    }
    u32 failed{};
    for (u32 i = 0; i < c.count; ++i)
        if (c.pending[i].failed)
            ++failed;
    check(failed == 100 && c.count == 102,
          "bulk read: third failure keeps only current failed targets for explicit retry");
    bulk_read_ack_reset(&c);
    StableStorage banks[2]{};
    check(stable_storage_initialize(&banks[0], 4096, 0, sizeof(BulkReadAckIntent), alignof(BulkReadAckIntent)) &&
              stable_storage_initialize(&banks[1], 100, 0, sizeof(BulkReadAckIntent), alignof(BulkReadAckIntent)),
          "bulk read: reserved banks initialize");
    bulk_read_ack_initialize(&c, {stable_storage_data<BulkReadAckIntent>(banks[0]), 4096},
                             {stable_storage_data<BulkReadAckIntent>(banks[1]), 100}, &banks[0], &banks[1]);
    g_stable_storage_reserve_limit = 100;
    const u32 old_revision = c.revision;
    check(!bulk_read_ack_queue(&c, {bulk_entries, 101}) && c.count == 0 && c.revision == old_revision &&
              !c.inflight && !bulk_read_ack_next_wake(c),
          "bulk read: failed 101-prefix reserve has no logical partial plan");
    g_stable_storage_reserve_limit = ~0u;
    check(bulk_read_ack_queue(&c, {bulk_entries, 101}) && c.count == 101 &&
              bulk_read_ack_peek(&c, 1, {bulk_batch, 100}, &count) &&
              bulk_read_ack_admit(&c, {bulk_batch, count}, 70, &ticket),
          "bulk read: 101 reserves whole queue and immutable 100 prefix before admission");
    const auto saved = c.flight[0];
    check(bulk_read_ack_cancel(&c, 1000, 1) && bytes_equal(&saved, &c.flight[0], sizeof(saved)) &&
              c.count == 100 && bulk_read_ack_complete(&c, ticket, true, false, 1, 0) && c.count == 1 &&
              c.pending[0].channel_id == 1100,
          "bulk read: newer unread cancellation preserves admitted evidence and the final one target");
    auto invalid = bulk_entry(9999);
    invalid.message_id = 0;
    const auto before = c;
    check(!bulk_read_ack_queue(&c, {&invalid, 1}) && c.count == before.count &&
              c.revision == before.revision,
          "bulk read: zero cursor never becomes outgoing bulk acknowledgement");
    check(bulk_read_ack_next_wake(c) == 1001, "bulk read: the actor cooldown is the next wake");
    bulk_read_ack_reset(&c, true);
    check(!c.count && !c.inflight && !bulk_read_ack_next_wake(c) && c.not_before_ms == 1001,
          "bulk read: READY reset retires logical work while optionally retaining actor cooldown");
    for (auto& bank : banks) stable_storage_release(&bank);
}
} // namespace maicord
