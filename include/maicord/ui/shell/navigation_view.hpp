#pragma once

#include "maicord/model/chat/chat_state.hpp"

namespace maicord {
struct GuildFolderSettings;
struct VoiceStateStore;
struct UiTextMeasureCache;
enum class UiPresence : u8;

// conversation: an unread direct message pinned above the servers; the row id
// is its channel.
enum class GuildFolderRole : u8 { none, header, member, conversation };
inline constexpr u32 kNavigationConversationPinMaximum = 20;
// The scheduled events entry leads a server's channel list: a synthetic row
// with this id and type (never a channel; activating it opens the events).
inline constexpr u64 kNavigationEventsRowId = 0x4556454E54535257ull;
inline constexpr u8 kNavigationEventsRowType = 0xEE;
constexpr bool navigation_events_row(u64 id) noexcept { return id == kNavigationEventsRowId; }
// "Message requests" leads the conversation list while requests exist; the
// row toggles the list between conversations and message requests.
inline constexpr u64 kNavigationRequestsRowId = 0x4D53475245515257ull;
inline constexpr u8 kNavigationRequestsRowType = 0xED;
constexpr bool navigation_requests_row(u64 id) noexcept { return id == kNavigationRequestsRowId; }
// The Boost Goal row (boosts toward the goal) and the Server Hub row lead a server's list before the events row.
// The Boost Goal and the last of a server's leading rows end with a divider (their `collapsed` is set).
inline constexpr u64 kNavigationBoostRowId = 0x424F4F5354475257ull;
inline constexpr u8 kNavigationBoostRowType = 0xEC;
inline constexpr u64 kNavigationHubRowId = 0x53504143454E5257ull;
inline constexpr u8 kNavigationHubRowType = 0xEA;
// The Channels & Roles row (Browse Channels without onboarding questions) follows the events row on a community
// server.
inline constexpr u64 kNavigationChannelsRolesRowId = 0x4348524F4C455352ull;
inline constexpr u8 kNavigationChannelsRolesRowType = 0xEB;
// The Server Guide row leads a server's list (above the Boost Goal row) when the server has a guide.
inline constexpr u64 kNavigationGuideRowId = 0x4755494445524F57ull;
inline constexpr u8 kNavigationGuideRowType = 0xE9;
#if defined(MAICORD_TOUCH_SHELL)
// The phone's Servers page (the server rail's "+") names the header without a row in the list.
inline constexpr u64 kNavigationServersRowId = 0x5345525645525357ull;
#endif
constexpr bool navigation_lead_row(u8 type) noexcept {
    return type == kNavigationBoostRowType || type == kNavigationHubRowType || type == kNavigationEventsRowType ||
           type == kNavigationChannelsRolesRowType || type == kNavigationGuideRowType;
}
// The rows that show a content page; the header leads with their glyph.
constexpr bool navigation_page_row(u64 id) noexcept {
    return id == kNavigationHubRowId || id == kNavigationChannelsRolesRowId || id == kNavigationGuideRowId;
}
inline constexpr u32 kGuildFolderNoColor = ~0u;

// Guild rows follow the display order, after up to
// kNavigationConversationPinMaximum conversation pins (newest first). A folder
// header (id carries kGuildFolderRowMarker) precedes its members; collapsed
// members stay in the list so guild navigation still reaches them, but the
// rail hides them.
struct GuildViewRow {
    u64 id;
    u32 revision;
    u32 mention_count;
    u16 generation;
    bool selected;
    bool unavailable;
    bool unread;
    bool has_icon;
    bool muted;
    u64 folder_id;      // header row id shared by the header and its members
    u32 folder_color;   // 0xRRGGBB or kGuildFolderNoColor
    u16 folder_size;    // header: member rows that follow
    u16 folder_index;   // GuildFolderSettings index, kGuildDisplayNoFolder outside folders
    GuildFolderRole folder_role;
    bool folder_expanded;
    u8 avatar_shape; // conversation pins: ui_private_avatar_shape
};

// The controls a guild channel row offers (ui/guild/channel_controls.hpp).
enum ChannelRowControl : u8 {
    channel_row_invite = 1u << 0,   // Create Invite
    channel_row_settings = 1u << 1, // Edit Channel
    channel_row_create = 1u << 2,   // a category's Create Channel
};
struct ChannelViewRow {
    u64 id;
    u64 parent_id;
    u32 revision;
    u32 actions;
    u32 mention_count;
    u16 generation;
    u8 type;
    u8 depth;
    bool selected;
    bool selectable;
    bool unread;
    bool collapsed; // A category's state; on the last leading row or pinned conversation, the divider below it.
    u16 voice_count; // Connected users drawn under a voice channel row.
    bool muted;      // Own or category notification mute, drawn dimmed.
    bool stage_live; // Stage channel with a live stage instance (topic line, green icon).
    bool voice_subtitle; // Voice channel status, or "Set a channel status", under the name.
    bool voice_invite;   // "Invite to Voice" after the users (the connected channel).
    u8 controls;         // ChannelRowControl bits.
    // "Show hidden channels": a channel the account cannot view, listed read-only
    // with a lock. It is never selected, fetched or joined.
    bool locked;
    u16 user_limit; // A voice or stage channel's user_limit (0: none); see shell_navigation_limit_pill.
};

struct ChannelSortKey {
    u64 group_id;
    u64 base_id;
    u64 row_id;
    u32 group_position;
    u32 base_position;
    u32 row_position;
    u8 group_rank;
    u8 row_rank;
    u8 depth;
    u16 slot;  // the channel's store slot; keys are indexed by projection position
};
#if defined(MAICORD_TOUCH_SHELL)
// The selected channel and server in the touch headers (NavigationView::touch_traits): the word after the server's
// member count (its badge is guild_badge, as on the desktop header), and the lock on the chat header's glyph for a
// channel that @everyone cannot view.
enum NavigationTouchTrait : u8 { navigation_touch_discoverable = 4, navigation_touch_locked = 8 };
// Touch Home's Active Now (Discord's strip under the Messages header): one card for each online friend whose status
// shows something (ui_user_activity_status): the art (the activity's image, else the custom status's server emoji,
// else its Unicode emoji, else the activity's glyph, else a status glyph), the friend's avatar with its status, the
// name, and the status line under it when there is one.
inline constexpr u32 kNavigationActiveNowCards = 12;
struct ProfileMedia;
struct NavigationActiveCard {
    u64 user_id;
    Utf8View name, line, emoji;
    // The activity's large image (its small one when it has no large), keyed by URL, else a custom status's server
    // emoji; null without one. Its rectangle is the card's art tile (shell_touch_active_card).
    const ProfileMedia* art;
    u8 glyph;    // UiActivityGlyph
    u8 presence; // UiPresence
};
struct NavigationActiveNow {
    const NavigationActiveCard* cards;
    u32 count, revision;
    float scroll;                // how far the strip is scrolled left (DIPs, host-set from the finger)
    UiTextMeasureCache* measure; // measures the cards' names and lines (host-set)
};
#endif

struct NavigationView {
    GuildViewRow* guild_rows;
    ChannelViewRow* channel_rows;
    u16* channel_scratch;
    u8* channel_visibility_scratch;
    ChannelSortKey* channel_sort_keys;
    u32 guild_capacity;
    u32 channel_capacity;
    u32 channel_visibility_capacity;
    u32 guild_count;
    u32 channel_count;
    u32 revision;
    u32 guild_revision;
    u32 channel_revision;
    u32 source_guild_mutations;
    u32 source_channel_mutations;
    u32 source_selection_revision;
    u64 selected_guild_id;
    u64 selected_channel_id;
    const VoiceStateStore* voice_states;
    // Local voice session: the account panel, and the one voice row a collapsed
    // category keeps. Whoever changes it sets connected_voice_stale.
    u64 connected_voice_channel_id;
    u32 source_voice_revision;
    u32 expanded_folder_count;
    // Borrowed folder layout; null keeps the state's join order without folders.
    const GuildFolderSettings* guild_folders;
    const u64* expanded_folders; // header row ids
    u32 folder_revision;         // host-bumped on layout/expansion changes
    u32 source_folder_revision;  // folder_revision captured by the last rebuild
    // Borrowed voice connection card and account panel voice buttons; null hides the card.
    const struct UiVoicePanelView* voice_panel;
    // Borrowed presence, typing and membership sources for conversation rows.
    const struct UiPrivateRowSource* private_rows;
    // Borrowed live stages (topic line under stage channel rows); may be null.
    const struct StageInstanceStore* stage_instances;
    u32 source_stage_revision;
    // Borrowed voice channel statuses, timers and the invite row; may be null.
    const struct UiVoiceChannelExtras* voice_extras;
    // Borrowed topic of the selected channel (ui/shell/channel_topic.hpp); null without one. The host bumps revision
    // when it changes.
    const struct UiChannelTopicText* channel_topic;
    u32 source_extras_revision;
    // Host-set (home): the Friends view owns the content pane, so no
    // conversation row shows as selected. Bump requests_revision on change.
    bool friends_mode;
    // Host-set: show the events row for the selected server with this count
    // ("N Events", or "Events" at zero). Bump events_revision on change.
    bool events_row;
    // Host-set from the built-in extras (preferences); they fill the padding before event_count.
    // role_colors: voice participants take their role colour. show_hidden lists locked channels
    // (bump requests_revision on change).
    bool role_colors;
    bool show_hidden;
    u32 event_count;
    u32 events_revision;
    u32 source_events_revision;
    char events_label[24];
    u8 events_label_bytes;
    // Host-set: the Boost Goal row (boost_count of boost_goal boosts), the Server Hub row and the Channels & Roles
    // row (named Browse Channels when browse_channels is set) and the Server Guide row for the selected server. Bump
    // events_revision on change.
    bool boost_row, hub_row, channels_roles_row, browse_channels, guide_row;
    // Host-set each frame: the account's own status (application_self_presence), shown on the account panel's avatar.
    UiPresence self_presence;
    u16 boost_count, boost_goal;
    // Host-set: the selected server's badge before its name in the header (a UiGuildCardBadge, 0 none), its boost
    // level and whether it has boosts. Bump events_revision on change.
    u8 guild_badge, guild_boost_tier;
    bool guild_boosted;
    // Host-set with connected_voice_channel_id; cleared by the rebuild.
    bool connected_voice_stale;
    // Host-set (home): the "Message requests" row with this pending count;
    // requests_mode lists only message requests. Bump requests_revision.
    bool requests_row;
    bool requests_mode;
    u32 request_count;
    u32 requests_revision;
    u32 source_requests_revision;
    // Host-set: the Home button badge (incoming friend requests plus message
    // requests). Bump requests_revision on change.
    u32 home_badge;
    // Host-set (home): the pinned conversations in the user's order, which lead the list (ids it does not hold are
    // left out). Bump requests_revision on change.
    ConstSlice<u64> pinned_conversations;
    // Host-set before a rebuild: the time in Unix seconds that decides which joined threads are still active (their
    // last activity within their auto-archive time); zero keeps every one.
    u32 now_seconds;
    // Set by the rebuild: the Unix second at which the first thread listed only for being active stops being so;
    // zero when none is. The host rebuilds then.
    u32 thread_active_until;
#if defined(MAICORD_TOUCH_SHELL)
    // Host-set (touch): the selected server channel's online member count for the chat's header; zero hides it. The
    // selected server's member count and NavigationTouchTrait bits for its header.
    u32 touch_online, touch_members;
    u8 touch_traits;
    // Host-set (touch): the account's name on the You Bar, which the chevron to the account sheet follows.
    Utf8View touch_you_name;
    // Host-set (touch): Home's Active Now; null or empty hides the strip.
    const NavigationActiveNow* touch_active_now;
    // Host-set (touch): the conversation the chat page showed last in this run; zero before any. A touch list marks a
    // conversation selected only while it is this one, as Discord's Home does: a selection restored at start is not.
    // The host bumps requests_revision when it changes.
    u64 touch_opened_private;
    // Host-set (touch): the Unix second the voice rows' session timers show (Discord's ticked now); zero hides them.
    u32 touch_now_s;
#endif
};

enum class NavigationViewError : u8 {
    none,
    invalid_input,
    guild_capacity,
    channel_capacity,
    invalid_hierarchy,
};

struct NavigationViewResult {
    u32 guild_count;
    u32 channel_count;
    NavigationViewError error;
    bool changed;

    constexpr bool ok() const noexcept { return error == NavigationViewError::none; }
};

// Leaves the bytes of the caller-owned arrays unchanged: readers use the published row counts, and the rebuild
// writes each new row and all required scratch before use.
bool navigation_view_initialize(NavigationView* view, const Slice<GuildViewRow>& guild_rows,
                                const Slice<ChannelViewRow>& channel_rows, const Slice<u16>& channel_scratch,
                                const Slice<u8>& channel_visibility_scratch,
                                const Slice<ChannelSortKey>& channel_sort_keys) noexcept;
NavigationViewResult navigation_view_rebuild(NavigationView* view,
                                                            const ChatStateStore& state) noexcept;
const GuildViewRow* navigation_view_find_guild(const NavigationView& view,
                                                              u64 guild_id) noexcept;
const ChannelViewRow* navigation_view_find_channel(const NavigationView& view,
                                                                  u64 channel_id) noexcept;
inline constexpr u32 kNavigationVoiceRowsMaximum = 99;
// Recounts voice_count from view->voice_states (stage_live from
// view->stage_instances, the voice extras flags from view->voice_extras)
// after a voice-state, stage or extras change.
bool navigation_view_refresh_voice(NavigationView* view) noexcept;
// Guild rows that represent selectable guilds (folder headers and
// conversation pins excluded).
constexpr bool guild_view_row_is_guild(const GuildViewRow& row) noexcept {
    return row.id && row.folder_role != GuildFolderRole::header && row.folder_role != GuildFolderRole::conversation;
}
constexpr bool guild_view_row_hidden(const GuildViewRow& row) noexcept {
    return row.folder_role == GuildFolderRole::member && !row.folder_expanded;
}

} // namespace maicord
