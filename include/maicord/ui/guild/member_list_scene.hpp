#pragma once

#include "maicord/model/guild/member_list.hpp"
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/layout/list_navigation.hpp"
#include "maicord/ui/layout/density.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
struct UiTextMeasureCache;
struct UiChannelDetails;

struct UiBadgeWidget;

struct UiActivityStatus;

struct UiPluginSlotBadge;
enum class UiPresence : u8;

inline constexpr u32 kMemberListSceneOverscanRows = 2;
// A member row: UI Density's list item (38, 42 or 48 DIPs) with a 1-DIP gap above and below.
inline float member_list_row_height() noexcept { return ui_density_list_item(g_ui_density) + 2.0f; }
inline constexpr u32 kMemberListWidgetsPerRow = 4;

enum class MemberListSceneError : u8 { none, invalid_input, capacity, widget, layout };

struct MemberListSceneResult {
    MemberListSceneError error;
    u32 first;
    u32 count;
    float scroll_dips;
    bool changed;

    constexpr bool ok() const noexcept { return error == MemberListSceneError::none; }
};

// A materialized row: its widgets and, while it is resident, a copy of the source row it shows (a row that has
// not arrived is the zeroed row). user_id and kind repeat the copy's fields because every consumer asks for them.
struct MemberListRowWidget {
    UiWidgetHandle widget;
    UiWidgetHandle avatar;
    UiWidgetHandle label;
    UiWidgetHandle status;
    u64 user_id;
    u32 source_index;
    MemberListRowKind kind;
    bool resident;
    MemberListRow source_row;
};

struct MemberListHit {
    u64 user_id;
    UiWidgetHandle widget;
    u32 source_index;
};

struct MemberMediaCache;

struct MemberListScene {
    UiTextMeasureCache* measure;
    // Optional per-user cache of resolved row media and name badges (see
    // profile_media.hpp): rows that only moved reuse their resolution.
    MemberMediaCache* media_cache;
    UiWidgetManager widgets;
    Slice<MemberListRowWidget> rows;
    UiVirtualRowStorageOwner* row_storage;
    const MemberListView* source;
    const GuildMemberStore* members;
    const UserStore* users;
    const ChatStateStore* state;
    UiWidgetHandle root;
    UiRect viewport;
    u64 focused_user_id;
    u64 restore_channel_id;
    float content_height;
    float scroll_dips;
    u32 source_revision;
    u32 source_count;
    u32 focused_source_index;
    u32 first;
    u32 count;
    u32 rebuilds;
    u32 layout_passes;
    bool active;
    // Windows' client-area animation setting reported off, published by the app with its cached copy.
    bool system_animation_off;
    // Accessibility's Role Colors as the message scene has it (kMessageRoleColorsOnNames, Dot, Hidden), published by
    // the app: names in the role colour, a role dot before the name, or neither.
    u8 role_style;
    // The display's DPI, for the pixel size ornaments are requested at (0: 96).
    u16 media_dpi;
    // The own status that the materialized rows carry: a change materializes the rows again.
    GuildMemberStatus materialized_self_status;
    // The account's own status: the frame's NavigationView::self_presence, borrowed from the app (null or unknown: the
    // server's status stays). As in the official client, the account's own row shows it in place of the status that
    // the server reports. Its presence and member numberings match.
    const UiPresence* self_presence;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's channel details page (channel_details_scene.hpp), published by the app (null elsewhere): the
    // rows are table rows in cards (kUiTouchRowHeight, the avatar in the 32-DIP icon box), the headings group titles in
    // sentence case, and `lead` DIPs of the page (the Invite Members card) scroll above the first row.
    const UiChannelDetails* details;
    float lead;
    bool touch_rows; // the materialized rows are the details page's
#endif
    void (*viewport_changed)() noexcept;
};

// The scene's row height: UI Density's member row, or a table row on the touch shell's details page.
inline float member_list_scene_row_height([[maybe_unused]] const MemberListScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (scene.details) return kUiTouchRowHeight;
#endif
    return member_list_row_height();
}

bool member_list_scene_initialize(MemberListScene* scene, Slice<MemberListRowWidget> rows,
                                  Slice<UiWidget> widgets, Slice<UiLayoutNode> layout_nodes) noexcept;
MemberListSceneResult member_list_scene_update(MemberListScene* scene,
                                               const MemberListView* source,
                                               const GuildMemberStore* members,
                                               const UserStore* users,
                                               const ChatStateStore* state, const UiRect& viewport,
                                               float requested_scroll_dips) noexcept;
MemberListSceneResult member_list_scene_scroll(MemberListScene* scene, float delta_dips) noexcept;
const MemberListRowWidget* member_list_scene_resolve(const MemberListScene& scene,
                                                     UiWidgetHandle widget) noexcept;
const UiLayoutNode* member_list_scene_layout_node(const MemberListScene& scene,
                                                  UiWidgetHandle widget) noexcept;
// The member row a hit test of the scene's widgets returned (none for other widgets and for rows not resident).
MemberListHit member_list_scene_hit(const MemberListScene& scene, UiWidgetHandle hit) noexcept;
MemberListHit member_list_scene_hit_test(const MemberListScene& scene, float x, float y) noexcept;
bool member_list_scene_focus_user(MemberListScene* scene, u64 user_id) noexcept;
bool member_list_scene_row_resident(const MemberListScene& scene, u32 index) noexcept;
bool member_list_scene_reveal_user(MemberListScene* scene, u64 user_id) noexcept;
MemberListHit member_list_scene_navigate(MemberListScene* scene, UiListMove move) noexcept;
MemberListHit member_list_scene_page(MemberListScene* scene, bool reverse) noexcept;

// The stamp of every scene-wide input of the member media cache (0 without a source). member_list_badge and the
// member media placements take it, so a loop over the rows computes it once; it holds while the scene and the
// stores it reads are unchanged.
u64 member_media_scene_stamp(const MemberListScene&) noexcept;
UiBadgeWidget member_list_badge(const MemberListScene&, u64 stamp, u32 index) noexcept;
// member_list_badge without the scene's media cache (the cache fills from it).
UiBadgeWidget member_list_badge_resolve(const MemberListScene&, u32 index) noexcept;
// The crown after the group owner's name in a group DM's list (empty on other rows and on a server's list). The
// name, the crown and the row's tag follow each other as in Discord's mobile UserRow (PhoenixRE.md), the crown
// kUiMemberCrownGap after the name and the tag kUiMemberTagGap after the crown.
UiRect member_list_crown_rectangle(const MemberListScene&, u32 index) noexcept;
// The owner the crown follows: a group DM's owner (zero on a server's list and for a one-to-one DM), and
// on the touch details page a server's owner too (Discord mobile's rows). The scene must have rows.
u64 member_list_group_owner(const MemberListScene&) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
inline constexpr float kUiMemberCrownExtent = kUiTouchMemberCrown, kUiMemberCrownGap = kUiTouchNameLineGap;
inline constexpr float kUiMemberTagGap = kUiTouchNameLineGap;
#else
inline constexpr float kUiMemberCrownExtent = 14, kUiMemberCrownGap = 4, kUiMemberTagGap = 6;
#endif
// Plugin member badge, right-aligned in the row; empty when it would overlap the name badge.
UiPluginSlotBadge member_list_plugin_badge(const MemberListScene&, u32 index) noexcept;
// The plugin badge under the point, with its row's user; empty when none.
UiPluginSlotBadge member_list_plugin_hit(const MemberListScene&, float x, float y, u64* user_id) noexcept;
// A verified APP tag's check under the point (its "Verified App" tooltip
// anchor), with its row's user and widget; empty when none.
UiRect member_list_app_check_hit(const MemberListScene&, float x, float y, u64* user_id,
                                 UiWidgetHandle* row_widget) noexcept;
// A member row's status line (activity_status.hpp): its server's line, else
// the global one. False for groups, offline members and rows without one.
// Without storage only the glyph and custom status resolve.
bool member_list_row_status(const MemberListScene&, u32 index, const Slice<char>& storage, UiActivityStatus* output) noexcept;
// The name and status lines of a label's content rectangle when a status shows.
UiRect member_list_row_name_line(UiRect label) noexcept;
UiRect member_list_row_status_line(UiRect label) noexcept;
// A resident group row's heading ("ONLINE — 1,000", plus "(partial)" in an incomplete thread list), formatted
// into `storage` (160 bytes hold any heading). Empty for member rows.
Utf8View member_list_group_label(const MemberListScene&, u32 index, Slice<char> storage) noexcept;
}
