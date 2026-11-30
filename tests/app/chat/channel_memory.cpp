#include "maicord/app/chat/channel_memory.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/app/chat/messages/event_pump.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/app/gateway/client_event.hpp"

namespace maicord {
namespace {
constexpr u32 kBlocked = kChannelObfuscatedFlag;

struct Fixture {
    ChatStateStore state;
    GuildRecord guilds[4];
    ChannelRecord channels[24];
    u16 guild_order[4], channel_order[24];
    u8 names[4096];
};

bool add_guild(Fixture& f, u64 id) noexcept {
    return chat_state_store_upsert_guild(&f.state, {id, utf8_literal("Guild"), GuildMutationKind::create, 1}).ok();
}
bool add(Fixture& f, u64 id, u64 guild, u8 type, u32 position, u64 parent = 0, u32 flags = 0) noexcept {
    return chat_state_store_upsert_channel(&f.state, {id, guild, parent, {}, position, flags, type}).ok();
}
// Guild 20: text 201 and 202, voice 203, thread 204 under 202. Guild 21: text 211 and 212. DMs 30 and 31.
bool populate(Fixture& f) noexcept {
    return add(f, 30, 0, 3, 0) && add(f, 31, 0, 3, 0) && add_guild(f, 20) && add_guild(f, 21) &&
           add(f, 201, 20, 0, 0) && add(f, 202, 20, 0, 1) && add(f, 203, 20, 2, 2) && add(f, 204, 20, 11, 0, 202) &&
           add(f, 211, 21, 0, 0) && add(f, 212, 21, 0, 1);
}
bool initialize(Fixture& f) noexcept {
    clear_bytes(&f, sizeof(f));
    const bool ok = chat_state_store_initialize(&f.state, {f.guilds, 4}, {f.guild_order, 4}, {f.channels, 24},
                                                {f.channel_order, 24}, {f.names, 4096});
    f.state.self_user_id = 1;
    return ok;
}
// What the host does on a guild click: recall, select, observe.
u64 visit_guild(Fixture& f, ChannelMemory& memory, u64 guild) noexcept {
    const ChannelMemoryEntry* found = channel_memory_find(memory, guild);
    chat_state_store_select_guild(&f.state, guild, found ? found->channel_id : 0, found ? found->parent_id : 0);
    channel_memory_observe(&memory, f.state);
    return f.state.selected_channel_id;
}
u64 visit_channel(Fixture& f, ChannelMemory& memory, u64 channel) noexcept {
    chat_state_store_select_channel(&f.state, channel);
    channel_memory_observe(&memory, f.state);
    return f.state.selected_channel_id;
}
bool temporary_path(wchar_t* path, u32 capacity) noexcept {
    const DWORD length = GetTempPathW(capacity, path);
    constexpr wchar_t name[] = L"maicord-channel-memory-test.bin";
    if (!length || length + sizeof(name) / sizeof(wchar_t) > capacity)
        return false;
    for (u32 i = 0; i < sizeof(name) / sizeof(wchar_t); ++i)
        path[length + i] = name[i];
    return true;
}
bool write_raw(const wchar_t* path, const void* bytes, u32 count) noexcept {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, bytes, count, &written, nullptr);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    return ok;
}
ChannelMemoryTab make_tab(u64 channel, u64 guild, const char* label) noexcept {
    ChannelMemoryTab tab{channel, guild, 0, {}};
    while (label[tab.label_bytes])
        tab.label[tab.label_bytes] = label[tab.label_bytes], ++tab.label_bytes;
    return tab;
}
} // namespace

void test_channel_memory(void (*check)(bool, const char*) noexcept) noexcept {
    ChannelMemory memory{};
    check(channel_memory_remember(&memory, 20, 201, 0) && channel_memory_remember(&memory, 21, 211, 0) &&
              memory.count == 2 && channel_memory_find(memory, 20)->channel_id == 201 &&
              channel_memory_latest(memory)->guild_id == 21 && !channel_memory_find(memory, 22),
          "channel memory remembers one channel per guild and leads with the latest");
    const u32 revision = memory.revision;
    check(!channel_memory_remember(&memory, 21, 211, 0) && memory.revision == revision &&
              !channel_memory_remember(&memory, 22, 0, 0) && !channel_memory_remember(&memory, 22, 5, 5) &&
              memory.count == 2,
          "an unchanged lead, a zero channel or a self-parented channel records nothing");
    check(channel_memory_remember(&memory, 20, 202, 0) && memory.count == 2 &&
              channel_memory_latest(memory)->channel_id == 202 && memory.entries[1].guild_id == 21,
          "a new channel replaces the guild's entry and moves it to the front");
    check(channel_memory_remember(&memory, 21, 211, 0) && memory.entries[0].guild_id == 21 &&
              memory.entries[1].guild_id == 20 && memory.revision != revision,
          "revisiting a guild with the same channel only refreshes its recency");

    ChannelMemory lru{};
    for (u64 guild = 1; guild <= kChannelMemoryCapacity; ++guild)
        channel_memory_remember(&lru, guild, guild * 10, 0);
    check(lru.count == kChannelMemoryCapacity && channel_memory_find(lru, 1) &&
              lru.entries[0].guild_id == kChannelMemoryCapacity,
          "channel memory fills to its fixed capacity");
    channel_memory_remember(&lru, 1, 10, 0); // Touch the oldest so the next oldest goes.
    channel_memory_remember(&lru, 1000, 5000, 0);
    check(lru.count == kChannelMemoryCapacity && channel_memory_find(lru, 1) && !channel_memory_find(lru, 2) &&
              channel_memory_find(lru, 3) && channel_memory_latest(lru)->guild_id == 1000 &&
              lru.entries[1].guild_id == 1,
          "a full table evicts the least recently used guild");

    Fixture f;
    ChannelMemory visits{};
    check(initialize(f) && populate(f), "channel memory fixture builds");
    check(visit_guild(f, visits, 20) == 201 && visit_channel(f, visits, 202) == 202 &&
              visit_guild(f, visits, 21) == 211 && visit_channel(f, visits, 212) == 212,
          "a guild without a memory lands on its default channel and visits are recorded");
    check(visit_guild(f, visits, 20) == 202 && visit_guild(f, visits, 21) == 212 && visit_guild(f, visits, 20) == 202,
          "returning to a guild restores its last channel");
    check(visit_channel(f, visits, 30) == 30 && channel_memory_find(visits, 0)->channel_id == 30 &&
              visit_channel(f, visits, 31) == 31 && chat_state_store_select_home(&f.state).ok() &&
              f.state.selected_channel_id == 31,
          "Home remembers its last conversation");
    check(visit_guild(f, visits, 20) == 202 && f.state.selected_guild_id == 20,
          "guild selection leaves Home's conversation intact");

    // Voice chat is remembered when chosen, but never becomes a guild's default.
    check(visit_channel(f, visits, 203) == 203 && visit_guild(f, visits, 21) == 212 && visit_guild(f, visits, 20) == 203,
          "an explicitly selected voice channel's chat is restored");
    // Threads restore, and fall back to the parent when they are no longer reachable.
    check(visit_channel(f, visits, 204) == 204 && channel_memory_find(visits, 20)->parent_id == 202 &&
              visit_guild(f, visits, 21) == 212 && visit_guild(f, visits, 20) == 204,
          "a thread is remembered with its parent and restored");
    check(add(f, 204, 20, 11, 0, 202, kBlocked) && visit_guild(f, visits, 21) == 212 &&
              visit_guild(f, visits, 20) == 202,
          "an unreachable thread falls back to its parent channel");
    check(chat_state_store_select_guild(&f.state, 20, 999).ok() && f.state.selected_channel_id == 201,
          "a deleted channel falls back to the guild's default channel");
    check(chat_state_store_select_guild(&f.state, 21, 999, 998).ok() && f.state.selected_channel_id == 211,
          "a missing thread and parent fall back to the default channel");
    check(chat_state_store_select_guild(&f.state, 21, 201).ok() && f.state.selected_channel_id == 211,
          "a remembered channel of another guild is ignored");
    check(add(f, 202, 20, 0, 1, 0, kBlocked) && chat_state_store_select_guild(&f.state, 20, 202).ok() &&
              f.state.selected_channel_id == 201,
          "an unreadable channel falls back to the default channel");
    check(chat_state_store_select_guild(&f.state, 21, 1).ok() && chat_state_store_select_guild(&f.state, 20, 204, 202).ok() &&
              f.state.selected_channel_id == 201,
          "an unreadable thread and parent fall back to the default channel");

    // Observation skips unchosen selections.
    Fixture pending;
    ChannelMemory observed{};
    check(initialize(pending) && !channel_memory_observe(&observed, pending.state) && observed.count == 0,
          "nothing is recorded without a selection");
    check(populate(pending) && pending.state.selected_channel_id != 0 &&
              (pending.state.restore_channel_id = 211, !channel_memory_observe(&observed, pending.state)) &&
              observed.count == 0,
          "nothing is recorded while a restoration is pending");

    // Persistence.
    u8 record[kChannelMemoryFileBytes];
    const u32 bytes = channel_memory_encode(visits, {record, sizeof(record)});
    ChannelMemory decoded{};
    bool same = bytes && channel_memory_decode({record, bytes}, &decoded) && decoded.count == visits.count;
    for (u32 i = 0; same && i < visits.count; ++i)
        same = decoded.entries[i].guild_id == visits.entries[i].guild_id &&
               decoded.entries[i].channel_id == visits.entries[i].channel_id &&
               decoded.entries[i].parent_id == visits.entries[i].parent_id;
    check(same && bytes == 10 + visits.count * kChannelMemoryEntryBytes, "channel memory round-trips in order");
    // Keep the on-disk byte order independent of the matching decoder.
    const u64 wire_ids[]{0x0123456789abcdefull,0xfedcba9876543210ull,0x1020304050607080ull};
    ChannelMemory wide{};channel_memory_remember(&wide,wire_ids[0],wire_ids[1],wire_ids[2]);
    u8 unaligned[36]{};unaligned[0]=0xa5;unaligned[35]=0x5a;
    const u32 wide_bytes=channel_memory_encode(wide,{unaligned+1,34});
    bool exact=wide_bytes==34&&unaligned[0]==0xa5&&unaligned[35]==0x5a;
    for(u32 field=0;field<3;++field)for(u32 byte=0;byte<8;++byte)
        exact=exact&&unaligned[7+field*8+byte]==static_cast<u8>(wire_ids[field]>>(byte*8));
    u32 expected_hash=2166136261u;
    for(u32 byte=1;byte<=30;++byte)expected_hash=(expected_hash^unaligned[byte])*16777619u;
    for(u32 byte=0;byte<4;++byte)
        exact=exact&&unaligned[31+byte]==static_cast<u8>(expected_hash>>(byte*8));
    check(exact&&channel_memory_decode({unaligned+1,34},&decoded)&&decoded.count==1&&
              decoded.entries[0].guild_id==wire_ids[0]&&decoded.entries[0].channel_id==wire_ids[1]&&
              decoded.entries[0].parent_id==wire_ids[2],
          "channel memory preserves exact unaligned 64-bit fields, checksum and adjacent bytes");
    ChannelMemory full{};
    for (u64 guild = 1; guild <= kChannelMemoryCapacity; ++guild)
        channel_memory_remember(&full, guild, guild + 1000, guild % 2 ? guild + 2000 : 0);
    ChannelMemoryTab sixteen[kChannelMemoryTabCapacity]{};
    for (u32 i = 0; i < kChannelMemoryTabCapacity; ++i) {
        sixteen[i] = make_tab(500 + i, 20, "x");
        sixteen[i].label_bytes = kChannelMemoryTabLabelBytes;
        for (u32 c = 0; c < kChannelMemoryTabLabelBytes; ++c)
            sixteen[i].label[c] = 'a' + static_cast<char>(c % 26);
    }
    channel_memory_set_tabs(&full, {sixteen, kChannelMemoryTabCapacity});
    for (u64 id = 1; id <= kChannelMemoryPinCapacity; ++id)
        channel_memory_pin(&full, id + 3000, true);
    check(full.pinned_count == kChannelMemoryPinCapacity && !channel_memory_pin(&full, 5000, true) &&
              full.pinned[kChannelMemoryPinCapacity - 1] == 3000 + kChannelMemoryPinCapacity,
          "the pinned list holds 64 conversations and refuses another");
    u8 big[kChannelMemoryFileBytes];
    const u32 big_bytes = channel_memory_encode(full, {big, sizeof(big)});
    check(big_bytes == kChannelMemoryFileBytes && channel_memory_decode({big, big_bytes}, &decoded) &&
              decoded.count == kChannelMemoryCapacity && decoded.tab_count == kChannelMemoryTabCapacity &&
              decoded.tabs[15].channel_id == 515 && decoded.tabs[15].label_bytes == kChannelMemoryTabLabelBytes &&
              decoded.pinned_count == kChannelMemoryPinCapacity && decoded.pinned[63] == 3064,
          "a full table with sixteen tabs and 64 pinned conversations fits the bounded file size");

    ChannelMemory untouched{};
    channel_memory_remember(&untouched, 7, 70, 0);
    record[8] ^= 1;
    check(!channel_memory_decode({record, bytes}, &untouched) && untouched.count == 1 &&
              untouched.entries[0].channel_id == 70,
          "a checksum failure is rejected and leaves the table untouched");
    record[8] ^= 1;
    check(!channel_memory_decode({record, bytes - 1}, &untouched) && !channel_memory_decode({record, 5}, &untouched) &&
              !channel_memory_decode({record, 0}, &untouched) &&
              !channel_memory_decode({big, kChannelMemoryFileBytes + 1}, &untouched) && untouched.count == 1,
          "short, empty and oversized records are rejected");
    // Well-formed records with invalid content are rejected as well.
    ChannelMemory bad{};
    bad.count = 2;
    bad.entries[0] = {5, 50, 0};
    bad.entries[1] = {5, 51, 0};
    u8 bad_record[kChannelMemoryFileBytes];
    u32 bad_bytes = channel_memory_encode(bad, {bad_record, sizeof(bad_record)});
    check(bad_bytes && !channel_memory_decode({bad_record, bad_bytes}, &untouched), "a duplicated guild is rejected");
    bad.entries[1] = {6, 0, 0};
    bad_bytes = channel_memory_encode(bad, {bad_record, sizeof(bad_record)});
    check(bad_bytes && !channel_memory_decode({bad_record, bad_bytes}, &untouched), "a zero channel is rejected");
    bad.entries[1] = {6, 60, 0};
    bad_bytes = channel_memory_encode(bad, {bad_record, sizeof(bad_record)});
    check(bad_bytes && channel_memory_decode({bad_record, bad_bytes}, &decoded), "a valid two-entry record decodes");
    bad_record[4] = 4;
    check(!channel_memory_decode({bad_record, bad_bytes}, &untouched) && untouched.count == 1,
          "an unknown version is rejected");

    // Title bar tabs: a table without them stays a version 1 record, with them version 2 appends their channels.
    check(record[4] == 1 && channel_memory_decode({record, bytes}, &decoded) && decoded.tab_count == 0 &&
              decoded.pinned_count == 0,
          "a record without tabs is version 1 and decodes with no tabs and no pinned conversations");
    ChannelMemory tabbed{};
    channel_memory_remember(&tabbed, 20, 201, 0);
    const ChannelMemoryTab open_tabs[]{make_tab(201, 20, "Gen"), make_tab(211, 21, "Other"), make_tab(30, 0, "Friend")};
    check(channel_memory_set_tabs(&tabbed, {open_tabs, 3}) && !channel_memory_set_tabs(&tabbed, {open_tabs, 3}) &&
              tabbed.tab_count == 3,
          "channel memory stores its tabs and reports only changes");
    u8 tab_record[kChannelMemoryFileBytes];
    const u32 tab_bytes = channel_memory_encode(tabbed, {tab_record, sizeof(tab_record)});
    ChannelMemory tab_decoded{};
    check(tab_bytes == 6 + kChannelMemoryEntryBytes + 1 + 3 * 17 + 3 + 5 + 6 + 4 && tab_record[4] == 2 &&
              channel_memory_decode({tab_record, tab_bytes}, &tab_decoded) && tab_decoded.count == 1 &&
              tab_decoded.tab_count == 3 && tab_decoded.tabs[0].channel_id == 201 &&
              tab_decoded.tabs[1].channel_id == 211 && tab_decoded.tabs[1].guild_id == 21 &&
              tab_decoded.tabs[2].channel_id == 30 && tab_decoded.tabs[2].guild_id == 0 &&
              tab_decoded.tabs[2].label_bytes == 6 && bytes_equal(tab_decoded.tabs[2].label, "Friend", 6) &&
              tab_decoded.pinned_count == 0,
          "a version 2 record round-trips its tabs in order");
    tab_record[tab_bytes - 5] ^= 1;
    check(!channel_memory_decode({tab_record, tab_bytes}, &untouched) && untouched.count == 1 &&
              !channel_memory_decode({tab_record, tab_bytes - 1}, &untouched),
          "a version 2 record with a changed tab or a missing byte is rejected");
    // One tab that cannot be used costs that tab: the entries and the other tabs survive. Encoding writes whatever the
    // table holds, so a bad tab reaches the record here as it would from a hand-edited file.
    ChannelMemory bad_tabs = tabbed;
    bad_tabs.tabs[1].channel_id = 0;
    u32 bad_tab_bytes = channel_memory_encode(bad_tabs, {tab_record, sizeof(tab_record)});
    ChannelMemory survivors{};
    bool skipped = bad_tab_bytes && channel_memory_decode({tab_record, bad_tab_bytes}, &survivors) &&
                   survivors.count == 1 && survivors.tab_count == 2 && survivors.tabs[0].channel_id == 201 &&
                   survivors.tabs[1].channel_id == 30 && survivors.tabs[1].label_bytes == 6;
    bad_tabs.tabs[1] = bad_tabs.tabs[0];
    bad_tab_bytes = channel_memory_encode(bad_tabs, {tab_record, sizeof(tab_record)});
    skipped = skipped && bad_tab_bytes && channel_memory_decode({tab_record, bad_tab_bytes}, &survivors) &&
              survivors.tab_count == 2 && survivors.tabs[0].channel_id == 201 && survivors.tabs[1].channel_id == 30;
    bad_tabs = tabbed;
    bad_tabs.tabs[0].label[0] = static_cast<char>(0xff);
    bad_tab_bytes = channel_memory_encode(bad_tabs, {tab_record, sizeof(tab_record)});
    check(skipped && bad_tab_bytes && channel_memory_decode({tab_record, bad_tab_bytes}, &survivors) &&
              survivors.count == 1 && survivors.tab_count == 2 && survivors.tabs[0].channel_id == 211 &&
              survivors.tabs[1].channel_id == 30,
          "a tab with no channel, a repeated one or a label that is not UTF-8 is skipped, and the rest is kept");
    // A record that claims more label than the file holds ends the tabs there; what came before it stays.
    const u32 cut_bytes = channel_memory_encode(tabbed, {tab_record, sizeof(tab_record)});
    const u32 cut_body = cut_bytes - 4;
    tab_record[cut_body - 7] = kChannelMemoryTabLabelBytes;
    byte_store_le32(tab_record + cut_body, hash32_bytes(tab_record, cut_body));
    check(channel_memory_decode({tab_record, cut_bytes}, &survivors) && survivors.count == 1 && survivors.tab_count == 2 &&
              survivors.tabs[1].channel_id == 211,
          "a tab record that runs past the file ends the tabs and keeps the earlier ones");
    check(channel_memory_set_tabs(&tabbed, {}) && tabbed.tab_count == 0 &&
              channel_memory_encode(tabbed, {tab_record, sizeof(tab_record)}) == 10 + kChannelMemoryEntryBytes &&
              tab_record[4] == 1,
          "clearing the tabs returns to a version 1 record");
    channel_memory_set_tabs(&tabbed, {open_tabs, 3});

    // Pinned conversations: appended once, moved among themselves, then a version 3 record after the tabs.
    ChannelMemory pins{};
    check(channel_memory_pin(&pins, 30, true) && channel_memory_pin(&pins, 31, true) &&
              channel_memory_pin(&pins, 32, true) && !channel_memory_pin(&pins, 31, true) &&
              !channel_memory_pin(&pins, 0, true) && !channel_memory_pin(&pins, 33, false) && pins.pinned_count == 3 &&
              pins.pinned[0] == 30 && pins.pinned[2] == 32,
          "pinning appends a conversation once and reports only changes");
    check(channel_memory_move_pin(&pins, 32, 30, false) && pins.pinned[0] == 32 && pins.pinned[1] == 30 &&
              pins.pinned[2] == 31 && channel_memory_move_pin(&pins, 32, 31, true) && pins.pinned[0] == 30 &&
              pins.pinned[1] == 31 && pins.pinned[2] == 32,
          "a pinned conversation moves before or after another");
    const u32 pins_revision = pins.revision;
    check(!channel_memory_move_pin(&pins, 30, 31, false) && !channel_memory_move_pin(&pins, 31, 30, true) &&
              !channel_memory_move_pin(&pins, 30, 30, true) && !channel_memory_move_pin(&pins, 30, 99, true) &&
              !channel_memory_move_pin(&pins, 99, 30, true) && pins.revision == pins_revision,
          "a move in place or with a conversation that is not pinned does nothing");
    check(channel_memory_pin(&pins, 31, false) && pins.pinned_count == 2 && pins.pinned[1] == 32 &&
              channel_memory_pin(&pins, 31, true) && pins.pinned[2] == 31,
          "unpinning closes the gap and pinning again puts the conversation last");
    // Move up and Move down pass over the pinned conversations that the store does not hold.
    ChannelMemory shown{};
    channel_memory_pin(&shown, 30, true);
    channel_memory_pin(&shown, 99, true);
    channel_memory_pin(&shown, 31, true);
    const ConstSlice<u64> shown_list{shown.pinned, shown.pinned_count};
    check(channel_memory_pin_neighbor(shown_list, f.state, 31, false) == 30 &&
              channel_memory_pin_neighbor(shown_list, f.state, 30, true) == 31 &&
              !channel_memory_pin_neighbor(shown_list, f.state, 30, false) &&
              !channel_memory_pin_neighbor(shown_list, f.state, 31, true) &&
              !channel_memory_pin_neighbor(shown_list, f.state, 201, false) &&
              !channel_memory_pin_neighbor(shown_list, f.state, 201, true),
          "Move up and Move down take the nearest pinned conversation the store holds");
    ChannelMemory pinned_tabs = tabbed;
    channel_memory_pin(&pinned_tabs, 31, true);
    channel_memory_pin(&pinned_tabs, 30, true);
    u8 pin_record[kChannelMemoryFileBytes];
    const u32 pin_bytes = channel_memory_encode(pinned_tabs, {pin_record, sizeof(pin_record)});
    ChannelMemory pin_decoded{};
    check(pin_bytes == 6 + kChannelMemoryEntryBytes + 1 + 3 * 17 + 3 + 5 + 6 + 1 + 2 * 8 + 4 && pin_record[4] == 3 &&
              channel_memory_decode({pin_record, pin_bytes}, &pin_decoded) && pin_decoded.count == 1 &&
              pin_decoded.tab_count == 3 && pin_decoded.tabs[2].channel_id == 30 && pin_decoded.pinned_count == 2 &&
              pin_decoded.pinned[0] == 31 && pin_decoded.pinned[1] == 30,
          "a version 3 record round-trips its tabs and pinned conversations in order");
    ChannelMemory pins_only{};
    channel_memory_remember(&pins_only, 20, 201, 0);
    channel_memory_pin(&pins_only, 30, true);
    const u32 pins_only_bytes = channel_memory_encode(pins_only, {pin_record, sizeof(pin_record)});
    check(pins_only_bytes == 6 + kChannelMemoryEntryBytes + 1 + 1 + 8 + 4 && pin_record[4] == 3 &&
              channel_memory_decode({pin_record, pins_only_bytes}, &pin_decoded) && pin_decoded.count == 1 &&
              pin_decoded.tab_count == 0 && pin_decoded.pinned_count == 1 && pin_decoded.pinned[0] == 30,
          "pinned conversations without tabs write a version 3 record with no tabs");
    // A zero or repeated id is skipped and a count past the file ends the list: the rest of the record stays.
    ChannelMemory bad_pins = pinned_tabs;
    bad_pins.pinned_count = 4;
    bad_pins.pinned[0] = 0;
    bad_pins.pinned[2] = 30;
    bad_pins.pinned[3] = 32;
    u32 bad_pin_bytes = channel_memory_encode(bad_pins, {pin_record, sizeof(pin_record)});
    check(channel_memory_decode({pin_record, bad_pin_bytes}, &pin_decoded) && pin_decoded.count == 1 &&
              pin_decoded.tab_count == 3 && pin_decoded.pinned_count == 2 && pin_decoded.pinned[0] == 30 &&
              pin_decoded.pinned[1] == 32,
          "a pinned id of zero or a repeated one is skipped, and the rest is kept");
    bad_pin_bytes = channel_memory_encode(pinned_tabs, {pin_record, sizeof(pin_record)});
    pin_record[bad_pin_bytes - 4 - 17] = 9;
    byte_store_le32(pin_record + bad_pin_bytes - 4, hash32_bytes(pin_record, bad_pin_bytes - 4));
    check(channel_memory_decode({pin_record, bad_pin_bytes}, &pin_decoded) && pin_decoded.tab_count == 3 &&
              pin_decoded.pinned_count == 2 && pin_decoded.pinned[1] == 30,
          "a pinned count past the file keeps the ids it holds");
    pin_record[10] ^= 1;
    check(!channel_memory_decode({pin_record, bad_pin_bytes}, &untouched) && untouched.count == 1,
          "a version 3 record with a changed byte is rejected");
    channel_memory_pin(&tabbed, 30, true);

    wchar_t path[512];
    ChannelMemory loaded{};
    const bool have_path = temporary_path(path, 512);
    ChannelMemory tab_loaded{};
    check(have_path && channel_memory_save_file(path, tabbed) && channel_memory_load_file(path, &tab_loaded) &&
              tab_loaded.count == 1 && channel_memory_latest(tab_loaded)->channel_id == 201 &&
              tab_loaded.tab_count == 3 && tab_loaded.tabs[2].channel_id == 30 && tab_loaded.tabs[1].guild_id == 21 &&
              tab_loaded.tabs[1].label_bytes == 5 && bytes_equal(tab_loaded.tabs[1].label, "Other", 5) &&
              tab_loaded.pinned_count == 1 && tab_loaded.pinned[0] == 30,
          "channel memory persists its entries, tabs and pinned conversations to a file");
    if (have_path) {
        DeleteFileW(path);
        check(write_raw(path, "MCCM\x01\x05garbage", 13) && !channel_memory_load_file(path, &loaded) && loaded.count == 0,
              "a corrupt file loads an empty table");
        DeleteFileW(path);
        check(channel_memory_load_file(path, &loaded) && loaded.count == 0, "a missing file is an empty table");
    }
    wchar_t profile[512];
    wchar_t other[512];
    const bool built = channel_memory_path(0x1234, profile, 512) && channel_memory_path(0x1235, other, 512);
    const u32 profile_length = built ? wide_length(profile, 512) : 0;
    check(built && profile_length > 0 && profile_length == wide_length(other, 512) &&
              !bytes_equal(profile, other, profile_length * 2) && !channel_memory_path(0, other, 512),
          "the file is keyed by profile");

    // Startup restoration through the READY pump.
    ChannelMemory previous{};
    channel_memory_remember(&previous, 0, 30, 0);
    channel_memory_remember(&previous, 21, 212, 0);
    Fixture startup;
    MessageTimeline timeline{};
    MessageEventPump pump{};
    u64 ids[4]{};
    check(initialize(startup), "startup fixture builds");
    pump.state = &startup.state;
    pump.timeline = &timeline;
    pump.guild_id_scratch = {ids, 4};
    channel_memory_seed_restore(previous, &startup.state);
    check(startup.state.restore_channel_id == 212 && startup.state.restore_guild_id == 21 &&
              !startup.state.home_selected && startup.state.last_private_channel_id == 30 &&
              !startup.state.selected_channel_id,
          "the latest selection becomes the restoration target before the first frame");
    const auto consume = [&](GatewayClientEventKind kind, GatewayClientDispatchKind dispatch, u64 time) noexcept {
        GatewayClientEvent e{};
        e.kind = kind;
        e.state.id = 1;
        e.dispatch_kind = dispatch;
        e.timestamp_ms = time;
        return message_event_pump_consume(&pump, e, {}).ok();
    };
    check(consume(GatewayClientEventKind::ready, GatewayClientDispatchKind::unknown, 100) &&
              startup.state.restore_channel_id == 212 && add_guild(startup, 21) && add(startup, 211, 21, 0, 0) &&
              !startup.state.selected_channel_id && add(startup, 212, 21, 0, 1) &&
              startup.state.selected_channel_id == 212 && startup.state.selected_guild_id == 21 &&
              !startup.state.restore_channel_id,
          "READY places the remembered channel when it arrives");
    check(add(startup, 30, 0, 3, 0) && chat_state_store_select_home(&startup.state).ok() &&
              startup.state.selected_channel_id == 30,
          "Home reopens the last conversation remembered by the previous run");

    Fixture missing;
    pump.state = &missing.state;
    check(initialize(missing), "fallback fixture builds");
    channel_memory_seed_restore(previous, &missing.state);
    check(consume(GatewayClientEventKind::ready, GatewayClientDispatchKind::unknown, 200) && add_guild(missing, 21) &&
              add(missing, 211, 21, 0, 0) && !missing.state.selected_channel_id &&
              consume(GatewayClientEventKind::dispatch, GatewayClientDispatchKind::ready_state_complete, 300) &&
              missing.state.selected_channel_id == 211 && !missing.state.restore_channel_id,
          "a remembered channel that no longer exists falls back to its guild's default");

    Fixture dm;
    pump.state = &dm.state;
    ChannelMemory home_last{};
    channel_memory_remember(&home_last, 20, 201, 0);
    channel_memory_remember(&home_last, 0, 31, 0);
    check(initialize(dm), "home fixture builds");
    channel_memory_seed_restore(home_last, &dm.state);
    check(dm.state.home_selected && dm.state.restore_guild_id == 0 &&
              consume(GatewayClientEventKind::ready, GatewayClientDispatchKind::unknown, 400) &&
              add(dm, 30, 0, 3, 0) && !dm.state.selected_channel_id && add(dm, 31, 0, 3, 0) &&
              dm.state.selected_channel_id == 31 && dm.state.home_selected,
          "a last conversation on Home is restored at startup");

    Fixture empty;
    check(initialize(empty), "empty fixture builds");
    channel_memory_seed_restore(ChannelMemory{}, &empty.state);
    check(!empty.state.restore_channel_id && !empty.state.home_selected && !empty.state.last_private_channel_id,
          "an empty memory leaves the default startup selection alone");
}
} // namespace maicord
