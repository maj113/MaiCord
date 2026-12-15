#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {

// Server details that GuildRecord does not hold, kept per guild beside the
// chat state: boost state, system-message flags, community channels, the
// description and vanity code, and features.

// Fields observed for a guild; only these replace stored values.
enum GuildDetailField : u16 {
    guild_detail_premium_tier = 1u << 0,
    guild_detail_boost_count = 1u << 1,
    guild_detail_system_channel_flags = 1u << 2,
    guild_detail_rules_channel = 1u << 3,
    guild_detail_public_updates_channel = 1u << 4,
    guild_detail_safety_alerts_channel = 1u << 5,
    guild_detail_progress_bar = 1u << 6,
    guild_detail_description = 1u << 7,
    guild_detail_vanity = 1u << 8,
    guild_detail_incidents = 1u << 9,
    // The complete features array; every name is carried.
    guild_detail_features = 1u << 10,
    guild_detail_member_count = 1u << 11,
    guild_detail_splash = 1u << 12,
    // preferred_locale, and owner_configured_content_level with nsfw_level.
    guild_detail_preferred_locale = 1u << 13,
    guild_detail_content_level = 1u << 14,
    guild_detail_discovery_splash = 1u << 15,
    guild_detail_all = 0xFFFF,
};

// Features Server Settings reads, decoded from the feature names. Names
// without a bit are still kept verbatim where the raw list is retained.
enum GuildFeature : u64 {
    guild_feature_more_emoji = 1ull << 0,
    guild_feature_more_stickers = 1ull << 1,
    guild_feature_role_icons = 1ull << 2,
    guild_feature_banner = 1ull << 3,
    guild_feature_animated_banner = 1ull << 5,
    guild_feature_community = 1ull << 6,
    guild_feature_activity_feed_enabled = 1ull << 7,
    guild_feature_activity_feed_disabled = 1ull << 8,
    guild_feature_vanity_url = 1ull << 9,
    guild_feature_invite_splash = 1ull << 10,
    guild_feature_creator_monetizable = 1ull << 18,
    guild_feature_creator_monetizable_provisional = 1ull << 19,
    guild_feature_creator_monetizable_disabled = 1ull << 20,
    guild_feature_summaries_ga = 1ull << 24,
    guild_feature_summaries_enabled = 1ull << 25,
    // GUILD_TAGS (the Server Tag) and the badge packs it may add.
    guild_feature_guild_tags = 1ull << 32,
    guild_feature_badge_pack_pets = 1ull << 33,
    guild_feature_badge_pack_flex = 1ull << 34,
    guild_feature_badge_pack_plant = 1ull << 35,
    guild_feature_badge_pack_creepy_crawlies = 1ull << 36,
    // Access: discovery and membership screening; VERIFIED and PARTNERED
    // servers skip the discovery requirements.
    guild_feature_discoverable = 1ull << 40,
    guild_feature_verification_gate = 1ull << 41,
    guild_feature_manual_approval = 1ull << 42,
    guild_feature_preview_enabled = 1ull << 43,
    guild_feature_verified = 1ull << 44,
    guild_feature_partnered = 1ull << 45,
    // The boost goal leaves out the boosts of level 3 (see guild_boost_goal).
    guild_feature_tier_3_override = 1ull << 46,
};
// Zero for names Server Settings does not act on.
u64 guild_feature_bit(Utf8View name) noexcept;
// The canonical name of one guild_feature_* bit; empty for anything else.
Utf8View guild_feature_name(u64 bit) noexcept;
// Walks a run of feature names, each one length byte and its bytes. False
// at the end or at a malformed entry.
bool guild_feature_name_next(ConstSlice<u8> names, u32* cursor, Utf8View* name) noexcept;

inline constexpr u32 kGuildDetailDescriptionMaximumBytes = 1'200;
inline constexpr u32 kGuildDetailVanityMaximumBytes = 64;
// An image hash: 32 hex characters, "a_" first when animated.
inline constexpr u32 kGuildDetailHashBytes = 34;
// A locale code (en-US, es-419).
inline constexpr u32 kGuildDetailLocaleBytes = 8;

// The Server Hub's gate, as the guild object carries it: the guild experiment "2026-09-guild-spaces" (Murmur3
// kGuildSpaceExperimentHash in `experiments.assignments`) and guild_space_settings. A known bit says the object
// carried that part, so an update without it keeps the stored bits.
inline constexpr u32 kGuildSpaceExperimentHash = 4201393060u;
enum GuildSpaceBit : u8 {
    guild_space_trial = 1u << 0, // the experiment's variant 1 (enabled), not only as an eligibility gate
    guild_space_trial_known = 1u << 1,
    guild_space_disabled = 1u << 2,  // settings.enabled is false
    guild_space_published = 1u << 3, // settings.enabled with publish_status 1 (PUBLISHED)
    guild_space_settings_known = 1u << 4,
};
// The official client's rule: the experiment is on and the settings are not disabled. Only an account that can
// manage the server sees an unpublished hub.
constexpr bool guild_space_visible(u8 space, bool manage) noexcept {
    return (space & guild_space_trial) && !(space & guild_space_disabled) &&
           (manage || (space & guild_space_published));
}
// The Boost Goal's target: 14 boosts for level 3 (none with PREMIUM_TIER_3_OVERRIDE), plus the perks that level
// does not include. These are the Server Tag (3), enhanced role colours (3) and the four badge packs (3, 5, 3, 2).
// The official client also adds two perks that it shows only under experiments. MaiCord does not show them.
constexpr u32 guild_boost_goal(u64 features) noexcept {
    return (features & guild_feature_tier_3_override ? 0u : 14u) + 19u;
}

// The fixed part of one guild's details, as the Gateway decoder stores it ahead of its texts in the event payload
// (gateway_client_event_guild_details) and the store reads it. `known` holds guild_detail_* bits.
struct GuildDetails {
    u64 rules_channel_id;
    u64 public_updates_channel_id;
    u64 safety_alerts_channel_id;
    u32 system_channel_flags;
    u32 premium_subscription_count;
    u32 member_count;
    u16 known;
    u16 description_bytes;
    u16 feature_names_bytes;
    u16 feature_count;
    u8 vanity_bytes;
    u8 premium_tier;
    bool premium_progress_bar_enabled;
    // The invite splash hash; empty for none.
    u8 splash_bytes;
    char splash[kGuildDetailHashBytes];
    // preferred_locale (en-US, es-419) and the content levels.
    u8 preferred_locale_bytes;
    u8 owner_configured_content_level;
    u8 nsfw_level;
    char preferred_locale[kGuildDetailLocaleBytes];
    // The Discovery banner hash; empty for none.
    u8 discovery_splash_bytes;
    char discovery_splash[kGuildDetailHashBytes];
    // The Server Hub's gate (GuildSpaceBit).
    u8 space;
};
static_assert(sizeof(GuildDetails) == 136);

struct GuildDetailRecord {
    u64 guild_id;
    u64 rules_channel_id;
    u64 public_updates_channel_id;
    u64 safety_alerts_channel_id;
    u64 features;
    u32 system_channel_flags;
    u32 premium_subscription_count;
    // The guild's member_count when it was created or joined.
    u32 member_count;
    // Text bank region: description, vanity code, then the retained names.
    u32 text_offset;
    u16 description_bytes;
    u16 feature_names_bytes;
    u16 feature_count;
    u16 known;
    u8 vanity_bytes;
    u8 premium_tier;
    bool premium_progress_bar_enabled;
    // The names below are the server's complete list in its order.
    bool feature_names_kept;
    u8 splash_bytes;
    char splash[kGuildDetailHashBytes];
    u8 preferred_locale_bytes;
    // 0 default, 1 explicit, 2 safe, 3 age-restricted.
    u8 owner_configured_content_level;
    u8 nsfw_level;
    char preferred_locale[kGuildDetailLocaleBytes];
    u8 discovery_splash_bytes;
    char discovery_splash[kGuildDetailHashBytes];
    u8 space; // GuildSpaceBit
};

struct GuildDetailStore {
    GuildDetailRecord* records;
    char* text;
    u32 capacity;
    u32 count;
    u32 text_capacity;
    u32 text_used;
    u32 revision;
};

// One guild's observation: the fields `details.known` names, and its texts. Views are borrowed for the call; the
// byte counts of the texts in `details` are not read. Feature names replace the stored run only when
// keep_feature_names is set; otherwise the stored run is dropped while the feature bits still update.
struct GuildDetailInput {
    u64 guild_id;
    GuildDetails details;
    Utf8View description;
    Utf8View vanity_url_code;
    ConstSlice<u8> feature_names;
    bool keep_feature_names;
};

bool guild_detail_store_bind(GuildDetailStore* store, Slice<GuildDetailRecord> records, Slice<char> text) noexcept;
void guild_detail_store_clear(GuildDetailStore* store) noexcept;
// False for invalid input or a full record table. When the text bank cannot
// hold everything even after compaction, the retained names go first, then
// the description; their known bits are cleared.
bool guild_detail_store_apply(GuildDetailStore* store, const GuildDetailInput& input) noexcept;
bool guild_detail_store_remove(GuildDetailStore* store, u64 guild_id) noexcept;
const GuildDetailRecord* guild_detail_store_find(const GuildDetailStore& store, u64 guild_id) noexcept;
Utf8View guild_detail_store_vanity_url_code(const GuildDetailStore& store, const GuildDetailRecord& record) noexcept;
inline Utf8View guild_detail_store_splash(const GuildDetailRecord& record) noexcept {
    return {record.splash, record.splash_bytes};
}
// Empty unless feature_names_kept.
ConstSlice<u8> guild_detail_store_feature_names(const GuildDetailStore& store, const GuildDetailRecord& record) noexcept;

} // namespace maicord
