#include "maicord/app/chat/channel_memory.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
bool temporary_path(wchar_t* path, u32 capacity) noexcept {
    const DWORD length = GetTempPathW(capacity, path);
    constexpr wchar_t name[] = L"maicord-channel-memory-test.bin";
    if (!length || length + sizeof(name) / sizeof(wchar_t) > capacity) return false;
    for (u32 i = 0; i < sizeof(name) / sizeof(wchar_t); ++i) path[length + i] = name[i];
    return true;
}
bool write_raw(const wchar_t* path, const void* bytes, u32 count) noexcept {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool ok = file != INVALID_HANDLE_VALUE && WriteFile(file, bytes, count, &written, nullptr);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    return ok;
}
ChannelMemoryTab make_tab(u64 channel, u64 guild, const char* label) noexcept {
    ChannelMemoryTab tab{channel, guild, 0, {}};
    while (label[tab.label_bytes]) tab.label[tab.label_bytes] = label[tab.label_bytes], ++tab.label_bytes;
    return tab;
}
} // namespace

void test_channel_memory(void (*check)(bool, const char*) noexcept) noexcept {
    ChannelMemory visits{};
    channel_memory_remember(&visits, 20, 202, 0);
    channel_memory_remember(&visits, 0, 31, 0);
    channel_memory_remember(&visits, 21, 212, 0);
    channel_memory_remember(&visits, 20, 204, 202);

    u8 record[kChannelMemoryFileBytes];
    const u32 bytes = channel_memory_encode(visits, {record, sizeof(record)});
    ChannelMemory decoded{};
    bool same = bytes && channel_memory_decode({record, bytes}, &decoded) && decoded.count == visits.count;
    for (u32 i = 0; same && i < visits.count; ++i)
        same = decoded.entries[i].guild_id == visits.entries[i].guild_id &&
               decoded.entries[i].channel_id == visits.entries[i].channel_id &&
               decoded.entries[i].parent_id == visits.entries[i].parent_id;
    check(same && visits.count == 3 && bytes == 10 + visits.count * kChannelMemoryEntryBytes,
          "channel memory round-trips in order");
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
    for (u64 id = 1; id <= kChannelMemoryPinCapacity; ++id) channel_memory_pin(&full, id + 3000, true);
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
}
} // namespace maicord
