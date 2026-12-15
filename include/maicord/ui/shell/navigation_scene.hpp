#pragma once

#include "maicord/ui/shell/navigation_view.hpp"
#include "maicord/ui/layout/density.hpp"
#include "maicord/ui/shell/navigation_drag.hpp"
#include "maicord/ui/core/widget_manager.hpp"

namespace maicord {

struct UiVirtualRowStorageOwner;

inline constexpr u32 kShellNavigationOverscanRows = 2;
// Guild channel rows: a head of 30, 34 or 38 DIPs (UI Density's Compact, Default and Spacious; on touch 4 more,
// Discord mobile's 36-DIP highlight at Default), whose highlight, 2 DIPs shorter, runs from 6 DIPs in to 8 DIPs
// before the edge, a 20-DIP glyph 6 DIPs inside the highlight and the name 6 DIPs after it; each depth indents 12 DIPs.
// Voice channels grow by a 32-DIP row per connected user.
inline float shell_navigation_head_height() noexcept {
    if (g_ui_touch_lists) return ui_density_channel_head(g_ui_density) + 4.0f;
    return ui_density_channel_head(g_ui_density);
}
inline constexpr float kShellNavigationVoiceUserHeight = 32.0f;
inline constexpr float kShellChannelHighlightLeft = 6.0f, kShellChannelHighlightRight = 8.0f;
inline constexpr float kShellChannelIcon = 20.0f, kShellChannelIconLeft = 12.0f;
inline constexpr float kShellChannelLabelLeft = 38.0f, kShellChannelIndent = 12.0f;
// The Boost Goal's pill in its row: 8 DIPs shorter than the head and centred on it, across the highlight's span; on
// touch 16 DIPs inside the column's sides, as the search pill and the hairlines (Discord's mobile list).
inline UiRect shell_boost_goal_track(const UiRect& row, bool touch) noexcept {
    const float centre = row.top + shell_navigation_head_height() * .5f,
                half = shell_navigation_head_height() * .5f - 4.0f;
    return {row.left + (touch ? 16.0f : kShellChannelHighlightLeft), centre - half,
            row.right - (touch ? 16.0f : kShellChannelHighlightRight), centre + half};
}
inline constexpr float kShellCategoryHeight = 32.0f, kShellCategoryLineTop = 8.0f;
inline constexpr float kShellCategoryNameLeft = 12.0f, kShellCategoryChevron = 12.0f, kShellCategoryGap = 4.0f;
// Row controls: Create Invite and Edit Channel on a hovered or selected channel, a
// category's Create Channel.
inline constexpr float kShellChannelControl = 16.0f, kShellChannelControlGap = 4.0f;
// The rows leading a server's list (events) end with a 9-DIP divider band whose
// 1-DIP line runs from 12 DIPs in to 3 DIPs before the edge.
inline constexpr float kShellNavigationDividerBand = 9.0f;
// A live stage's topic or a voice channel's status takes one line under the
// head; "Invite to Voice" follows the connected channel's users.
inline constexpr float kShellNavigationStageTopicHeight = 20.0f;
inline constexpr float kShellNavigationVoiceInviteHeight = 32.0f;
inline float shell_navigation_voice_top(const ChannelViewRow& row) noexcept {
    return shell_navigation_head_height() +
           (row.stage_live || row.voice_subtitle ? kShellNavigationStageTopicHeight : 0.0f);
}

// Threads draw with a spine instead of an icon: a rail under the
// parent channel icon that curves into each thread row and continues down
// while sibling threads follow. Points are rail centre lines in DIPs.
inline constexpr float kShellThreadSpineWidth = 2.0f;
inline constexpr float kShellThreadSpineRadius = 8.0f;
constexpr bool shell_navigation_thread_row(const ChannelViewRow& row) noexcept {
    return row.type >= 10 && row.type <= 12;
}
// A guild row's indent: 12 DIPs a level. A touch list (Discord mobile's) does not indent a category's channels; every
// channel and category starts 4 DIPs further in, a thread one level more, under its channel's icon.
inline float shell_navigation_indent(const ChannelViewRow& row) noexcept {
    if (g_ui_touch_lists && !channel_is_private(row.type))
        return 4.0f + (shell_navigation_thread_row(row) ? kShellChannelIndent : 0.0f);
    return static_cast<float>(row.depth) * kShellChannelIndent;
}
struct ShellThreadSpine {
    UiPoint rail_top, arc_start, arc_end, arm_end;
    float continue_bottom; // rail end below the elbow; arc_start.y when it stops
};
// icon is the thread row's (unpainted) icon slot; the parent icon sits one
// indent (12 DIP) to its left. first starts the rail just below that icon.
ShellThreadSpine shell_navigation_thread_spine(UiRect row, float row_height, UiRect icon, bool first,
                                               bool continues) noexcept;

enum class ShellNavigationSceneError : u8 { none, invalid_input, capacity, widget, layout };

struct ShellNavigationSceneResult {
    ShellNavigationSceneError error;
    u32 first;
    u32 count;
    float scroll_dips;
    bool changed;

    constexpr bool ok() const noexcept { return error == ShellNavigationSceneError::none; }
};

struct ShellNavigationRowWidget {
    ChannelViewRow view;
    UiWidgetHandle widget;
    UiWidgetHandle icon;
    UiWidgetHandle label;
    UiWidgetHandle mention_badge;
    u32 source_index;
};

struct ShellNavigationHit {
    u64 id;
    UiWidgetHandle widget;
    u32 source_index;
    bool selectable;
};

struct ShellNavigationScene {
    UiWidgetManager widgets;
    Slice<ShellNavigationRowWidget> rows;
    UiVirtualRowStorageOwner* row_storage;
    UiWidgetHandle root;
    UiRect viewport;
    const ChannelViewRow* source_rows;
    u64 focused_channel_id;
    float content_height;
    float scroll_dips;
    u32 source_revision;
    u32 source_count;
    u32 first;
    u32 count;
    u32 rebuilds;
    u32 layout_passes;
    bool active;
#if defined(MAICORD_TOUCH_SHELL)
    // The rows were laid out for touch (g_ui_touch_lists): a shell that changes between the two lays them out again.
    bool touch_lists;
#endif
    // Drag-and-drop reorder: the dimmed source and the drop line or ring.
    NavigationDragVisual drag;
    // Host-set through shell_navigation_scene_set_banner: the list's extra top
    // inset under the server banner, whether the pointer is over the header, and
    // a revision the presentation stamp follows for banner media and hover changes.
    float banner_inset;
    bool banner_header_hovered;
    u32 banner_revision;
    // Host-set: the category whose chevron is turning after a collapse toggle (0: none; its row draws the
    // chevron pointing down, turned by -90 degrees times chevron_turn in [0, 1]) and the turn now.
    u64 chevron_category;
    float chevron_turn;
};

float shell_navigation_row_height(const ChannelViewRow& row) noexcept;
// The controls a row shows now: Create Invite and Edit Channel while the
// channel is hovered or selected, a category's Create Channel always.
u8 shell_navigation_row_controls(const ChannelViewRow& row, bool hovered, bool selected) noexcept;
// A control's button in the row laid out at `row` (right to left: Edit
// Channel, Create Invite, both before a mention badge); empty when the row
// lacks the control.
UiRect shell_navigation_control_rectangle(const UiRect& row, const ChannelViewRow& view, ChannelRowControl control) noexcept;
// Where a row's name must end: before its leftmost shown control, else `right`.
float shell_navigation_controls_left(const UiRect& row, const ChannelViewRow& view, u8 shown, float right) noexcept;
// The user limit pill of a voice or stage channel row, as the official client draws it: a 20-DIP box (1-DIP border)
// with the users in the channel in a 28-DIP part, then the limit on a darker 20-DIP part with a slanted left edge. The
// row shows it when the channel has a limit and the account can connect, but not while the row is selected, is
// hovered (it then shows its controls) or shows a mention badge. A stage's 10,000 is its maximum, not a limit. A limit
// from 100 up widens its part by 7 DIPs for each digit after two. The row counts at most 99 users.
struct ShellLimitPill {
    UiRect box;
    float split; // where the limit part starts
};
bool shell_navigation_limit_pill(const UiRect& row, const ChannelViewRow& view, bool hovered, bool selected,
                                 ShellLimitPill* out) noexcept;
// A pill count below 10,000 with at least two digits ("00", "02", "150"): writes up to 4 bytes, returns the count.
u32 shell_navigation_limit_digits(u32 value, char* out) noexcept;
// The banner state for the selected server: inset 0 (no banner) or
// kUiGuildBannerListInset. A changed inset rebuilds the list on the next update.
bool shell_navigation_scene_set_banner(ShellNavigationScene* scene, float inset, bool header_hovered,
                                       u32 revision) noexcept;
constexpr float shell_navigation_top_inset(const ShellNavigationScene& scene) noexcept {
    return 8.0f + scene.banner_inset;
}
bool shell_navigation_scene_initialize(ShellNavigationScene* scene,
                                       Slice<ShellNavigationRowWidget> row_storage,
                                       Slice<UiWidget> widget_storage,
                                       Slice<UiLayoutNode> layout_storage) noexcept;
ShellNavigationSceneResult shell_navigation_scene_update(ShellNavigationScene* scene,
                                                         const NavigationView* view, const UiRect& viewport,
                                                         float requested_scroll_dips) noexcept;
ShellNavigationSceneResult shell_navigation_scene_scroll(ShellNavigationScene* scene,
                                                         const NavigationView* view,
                                                         float delta_dips) noexcept;
const ShellNavigationRowWidget* shell_navigation_scene_resolve(const ShellNavigationScene& scene,
                                                               UiWidgetHandle widget) noexcept;
const UiLayoutNode* shell_navigation_scene_layout_node(const ShellNavigationScene& scene,
                                                       const ShellNavigationRowWidget& row) noexcept;
ShellNavigationHit shell_navigation_scene_hit_test(const ShellNavigationScene& scene, float x,
                                                   float y) noexcept;
bool shell_navigation_scene_focus_channel(ShellNavigationScene* scene, u64 channel_id) noexcept;
bool shell_navigation_scene_reveal_channel(ShellNavigationScene* scene, const NavigationView& view,
                                           u64 channel_id) noexcept;
ShellNavigationHit shell_navigation_scene_page(ShellNavigationScene* scene, const NavigationView& view,
                                              bool reverse) noexcept;

} // namespace maicord
