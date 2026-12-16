#pragma once

#include "maicord/model/user/activity.hpp"
#include "maicord/model/user/image_crop.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/model/user/profile.hpp"
#include "maicord/ui/widgets/button_keyboard.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/text/measure_cache.hpp"
namespace maicord {
struct UiBadgeWidget;
struct ChatStateStore;
struct VoiceStateStore;
struct UiScrollBinding;
struct UserStore;
struct GameStore;
enum class UiPresence : u8;
// User profile surfaces: the click popout (compact card), the full profile
// modal (profile card and tab panel) and the profile editor's preview.
// Geometry is in DIPs.
enum class ProfileAction : u16 {
    none,
    close,
    // Opens the full profile (avatar, name, username, View Full Profile).
    expand,
    // The footer message field (popout) or the Message button (modal).
    message,
    // Edit Profile: the main editor, or the per-server menu in a server.
    edit,
    retry,
    // Modal tabs and the mutuals row's chips (the DM panel opens the full
    // profile on their tab).
    activity,
    friends,
    servers,
    open_friend,
    open_server,
    remove_role,
    // The "+" role button: the host opens the role picker.
    choose_roles,
    // A plugin profile-section node; the part's target is its node index.
    plugin_slot,
    // The modal's note field: starts editing it.
    note,
    // The popout's hover note button: the full profile at its Note field.
    open_note,
    add_friend,
    // Friend / pending header button: the host opens Friend Actions.
    relationship,
    // "More": the host opens the user menu.
    more,
    // "View Full Bio": the full profile.
    view_bio,
    // "+N" expands the roles; the chevron collapses them.
    roles_toggle,
    // The popout's activity card: the full profile on Activity.
    card,
    // Accept on the incoming friend request card.
    accept_friend,
    // The server tag chip: the host opens the server tag popout (target: guild).
    guild_tag,
    // Rich presence card buttons (source: the activity's index in
    // activity_set). A custom button (target: button index) opens its URL from
    // the activity's metadata; Watch opens the stream; Ask to Join is shown
    // disabled.
    activity_button,
    activity_watch,
    activity_join,
    // No action: the part only carries a hint (tooltip).
    hint,
    // A profile badge (source: its index in badges): opens its link, if any.
    badge,
    // A bot's popular command chip (source: its index in commands): the host
    // puts the command in the composer.
    command,
    // The full profile's Board tab (and the popout's Game Collection row).
    widgets,
    // A Board widget's "Show more" / "Show less" (source: its widget index).
    widget_more,
    // A Board game's cover or name (target: the game's application ID): its game profile.
    game,
    // The signed-in user's empty Activity tab: Settings at Registered Games.
    add_game,
    // The popout message field's emoji button: the host opens the emoji picker for the field.
    emoji,
    // A Spotify card (source: the activity's index): Play on Spotify and the
    // track title open the track's page (target 0), the album art the album's
    // (target 1, from the activity's metadata).
    activity_spotify,
    // The voice card: its channel and Join Voice join the call (or open it
    // when already there); "in <server>" opens the server (target: its ID).
    voice_join,
    voice_guild,
    // A connected account's name and its arrow (source: its index in connections): opens the account's page.
    connection,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch You page: the avatar opens Set Status, the name's chevron the Account sheet, the thought bubble the
    // custom status editor; the floating dock's Settings pushes Settings. The touch profile sheet's Main tab.
    set_status,
    account,
    custom_status,
    settings,
    main_tab,
    // The touch profile editor's preview (ProfileScene::edit_buttons): the banner's and the avatar's edit buttons.
    edit_banner,
    edit_avatar,
    // The touch profile sheet's Call button: a voice call in the DM with the user (ProfileScene::call_channel).
    call,
#endif
};
enum class ProfilePhase : u8 { loading, ready, failed };
// Where the card is presented: the click popout, the full profile modal, or
// the profile editor's live preview (a non-interactive popout-sized card at
// the anchor's top-left, without footer or close; it reports its height), or
// the DM profile panel filling its slot (the anchor) beside a one-to-one DM,
// or the touch shell's You page filling its page (the anchor, system bars included).
enum class ProfilePresentation : u8 {
    popout,
    modal,
    preview,
    panel,
#if defined(MAICORD_TOUCH_SHELL)
    page
#endif
};
// Which side of its anchor a popout opens on.
enum class ProfilePlacement : u8 { right, left, above };
// A picked image shown before upload (profile editor preview): the local
// preview-atlas key and the crop the user chose (image_crop.hpp).
struct ProfilePendingImage {
    MediaAssetKey key;
    ImageCropState crop;
    bool active;
};
enum class ProfileMediaKind : u8 {
    none,
    banner,
    avatar,
    decoration,
    badge,
    guild_icon,
    peer_avatar,
    peer_guild,
    status_emoji,
    // Not media: a plugin profile-section chip; source holds its icon, style its tone.
    plugin_slot,
    // Rich presence card (source: the activity's index in activity_set): its
    // artwork and, not media, the progress track.
    activity_large,
    activity_small,
    activity_progress,
    // Not media: card text, the right-aligned end clock, the card itself and
    // its buttons.
    activity_text,
    activity_clock,
    activity_card,
    activity_action,
    // The current server's icon beside its Member Since date.
    member_guild,
    // A Board game's cover, or its icon without one (target: the game's ID).
    widget_game,
    // The Game Collection row's game icon (target: the game's ID); one with style 1 is dimmed under "+N".
    collection_game,
    // A voice card member's avatar (target: the user's ID).
    voice_avatar,
    // The editor preview's member row: the drafted nameplate's still behind it.
    nameplate,
    // A connected account's logo (source: its index in connections), and the small game picture beside one of
    // its statistics (source: a ProfileConnectionChipIcon).
    connection_logo,
    connection_chip
};
// How a part paints (its widget kind stays text, button or container).
enum class ProfileLook : u8 {
    plain,
    // 32 DIP circle over the banner (header buttons, the modal's close).
    header_button,
    // A bare icon control (note button, role remove, connection mark).
    icon,
    // Primary and secondary buttons; icon_only secondary buttons are square.
    primary,
    secondary,
    // Activity and notice overlays; peek is the stacked card behind them.
    card,
    peek,
    // Mutual friend/server rows: hover background.
    row,
    // Role pill (color: role colour) and the +N / add-role pills.
    role,
    pill,
    tab,
    // 4 DIP separator dot.
    dot,
    // The popout footer's message field background.
    input,
    bubble,
    box,
    // A 1 DIP divider.
    rule,
    // The badge list's box: lighter while one of its badges is hovered.
    badge_box,
    // The Game Collection's 24 DIP plate behind a game icon, and the veil
    // behind its "+N".
    game_plate,
    count_veil,
    // A circle behind a voice card member's avatar and its "+N".
    avatar_plate,
    // The white tile behind a connected account's logo.
    connection_tile,
#if defined(MAICORD_TOUCH_SHELL)
    // The You page's floating dock: a card with a border.
    dock
#endif
};
// Text colour roles (resolved per profile theme in paint/text).
enum class ProfileTone : u8 {
    normal,
    strong,
    subtle,
    muted,
    positive,
    // Errors (a note that could not be saved).
    danger,
    link,
    on_accent,
    custom,
#if defined(MAICORD_TOUCH_SHELL)
    // A selected tab's label: the theme's accent (ui_emphasis_ink), the gradient's on a gradient theme.
    selected
#endif
};
struct ProfilePart {
    u64 target;
    Utf8View text;
    // Tooltip text (activity artwork hover text, a cut-off line, a disabled
    // action's reason).
    Utf8View hint;
    Color color;
    UiWidgetHandle widget;
    u32 style;
    ProfileAction action;
    u16 source;
    // A UiIcon for icon looks and leading button icons; kProfileNoIcon none.
    u16 icon;
    ProfileMediaKind media;
    ProfileLook look;
    ProfileTone tone;
    bool wrap, centered;
    // 1-based index of the part's chip in the scene's badge list; 0 for none.
    u8 badge;
};
inline constexpr u16 kProfileNoIcon = 0xFFFF;
// A public application's icon hash (GET /applications/public); an empty hash
// once the application is known to have none or could not be fetched.
struct ProfileApplication {
    u64 id;
    ProfileString<64> icon;
};
// A bot's command the panel's Commands section offers (host-owned text,
// borrowed until the next layout): "/name" with its description as the hint.
// A profile lists at most five (popular_application_command_ids).
struct ProfileCommand {
    u64 id;
    Utf8View name, description;
};
inline constexpr u32 kProfileCommandMaximum = 5;
struct ProfileTextHit {
    UiWidgetHandle owner;
    UiRect layout, ink;
};
// The full profile's tabs in the official order; a tab shows only where it
// applies (Board with game widgets; the mutual lists not for oneself, a bot
// only Mutual Servers). The touch profile sheet adds its Main tab (bio, dates, connections).
#if defined(MAICORD_TOUCH_SHELL)
enum class ProfileTab : u8 { widgets, activity, friends, servers, main };
#else
enum class ProfileTab : u8 { widgets, activity, friends, servers };
#endif
struct ProfileScene {
    // Only plain inline action labels use ink hits; cards retain their full targets.
    mutable ProfileTextHit text_hits[16];
    mutable u32 text_hit_count;
    UiWidgetManager widgets;
    Arena storage;
    ProfilePart* parts;
    u32 part_count;
    // row_name_widget: the editor preview's member row name, drawn in the name style like name_widget.
    UiWidgetHandle root, panel, body, message_field, bio_widget, name_widget, row_name_widget;
    ProfileString<kProfileBioMaximumUtf8Bytes> bio_display;
    // Every bio byte carries the text-sm size (gaps between styles included).
    TextStyleSpan bio_styles[260];
    MessageMarkdownSemantic bio_semantics[64];
    u32 bio_style_count, bio_semantic_count, bio_revealed[64], bio_revealed_count, bio_pressed;
    u64 bio_signature;
    UiEditView edit;
    UiRect edit_rectangle, edit_content;
    ProfileString<192> message_placeholder;
    bool message_failed;
    UiButtonKeyboard keyboard;
    UiTextMeasureCache* measure;
    const ProfileEffect* effect;
    u64 effect_started_ms, name_started_ms;
    // decorations_hidden: g_ui_profile_decorations_off at the last layout (a change lays the scene out again).
    bool reduced_motion, banner_compatibility, decorations_hidden;
    // The display's DPI, for the pixel size the card's CDN images are requested at (0: 96).
    u16 media_dpi;
    UiPresence presence;
    // Online on mobile only: the avatar shows the phone status.
    bool presence_mobile;
    bool focus_visible;
    const UserProfile* profile;
    const ChatStateStore* state;
    const UserStore* users;
    UiRect viewport, anchor, rectangle, scroll_viewport;
    // Laid-out header geometry (absolute DIPs): banner, avatar, its
    // decoration and status dot, the card holding them (the modal's profile
    // card) and the profile effect's area.
    UiRect banner, avatar, decoration, status, card, effect_area, secondary_viewport;
    float avatar_stroke;
    float secondary_scroll, secondary_height;
    u64 self_id;
    u64 opens;
    u32 revision, users_revision, activity_revision, permission_revision;
    float scroll, content_height;
    ProfilePhase phase;
    u16 http_status;
    u8 tab;
    // Host facts: the relationship (0 none, 1 friend, 2 incoming, 3 outgoing,
    // 4 blocked), since when (Unix ms, 0 unknown) and where the popout opens.
    u8 relation;
    u64 friends_since_ms;
    ProfilePlacement placement;
    bool active, roles_busy, roles_expanded, can_manage_roles;
    // The panel's Commands section: the bot's popular commands the host
    // resolved (set before layout; empty hides the section).
    ConstSlice<ProfileCommand> commands;
    // Pointer over the card: the note button shows and the effect dims. stack_hovered: over the popout's card
    // stack (see stack).
    bool hovered, stack_hovered;
    u64 hover_changed_ms;
    // Popout entrance: translated 10 DIPs toward the anchor, settling over
    // 200 ms (opened_ms is the open time; the host re-lays out meanwhile).
    u64 opened_ms;
    float intro_offset;
    // The popout's card stack (its first card with the next one peeking below it, issue #30): the area of both
    // cards as drawn, inside the body (empty without a peek), and the host's eased hover shift in DIPs: the first
    // card rises by it and the peek extends down by it, as the official stack parts while hovered.
    float stack_shift;
    UiRect stack;
    // Theme resolved at layout (Nitro theme colours, its dark/light choice).
    // avatar_themed: a Nitro card without theme colours of its own, themed from
    // its avatar (avatar_theme once read, else kProfileAvatarThemeFallback).
    bool themed, theme_dark, avatar_themed;
    u32 theme_primary, theme_secondary, banner_color;
    bool has_banner_color;
    // The avatar's colours (image_palette of a still picture of it), which the
    // host reads once that picture is resident: avatar_color, the banner's fill
    // when the profile names no colour (!has_banner_color), from the saved
    // avatar as drawn; avatar_theme, an avatar-themed card's two colours, from
    // the avatar at 80 DIPs (in the editor's preview a picked, unsaved avatar's
    // crop, as the official client themes it). Each key names the picture its
    // colours came from; avatar_theme_crop, the picked crop's signature (0 for
    // the saved avatar).
    MediaAssetKey avatar_color_key, avatar_theme_key;
    u64 avatar_theme_crop;
    u32 avatar_color, avatar_theme[2];
    bool has_avatar_color, has_avatar_theme;
    // Set before profile_scene_open. Preview cards draw pending images in
    // place of the saved avatar/banner and publish their laid-out height.
    ProfilePresentation presentation;
    ProfilePendingImage pending_avatar, pending_banner;
    float preview_height;
    // Visible activity timers (elapsed time, progress) advance once a second
    // through profile_scene_tick; activity_clock_s is the Unix second shown.
    bool activity_timed;
    u64 activity_clock_s;
    // The activities laid out (a copy of the store's, so the cards and their
    // media agree), and applications whose icons stand in for missing art.
    const UserActivitySet* activity_set;
    ConstSlice<ProfileApplication> applications;
    // Applications a laid-out card would show the icon of, not in applications.
    u64 missing_icons[kUserActivityMaximum];
    u32 missing_icon_count;
    // Activity artwork and Game Collection icon corner radii, from the theme the card was last painted with.
    mutable float activity_art_radius, game_icon_radius;
    // The voice card: every voice state (null: no card), the revision laid
    // out, and the channel this account's call is in (Join Voice reads Open
    // Voice there). Host-owned.
    const VoiceStateStore* voice_states;
    u32 voice_revision;
    u64 connected_channel;
    // Note about another user. The host owns the text (borrowed until the next
    // layout); while note_editing the edit view belongs to the note field.
    Utf8View note_text;
    // note_failed: the last save was refused (an error shows under the note).
    // hide_personal: Streamer Mode hides the bio, connections and the note.
    bool note_visible, note_loading, note_editing, note_failed, hide_personal;
    UiWidgetHandle note_field;
    // The full profile opened at its Note: the next layout scrolls the card
    // body to note_offset (the note section's top in body content).
    bool scroll_to_note;
    float note_offset;
    // The modal's corners are rounded only when it does not fill the window.
    bool modal_rounded;
    // The Board's games (host-owned cache; null draws them as placeholders)
    // and its widgets showing all their games (bit: widget index).
    const GameStore* games;
    u8 widgets_expanded;
    // The full profile's requested tab; one not shown selects the first
    // (layout then keeps that, once the profile has loaded). tab is the
    // shown tab's index, set by layout.
    ProfileTab section;
#if defined(MAICORD_TOUCH_SHELL)
    // The You page (ProfilePresentation::page): the system bars' insets inside its anchor (the banner runs behind the
    // status bar, the dock stays above the navigation bar), and the Friends row's faces (host-owned user IDs, at most
    // kProfilePageFriends).
    float inset_top, inset_bottom;
    ConstSlice<u64> friends;
    // The touch status editor's preview card (host-owned text; null data: none): the bubble shows the typed status,
    // or its prompt while the text is empty, as Discord's.
    Utf8View status_draft;
    // The touch profile sheet (a popout on a phone, as Discord's): the sheet's width, 0 for the desktop card. The
    // sheet is the profile: the You page's layout for another user, its banner under the sheet's handle, opened tall
    // (ui_touch_sheet_cap of the viewport) and scrolled inside.
    float sheet;
    // The touch shell shows profiles as sheets (PopupScene::sheets): the DM panel's card drops its desktop-only View
    // Full Profile bar (its avatar, name and rows open the profile sheet).
    bool touch_sheets;
    // The touch profile editor's preview, as Discord's: a pencil button in the banner's top-right corner and one on
    // the avatar's (ProfileAction::edit_banner, ::edit_avatar); the only parts it hit-tests.
    bool edit_buttons;
    // The sheet's one-to-one DM with the user, which its Call button calls (set by the host before layout; 0: no Call).
    u64 call_channel;
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
inline constexpr u32 kProfilePageFriends = 5;
#endif
bool profile_scene_open(ProfileScene* scene, const UserProfile* profile, const ChatStateStore* state,
                        const UserStore* users, u64 self, const UiRect& anchor, const UiRect& viewport) noexcept;
bool profile_scene_layout(ProfileScene* scene, const UiRect& viewport, bool force) noexcept;
// Advances visible activity timers to now. Text of an unchanged length is
// rewritten in place; anything else lays the card out again. True when the
// card changed (the host repaints its text).
bool profile_scene_tick(ProfileScene* scene, u64 unix_now_ms) noexcept;
// The tooltip of a part (empty without one) and its visible rectangle.
Utf8View profile_scene_hint(const ProfileScene& scene, UiWidgetHandle widget, UiRect* anchor) noexcept;
UiScrollBinding profile_scene_scroll_binding(ProfileScene*, bool secondary = false) noexcept;
// Absolute-position adapter; wheel and key input must use the shared scroll host.
bool profile_scene_scroll(ProfileScene* scene, float delta, bool secondary = false) noexcept;
void profile_scene_release(ProfileScene* scene) noexcept;
// The banner's fill: the profile's colour (ProfileDisplay::color), else its
// avatar's once read, else the theme's colourless banner.
Color profile_scene_banner_color(const ProfileScene& scene, const Theme& theme) noexcept;
bool profile_scene_paint(const ProfileScene& scene, const Theme& theme, PaintStream* paint) noexcept;
// Activity card glyphs: timer chips and the artwork placeholder.
enum class ProfileActivityGlyph : u8;
enum class UiIcon : u8;
UiIcon profile_activity_glyph_icon(ProfileActivityGlyph) noexcept;
// The rounded region the card's media (banner, profile effect) must stay
// inside, in the radius the card itself is painted with: the popout (inside a
// Nitro theme's 2 DIP border) or the modal's profile card, whose top corners
// alone round because it runs on past the modal's bottom edge.
struct ProfileCardMask {
    UiRect rectangle;
    float radius;
};
ProfileCardMask profile_scene_card_mask(const ProfileScene& scene, const Theme& theme) noexcept;
// Optionally seals the boundary before controls/focus, which remain above the
// profile effect. Earlier foreground geometry and card text go below it.
bool profile_scene_foreground(const ProfileScene& scene, const Theme& theme, PaintStream* paint,
                              const UiEditGeometry* edit = nullptr, u32 dpi = 96,
                              u32* controls_first_batch = nullptr) noexcept;
ProfileAction profile_scene_action(const ProfileScene& scene, UiWidgetHandle widget) noexcept;
// Whether (x, y) is over the text of the card's edit field: inside it, but not on its emoji button.
bool profile_scene_over_edit(const ProfileScene& scene, float x, float y) noexcept;
// The part behind a widget, or null.
const ProfilePart* profile_scene_part(const ProfileScene& scene, UiWidgetHandle widget) noexcept;
// The chip a part draws (a tag or plugin chip), or null.
const UiBadgeWidget* profile_scene_badge(const ProfileScene& scene, const ProfilePart& part) noexcept;
UiWidgetHandle profile_scene_hit_test(const ProfileScene&, float x, float y) noexcept;
// Adds the card's widgets beneath parent for UI Automation and returns its
// node (kUiAccessNone when inactive or full). Hinted parts are named by their
// hint; a badge is a link when it has one, else an image.
struct UiAccessTree;
u32 profile_scene_access(UiAccessTree* tree, u32 parent, const ProfileScene& scene, u8 surface,
                         bool focus_owner) noexcept;
void profile_scene_publish_text_hit(const ProfileScene&, UiWidgetReference, const UiRect& layout,
                                     const UiRect& ink, const UiRect& clip) noexcept;
// Popout entrance offset at now (0 when settled or under reduced motion).
float profile_scene_intro_offset(const ProfileScene& scene, u64 now_ms) noexcept;
// Effect opacity at now: 1, fading to .35 over 600 ms while hovered.
float profile_scene_effect_opacity(const ProfileScene& scene, u64 now_ms) noexcept;
bool profile_scene_animating(const ProfileScene* scene, u64 now) noexcept;
bool profile_scene_text_output(const ProfileScene& s, const Theme& theme, UiTextOutput* text,
                               const UiEditGeometry* edit) noexcept;
} // namespace maicord
