#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
inline constexpr u32 kThreadMemberMaximumIds = 2048;
struct StableStorage;
// Identity retention is independent of the bounded guild profile cache. The
// inactive bank stages a replacement so an interrupted snapshot stays invisible.
struct ThreadMemberStore {
    Slice<u64> banks[2];
    u64 guild_id, thread_id;
    u32 count, revision, generation, staging_count;
    StableStorage* backing; // two banks, or null
    u32 backed_count;
    u8 active_bank;
    bool known, incomplete, staging, staging_incomplete, staging_sorted;
};
// Both Slice counts describe reserved capacity; initialize and selection never touch their contents. With backing
// (the two StableStorage banks whose data the slices are), stable_storage_reserve backs both before an ID is written;
// without it, the caller banks are fixed and fully writable.
bool thread_member_store_initialize(ThreadMemberStore* store, Slice<u64> first, Slice<u64> second,
                                    StableStorage* backing = nullptr) noexcept;
bool thread_member_store_select(ThreadMemberStore* store,
    u64 guild_id, u64 thread_id) noexcept;
void thread_member_store_reset_snapshot(ThreadMemberStore* store) noexcept;
bool thread_member_store_owns(const ThreadMemberStore& store,
    u64 guild_id, u64 thread_id) noexcept;
bool thread_member_store_contains(const ThreadMemberStore& store, u64 user_id) noexcept;
bool thread_member_store_snapshot_begin(ThreadMemberStore* store,
    u64 guild_id, u64 thread_id) noexcept;
bool thread_member_store_snapshot_append(ThreadMemberStore* store, u64 user_id) noexcept;
bool thread_member_store_snapshot_commit(ThreadMemberStore* store, bool incomplete = false) noexcept;
void thread_member_store_snapshot_abort(ThreadMemberStore* store) noexcept;
bool thread_member_store_add(ThreadMemberStore* store, u64 user_id) noexcept;
bool thread_member_store_remove(ThreadMemberStore* store, u64 user_id) noexcept;
} // namespace maicord
