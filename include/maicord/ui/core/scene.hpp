#pragma once

#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/layout/surface_geometry.hpp"
#include "maicord/ui/theme/styles.hpp"

namespace maicord {

struct UiNoticeBand;
inline constexpr u32 kMaximumUiNodes = 32;
// The guild header dropdown: a chevron (X while open) at the trailing edge of
// the 32-DIP button, with 8-DIP rounded corners.
inline constexpr float kUiShellGuildMenuChevron = 12.0f;
inline constexpr float kUiShellGuildMenuRadius = 8.0f;
// Invite People beside the server name: a 32-DIP button with an 18-DIP glyph.
inline constexpr float kUiShellGuildInvite = 32.0f, kUiShellGuildInviteGlyph = 18.0f;
inline constexpr float kUiShellMinimumMessageWidthDips = 320.0f;

enum class UiSemantic : u8 {
    root,
    guild_rail,
    channel_sidebar,
    channel_header,
    channel_navigation,
    channel_footer,
    content,
    title_bar,
    title_label,
    member_toggle,
    message_view,
    composer,
    member_sidebar,
    home_button,
    guild_navigation,
    settings,
    friends_button,
    pins_toggle,
    threads_toggle,
    thread_header,
    thread_status,
    thread_primary,
    thread_overflow,
    thread_feedback,
    thread_cancel,
    private_create,
    private_add,
    private_call,
    // A one-to-one DM's header identity (avatar and name): opens the full profile, shows the other names.
    private_identity,
    inbox_toggle,
    // The server name and chevron above the channel list (guild views only):
    // opens the server header popout.
    guild_menu,
    // Invite People at the end of the server header (with the
    // ui_shell_layout_guild_invite flag).
    guild_invite,
    // Home's header: the "Find or start a conversation" bar, opening the quick switcher.
    private_search,
    // Home's "Direct Messages" heading above the conversations, holding private_create.
    private_heading,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell (ui_scene_layout_touch): the chat page's back button and search, and the header of a page pushed
    // over Home or the chat (channel details, Notifications) with its back button. You's page has no header row (its
    // card draws its own close): a zero-height header marks where its page starts.
    back_button,
    chat_search,
    page_header,
    page_back,
    // Notifications' header ends with Discord's For Later buttons: Bookmarks and Reminders.
    page_bookmarks,
    page_reminders,
    // Touch Home: the strip of friends' activities under the Messages header (ui_shell_layout_active_now).
    active_now,
#endif
    count,
};

enum class UiShellView : u8 { guild_channel, friends, private_channels, count };

enum UiShellLayoutFlags : u16 {
    ui_shell_layout_navigation = 1u << 0,
    ui_shell_layout_members = 1u << 1,
    ui_shell_layout_composer = 1u << 2,
    ui_shell_layout_pins = 1u << 3,
    ui_shell_layout_threads = 1u << 4,
    // A DM or group DM is open: the title bar offers add people and call.
    ui_shell_layout_private = 1u << 5,
    // The selected server has a channel the account may invite people to.
    ui_shell_layout_guild_invite = 1u << 6,
    // A content page (the Server Hub, Channels & Roles) covers the channel: the header holds the page's title alone
    // (no member toggle, search field or inbox) and the member list makes way.
    ui_shell_layout_page = 1u << 7,
    // Set by ui_scene_layout_touch in UiScene::layout_flags: the scene holds the touch shell's pane spaces.
    ui_shell_layout_touch = 1u << 8,
    // Touch: the selected server is a community or discoverable, so its header shows the members line under the name.
    ui_shell_layout_guild_members = 1u << 9,
    // Touch: the selected server has a banner, which spans the channel panel's top above its header.
    ui_shell_layout_guild_banner = 1u << 10,
    // Touch Home: a friend shows an activity, so the Active Now strip sits under the Messages header.
    ui_shell_layout_active_now = 1u << 11,
    // Desktop (Appearance > Server list): the server rail runs along the top, a band guild_rail_width high across the
    // window, and the panes lie below it from the window's left edge.
    ui_shell_layout_rail_top = 1u << 12,
};

struct UiShellLayoutMetrics {
    u32 revision;
    u16 flags;
    float guild_rail_width;
    float navigation_width;
    float member_sidebar_width;
    float navigation_gutter_before;
    float content_gutter_before;
    float title_bar_height;
    float navigation_header_height;
    float navigation_footer_height;
    float member_sidebar_top;
    float message_bottom_margin;
    float composer_height;
    UiInsets composer_margin;
    UiInsets navigation_header_padding;
    UiInsets title_bar_padding;
    // Space kept free above the account panel (voice connection card). The
    // panel spans the server rail and the channel list, which both end above it.
    float navigation_footer_reserve;
    // The app-wide notice band's shown height (ui/shell/notice_band.hpp), 0 without one: the whole shell lays out
    // below it, so its panes and their hit-tests shift down by it.
    float notice_height;
    // The top part of composer_height (its typing strip) that draws over the bottom of the message list: the
    // list reaches that far below the composer's top, so the strip takes none of the list's bottom spacing.
    float composer_overlap;
    // A one-to-one DM header's identity (avatar and name) as one focusable button of this width, 0 without one
    // (UiSemantic::private_identity; ui_private_header_identity).
    float private_identity_width;
};

// The rail's share of the window's width beside the panes, none while it runs along the top.
constexpr float ui_shell_rail_inline(const UiShellLayoutMetrics& metrics) noexcept {
    return metrics.flags & ui_shell_layout_rail_top ? 0.0f : metrics.guild_rail_width;
}
// The rail's share of the window's height above the panes: its band along the top, else none.
constexpr float ui_shell_rail_block(const UiShellLayoutMetrics& metrics) noexcept {
    return metrics.flags & ui_shell_layout_rail_top ? metrics.guild_rail_width : 0.0f;
}

// A server channel's shell layout. The theme sets the widths, gutters and header heights.
constexpr UiShellLayoutMetrics ui_guild_channel_shell_layout_metrics(const UiThemeMetrics& theme_metrics) noexcept {
    return {
        1,
        static_cast<u16>(ui_shell_layout_navigation | ui_shell_layout_members | ui_shell_layout_composer),
        theme_metrics.shell_rail_width,
        theme_metrics.shell_sidebar_width,
        theme_metrics.shell_member_width,
        theme_metrics.shell_gutter,
        theme_metrics.shell_gutter,
        theme_metrics.shell_header_height,
        theme_metrics.shell_header_height,
        48.0f,
        theme_metrics.shell_header_height,
        10.0f,
        48.0f,
        UiInsets{kUiFloatingSurfaceInset, kUiFloatingSurfaceInset, kUiFloatingSurfaceInset,
                 kUiFloatingSurfaceInset},
        UiInsets{16.0f, 4.0f, 16.0f, 4.0f},
        UiInsets{16.0f, 4.0f, 16.0f, 4.0f},
    };
}
// The Friends shell layout: no member list or composer. The theme sets the widths, gutters and header heights.
constexpr UiShellLayoutMetrics ui_friends_shell_layout_metrics(const UiThemeMetrics& theme_metrics) noexcept {
    return {
        1,
        ui_shell_layout_navigation,
        theme_metrics.shell_rail_width,
        theme_metrics.shell_sidebar_width,
        0.0f,
        theme_metrics.shell_gutter,
        theme_metrics.shell_gutter,
        theme_metrics.shell_header_height,
        theme_metrics.shell_header_height,
        48.0f,
        0.0f,
        0.0f,
        0.0f,
        UiInsets{},
        UiInsets{16.0f, 4.0f, 16.0f, 4.0f},
        UiInsets{16.0f, 4.0f, 16.0f, 4.0f},
    };
}

struct UiScene {
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiWidgetHandle semantics[static_cast<u32>(UiSemantic::count)];
    // Widgets of the last successful layout; zero before the first.
    u32 count;
    u32 layout_rebuilds;
    u32 layout_passes;
    float width;
    float height;
    u32 layout_metrics_revision;
    u8 layout_variant;
    // The metrics flags of the last layout.
    u16 layout_flags;
    UiShellView view;
    // Host state: the server header popout is open (chevron becomes an X).
    bool guild_menu_expanded;
    // Host state: the member toggle switches the DM profile (a one-to-one DM),
    // which the window is too narrow for while unavailable.
    bool side_panel_profile, side_panel_unavailable;
    // Host state: the app-wide notice band (ui/shell/notice_band.hpp) drawn over the root's top inset
    // (UiShellLayoutMetrics::notice_height); null without one.
    const UiNoticeBand* notice;
};

struct UiVirtualRange {
    u32 first;
    u32 count;
    float first_offset;
};

// Shared trailing header controls, in the shell's actual DIP coordinates.
// These rectangles also describe the retained member button's hit target.
struct UiShellHeaderGeometry {
    UiRect title;
    UiRect label;
    UiRect member_toggle;
    UiRect search_field;
    UiRect pins;
    UiRect threads;
    UiRect inbox;
};

// The touch shell (Android): Home (the server rail with the conversations at its top, and the channel or conversation
// list) over the You Bar (the account panel: avatar, name and status, the bell), with pages pushed over it: the chat,
// Notifications and You over Home, the channel details over the chat, and Settings (its list of sections, then a
// section) over You. Each page is laid out at the full screen width. Two pane spaces are laid out side by side: the
// front page at x = 0 and the back page one width to its right, off screen until the stack controller slides it in
// with the renderer's stack pose (ui/shell/touch_stack.hpp). Pointer hits at x < width therefore reach only the front
// page. With `home` (the medium class) Home stands that wide at x = 0 and the pages take the rest, their pane spaces
// from x = home. The settings pages are the settings scene's (its pane spaces likewise); the shell keeps You laid out
// under them. Search is a full-window surface pushed over the page it searches from, which stays laid out under it.
enum class UiTouchPage : u8 { root, chat, details, notifications, you, settings, section, search };
struct UiTouchShellLayout {
    float top_inset, bottom_inset; // the status and navigation bars and the keyboard, DIPs
    UiTouchPage front, back;
#if defined(MAICORD_TOUCH_SHELL)
    float left_inset, right_inset; // the cutout or the navigation bar in landscape, DIPs
    float home;                    // Home's width beside the pages, DIPs (0: Home is a page)
    // The part of bottom_inset that only the pages take (the keyboard under a field on them, beside Home), DIPs: Home
    // and the root keep bottom_inset less it. 0: every pane sits on bottom_inset.
    float lift;
#endif
};
// The minimum touch target, the You Bar's height and its margin from the page's sides.
inline constexpr float kUiTouchTarget = 48.0f, kUiTouchYouBarHeight = 56.0f, kUiTouchYouBarMargin = 16.0f;
// The touch server header (Discord's, captures 04, 04b and 18).
inline constexpr float kUiTouchGuildHeaderPadding = 16.0f, kUiTouchGuildName = 24.0f, kUiTouchGuildMembers = 18.0f;
inline constexpr float kUiTouchGuildSearch = 32.0f;
// The touch Messages header (Discord's, capture 05; PhoenixRE): the title's line, then a row of 32-high buttons
// (search and New Message squares, Add Friends between them). The Active Now strip under it: cards 88 high, 16 above
// the conversations.
inline constexpr float kUiTouchMessagesButton = 32.0f, kUiTouchMessagesGap = 12.0f,
                       kUiTouchMessagesHeaderBottom = 12.0f;
inline constexpr float kUiTouchMessagesHeader =
    kUiTouchGuildHeaderPadding + kUiTouchGuildName + 8.0f + kUiTouchMessagesButton + kUiTouchMessagesHeaderBottom;
inline constexpr float kUiTouchActiveNowCard = 88.0f, kUiTouchActiveNowBottom = 16.0f;
// The platform lays the shell out for touch: compiled everywhere, used only on Android.
#if defined(__ANDROID__)
inline constexpr bool kUiTouchShell = true;
#else
inline constexpr bool kUiTouchShell = false;
#endif
// The theme's metrics on touch: menu rows (context menu sheets) a touch target high, controls at least 40 DIP, and
// Discord's mobile message rows (PhoenixRE.md §5.1): the 40 avatar 12 from the left, the content 12 beside it (64
// in), 12 from the right, 16 above each group.
constexpr UiThemeMetrics ui_touch_theme_metrics(UiThemeMetrics metrics) noexcept {
    metrics.menu_compact_height = maximum(metrics.menu_compact_height, kUiTouchTarget);
    metrics.menu_row_height = maximum(metrics.menu_row_height, kUiTouchTarget);
    metrics.control_height = maximum(metrics.control_height, 40.f);
    metrics.message_left = metrics.message_right = metrics.message_avatar_gap = 12.f;
    metrics.message_top = 16.f;
    return metrics;
}

// The height a message row is given before it is measured.
inline constexpr float kUiBootstrapMessageRowHeight = 68.0f;

bool ui_scene_initialize_bootstrap(UiScene* scene) noexcept;
void ui_scene_release(UiScene* scene) noexcept;
bool ui_scene_layout_with_metrics(UiScene* scene, UiShellView view, const UiShellLayoutMetrics& metrics,
                                  float width, float height) noexcept;
// The touch shell's pane spaces from metrics' rail width, headers and composer (ui_shell_layout_navigation and
// ui_shell_layout_members are ignored: Home has its lists, the details page the members). A changed front, back,
// view, flags, revision or width rebuilds the widgets; insets and height only move them.
bool ui_scene_layout_touch(UiScene* scene, UiShellView view, const UiShellLayoutMetrics& metrics,
                           const UiTouchShellLayout& touch, float width, float height) noexcept;
// The touch shell's structure as ui_scene_layout_touch records it in UiScene::layout_variant: front and back.
constexpr u8 ui_touch_shell_variant(const UiTouchShellLayout& touch) noexcept {
    return static_cast<u8>(static_cast<u32>(touch.front) | static_cast<u32>(touch.back) << 3);
}
// The pushed page a touch shell's page header belongs to (details, Notifications or You), root without one or in a
// desktop layout (a wide window).
inline UiTouchPage ui_scene_touch_page(const UiScene& scene) noexcept {
    const u32 front = scene.layout_variant & 7u, back = scene.layout_variant >> 3 & 7u;
    return !(scene.layout_flags & ui_shell_layout_touch)              ? UiTouchPage::root
           : front >= static_cast<u32>(UiTouchPage::details) ? static_cast<UiTouchPage>(front)
           : back >= static_cast<u32>(UiTouchPage::details)  ? static_cast<UiTouchPage>(back)
                                                             : UiTouchPage::root;
}
// The body of a touch page's header page (Notifications, You): below its header, down to the bottom inset. The host
// lays the inbox and the profile card out there. Empty without a page header.
UiRect ui_scene_touch_page_body(const UiScene& scene) noexcept;
// The title of the touch page's header: Notifications, You, and on the details page Profile in a one-to-one DM (the
// scene's side_panel_profile, the other user's profile) else Members.
Utf8View ui_scene_touch_page_title(const UiScene& scene) noexcept;
// The flags that decide the header's controls (on touch the server header's members line and banner too).
inline constexpr u16 kUiShellHeaderFlags = static_cast<u16>(ui_shell_layout_pins | ui_shell_layout_threads |
                                                             ui_shell_layout_private | ui_shell_layout_guild_invite |
                                                             ui_shell_layout_page
#if defined(MAICORD_TOUCH_SHELL)
                                                             | ui_shell_layout_guild_members
                                                             | ui_shell_layout_guild_banner | ui_shell_layout_active_now
#endif
);
// The last layout used other header flags than `flags` (a channel's type or
// permissions arrived since): the host lays the shell out again.
bool ui_scene_header_stale(const UiScene& scene, u16 flags) noexcept;
// Composer content width using layout's pane visibility and margins, without
// constructing widgets or running a layout pass.
float ui_scene_composer_width(const UiShellLayoutMetrics& metrics, float width) noexcept;
// The visible, laid-out node of `semantic`, or null.
const UiLayoutNode* ui_scene_node(const UiScene& scene, UiSemantic semantic) noexcept;
// The widget behind `semantic`'s node.
inline UiWidgetHandle ui_scene_widget(const UiScene& scene, UiSemantic semantic) noexcept {
    return scene.semantics[static_cast<u32>(semantic)];
}
UiRect ui_scene_content_rectangle(const UiScene& scene, UiSemantic semantic) noexcept;
UiShellHeaderGeometry ui_scene_header_geometry(const UiScene& scene) noexcept;

} // namespace maicord
