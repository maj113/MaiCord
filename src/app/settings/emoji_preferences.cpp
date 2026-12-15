#include "emoji_preferences.hpp"
#include "maicord/core/memory.hpp"
#include "../media/picker.hpp"
#include "../chat/composer/composer.hpp"
#include "account_broker.hpp"
#include "../shell/state.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/user/emoji_preferences.hpp"
#include "maicord/ui/chat/messages/reaction_picker.hpp"

namespace maicord::app_detail {
namespace {
constexpr u64 kUseFlushDelayMs = 60'000, kFailureBackoffMs = 30'000;
constexpr u32 kKeyBytes = kEmojiPreferencesMaximumKeyBytes;
// The patch codec bounds edits per write; later edits follow in the next write.
constexpr u32 kPatchEdits = 64;

struct Broker : AccountBroker {
    ReactionPreferenceRemoteUsage remote[kReactionPreferenceKindCount][kReactionPreferenceUsageCapacity];
    ReactionEmojiRef remote_favorites[kReactionPreferenceFavoriteCapacity];
    EmojiFrecencyEntry entries[kReactionPreferenceKindCount][kReactionPreferenceUsageCapacity];
    char entry_keys[kReactionPreferenceKindCount][kReactionPreferenceUsageCapacity][kKeyBytes];
    EmojiFavoriteEdit edits[kPatchEdits];
    char edit_keys[kPatchEdits][kKeyBytes];
    u32 remote_count[kReactionPreferenceKindCount], remote_favorite_count;
    // Borrowed from the settings-proto/2 copy of settings_revision (read_settings).
    EmojiPreferencesSnapshot snapshot;
    u64 retry_at;
    u32 submitted_edits, submitted_uses;
    u8 attempts;
};
Broker* broker;
u32 write(Slice<u8> output) noexcept;
void saved(FrecencySaveOutcome outcome) noexcept;
constexpr FrecencyWriter kWriter{write, saved};

ReactionPreferenceStore* store() noexcept {
    return g_app.account_ui ? &g_app.account_ui->reaction_preferences : nullptr;
}
__forceinline void clear_scope(Broker& p) noexcept {
    reset_value(&p.snapshot);
    p.settings_revision = 0;
    p.authoritative = p.fetch_wanted = false;
    p.attempts = 0;
    p.retry_at = 0;
}
Broker* ensure() noexcept {
    if (!broker) broker = commit_pages<Broker>();
    return broker;
}

bool visit_favorite(void* context, Utf8View key) noexcept {
    auto& p = *static_cast<Broker*>(context);
    const auto emoji = reaction_emoji_from_settings_key(key);
    if (emoji.valid() && p.remote_favorite_count < kReactionPreferenceFavoriteCapacity)
        p.remote_favorites[p.remote_favorite_count++] = emoji;
    return true;
}
struct FrecencyVisit {
    Broker* p;
    u32 kind;
};
bool visit_frecency(void* context, Utf8View key, const FrecencyItem& item) noexcept {
    auto& visit = *static_cast<FrecencyVisit*>(context);
    auto& p = *visit.p;
    const auto emoji = reaction_emoji_from_settings_key(key);
    if (!emoji.valid()) return true;
    u32 slot = 0;
    while (slot < p.remote_count[visit.kind] && !(p.remote[visit.kind][slot].emoji == emoji)) ++slot;
    if (slot == p.remote_count[visit.kind]) {
        if (slot == kReactionPreferenceUsageCapacity) return true;
        ++p.remote_count[visit.kind];
    }
    auto& target = p.remote[visit.kind][slot];
    target.emoji = emoji;
    target.total_uses = item.total_uses;
    target.recent_count = minimum<u8>(item.recent_count, static_cast<u8>(kReactionPreferenceRecentUseCapacity));
    for (u32 i = 0; i < target.recent_count; ++i)
        target.recent_uses[i] = item.recent_uses[item.recent_count - target.recent_count + i];
    return true;
}
__forceinline void apply_snapshot(Broker& p) noexcept {
    auto* preferences = store();
    if (!preferences) return;
    p.remote_favorite_count = 0;
    p.remote_count[0] = p.remote_count[1] = 0;
    emoji_preferences_visit_favorites(p.snapshot.favorites, visit_favorite, &p);
    FrecencyVisit reaction{&p, static_cast<u32>(ReactionPreferenceKind::reaction)};
    FrecencyVisit message{&p, static_cast<u32>(ReactionPreferenceKind::message)};
    emoji_preferences_visit_frecency(p.snapshot.reaction_frecency, visit_frecency, &reaction);
    emoji_preferences_visit_frecency(p.snapshot.frecency, visit_frecency, &message);
    reaction_preferences_apply_remote(preferences, {p.remote_favorites, p.remote_favorite_count},
                                      {p.remote[0], p.remote_count[0]}, {p.remote[1], p.remote_count[1]},
                                      clock_unix_milliseconds());
    application_media_picker_emoji_preferences_changed();
    application_request_frame();
    if (g_app.composer_autocomplete.kind == ComposerAutocompleteKind::emoji) refresh_active_autocomplete();
}
// Reads the settings-proto/2 copy again once it changed. Its groups are borrowed: whatever reads p.snapshot reads
// through here first.
void refresh(Broker& p) noexcept {
    const u64 revision = application_frecency_settings_revision();
    if (p.settings_revision == revision) return;
    p.settings_revision = revision;
    const ConstSlice<u8> message = application_frecency_settings_message();
    const bool valid = message.data && emoji_preferences_decode(message, &p.snapshot) == EmojiPreferencesError::none;
    if (!valid) reset_value(&p.snapshot);
    p.authoritative = valid && application_frecency_settings_current();
    if (p.authoritative) p.fetch_wanted = false;
    else if (application_frecency_settings_failed() && p.fetch_wanted) {
        // The GET failed: it goes again after the backoff, three times.
        p.retry_at = clock_monotonic_milliseconds() + kFailureBackoffMs;
        if (++p.attempts >= 3) {
            p.attempts = 0;
            p.fetch_wanted = false;
        }
    }
    if (valid) apply_snapshot(p);
}

// Keys match observed entries by emoji, so keys other clients wrote are sent
// back as received; this client's own key is only used for new entries.
u64 preference_identity(Utf8View key) noexcept {
    const auto emoji = reaction_emoji_from_settings_key(key);
    return !emoji.valid() ? 0 : emoji.custom() ? emoji.custom_id : (1ull << 63) | emoji.catalog_index;
}
__forceinline bool use_pending(const ReactionPreferenceStore& preferences, u32 kind, ReactionEmojiRef emoji) noexcept {
    for (u32 i = 0; i < preferences.pending_use_count; ++i)
        if (static_cast<u32>(preferences.pending_uses[i].kind) == kind && preferences.pending_uses[i].emoji == emoji)
            return true;
    return false;
}

// Monotonic time when the batched uses should be written, or 0 when none.
u64 uses_due(const ReactionPreferenceStore& preferences) noexcept {
    if (!preferences.pending_use_count) return 0;
    // Batch composer and reaction uses; the official client sends them with later saves.
    u64 oldest = ~u64{0};
    for (u32 i = 0; i < preferences.pending_use_count; ++i)
        oldest = minimum(oldest, preferences.pending_uses[i].timestamp_ms);
    const u64 unix_now = clock_unix_milliseconds(), now = clock_monotonic_milliseconds();
    return now + (oldest + kUseFlushDelayMs > unix_now ? oldest + kUseFlushDelayMs - unix_now : 0);
}
// Tells the settings lane what the preferences need: a current copy for the picker and ':' suggestions (a write
// asks for one too), then the save of favorite edits at once and of uses with their batch. After a failure both
// wait for the backoff.
void schedule(const Broker& p) noexcept {
    const auto* preferences = store();
    const u64 retry = maximum<u64>(1, p.retry_at);
    const u64 uses = preferences ? uses_due(*preferences) : 0;
    const bool edits = preferences && preferences->favorite_edit_count;
    application_frecency_settings_want(&kWriter, p.fetch_wanted ? retry : 0);
    application_frecency_settings_save(&kWriter, edits ? retry : uses ? maximum(retry, uses) : 0);
}
void read_settings(Broker& p) noexcept {
    refresh(p);
    schedule(p);
}
// The favorite edits (at most kPatchEdits) and, with pending uses, both frecency tables, written on the copy.
u32 write(Slice<u8> output) noexcept {
    auto* p = broker;
    auto* preferences = store();
    if (!p || !preferences || !broker_scope(*p)) return 0;
    refresh(*p);
    EmojiPreferencesPatch request{};
    u32 edit_count = 0;
    const u32 sending = minimum(preferences->favorite_edit_count, kPatchEdits);
    for (u32 i = 0; i < sending; ++i) {
        const u32 bytes =
            reaction_emoji_settings_key(preferences->favorite_edits[i].emoji, {p->edit_keys[edit_count], kKeyBytes});
        if (bytes) {
            p->edits[edit_count] = {{p->edit_keys[edit_count], bytes}, preferences->favorite_edits[i].favorite};
            ++edit_count;
        }
    }
    request.observed_favorites = p->snapshot.favorites;
    request.favorite_edits = {p->edits, edit_count};
    request.write_frecency = preferences->pending_use_count != 0;
    if (request.write_frecency) {
        u32 counts[kReactionPreferenceKindCount]{};
        for (u32 kind = 0; kind < kReactionPreferenceKindCount; ++kind) {
            const auto& table = preferences->tables[kind];
            for (const auto& usage : table.usage) {
                if (!usage.occupied) continue;
                const u32 bytes =
                    reaction_emoji_settings_key(usage.emoji, {p->entry_keys[kind][counts[kind]], kKeyBytes});
                if (!bytes) continue;
                auto& entry = p->entries[kind][counts[kind]];
                entry.key = {p->entry_keys[kind][counts[kind]], bytes};
                entry.updated = use_pending(*preferences, kind, usage.emoji);
                entry.item.total_uses = usage.total_uses;
                entry.item.frecency = static_cast<i32>(usage.frecency);
                entry.item.score = usage.score;
                entry.item.recent_count = usage.recent_count;
                for (u32 i = 0; i < usage.recent_count; ++i)
                    entry.item.recent_uses[i] = usage.recent_uses[i];
                ++counts[kind];
            }
        }
        request.observed_reaction_frecency = p->snapshot.reaction_frecency;
        request.observed_frecency = p->snapshot.frecency;
        request.reaction_frecency = {p->entries[0], counts[0]};
        request.frecency = {p->entries[1], counts[1]};
    }
    request.identity = preference_identity;
    // Unrepresentable edits alone write nothing; the answer drops them.
    p->submitted_edits = sending;
    p->submitted_uses = preferences->pending_use_count;
    if (!request.favorite_edits.count && !request.write_frecency) return 0;
    const auto written = emoji_preferences_write(request, output);
    return written.ok() ? written.bytes : ~0u;
}
void saved(FrecencySaveOutcome outcome) noexcept {
    auto* p = broker;
    auto* preferences = store();
    if (!p || !preferences || !broker_scope(*p)) return;
    if (outcome == FrecencySaveOutcome::saved) {
        reaction_preferences_commit(preferences, p->submitted_edits, p->submitted_uses);
        p->attempts = 0;
        p->retry_at = 0;
    } else if (outcome == FrecencySaveOutcome::failed && ++p->attempts < 3) {
        p->retry_at = clock_monotonic_milliseconds() + kFailureBackoffMs;
    } else {
        // Out of date twice, over the favorite limit, or failed three times: drop this batch of edits, keep uses.
        reaction_preferences_commit(preferences, p->submitted_edits, 0);
        p->attempts = 0;
    }
    p->submitted_edits = p->submitted_uses = 0;
    p->settings_revision = 0;
    read_settings(*p);
}
}

bool application_emoji_preferences_toggle_favorite(ReactionEmojiRef emoji) noexcept {
    auto* preferences = store();
    if (!preferences || !reaction_preferences_toggle_favorite_emoji(preferences, emoji).ok()) return false;
    if (ensure()) application_emoji_preferences_synchronize();
    application_request_frame();
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
bool application_emoji_preferences_favorite(ReactionEmojiRef emoji) noexcept {
    const auto* preferences = store();
    if (!preferences) return false;
    const auto favorites = reaction_preferences_favorites(*preferences);
    for (u32 i = 0; i < favorites.count; ++i)
        if (favorites[i] == emoji) return true;
    return false;
}

u32 application_emoji_preferences_revision() noexcept {
    const auto* preferences = store();
    return preferences ? preferences->revision : 0;
}
#endif

void application_emoji_preferences_track_reaction(ReactionEmojiRef emoji) noexcept {
    auto* preferences = store();
    if (!preferences || !emoji.valid()) return;
    // A reaction counts toward both the reaction and composer histories.
    const u64 now = clock_unix_milliseconds();
    reaction_preferences_track_emoji(preferences, ReactionPreferenceKind::reaction, emoji, now);
    reaction_preferences_track_emoji(preferences, ReactionPreferenceKind::message, emoji, now);
    if (ensure()) application_emoji_preferences_synchronize();
}

ApplicationEmojiUse application_emoji_preferences_scan(Utf8View content) noexcept {
    ApplicationEmojiUse uses{};
    uses.count = reaction_emoji_scan_message(content, {uses.emoji, kApplicationEmojiUseCapacity});
    return uses;
}

void application_emoji_preferences_track_message(const ApplicationEmojiUse& uses) noexcept {
    auto* preferences = store();
    if (!preferences || !uses.count) return;
    const u64 now = clock_unix_milliseconds();
    for (u32 i = 0; i < uses.count; ++i)
        reaction_preferences_track_emoji(preferences, ReactionPreferenceKind::message, uses.emoji[i], now);
    if (ensure()) application_emoji_preferences_synchronize();
}

ConstSlice<u8> application_emoji_preferences_sticker_frecency() noexcept {
    const auto* p = broker;
    // Borrowed from the copy, so only while the copy is the one read last.
    return p && broker_scope(*p) && p->settings_revision == application_frecency_settings_revision()
               ? p->snapshot.sticker_frecency
               : ConstSlice<u8>{};
}

void application_emoji_preferences_open() noexcept {
    if (!account_online() || !ensure()) return;
    application_emoji_preferences_synchronize();
    auto& p = *broker;
    if (broker_scope(p) && !p.authoritative) {
        p.fetch_wanted = true;
        p.retry_at = 0;
        schedule(p);
    }
}

void application_emoji_preferences_load() noexcept {
    if (!account_online() || !ensure()) return;
    application_emoji_preferences_synchronize();
    auto& p = *broker;
    if (broker_scope(p) && !p.authoritative && !p.fetch_wanted) {
        p.fetch_wanted = true;
        schedule(p);
    }
}

void application_emoji_preferences_synchronize() noexcept {
    auto* p = broker;
    if (!p) return;
    if (!broker_scope(*p)) {
        if (p->profile_id || p->self_user_id) {
            clear_scope(*p);
            p->profile_id = p->self_user_id = 0;
        }
        if (!account_online()) return;
        // Fetched lazily: on the first picker open or before the first write.
        broker_bind(*p);
    }
    read_settings(*p);
}

void application_emoji_preferences_release() noexcept {
    auto* p = broker;
    if (!p) return;
    broker = nullptr;
    application_frecency_settings_want(&kWriter, 0);
    application_frecency_settings_save(&kWriter, 0);
    dispose(p);
}
}
