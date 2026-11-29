#include "maicord/model/guild/thread_member_store.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/core/base.hpp"
#include "maicord/core/heap_sort.hpp"
#include "maicord/model/chat/sorted_search.hpp"

namespace maicord {
namespace {
u32 lower_bound(Slice<u64> ids, u32 count, u64 id) noexcept {
    return sorted_lower_bound(count, [&](u32 at) noexcept { return ids[at] < id; });
}
bool grow(ThreadMemberStore* store, u32 count) noexcept {
    if (!stable_storage_reserve(&store->backing[0], count) || !stable_storage_reserve(&store->backing[1], count))
        return false;
    store->backed_count = count; return true;
}
// Every appended ID passes here: the backed check stays inline, growth is the call.
__forceinline bool reserve(ThreadMemberStore* store, u32 count) noexcept {
    return !store->backing || count <= store->backed_count || grow(store, count);
}
void compact_stage(ThreadMemberStore* store) noexcept {
    if (store->staging_sorted) return;
    const auto bank = store->banks[store->active_bank ^ 1];
    heap_sort_shared(bank.data, store->staging_count, [](u64 a, u64 b) noexcept { return a < b; });
    u32 unique = 0;
    for (u32 i = 0; i < store->staging_count; ++i)
        if (!unique || bank[i] != bank[unique - 1]) bank[unique++] = bank[i];
    store->staging_count = unique; store->staging_sorted = true;
}
}
// The one release caller gives two disjoint banks of kThreadMemberMaximumIds.
bool thread_member_store_initialize(ThreadMemberStore* store, Slice<u64> first, Slice<u64> second,
                                    StableStorage* backing) noexcept {
    reset_value(store); store->banks[0] = first; store->banks[1] = second; store->backing = backing; return true;
}
bool thread_member_store_select(ThreadMemberStore* store, u64 guild_id, u64 thread_id) noexcept {
    if (!guild_id != !thread_id) return false;
    if (store->guild_id == guild_id && store->thread_id == thread_id) return true;
    store->guild_id = guild_id; store->thread_id = thread_id;
    thread_member_store_reset_snapshot(store); return true;
}
void thread_member_store_reset_snapshot(ThreadMemberStore* store) noexcept {
    store->count = 0; store->known = false; store->incomplete = false;
    store->staging = false; store->staging_count = 0;
    saturating_increment(store->revision); ++store->generation;
    if (!store->generation) ++store->generation;
}
bool thread_member_store_owns(const ThreadMemberStore& store, u64 guild_id, u64 thread_id) noexcept {
    return guild_id && thread_id && store.guild_id == guild_id && store.thread_id == thread_id;
}
bool thread_member_store_contains(const ThreadMemberStore& store, u64 id) noexcept {
    if (!id || !store.known || !store.banks[store.active_bank].data) return false;
    const u32 pos = lower_bound(store.banks[store.active_bank], store.count, id);
    return pos < store.count && store.banks[store.active_bank][pos] == id;
}
bool thread_member_store_snapshot_begin(ThreadMemberStore* store, u64 guild_id, u64 thread_id) noexcept {
    if (!thread_member_store_owns(*store, guild_id, thread_id)) return false;
    store->staging = true; store->staging_count = 0; store->staging_incomplete = false; store->staging_sorted = true; return true;
}
bool thread_member_store_snapshot_append(ThreadMemberStore* store, u64 id) noexcept {
    if (!store->staging) return false;
    const auto bank = store->banks[store->active_bank ^ 1];
    if (store->staging_count == bank.count) {
        // Free duplicate staging slots before diagnosing a distinct-ID overflow.
        compact_stage(store);
        const u32 position = lower_bound(bank, store->staging_count, id);
        if (position < store->staging_count && bank[position] == id) return true;
        if (store->staging_count == bank.count) { store->staging_incomplete = true; return true; }
    }
    if (!reserve(store, store->staging_count + 1)) { store->staging = false; return false; }
    bank[store->staging_count++] = id; store->staging_sorted = false;
    return true;
}
bool thread_member_store_snapshot_commit(ThreadMemberStore* store, bool incomplete) noexcept {
    if (!store->staging) return false;
    compact_stage(store);
    store->active_bank ^= 1; store->count = store->staging_count;
    store->known = true; store->incomplete = incomplete || store->staging_incomplete;
    store->staging = false; saturating_increment(store->revision); return true;
}
void thread_member_store_snapshot_abort(ThreadMemberStore* store) noexcept { store->staging = false; }
bool thread_member_store_add(ThreadMemberStore* store, u64 id) noexcept {
    if (!store->known || !id) return false;
    const auto bank = store->banks[store->active_bank];
    const u32 position = lower_bound(bank, store->count, id);
    if (position < store->count && bank[position] == id) return false;
    if (store->count == bank.count || !reserve(store, store->count + 1)) {
        saturating_increment_if(!store->incomplete, store->revision); store->incomplete = true; return false;
    }
    sorted_insert_gap(bank.data, store->count, position);
    bank[position] = id; ++store->count; saturating_increment(store->revision); return true;
}
bool thread_member_store_remove(ThreadMemberStore* store, u64 id) noexcept {
    if (!store->known || !id) return false;
    const auto bank = store->banks[store->active_bank];
    const u32 pos = lower_bound(bank, store->count, id);
    if (pos == store->count || bank[pos] != id) return false;
    sorted_erase_gap(bank.data, store->count, pos);
    --store->count; saturating_increment(store->revision); return true;
}
} // namespace maicord
