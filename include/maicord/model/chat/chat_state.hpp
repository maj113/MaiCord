#pragma once

#include "maicord/core/utf.hpp"
#include "maicord/model/chat/upload_allowance.hpp"
#include "maicord/model/chat/content_policy.hpp"

namespace maicord {
struct PrivateChannelStore;
struct ReadStateStore;
struct StableStorage;
struct RelationshipStore;
struct ChatStateStore;

inline constexpr u32 kChannelObfuscatedFlag = 1u << 17;
inline constexpr u8 kChannelContentAgeRestricted = 1u << 0;
inline constexpr u32 kGuildRoleMaximum = 256;
inline constexpr u32 kGuildIconHashMaximumBytes = 34;
// Boost tier 3 allows 250 static, 250 animated and 25 role-subscription emoji,
// plus purchased slots.
inline constexpr u32 kGuildEmojiMaximum = 640;
inline constexpr u32 kCustomEmojiNameMaximumBytes = 32;

enum ChannelAction : u32 {
    channel_action_view = 1u << 0,
    channel_action_read_history = 1u << 1,
    channel_action_send_messages = 1u << 2,
    channel_action_add_reactions = 1u << 3,
    channel_action_attach_files = 1u << 4,
    channel_action_mention_everyone = 1u << 5,
    channel_action_manage_messages = 1u << 6,
    channel_action_manage_channel = 1u << 7,
    channel_action_manage_threads = 1u << 8,
    channel_action_create_public_threads = 1u << 9,
    channel_action_connect = 1u << 10,
    channel_action_stream = 1u << 11,
    channel_action_move_members = 1u << 12,
    channel_action_send_voice_messages = 1u << 13,
    channel_action_pin_messages = 1u << 14,
};

enum class GuildMutationKind : u8 { create, update, unavailable, remove };

enum GuildSettingsField : u16 {
    guild_settings_mfa_level = 1u << 0,
    guild_settings_verification_level = 1u << 1,
    guild_settings_default_notifications = 1u << 2,
    guild_settings_explicit_content_filter = 1u << 3,
    guild_settings_system_channel = 1u << 4,
    guild_settings_afk_channel = 1u << 5,
    guild_settings_afk_timeout = 1u << 6,
    guild_settings_self_timeout = 1u << 7,
    // The current member's pending and onboarding state (GuildSelfMember).
    guild_settings_self_member = 1u << 8,
    // Quarantine is independent of pending/onboarding partial observations.
    guild_settings_self_quarantine = 1u << 9,
    guild_settings_all = 0x3FFu,
};
// GuildSettings::self_member bits, from the member object's pending flag and
// member flags for onboarding and AutoMod quarantine.
enum GuildSelfMember : u8 {
    guild_self_member_pending = 1u << 0,
    guild_self_member_onboarding_completed = 1u << 1,
    // Previewing (lurking): a live GUILD_CREATE without a join time and
    // without the current member. A later member update replaces it.
    guild_self_member_lurking = 1u << 2,
    guild_self_member_quarantined = 1u << 3,
};
// Active AutoMod name and guild-tag quarantine flags. The retired bio flag
// does not quarantine a member.
constexpr bool guild_member_flags_quarantined(u32 flags) noexcept {
    return (flags & ((1u << 7) | (1u << 10))) != 0;
}
// Community features carried in GuildRecord::upload_features above the
// upload-size bits (1, 2, 4), from the guild's features array, and
// ANIMATED_BANNER (an a_ banner animates only with it).
enum GuildCommunityFeature : u8 {
    guild_record_community = 1u << 3,
    guild_record_onboarding = 1u << 4,
    guild_record_verification_gate = 1u << 5,
    guild_record_onboarding_prompts = 1u << 6,
    guild_record_animated_banner = 1u << 7,
};
// Rules hold the composer while the member is pending in a server that
// screens members (onboarding servers clear pending through onboarding).
constexpr bool guild_rules_gate(u8 features, u8 self_member, bool self_member_known) noexcept {
    return self_member_known && (self_member & guild_self_member_pending) &&
           ((features & guild_record_verification_gate) || !(features & guild_record_onboarding));
}

// Partial observation; only fields in `known` replace stored values.
struct GuildSettings {
    u64 system_channel_id;
    u64 afk_channel_id;
    u32 afk_timeout_seconds;
    // Unix seconds; zero when the current account is not timed out.
    u32 self_communication_disabled_until;
    u16 known;
    u8 mfa_level;
    u8 verification_level;
    u8 default_message_notifications;
    u8 explicit_content_filter;
    u8 self_member;
};
constexpr bool guild_self_quarantined(const GuildSettings& settings) noexcept {
    return (settings.known & guild_settings_self_quarantine) &&
           (settings.self_member & guild_self_member_quarantined);
}

// The input structs have no default member initializers: with them `T x{}` stores field by field, without them it is
// one fill. Omitted trailing members of a braced list and `T x{}` are still zero; never declare one as `T x;`.
struct GuildInput {
    u64 id;
    Utf8View name;
    GuildMutationKind kind;
    u64 owner_id;
    Utf8View icon_hash;
    bool icon_known;
    u8 upload_features;
    bool upload_features_known;
    // ENHANCED_ROLE_COLORS; replaces the stored flag with upload_features.
    bool enhanced_role_colors;
    u8 nsfw_level;
    bool nsfw_level_known;
    const GuildSettings* settings;
    // "banner" key seen: the hash (empty for null) replaces the stored one.
    Utf8View banner_hash;
    bool banner_known;
    // The current member's join time (the gateway guild's joined_at) in Unix seconds; zero keeps the stored one.
    u32 joined_seconds;
};

struct ChannelInput {
    u64 id;
    u64 guild_id;
    u64 parent_id;
    Utf8View name;
    u32 position;
    u32 flags;
    u8 type;
    u64 last_message_id;
    bool last_message_known;
    u64 member_list_id;
    bool member_list_id_known;
    bool name_known;
    bool thread_archived;
    bool thread_archived_known;
    u8 content_policy;
    bool content_policy_known;
    bool thread_locked;
    bool thread_locked_known;
    bool thread_self_joined;
    bool thread_self_joined_known;
    bool thread_listed_active;
    bool thread_active_known;
    u16 rate_limit_per_user;
    bool rate_limit_known;
    // Thread only: join time in Unix seconds; zero keeps the stored one.
    u32 thread_join_seconds;
    // Text/announcement/forum default thread archive, or a thread's own (channel_archive_code); zero keeps the stored
    // one.
    u8 default_archive_code;
    // Voice and stage channels: user_limit plus one (1 is no limit); zero keeps the stored one. Other types store 0.
    u16 user_limit;
};
// default_auto_archive_duration minutes as a code: 1 hour, 1 day, 3 days, 1 week
// are 1..4; any other value is 0 (unknown).
constexpr u8 channel_archive_code(u64 minutes) noexcept {
    return minutes == 60 ? 1 : minutes == 1440 ? 2 : minutes == 4320 ? 3 : minutes == 10080 ? 4 : 0;
}

// Unix seconds in 32 bits are enough for join times; a time outside that range is unknown.
constexpr u32 thread_join_seconds_from_ms(u64 timestamp_ms) noexcept {
    const u64 seconds = timestamp_ms / 1000;
    return seconds > 0xFFFFFFFFull ? 0u : static_cast<u32>(seconds);
}

// A list of channel records in ascending ID order, linked through ChannelRecord::guild_next. Each link is a slot
// plus one, so zero ends the list and a zeroed list is empty.
struct ChannelList {
    u16 head;
    u16 tail;
};

struct GuildRecord {
    u64 id;
    u64 owner_id;
    u64 base_permissions;
    u32 name_offset;
    u16 name_bytes;
    u16 generation;
    u32 revision;
    u32 unread_channels;
    u32 mention_count;
    u32 icon_variant;
    // The current member's join time in Unix seconds; zero when unknown. A channel without a read state reads from it.
    u32 joined_seconds;
    char icon_hash[kGuildIconHashMaximumBytes];
    u8 icon_hash_bytes;
    bool occupied : 1;
    bool unavailable : 1;
    bool permissions_resolved : 1;
    bool member_roles_known : 1;
    bool nsfw_level_known : 1;
    // User notification mute; the host projects it from guild settings.
    bool notification_muted : 1;
    // "Hide muted channels" (user guild settings hide_muted_channels): the
    // channel list leaves out muted channels and categories (the open
    // channel stays). The host projects it from guild settings.
    bool hide_muted_channels : 1;
    // Channel opt-in on a community server (user guild settings flags
    // OPT_IN_CHANNELS_ON): the channel list shows opted-in channels only.
    // The host projects it from guild settings.
    bool channel_opt_in : 1;
    u8 upload_features;
    u8 nsfw_level;
    // Guild banner hash (cdn /banners/{guild}/{hash}); a_ marks an animated one.
    char banner_hash[kGuildIconHashMaximumBytes];
    u8 banner_hash_bytes;
    // The server has ENHANCED_ROLE_COLORS: its roles' secondary and tertiary colours paint gradient names. A role keeps
    // its colours when the server loses the feature; the official client then shows the primary colour only.
    bool enhanced_role_colors;
    // The guild's emojis: records [emoji_first, emoji_first + emoji_count) of the store's emoji table. A guild's
    // emojis are replaced together, so they are one run of the table.
    u32 emoji_first;
    u32 emoji_count;
    // The guild's channels. The store keeps the list for each mutation, so a reader of one guild does not read
    // every channel record.
    ChannelList channel_list;
    GuildSettings settings;
};
static_assert(sizeof(GuildSettings) == 32 && sizeof(GuildRecord) == 176);

struct ChannelRecord {
    u64 id;
    u64 guild_id;
    u64 parent_id;
    u64 effective_permissions;
    u64 last_message_id;
    u64 last_read_message_id;
    u64 member_list_id;
    u32 name_offset;
    // The overwrite table holds at most 65,535 records, so an offset fits 16 bits.
    u16 overwrite_offset;
    // The next record of the same channel list (GuildRecord::channel_list, or the store's private or detached
    // list), as a slot plus one. Zero ends the list.
    u16 guild_next;
    union {
        u32 position;
        // Threads have no position: the word holds the current member's join
        // time in Unix seconds, zero when unknown.
        u32 thread_join_seconds;
    };
    u32 flags;
    u32 actions;
    u32 mention_count;
    u16 name_bytes;
    u16 generation;
    u16 overwrite_count;
    bool thread_archived : 1;
    bool thread_archived_known : 1;
    bool content_policy_known : 1;
    bool thread_locked : 1;
    bool thread_locked_known : 1;
    bool thread_self_joined : 1;
    bool thread_self_joined_known : 1;
    bool thread_listed_active : 1;
    u8 content_policy;
    u32 revision;
    u8 type;
    bool occupied : 1;
    bool permissions_resolved : 1;
    bool collapsed : 1;
    bool read_state_known : 1;
    bool read_auto_ack_suppressed : 1;
    bool read_mentions_incomplete : 1;
    bool read_flags_known : 1;
    bool read_last_viewed_known : 1;
    bool thread_active_known : 1;
    bool thread_listing_synced : 1;
    // Effective notification mute (own, category or guild): the guild aggregate counts it only with a mention.
    bool notification_muted : 1;
    // Own mute (a thread's own, a category's own on its row), drawn dimmed in channel lists.
    bool notification_dimmed : 1;
    // The channel, its category or (for a thread) its parent is opted in
    // (channel override flags OPT_IN_ENABLED); read while the guild has
    // channel_opt_in.
    bool opted_in : 1;
    // Own post creation has already updated its forum/media parent read state.
    // Retained metadata updates preserve this receipt; deleting the thread clears it.
    bool thread_parent_creation_noted : 1;
    // default_auto_archive_duration (a thread: its own auto_archive_duration) in two padding bits: 0 three days (the
    // client's default when the channel names none), 1 an hour, 2 a day, 3 a week; see
    // channel_default_archive_minutes.
    u8 default_archive : 2;
    // Slowmode in slowmode_encode form; fits existing padding.
    u8 slowmode_code;
    u32 read_last_viewed;
    u32 read_flags;
    // Voice and stage channels: user_limit, 0 for no limit (and for every other type).
    u16 user_limit;
    // The unread setting is mentions only (message_notifications_unreads_mentions_only): unread only with a mention.
    bool unread_mentions_only;
};
static_assert(sizeof(ChannelRecord) == 112);
// The thread archive a new thread in the channel takes by default (minutes); a thread's own archive time.
constexpr u16 channel_default_archive_minutes(const ChannelRecord& channel) noexcept {
    return channel.default_archive == 1 ? 60 : channel.default_archive == 2 ? 1440
           : channel.default_archive == 3 ? 10080 : 4320;
}
// Exact to 60 s, then 10 s / 60 s / 600 s steps (rounded down) up to 6 h.
// Every slowmode value the official client's settings offer encodes exactly.
constexpr u8 slowmode_encode(u32 seconds) noexcept {
    seconds = seconds > 21600 ? 21600 : seconds;
    return static_cast<u8>(seconds <= 60     ? seconds
                           : seconds <= 600  ? 60 + (seconds - 60) / 10
                           : seconds <= 3600 ? 114 + (seconds - 600) / 60
                                             : 164 + (seconds - 3600) / 600);
}
constexpr u32 slowmode_decode(u8 code) noexcept {
    return code <= 60    ? code
           : code <= 114 ? 60 + (code - 60u) * 10
           : code <= 164 ? 600 + (code - 114u) * 60
           : code <= 194 ? 3600 + (code - 164u) * 600
                         : 21600;
}
inline u32 channel_slowmode_seconds(const ChannelRecord& channel) noexcept {
    return slowmode_decode(channel.slowmode_code);
}
bool channel_is_thread(u8 type) noexcept;
bool channel_is_thread_parent(u8 type) noexcept;
// Thread read permission is distinct from joined/active mutation prerequisites.
// Private threads require resolved parent VIEW and known self membership or
// MANAGE_THREADS. Public reads do not depend on joining or archive state.
bool chat_state_store_thread_accessible(const ChatStateStore&, const ChannelRecord&) noexcept;
u32 chat_state_store_thread_actions(const ChatStateStore&, const ChannelRecord&) noexcept;
// Returns whether the observation was accepted, including an unchanged server-confirmed one.
// A different current self ID cannot mutate retained membership or metadata.
bool chat_state_store_set_thread_self_membership(ChatStateStore*, u64 thread_id, u64 self_user_id,
                                                    bool joined, bool known = true) noexcept;
// Records when the current member joined a joined thread; zero is ignored.
bool chat_state_store_set_thread_join_time(ChatStateStore*, u64 thread_id, u64 self_user_id,
                                              u32 seconds) noexcept;
bool chat_state_store_set_thread_archived(ChatStateStore*, u64 thread_id, u64 self_user_id,
                                             bool archived, bool known = true) noexcept;
// Active inventory is independent of stored archive metadata and read access.
bool chat_state_store_set_thread_active(ChatStateStore*, u64 thread_id, u64 self_user_id,
                                           bool active) noexcept;
// Only a valid complete LIST_SYNC scope establishes a parent's listing freshness.
bool chat_state_store_set_thread_listing_synced(ChatStateStore*, u64 parent_id, u64 self_user_id,
                                                   bool synced = true) noexcept;
// A zero guild covers every stored thread. Drops known state on a gap,
// account/READY replacement or unavailable guild without inventing negative results.
void chat_state_store_invalidate_thread_authority(ChatStateStore*, u64 guild_id = 0) noexcept;
// Threads inherit their parent channel's age restriction without copying
// derived policy into every child on a parent update.
bool chat_state_store_channel_age_restricted(const ChatStateStore& store,
                                                const ChannelRecord& channel) noexcept;

// Enhanced (gradient and holographic) role colours mark a present secondary or
// tertiary colour with this bit, so black stays distinct from "none".
inline constexpr u32 kRoleColorPresent = 1u << 24;
inline constexpr bool role_color_present(u32 color) noexcept { return (color & kRoleColorPresent) != 0; }
struct RoleRecord {
    u64 id;
    u64 guild_id;
    u64 permissions;
    u32 name_offset;
    u32 position;
    u32 color;
    u16 name_bytes;
    u8 self_assigned : 1;
    u8 hoist : 1;
    u8 managed : 1;
    u8 mentionable : 1;
    // Icon or unicode emoji present; the assets themselves come from the REST role list.
    u8 has_icon : 1;
    // tags.guild_connections is present: a linked role, listed last in profile pills.
    u8 linked : 1;
    // View server as role (chat_state_store_view_as_roles): a viewed role;
    // on @everyone, the guild's view is active.
    u8 viewing : 1;
    // colors.secondary_color / tertiary_color: RGB | kRoleColorPresent or zero.
    u32 secondary_color;
    u32 tertiary_color;
};

static_assert(sizeof(RoleRecord) == 48);

#pragma pack(push, 1)
struct PermissionOverwriteRecord {
    u64 id;
    u64 allow;
    u64 deny;
    u8 type;
};
#pragma pack(pop)

static_assert(sizeof(PermissionOverwriteRecord) == 25);

struct RoleInput {
    u64 id;
    u64 guild_id;
    u64 permissions;
    Utf8View name;
    u32 position;
    u32 color;
    bool hoist;
    bool managed;
    bool mentionable;
    bool has_icon;
    // Enhanced role colours: RGB | kRoleColorPresent, or zero when absent.
    u32 secondary_color;
    u32 tertiary_color;
    bool linked;
};

enum CustomEmojiFlag : u8 {
    custom_emoji_animated = 1u << 0,
    custom_emoji_available = 1u << 1,
    custom_emoji_managed = 1u << 2,
    custom_emoji_require_colons = 1u << 3,
};

struct CustomEmojiRecord {
    u64 id;
    u64 guild_id;
    u32 role_offset;
    u16 role_count;
    u8 name_bytes;
    u8 flags;
    char name[kCustomEmojiNameMaximumBytes];
};

struct CustomEmojiInput {
    u64 id;
    Utf8View name;
    ConstSlice<u8> role_ids_le;
    u16 role_count;
    u8 flags;
    u8 reserved;
};

enum class SelfMfaState : u8 { unknown, disabled, enabled };

enum class ChatStateBacking : u8 { channels, names, emojis, emoji_roles };
// Commits storage before the store first touches it. channels: the first
// `required` slots of both the channel records and the channel order. names:
// the first `required` bytes of name bank `bank` (bank n starts at
// n * name_bank_bytes). emojis, emoji_roles: the first `required` records of
// that array. Requests only grow; success leaves the range writable and zeroed.
using ChatStateBackingReserve = bool (*)(void* context, ChatStateBacking backing, u32 bank,
                                         u32 required) noexcept;

struct ChatStateStore {
    ReadStateStore* read_state;
    PrivateChannelStore* private_channels;
    GuildRecord* guilds;
    ChannelRecord* channels;
    // The live prefix is sorted by (guild_id, id); mutations may move role records.
    RoleRecord* roles;
    PermissionOverwriteRecord* overwrites;
    CustomEmojiRecord* emojis;
    u64* emoji_roles;
    u16* guild_order;
    u16* channel_order;
    u8* names;
    u32 guild_capacity;
    u32 channel_capacity;
    u32 role_capacity;
    u32 overwrite_capacity;
    StableStorage *role_bank, *overwrite_bank;
    u32 role_backed_count;
    u32 overwrite_backed_count;
    // Without a backing reserve every channel slot and name byte is backed.
    // Backing is not model state, so const admission checks may extend it.
    ChatStateBackingReserve backing_reserve;
    void* backing_context;
    mutable u32 channel_backed_count;
    mutable u32 name_backed_bytes[2];
    mutable u32 emoji_backed_count;
    mutable u32 emoji_role_backed_count;
    u32 emoji_capacity;
    u32 emoji_role_capacity;
    // From here to relationships: the content an account image restores (account_image.cpp adopt).
    u32 guild_count;
    u32 channel_count;
    u32 role_count;
    u32 overwrite_count;
    u32 emoji_count;
    u32 emoji_role_count;
    u32 name_bank_bytes;
    u32 name_used;
    u32 name_wasted;
    u32 guild_mutations;
    u32 channel_mutations;
    u32 permission_mutations;
    u32 activity_mutations;
    u32 emoji_mutations;
    u32 compactions;
    // Advances when a role's colours or a guild's ENHANCED_ROLE_COLORS change: what role gradients draw. It fills
    // the alignment gap before selected_guild_id.
    u32 role_style_mutations;
    u64 selected_guild_id;
    u64 selected_channel_id;
    u64 self_user_id;
    UploadPolicy upload_policy;
    u8 self_premium_type;
    // Uses the existing alignment gap before last_private_channel_id.
    AccountContentPolicy content_policy;
    u64 last_private_channel_id;
    u64 restore_channel_id;
    u64 restore_guild_id;
    u64 restore_deadline_ms;
    u32 selection_revision;
    u32 navigation_intent_revision;
    u8 active_name_bank;
    bool home_selected;
    SelfMfaState self_mfa;
    // A guild is being rebuilt: the default selection waits for its channels.
    bool selection_held;
    // Every slot below a hint is occupied, so READY insertion is amortized O(1).
    // Both fit existing tail padding.
    u16 guild_free_hint;
    u16 channel_free_hint;
    // The private channels (guild 0).
    ChannelList private_channel_list;
    // The guild channels that arrived before their guild record. The store moves a guild's channels into its
    // record's list when it creates the record.
    ChannelList detached_channel_list;
    // Friends and their personal nicknames, which name one-to-one DMs (the
    // host sets it while the relationships are loaded, else null).
    const RelationshipStore* relationships;
};
static_assert(sizeof(ChatStateStore) == 344);

enum class ChatStateStoreError : u8 {
    none,
    invalid_input,
    invalid_utf8,
    guild_capacity,
    channel_capacity,
    role_capacity,
    overwrite_capacity,
    emoji_capacity,
    emoji_role_capacity,
    name_capacity,
    not_found,
};

struct ChatStateStoreResult {
    u32 order_index;
    ChatStateStoreError error;
    bool inserted;
    bool selection_changed;

    constexpr bool ok() const noexcept { return error == ChatStateStoreError::none; }
};

enum class ChatStateSelectionError : u8 { none, invalid_input, not_found, unavailable, not_selectable };

struct ChatStateSelectionResult {
    ChatStateSelectionError error;
    bool changed;

    constexpr bool ok() const noexcept { return error == ChatStateSelectionError::none; }
};

// `zeroed` is for zero-filled (freshly committed) arrays: it leaves their
// contents unchanged, so record pages are touched only as slots fill. Active
// counts bound all order reads.
bool chat_state_store_initialize(ChatStateStore* store, Slice<GuildRecord> guilds,
                                 Slice<u16> guild_order, Slice<ChannelRecord> channels,
                                 Slice<u16> channel_order, Slice<u8> double_buffered_names,
                                 bool zeroed = false) noexcept;
// Binds an empty store, once, to logical slices of at most 65,535 rows: the data of two StableStorage banks with
// zero backed rows. stable_storage_reserve backs both requested prefixes, writable and zeroed, without model mutation.
void chat_state_store_bind_permissions_reserved(ChatStateStore* store, Slice<RoleRecord> roles,
                                                Slice<PermissionOverwriteRecord> overwrites, StableStorage* role_bank,
                                                StableStorage* overwrite_bank) noexcept;
// Moves channel records, channel order and name banks (and emoji arrays bound
// afterwards) to on-demand backing: nothing is backed until `reserve` commits
// it, so the slices passed to initialization may be reserved address space.
// Call on an empty store.
bool chat_state_store_bind_backing(ChatStateStore* store, ChatStateBackingReserve reserve,
                                   void* context) noexcept;
// Channel slots at or above this are unbacked and never occupied: scans over
// every slot stop here instead of at channel_capacity. Without a backing
// callback every slot is backed.
u32 chat_state_store_channel_slot_bound(const ChatStateStore& store) noexcept;
bool chat_state_store_prepare_permissions(ChatStateStore* store, u32 required_roles,
                                             u32 required_overwrites) noexcept;
// Requires an empty emoji model and leaves both array contents unchanged.
// The caller owns both complete writable arrays for the model lifetime.
// Active counts bound all reads. Publication initializes each active prefix.
bool chat_state_store_bind_emojis_sparse(ChatStateStore* store, Slice<CustomEmojiRecord> emojis,
                                            Slice<u64> emoji_roles) noexcept;
ChatStateStoreResult chat_state_store_upsert_guild(ChatStateStore* store,
                                                         const GuildInput& input) noexcept;
// Applies only the observed fields; a two-factor requirement change re-resolves
// guild permissions.
bool chat_state_store_set_guild_settings(ChatStateStore* store, u64 guild_id,
                                            const GuildSettings& settings) noexcept;
// Unix seconds. Keeps the current-account timeout separate from roles.
bool chat_state_store_set_self_timeout(ChatStateStore* store, u64 guild_id, u64 until_seconds) noexcept;
// Read one already validated role from caller-owned update input.
// The preflight never mutates the store or keeps a callback/view.
using RoleInputRead = bool (*)(const void* context, u32 index, RoleInput* output) noexcept;
using ChannelInputRead = bool (*)(const void* context, u32 index,
                                         ChannelInput* output) noexcept;
// A batch holds at most this many channels (the Gateway's thread list cap); a larger one is
// rejected with channel_capacity. Duplicate IDs are invalid_input, found with a hash set, not a rescan.
inline constexpr u32 kChatStateChannelBatchMaximum = 4096;
ChatStateStoreError chat_state_store_preflight_channel_batch(const ChatStateStore& store,
                                                                   u32 channel_count,
                                                                   ChannelInputRead read_channel,
                                                                   const void* context) noexcept;
ChatStateStoreError chat_state_store_preflight_guild_role_update(const ChatStateStore& store,
                                                                       const GuildInput& guild,
                                                                       u32 role_count,
                                                                       RoleInputRead read_role,
                                                                       const void* context) noexcept;
// Inputs are already validated as unique packet-order IDs. Readers and
// their borrowed views must not change through preflight and commit.
ChatStateStoreError chat_state_store_preflight_guild_create(
    const ChatStateStore& store, const GuildInput& guild, u32 role_count,
    RoleInputRead read_role, const void* role_context, u32 channel_count,
    ChannelInputRead read_channel, const void* channel_context) noexcept;
// Checks only that the store is initialized; not a global consistency check. Paths that
// cannot compact validate header/slot/target bounds without walking other names.
ChatStateStoreError chat_state_store_preflight_channel(const ChatStateStore& store,
                                                             const ChannelInput& input) noexcept;
ChatStateStoreResult chat_state_store_upsert_channel(ChatStateStore* store,
                                                           const ChannelInput& input) noexcept;
bool chat_state_store_remove_guild(ChatStateStore* store, u64 guild_id, bool unavailable) noexcept;
bool chat_state_store_remove_channel(ChatStateStore* store, u64 channel_id) noexcept;
void chat_state_store_remove_guild_channels(ChatStateStore* store, u64 guild_id) noexcept;
void chat_state_store_clear_guilds(ChatStateStore* store) noexcept;
u32 chat_state_store_clear_private_channels(ChatStateStore* store) noexcept;
bool chat_state_store_finish_restore(ChatStateStore* store) noexcept;
bool chat_state_store_expire_restore(ChatStateStore* store, u64 now_ms) noexcept;
const GuildRecord* chat_state_store_find_guild(const ChatStateStore& store,
                                                         u64 guild_id) noexcept;
const ChannelRecord* chat_state_store_find_channel(const ChatStateStore& store,
                                                             u64 channel_id) noexcept;
// The first record of the channel list that holds the guild's channels, in ascending ID order, or null. Guild 0
// gives the private channels. The guilds without a record share the detached list, so a reader still compares
// guild_id.
const ChannelRecord* chat_state_store_first_guild_channel(const ChatStateStore& store, u64 guild_id) noexcept;
inline const ChannelRecord* chat_state_store_next_guild_channel(const ChatStateStore& store,
                                                                const ChannelRecord& channel) noexcept {
    return channel.guild_next ? &store.channels[channel.guild_next - 1] : nullptr;
}
const RoleRecord* chat_state_store_find_role(const ChatStateStore& store, u64 guild_id,
                                                       u64 role_id) noexcept;
Utf8View chat_state_store_guild_name(const ChatStateStore& store,
                                        const GuildRecord& record) noexcept;
Utf8View chat_state_store_guild_icon_hash(const GuildRecord& record) noexcept;
// Empty when the guild has no banner (or it is not known yet).
Utf8View chat_state_store_guild_banner_hash(const GuildRecord& record) noexcept;
Utf8View chat_state_store_channel_name(const ChatStateStore& store,
                                          const ChannelRecord& record) noexcept;
Utf8View chat_state_store_role_name(const ChatStateStore& store,
                                       const RoleRecord& record) noexcept;
bool channel_is_message_capable(u8 type) noexcept;
// Text chat of a guild voice or stage channel ("text in voice").
constexpr bool channel_is_voice_chat(u8 type) noexcept { return type == 2 || type == 13; }
// The official client refuses to join a voice or stage channel whose user_limit `users` have reached. Move Members
// (with Connect, which channel_action_move_members implies) bypasses the limit.
constexpr bool channel_voice_full(const ChannelRecord& channel, u32 users) noexcept {
    return channel.user_limit && users >= channel.user_limit && !(channel.actions & channel_action_move_members);
}
constexpr bool channel_is_private(u8 type) noexcept { return type == 1 || type == 3; }
bool chat_state_store_touch_private_channel(ChatStateStore* store, u64 channel_id) noexcept;
ChatStateSelectionResult chat_state_store_select_home(ChatStateStore* store) noexcept;
bool chat_state_store_channel_visible(const ChatStateStore& store,
                                         const ChannelRecord& channel) noexcept;
// A guild channel (not a category or thread) whose View Channel permission is
// resolved and absent: "Show hidden channels" lists it locked. Nothing about
// such a channel is ever requested.
bool chat_state_store_channel_hidden(const ChatStateStore& store, const ChannelRecord& channel) noexcept;
u32 channel_actions(u8 type, u64 permissions, bool resolved) noexcept;
// Whether the channel counts toward its guild's unread aggregate (and so the server's pill, the badge and the inbox).
bool chat_state_store_channel_unread(const ChatStateStore& store,
                                        const ChannelRecord& channel) noexcept;
// Whether the channel's own row (channel list, tab) shows it unread. A muted server's channels still show theirs, as
// in the official client; only the channel's own mute (notification_dimmed) hides it.
bool chat_state_store_channel_listed_unread(const ChatStateStore& store, const ChannelRecord& channel) noexcept;
bool chat_state_store_self_has_role(const ChatStateStore& store, u64 guild_id, u64 role_id) noexcept;
const CustomEmojiRecord* chat_state_store_find_emoji(const ChatStateStore& store,
                                                         u64 emoji_id) noexcept;
// The guild's emojis, one run of the table; empty for an unknown guild.
ConstSlice<CustomEmojiRecord> chat_state_store_guild_emojis(const ChatStateStore& store, u64 guild_id) noexcept;
Utf8View chat_state_store_emoji_name(const CustomEmojiRecord& record) noexcept;
bool chat_state_store_emoji_usable(const ChatStateStore& store,
                                      const CustomEmojiRecord& record) noexcept;
// Whether using the custom emoji in a channel of server `channel_guild_id` (0: a DM) needs Nitro: without any tier only
// that server's static emoji go there.
bool chat_state_store_emoji_needs_nitro(const ChatStateStore& store, const CustomEmojiRecord& record,
                                        u64 channel_guild_id) noexcept;
// Whether other servers' custom emoji go in `channel` (null: none, as for a DM): a server channel whose resolved
// permissions lack Use External Emojis takes only its own server's emoji, as the official client rules.
bool chat_state_store_external_emoji_allowed(const ChannelRecord* channel) noexcept;
// Whether a replacement of the guild's emojis fits: none, or the full table
// (emoji_capacity or emoji_role_capacity); invalid_input for an unbound store
// or an out-of-range request.
ChatStateStoreError chat_state_store_guild_emoji_admission(const ChatStateStore& store, u64 guild_id,
                                                           u32 emoji_count, u32 role_count) noexcept;
// Appends the guild's new emojis as its run; false, without change, for a guild the store does not hold.
bool chat_state_store_replace_guild_emojis(ChatStateStore* store, u64 guild_id,
                                              ConstSlice<CustomEmojiInput> emojis) noexcept;
void chat_state_store_remove_guild_emojis(ChatStateStore* store, u64 guild_id) noexcept;
// Host projection of notification mutes. A muted channel (`muted`: own,
// category or guild) and one whose unread setting is `mentions_only` keep
// their mention count but count toward the guild aggregate only with a
// mention; the row shows no unread while `dimmed` (the channel's own mute) or
// `mentions_only`. Returns true when anything changed.
bool chat_state_store_set_channel_mute(ChatStateStore* store, u64 channel_id, bool muted, bool dimmed,
                                          bool mentions_only = false) noexcept;
bool chat_state_store_set_guild_mute(ChatStateStore* store, u64 guild_id, bool muted) noexcept;
// Changes a guild's "Hide muted channels" choice; true when it changed. The
// channel projection rebuilds from the bumped channel mutation counter.
bool chat_state_store_set_guild_hide_muted(ChatStateStore* store, u64 guild_id, bool hide) noexcept;
bool chat_state_store_set_guild_channel_opt_in(ChatStateStore* store, u64 guild_id, bool enabled) noexcept;
bool chat_state_store_set_channel_opted_in(ChatStateStore* store, u64 channel_id, bool opted_in) noexcept;
bool chat_state_store_note_message(ChatStateStore* store, u64 channel_id, u64 message_id,
                                      u64 author_id, bool current_member_mentioned, bool viewed,
                                      bool acknowledge_self = true, bool low_importance = false) noexcept;
// Reconciles validated history metadata without replaying CREATE activity or
// altering read cursors, mention counts, or manual auto-ACK suppression.
// An older or identical latest ID is an accepted no-op.
bool chat_state_store_note_history_latest(ChatStateStore* store, u64 channel_id,
                                             u64 latest_message_id) noexcept;
// Call only for a newly created post, after its thread record is retained.
// Advances a forum/media parent's latest ID without fabricating mentions.
// Own creation acknowledges only this post once; delayed receipts preserve
// newer unread state and an uncertain remaining mention count.
bool chat_state_store_note_thread(ChatStateStore* store, u64 parent_id,
                                     u64 thread_id, u64 owner_id) noexcept;
// Whether a replacement of the guild's roles and overwrites fits: none, or the
// full table (role_capacity or overwrite_capacity); invalid_input for an
// out-of-range request or an inconsistent store.
ChatStateStoreError chat_state_store_guild_permission_admission(const ChatStateStore& store,
                                                                u64 guild_id, u32 role_count,
                                                                u32 overwrite_count) noexcept;
bool chat_state_store_can_replace_channel_overwrites(const ChatStateStore& store, u64 channel_id,
                                                        u32 overwrite_count) noexcept;
void chat_state_store_remove_guild_roles(ChatStateStore* store, u64 guild_id) noexcept;
bool chat_state_store_upsert_role(ChatStateStore* store, const RoleInput& input) noexcept;
// The same store as chat_state_store_upsert_role for each role in packet order, with one move of the role table
// when the guild holds no roles (GUILD_CREATE removes them first). False at the first role that upsert_role refuses.
bool chat_state_store_insert_guild_roles(ChatStateStore* store, u64 guild_id, u32 role_count, RoleInputRead read_role,
                                         const void* context) noexcept;
bool chat_state_store_remove_role(ChatStateStore* store, u64 guild_id, u64 role_id) noexcept;
bool chat_state_store_set_self_roles(ChatStateStore* store, u64 guild_id, u64 owner_id,
                                        u64 self_user_id, ConstSlice<u64> role_ids) noexcept;
void chat_state_store_clear_channel_overwrites(ChatStateStore* store, u64 channel_id) noexcept;
bool chat_state_store_append_channel_overwrite(ChatStateStore* store, u64 channel_id,
                                                  const PermissionOverwriteRecord& input) noexcept;
void chat_state_store_recompute_guild_permissions(ChatStateStore* store, u64 guild_id) noexcept;
bool chat_state_store_select_default(ChatStateStore* store) noexcept;
// Lands on remembered_channel_id when it is still a selectable channel of the
// guild, else on remembered_parent_id (a thread's parent), else on the guild's
// default channel. Either hint may be 0.
ChatStateSelectionResult chat_state_store_select_guild(ChatStateStore* store, u64 guild_id,
                                                       u64 remembered_channel_id = 0,
                                                       u64 remembered_parent_id = 0) noexcept;
ChatStateSelectionResult chat_state_store_select_channel(ChatStateStore* store,
                                                               u64 channel_id) noexcept;
// Before READY: selects a resident server whose channels are not known yet,
// with no channel, and makes it the restoration target so READY lands on
// remembered_channel_id (0: the guild's default channel).
ChatStateSelectionResult chat_state_store_select_pending_guild(ChatStateStore* store, u64 guild_id,
                                                               u64 remembered_channel_id) noexcept;
// Startup shell, before READY: a guild channel takes the permissions it had
// when the shell was saved (a thread inherits its parent's), a conversation
// sorts by last_message_id, and none reads as unread, even after a history
// page reports newer messages. READY replaces all of it with real state.
bool chat_state_store_restore_channel(ChatStateStore* store, u64 channel_id, u64 permissions,
                                      u64 last_message_id) noexcept;

} // namespace maicord
