#include "maicord/model/user/activity.hpp"
#include "maicord/core/record_writer.hpp"
#include "maicord/core/utf.hpp"

namespace maicord {
namespace {
constexpr u8 kWireMarker = 0xA8;
constexpr u32 kMaximumUsers = kUserCacheMaximumUsers;
constexpr u32 kRecordMaximumBytes = kUserActivityRecordMaximumBytes;
// Bank budget: 512 bytes for each user, about twice a typical rich presence. The bank commits as it fills.
constexpr u32 kBankBytes = kMaximumUsers * 512;
constexpr u16 kDeadEntry = 0xFFFF;
struct Row {
    u64 user_id;
    u64 scope;  // guild of the presence that wrote it; 0 for friends
    u32 offset; // of the bank entry
    u32 last_seen;
};
// Bank entry header, followed by the record. A replaced or removed record
// keeps its header with slot kDeadEntry until compaction reclaims it.
struct Entry {
    u16 bytes;
    u16 slot;
};
static_assert(kRecordMaximumBytes < kDeadEntry && kMaximumUsers < kDeadEntry);
u8* bank(const UserActivityStore& s) noexcept { return const_cast<u8*>(stable_storage_data<u8>(s.bank)); }
Row* rows(const UserActivityStore& s) noexcept {
    return const_cast<Row*>(stable_storage_data<Row>(s.records));
}
// The index: an open-addressed table of row slots plus one (zero: free), with linear probing and at most half full;
// its capacity (s.index.capacity) is a power of two. Knuth, TAOCP vol. 3, 6.4: multiplicative (Fibonacci) hashing,
// and Algorithm R for a deletion without tombstones.
u16* slots(const UserActivityStore& s) noexcept {
    return const_cast<u16*>(stable_storage_data<u16>(s.index));
}
Entry entry(const UserActivityStore& s, u32 offset) noexcept {
    Entry e;
    copy_bytes(&e, bank(s) + offset, sizeof(e));
    return e;
}
void set_entry(const UserActivityStore& s, u32 offset, Entry e) noexcept {
    copy_bytes(bank(s) + offset, &e, sizeof(e));
}
u32 home(const UserActivityStore& s, u64 user) noexcept {
    return static_cast<u32>((user * 0x9E3779B97F4A7C15ull) >> 40) & (s.index.capacity - 1);
}
// The table position of the user, or the free position that ends its probe sequence. The table exists.
u32 locate(const UserActivityStore& s, u64 user) noexcept {
    const Row* r = rows(s);
    const u16* t = slots(s);
    const u32 mask = s.index.capacity - 1;
    u32 i = home(s, user);
    while (t[i] && r[t[i] - 1].user_id != user) i = (i + 1) & mask;
    return i;
}
const Row* find_row(const UserActivityStore& s, u64 user) noexcept {
    if (!user || !s.count) return nullptr;
    const u16 slot = slots(s)[locate(s, user)];
    return slot ? &rows(s)[slot - 1] : nullptr;
}
// Frees table position i: each later entry of the probe run moves into the hole unless its home lies cyclically in
// (hole, entry].
void erase_position(UserActivityStore* s, u32 i) noexcept {
    u16* t = slots(*s);
    const Row* r = rows(*s);
    const u32 mask = s->index.capacity - 1;
    for (u32 j = (i + 1) & mask; t[j]; j = (j + 1) & mask) {
        const u32 k = home(*s, r[t[j] - 1].user_id);
        if (((j - k) & mask) >= ((j - i) & mask)) {
            t[i] = t[j];
            i = j;
        }
    }
    t[i] = 0;
}
void release_entry(UserActivityStore* s, u32 offset) noexcept {
    Entry e = entry(*s, offset);
    s->bank_dead += sizeof(Entry) + e.bytes;
    e.slot = kDeadEntry;
    set_entry(*s, offset, e);
}
// Removes the user at table position `at`; the last row moves into its slot.
void remove(UserActivityStore* s, u32 at) noexcept {
    Row* r = rows(*s);
    u16* t = slots(*s);
    const u32 slot = t[at] - 1u;
    release_entry(s, r[slot].offset);
    erase_position(s, at);
    --s->count;
    if (slot == s->count) return;
    r[slot] = r[s->count];
    Entry moved = entry(*s, r[slot].offset);
    moved.slot = static_cast<u16>(slot);
    set_entry(*s, r[slot].offset, moved);
    // The moved user's entry still names the last slot, whose row keeps the user's ID.
    t[locate(*s, r[slot].user_id)] = static_cast<u16>(slot + 1);
}
// Doubles the table (64 entries first) and enters every row again.
bool grow_index(UserActivityStore* s) noexcept {
    const u32 capacity = s->index.capacity ? s->index.capacity * 2 : 64;
    if (!stable_storage_reserve(&s->index, capacity)) return false;
    u16* t = slots(*s);
    clear_bytes(t, capacity * u32{sizeof(u16)});
    const Row* r = rows(*s);
    for (u32 slot = 0; slot < s->count; ++slot) {
        u32 i = home(*s, r[slot].user_id);
        while (t[i]) i = (i + 1) & (capacity - 1);
        t[i] = static_cast<u16>(slot + 1);
    }
    return true;
}
// Evicts the least recently updated user other than `keep`; guild-scoped
// records go first, so busy servers cannot push friends out.
bool evict_oldest(UserActivityStore* s, u64 keep) noexcept {
    const Row* r = rows(*s);
    u32 slot = s->count;
    const auto older = [&](u32 i) noexcept {
        return (r[i].scope != 0) != (r[slot].scope != 0) ? r[i].scope != 0 : r[i].last_seen < r[slot].last_seen;
    };
    for (u32 i = 0; i < s->count; ++i)
        if (r[i].user_id != keep && (slot == s->count || older(i))) slot = i;
    if (slot == s->count) return false;
    remove(s, locate(*s, r[slot].user_id));
    return true;
}
void compact(UserActivityStore* s) noexcept {
    u8* b = bank(*s);
    Row* r = rows(*s);
    u32 read = 0, write = 0;
    while (read < s->bank_used) {
        const Entry e = entry(*s, read);
        const u32 bytes = sizeof(Entry) + e.bytes;
        if (e.slot != kDeadEntry) {
            copy_bytes(b + write, b + read, bytes);
            r[e.slot].offset = write;
            write += bytes;
        }
        read += bytes;
    }
    s->bank_used = write;
    s->bank_dead = 0;
}
// Room for `bytes` at the bank's end: reclaim holes, then commit pages, and at
// the budget evict the least recently updated users (never `keep`).
bool make_room(UserActivityStore* s, u32 bytes, u64 keep) noexcept {
    while (s->bank_used + bytes > s->bank.capacity) {
        if (s->bank_dead) compact(s);
        else if (!stable_storage_reserve(&s->bank, s->bank_used + bytes) && !evict_oldest(s, keep))
            return false;
    }
    return true;
}
void append(UserActivityStore* s, u32 slot, ConstSlice<u8> encoded) noexcept {
    rows(*s)[slot].offset = s->bank_used;
    set_entry(*s, s->bank_used, {static_cast<u16>(encoded.count), static_cast<u16>(slot)});
    copy_bytes(bank(*s) + s->bank_used + sizeof(Entry), encoded.data, encoded.count);
    s->bank_used += sizeof(Entry) + encoded.count;
}
} // namespace

u32 user_activities_write(const UserActivitySet& set, Slice<u8> output) noexcept {
    if (set.count > kUserActivityMaximum) return 0;
    RecordWriter w{output};
    w.scalar(kWireMarker);
    w.scalar(set.count);
    for (u32 i = 0; i < set.count; ++i) {
        const auto& a = set.items[i];
        u32 bytes = 0;
        for (u32 k = 0; k < kUserActivityFieldCount; ++k) bytes += a.lengths[k];
        if (bytes > kUserActivityTextBytes) return 0;
        const u8 type = static_cast<u8>(a.type), platform = static_cast<u8>(a.platform);
        w.scalar(type);
        w.scalar(a.button_count);
        w.scalar(a.detail);
        w.scalar(platform);
        w.scalar(a.application_id);
        w.scalar(a.start_ms);
        w.scalar(a.end_ms);
        w.scalar(a.created_ms);
        w.scalar(a.party_size);
        w.scalar(a.party_max);
        w.scalar(a.flags);
        w.put(a.lengths, sizeof(a.lengths));
        w.put(a.text, bytes);
    }
    return w.ok ? w.used : 0;
}
namespace {
// One activity's fixed bytes in a record: type, button count, detail and platform, the application ID and three times
// (8 bytes each), party size, party maximum and flags (4 bytes each), then the field lengths.
constexpr u32 kHeadBytes = 4 + 4 * 8 + 3 * 4 + 2 * kUserActivityFieldCount;
static_assert(kRecordMaximumBytes == 2 + kUserActivityMaximum * (kHeadBytes + kUserActivityTextBytes));
// Reads a record that user_activities_check accepted: the store keeps no other.
void decode(ConstSlice<u8> input, u64 user, UserActivitySet* output) noexcept {
    RecordReader r{input, 1}; // past the marker
    UserActivitySet& set = *output;
    r.scalar(set.count);
    set.user_id = user;
    for (u32 i = 0; i < set.count; ++i) {
        auto& a = set.items[i];
        r.scalar(a.type);
        r.scalar(a.button_count);
        r.scalar(a.detail);
        r.scalar(a.platform);
        r.scalar(a.application_id);
        r.scalar(a.start_ms);
        r.scalar(a.end_ms);
        r.scalar(a.created_ms);
        r.scalar(a.party_size);
        r.scalar(a.party_max);
        r.scalar(a.flags);
        r.get(a.lengths, sizeof(a.lengths));
        u32 bytes = 0;
        for (u32 k = 0; k < kUserActivityFieldCount; ++k) bytes += a.lengths[k];
        r.get(a.text, bytes);
    }
}
} // namespace

bool user_activities_check(ConstSlice<u8> record) noexcept {
    if (!record.data || record.count < 2 || record.data[0] != kWireMarker || record.data[1] > kUserActivityMaximum)
        return false;
    u32 at = 2;
    for (u32 i = 0; i < record.data[1]; ++i) {
        if (record.count - at < kHeadBytes) return false;
        const u8* head = record.data + at;
        if (head[0] > 5 || head[0] == 4 || head[1] > 2 || head[2] > 15 ||
            head[3] > static_cast<u8>(UserActivityPlatform::meta_quest))
            return false;
        u16 lengths[kUserActivityFieldCount];
        copy_bytes(lengths, head + kHeadBytes - sizeof(lengths), sizeof(lengths));
        u32 bytes = 0;
        for (u32 k = 0; k < kUserActivityFieldCount; ++k) {
            if (lengths[k] > kUserActivityFieldBudget[k]) return false;
            bytes += lengths[k];
        }
        at += kHeadBytes;
        if (bytes > kUserActivityTextBytes || !lengths[0] || record.count - at < bytes) return false;
        for (u32 k = 0; k < kUserActivityFieldCount; at += lengths[k++])
            if (!utf8_validate({reinterpret_cast<const char*>(record.data + at), lengths[k]}).valid) return false;
    }
    return at == record.count;
}

bool user_activity_find(const UserActivityStore& s, u64 user, UserActivitySet* output) noexcept {
    const Row* row = output ? find_row(s, user) : nullptr;
    if (!row) return false;
    decode({bank(s) + row->offset + sizeof(Entry), entry(s, row->offset).bytes}, user, output);
    return true;
}
bool user_activity_first_type(const UserActivityStore& s, u64 user, UserActivityType* output) noexcept {
    const Row* row = output ? find_row(s, user) : nullptr;
    const u8* record = row ? bank(s) + row->offset + sizeof(Entry) : nullptr;
    if (!record || !record[1]) return false;
    *output = static_cast<UserActivityType>(record[2]);
    return true;
}
bool user_activity_apply(UserActivityStore* s, u64 user, ConstSlice<u8> record, u64 scope, bool offline) noexcept {
    if (!user) return false;
    const u32 at = s->count ? locate(*s, user) : 0;
    const bool exists = s->count && slots(*s)[at];
    // A checked record of no activities is its two header bytes.
    if (record.count <= 2 || offline) {
        const u64 owner = exists ? rows(*s)[slots(*s)[at] - 1].scope : 0;
        if (exists && (offline || !scope || owner == scope)) {
            remove(s, at);
            ++s->revision;
        }
        return true;
    }
    const u32 bytes = record.count;
    if (exists) {
        Row& row = rows(*s)[slots(*s)[at] - 1];
        row.last_seen = ++s->clock;
        row.scope = scope;
        const Entry old = entry(*s, row.offset);
        u8* stored = bank(*s) + row.offset + sizeof(Entry);
        if (old.bytes == bytes && bytes_equal(stored, record.data, bytes)) return true;
        if (old.bytes == bytes) {
            copy_bytes(stored, record.data, bytes);
        } else {
            // Evictions may move this user's row; find it again afterwards.
            if (!make_room(s, sizeof(Entry) + bytes, user)) return false;
            const u32 slot = slots(*s)[locate(*s, user)] - 1u;
            rows(*s)[slot].scope = scope;
            release_entry(s, rows(*s)[slot].offset);
            append(s, slot, record);
        }
        ++s->revision;
        return true;
    }
    if (!s->records.arena.base &&
        (!stable_storage_initialize(&s->records, kMaximumUsers, 0, sizeof(Row)) ||
         !stable_storage_initialize(&s->index, 2 * kMaximumUsers, 0, sizeof(u16)) ||
         !stable_storage_initialize(&s->bank, kBankBytes, 0, 1))) {
        user_activity_release(s);
        return false;
    }
    if (s->count == kMaximumUsers) evict_oldest(s, 0);
    if (!make_room(s, sizeof(Entry) + bytes, 0) || !stable_storage_reserve(&s->records, s->count + 1) ||
        ((s->count + 1) * 2 > s->index.capacity && !grow_index(s)))
        return false;
    const u32 slot = s->count;
    rows(*s)[slot] = {user, scope, 0, ++s->clock};
    append(s, slot, record);
    slots(*s)[locate(*s, user)] = static_cast<u16>(slot + 1);
    ++s->count;
    ++s->revision;
    return true;
}
void user_activity_release(UserActivityStore* s) noexcept {
    if (!s) return;
    stable_storage_release(&s->records);
    stable_storage_release(&s->index);
    stable_storage_release(&s->bank);
    reset_value(s);
}
} // namespace maicord
