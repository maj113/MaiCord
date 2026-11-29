#include "maicord/model/chat/reaction_preferences.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "../../support/test_output.hpp"

#include "maicord/core/win32_kernel.hpp"
#include "../../support/released_memory.hpp"

namespace maicord::reaction_preference_storage_test {
u32 failures;
void check(bool success, const char* message) noexcept {
    test_check(&failures, success, message);
}
bool vm(const void* address, DWORD expected) noexcept {
    MEMORY_BASIC_INFORMATION information{};
    return VirtualQuery(address, &information, sizeof(information)) == sizeof(information) && information.State == expected;
}
void ownership() noexcept {
    ReactionPreferenceStore store{};
    check(reaction_preferences_initialize(&store) && !store.collapsed_guilds.arena.base &&
        !store.collapsed_guilds.arena.committed, "reaction storage: initialized account retains no guild bank reservation or commitment");
    check(reaction_preferences_toggle_favorite_emoji(&store, reaction_emoji_unicode(4)).ok() &&
        reaction_preferences_track_emoji(&store, ReactionPreferenceKind::reaction, reaction_emoji_unicode(4), 1000).ok() &&
        reaction_preferences_toggle_section(&store, 1).ok() && !store.collapsed_guilds.arena.base,
        "reaction storage: favorites, scoring and Unicode collapse do not allocate a guild bank");
    const auto first = reaction_preferences_toggle_section(&store, 16, 1007);
    auto* base = store.collapsed_guilds.arena.base;
    SYSTEM_INFO system{}; GetSystemInfo(&system);
    check(first.ok() && first.changed && base && vm(base, MEM_COMMIT) &&
        store.collapsed_guilds.arena.committed == system.dwPageSize &&
        reaction_preferences_section_collapsed(store, 16, 1007),
        "reaction storage: first guild collapse commits exactly one native page before publishing identity");
    for (u32 i = 0; i < kReactionPreferenceCollapsedGuildCapacity - 1; ++i)
        check(reaction_preferences_toggle_section(&store, 16, 2000 + i).ok(),
            "reaction storage: all 256 distinct guild identities remain supported");
    const u32 revision = store.revision;
    check(store.collapsed_guild_count == 256 && store.collapsed_guilds.capacity == 256 &&
        store.collapsed_guilds.arena.base == base && store.collapsed_guilds.arena.committed == system.dwPageSize &&
        reaction_preferences_toggle_section(&store, 16, 9000).error == ReactionPreferenceError::capacity &&
        store.collapsed_guild_count == 256 && store.revision == revision,
        "reaction storage: full-capacity overflow preserves state and stable bank with no extra page");
    check(reaction_preferences_toggle_section(&store, 16, 1007).ok() &&
        !reaction_preferences_section_collapsed(store, 16, 1007) && reaction_preferences_section_collapsed(store, 16, 2254),
        "reaction storage: removing first guild retains the final shifted identity");
    const auto expanded = memory_mark(base);
    for (u32 i = 0; i < kReactionPreferenceCollapsedGuildCapacity - 1; ++i)
        check(reaction_preferences_toggle_section(&store, 16, 2000 + i).ok(), "reaction storage: every retained guild can expand");
    check(!store.collapsed_guild_count && !store.collapsed_guilds.arena.base && memory_released(expanded) &&
        reaction_preferences_is_favorite_emoji(store, reaction_emoji_unicode(4)) && reaction_preferences_section_collapsed(store, 1),
        "reaction storage: last expansion releases the bank without losing favorite or Unicode section state");
    check(reaction_preferences_toggle_section(&store, 16, 1007).ok(), "reaction storage: collapse can allocate again after complete expansion");
    const auto released = memory_mark(store.collapsed_guilds.arena.base);
    reaction_preferences_release(&store);
    check(!store.next_sequence && !store.collapsed_guild_count && !store.collapsed_guilds.arena.base && memory_released(released),
        "reaction storage: explicit account release frees the bank and clears preference ownership");
}
// A read-only view over the bank's reservation makes the real commit fail.
void commit_failure() noexcept {
    ReactionPreferenceStore store{};
    auto& bank = store.collapsed_guilds;
    const bool reserved = reaction_preferences_initialize(&store) &&
                          stable_storage_initialize(&bank, 256, 0, sizeof(u64), alignof(u64), true);
    auto* original = bank.arena.base;
    HANDLE mapping = reserved ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READONLY, 0,
                                                   static_cast<DWORD>(bank.arena.reserved), nullptr)
                              : nullptr;
    auto* view = mapping ? static_cast<u8*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, bank.arena.reserved)) : nullptr;
    bool refused = false;
    if (view) {
        bank.arena.base = view;
        const u32 revision = store.revision;
        const auto result = reaction_preferences_toggle_section(&store, 16, 42);
        refused = result.error == ReactionPreferenceError::capacity && !result.changed && store.revision == revision &&
                  !store.collapsed_guild_count && !bank.capacity && !bank.arena.offset && !bank.arena.committed &&
                  !reaction_preferences_section_collapsed(store, 16, 42) && bank.arena.base == view;
        bank.arena.base = original;
        UnmapViewOfFile(view);
    }
    if (mapping) CloseHandle(mapping);
    check(refused, "reaction storage: actual commit rejection preserves revision, identity set and retained owner for retry");
    check(reaction_preferences_toggle_section(&store, 16, 42).ok() && reaction_preferences_section_collapsed(store, 16, 42),
        "reaction storage: restoring the original reservation allows retry of the same guild identity");
    const auto retried = memory_mark(original);
    reaction_preferences_release(&store);
    check(memory_released(retried), "reaction storage: retry owner releases its original VM reservation");
}
} // namespace maicord::reaction_preference_storage_test

MAICORD_TEST_ENTRY(maicord_reaction_preference_storage_entry) {
    using namespace maicord::reaction_preference_storage_test;
    ownership(); commit_failure();
    ::maicord::test_process_exit(failures ? 1u : 0u);
}
