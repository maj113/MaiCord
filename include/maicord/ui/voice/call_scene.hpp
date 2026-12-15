#pragma once
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/controls/touch_switch.hpp"

namespace maicord {
struct UiTextOutput;
#if defined(MAICORD_TOUCH_SHELL)
enum class UiIcon : u8;
#endif
// Call view: a header, a stage of participant tiles (a responsive 16:9 grid,
// or one focused tile above a filmstrip) and a control bar. Pure geometry and
// paint; the host projects participants, video residency and voice state and
// draws video frames and avatars into ui_call_scene_tile_media rectangles.
// Go Live streams are tiles of their own (stream != none).
inline constexpr u32 kUiCallMaximumTiles = 64;
inline constexpr u32 kUiCallNameBytes = 96;
inline constexpr u32 kUiCallTitleBytes = 128;
// Soundboard effect label on a tile (emoji and sound name).
inline constexpr u32 kUiCallEffectBytes = 112;
inline constexpr float kUiCallTileAspect = 16.f / 9.f;
inline constexpr float kUiCallHeaderHeight = 48, kUiCallBarHeight = 80;
// Control bar: 44-DIP rounded squares in groups (audio, video, stage), 4 DIP
// apart inside a group and 12 between groups, then the wider red disconnect
// button.
inline constexpr float kUiCallButton = 44, kUiCallDisconnectWidth = 60, kUiCallGroupGap = 4,
                       kUiCallControlGap = 12;
inline constexpr float kUiCallMinimumTileWidth = 192, kUiCallStageInset = 16;
inline constexpr u32 kUiCallMorphMs = 360;

// Responsive grid: the column count that gives the largest 16:9 tile inside
// width x height. Below the minimum tile width the grid keeps that width and
// scrolls vertically instead (content_height > height).
struct UiCallGridLayout {
    u32 columns, rows;
    float tile_width, tile_height, content_height;
};
// count > 0, width > 0, height > 0, gap >= 0.
UiCallGridLayout ui_call_grid_measure(float width, float height, u32 count, float gap) noexcept;
// Writes count tile rectangles (tiles holds count): rows are centered, a partial last row too;
// the block is centered vertically unless it scrolls (scroll offsets it).
bool ui_call_grid_place(UiRect area, u32 count, float gap, float scroll, Slice<UiRect> tiles,
                        UiCallGridLayout* layout) noexcept;
// Focus: the stage tile fills the area above a filmstrip of 16:9 tiles.
struct UiCallFocusLayout {
    UiRect stage, strip;
    float strip_tile_width, strip_tile_height, strip_content_width;
};
UiCallFocusLayout ui_call_focus_measure(UiRect area, u32 others, float gap) noexcept;
// Picture rectangle of a width x height video in a tile: contain letterboxes,
// cover fills the tile (the host clips to it). Empty for an empty picture.
UiRect ui_call_video_fit(const UiRect& tile, u32 width, u32 height, bool cover) noexcept;

enum class UiCallControl : u8 {
    none,
    close,      // Header: back to the chat view.
    mute,
    deafen,
    camera,       // Disabled: camera send is not implemented.
    screen_share, // Go Live: the screen share picker, or the stream menu while live (UiCallShare).
    disconnect,
    fullscreen,      // Control bar: toggles borderless fullscreen.
    tile_fullscreen, // Hover button on a tile: focus it and enter fullscreen.
    stream_watch,    // "Watch stream" on an unwatched stream tile.
    stream_stop,     // "Stop watching" (your own stream: "Stop Streaming") on the stream's hover bar.
    stream_volume,   // Stream volume (opens the volume menu) on the hover bar.
    stream_dismiss,  // Close an ended stream's tile.
    stage_hand,     // Raise or lower your hand (audience).
    stage_become,   // Moderators: speak without raising a hand.
    stage_audience, // Speakers: move yourself to the audience.
    stage_accept,   // Invite banner: join the speakers.
    stage_decline,  // Invite banner: stay in the audience.
    stage_start,    // Moderators: start the stage (topic form).
    stage_topic,    // Moderators: edit the live stage's topic.
    stage_end,      // Moderators: end the live stage.
    stage_invite,   // Hand-raise row: invite that user to speak (user_id).
    stage_move,     // Speaker tile: move that user to the audience (user_id).
    chat,           // Header: show or hide the channel's text chat beside the call.
    soundboard,     // Control bar: opens the soundboard picker.
    stream_viewers, // Your own stream tile's viewer count: lists who is watching.
#if defined(MAICORD_TOUCH_SHELL)
    route, // Control bar on touch: the audio output sheet (phone, speaker, headsets), drawn as the route in use.
    // A phone's voice panel (UiCallPhone): Join Voice, the header's invite and its channel title (the channel's
    // details), and the drawer's handle (a tap raises the drawer).
    join,
    invite,
    channel,
    drawer,
    // The raised drawer's rows (UiCallDrawerRow, in its order): Show Chat, Deafen, Change Audio Output, Only Show
    // Videos, Show My Own Camera, Invite a friend, Noise Suppression, Voice & Video Settings.
    drawer_chat,
    drawer_deafen,
    drawer_output,
    drawer_videos,
    drawer_camera,
    drawer_invite,
    drawer_noise,
    drawer_settings,
    // The call page's "Add people to Voice Chat" row over the drawer while you are alone (content.invite_nudge).
    invite_nudge,
    // Your camera's zoom pill on your own tile (UiCallZoom): a tap on a stop zooms to it; the hit's user_id is the
    // stop's index.
    zoom,
#endif
    count
};
// What the screen-share button offers in this call.
enum class UiCallShare : u8 {
    unavailable, // Disabled: this computer cannot stream ("Screen Sharing Unavailable").
    not_allowed, // Disabled: no Video permission in the channel.
    available,   // "Share Your Screen".
    live,        // Streaming: "Stop Streaming" (opens the stream menu), drawn active.
};
#if defined(MAICORD_CAMERA_SEND)
// What the camera button offers (MAICORD_CAMERA_SEND; elsewhere it says the camera isn't available yet).
enum class UiCallCamera : u8 {
    unavailable, // Disabled: no camera, or not in this call.
    off,         // "Turn On Camera".
    on,          // "Turn Off Camera", drawn active.
};
#endif
enum class UiCallStream : u8 {
    none,         // A participant (camera or avatar) tile.
    available,    // Someone is live; not watched.
    connecting,   // Watch requested; media not attached or no picture yet.
    live,         // Watched and attached.
    reconnecting, // The stream connection is being re-established.
    ended,        // The watched stream ended (see notice).
};
enum class UiCallStreamNotice : u8 {
    none,
    ended,       // "The stream has ended"
    full,        // The stream reached its viewer limit.
    not_allowed, // Missing permission.
    limited,     // Server-side safety rate limit.
    timed_out,   // No media server in time.
    failed,      // The stream connection failed.
    interrupted, // A fresh Gateway session dropped it.
};
// Copy for a notice ("The stream has ended", ...); empty for none.
Utf8View ui_call_stream_notice_text(UiCallStreamNotice) noexcept;
// Copy for a watched stream whose video this computer cannot decode (UiCallParticipant::video_failed).
Utf8View ui_call_video_failed_text() noexcept;
inline constexpr u32 kUiCallControlCount = static_cast<u32>(UiCallControl::count);

struct UiCallParticipant {
    u64 user_id;
    Utf8View name;                  // Copied by ui_call_scene_update.
    u32 video_ssrc;                 // Nonzero while a camera stream is announced.
    u16 video_width, video_height;  // Display extent of a resident frame; zero shows the avatar.
    bool speaking, muted, deafened; // Muted/deafened include server state.
    bool live;                      // LIVE badge on a participant tile.
    bool self;
    // Stream tiles: user_id is the host's stream tile ID; name the streamer.
    UiCallStream stream;
    UiCallStreamNotice notice; // Ended tiles.
    bool paused;               // The streamer paused (live tiles).
    // No picture, and this computer cannot decode the video: a live stream tile shows a notice, not the spinner.
    bool video_failed;
    u32 viewers;               // Shown with the LIVE badge when nonzero.
    MediaAssetKey preview;     // Preview thumbnail while no picture is drawn.
    // The user has a custom avatar (drawn by the host over the placeholder);
    // otherwise the tile shows initials on the identity colour.
    bool has_avatar;
    // A soundboard sound (or voice channel emoji) they just played: emoji and
    // sound name, shown briefly on the tile. Copied by ui_call_scene_update.
    Utf8View effect;
#if defined(MAICORD_TOUCH_SHELL)
    // A phone tile without a picture is filled with the avatar's dominant colour (0xRRGGBB) when tinted, as
    // Discord's; else with the theme's tile colour. ring: the speaking ring's share of its width (0 none, 1 whole),
    // which the host grows in and out on Discord's speaking spring.
    u32 tile_rgb;
    bool tile_tinted;
    float ring;
    // The name pill's text as shaped (DIPs, one line): the name, or "Unknown user" without one.
    float name_width;
#endif
};
// Stage channels: the participants are the speakers; everyone else is the
// audience band (count plus the first avatars); moderators see hand raises
// beside the speakers. The header shows the live topic.
inline constexpr u32 kUiCallStageAudienceShown = 32, kUiCallStageRequestsShown = 16;
inline constexpr u32 kUiCallStageTopicBytes = 480, kUiCallStageNoticeBytes = 128;
inline constexpr float kUiCallStageAudienceHeight = 96, kUiCallStageRequestsWidth = 264,
                       kUiCallStageBannerHeight = 56, kUiCallStageRowHeight = 44;
struct UiCallStagePerson {
    u64 user_id;
    Utf8View name; // Copied by ui_call_scene_update.
};
struct UiCallStage {
    bool active, live;
    bool hand_raised; // The local user's request to speak is pending.
    Utf8View topic;   // Live stage topic.
    Utf8View notice;  // Short status (a failed request); empty for none.
    u32 actions;      // StageAction bits for the local user.
    u32 audience_count, request_count;
    ConstSlice<UiCallStagePerson> audience; // Shown avatars, join order.
    ConstSlice<UiCallStagePerson> requests; // Hand raises, oldest first.
};
#if defined(MAICORD_TOUCH_SHELL)
// A phone's voice panel, Discord Android's (PhoenixRE voice_panel; captures 40-42, measured at 3.5 px per DIP), in
// place of the desktop view. `preview` before joining: a sheet along the viewport's bottom over the channel list
// (black, top corners 24) with the header (a chevron that dismisses it, the channel's title, the invite button), the
// participants' tiles or the empty state, and the controls drawer (mic, Join Voice, chat). `call` once joined: the
// whole page, black, with its header (chevron, title, then the route, invite and chat buttons), the tiles and the
// drawer (camera, mic, share, soundboard and the red hang-up). Tiles: one a square, two stacked, more in two columns
// (an odd last one across both) that scroll past the area. With the header and drawer hidden (chrome_hidden: a stage
// tap, or 3 s without one) the tiles centre in the whole viewport. `floating`: the call collapsed to Discord's in-app
// picture-in-picture tile (PhoenixRE voice_panel pip; captures 47-49), the viewport itself: one participant
// (content.focus_user, else the first) in a rounded square filled like a call tile, the avatar centred (or the
// video), your own tile with a white border. Like Discord's PiP user tile it has no speaking ring (the host leaves
// ring at zero), name, header, drawer or controls: the host takes its taps and drags.
enum class UiCallPhone : u8 { off, preview, call, floating };
inline constexpr float kUiCallPhoneFloatingRadius = 24, kUiCallPhoneFloatingAvatar = .56f,
                       kUiCallPhoneFloatingBorder = 2;
inline constexpr float kUiCallPhoneHeaderRow = 44, kUiCallPhonePreviewPad = 12, kUiCallPhoneEdge = 12;
inline constexpr float kUiCallPhoneButton = 48, kUiCallPhoneHeaderButton = 40, kUiCallPhoneRouteSquare = 32;
inline constexpr float kUiCallPhoneDrawer = 80, kUiCallPhoneDrawerWidth = 400, kUiCallPhoneDrawerRadius = 16;
inline constexpr float kUiCallPhoneDrawerPad = 16, kUiCallPhoneButtonRadius = 12, kUiCallPhoneHandleWidth = 32;
inline constexpr float kUiCallPhoneTileGap = 16, kUiCallPhoneTileRadius = 12, kUiCallPhoneAvatar = 80;
inline constexpr float kUiCallPhoneRing = 2, kUiCallPhoneRingGap = 1, kUiCallPhonePill = 24, kUiCallPhonePillBottom = 7;
inline constexpr float kUiCallPhonePreviewRadius = 24, kUiCallPhoneEmptyBody = 102, kUiCallPhonePreviewShare = .8f;
// Discord hides the header and drawer 3 s after they show (CONTROLS_HIDE_TIMEOUT).
inline constexpr u64 kUiCallPhoneChromeMs = 3'000;
// The preview sheet's height for `count` participants in a window `window` DIPs high: the header, the empty state
// and the drawer; with participants 80% of the window (Discord's expanded panel).
float ui_call_phone_preview_height(u32 count, float window) noexcept;
// The call page's drawer raised (captures 44 and 45): one surface that a finger or a tap on its handle raises from
// its 80 DIP rest, widening to the page's edges and going black by its middle rest, its five buttons pinned 16 under
// its top; under them its rows in cards (touch_table.hpp) scroll under the buttons once it reaches the top.
// content.drawer_rows lists the rows (UiCallDrawerRow, in order); content.drawer_on holds their switches.
enum UiCallDrawerRow : u16 {
    ui_call_row_chat = 1u << 0,
    ui_call_row_deafen = 1u << 1,
    ui_call_row_output = 1u << 2,
    ui_call_row_videos = 1u << 3,
    ui_call_row_camera = 1u << 4,
    ui_call_row_invite = 1u << 5,
    ui_call_row_noise = 1u << 6,
    ui_call_row_settings = 1u << 7,
};
inline constexpr u32 kUiCallDrawerRows = 8;
// Its rests above the 80 DIP rest in a call page `viewport`: `mid` with 60% of the page under its top (Discord's start
// detent), `top` at the page's top.
void ui_call_phone_drawer_rests(const UiRect& viewport, float* mid, float* top) noexcept;
// Your camera's zoom on the call page (PhoenixRE camera_zoom: the factors CONTROL_ZOOM_RATIO_RANGE offers and the one
// in use; min equal to max is no zoom). Discord's pill of stops sits on your own tile while it shows your camera: 34
// high, radius 17, 4 padding, black at 35%, centred 8 over the name pill (MaiCord's reading: Discord's offset is not
// known). Each stop is 36 wide. The stop in use (ui_call_zoom_active) is yellow (#FFD60A), the others white. A pinch
// on the tile zooms between the stops, and the stop in use then shows the factor.
struct UiCallZoom {
    float min, max, ratio;
};
inline constexpr u32 kUiCallZoomStops = 3, kUiCallZoomLabelBytes = 8;
inline constexpr float kUiCallZoomPill = 34, kUiCallZoomPad = 4, kUiCallZoomStop = 36, kUiCallZoomGap = 8;
// A factor this near a stop is at it.
inline constexpr float kUiCallZoomNear = .05f;
// The stops of a zoom from min to max, in order: min when below 1 (the wide lens), 1, and 2 when max reaches it. The
// lens switch points that Discord reads are MaiCord's inference, so 2 stands in for a telephoto lens. None without zoom.
u32 ui_call_zoom_stops(float min, float max, float (&stops)[kUiCallZoomStops]) noexcept;
// The stop in use at `ratio`: the highest one at most kUiCallZoomNear over it, else the first.
u32 ui_call_zoom_active(const float* stops, u32 count, float ratio) noexcept;
// A stop's label: "0.5×", "1×", "1.5×" (tenths). Live, a factor between stops: the same without the leading zero
// below 1 (".7×").
Utf8View ui_call_zoom_label(float factor, bool live, char (&buffer)[kUiCallZoomLabelBytes]) noexcept;
// The zoom after a pinch: the ratio scaled by the pinch's change of span, held to the range.
float ui_call_zoom_pinch(float ratio, float scale, float min, float max) noexcept;
#endif
struct UiCallContent {
    Utf8View title; // Channel or DM name.
    ConstSlice<UiCallParticipant> participants;
    u64 focus_user;
    float gap{8}; // Tile gap (theme space token).
    bool fullscreen, connected;
    bool self_mute, self_deaf, server_mute, server_deaf;
    UiCallStage stage;
    // Text in voice: the header offers the channel chat; open while it shows.
    bool chat_available, chat_open;
    // The bar offers the soundboard; open while its picker shows.
    bool soundboard_available, soundboard_open;
    // Width of the host's channel search field drawn in this header (zero:
    // none). The header reserves it a slot between the chat toggle and close.
    float search_width;
    UiCallShare share;
#if defined(MAICORD_TOUCH_SHELL)
    // A phone (touch): the bar offers the audio route (route_icon draws the one in use) instead of full screen, and
    // picture-in-picture shows the tiles alone in a small window.
    UiIcon route_icon;
    bool route, picture_in_picture;
    // A phone's voice panel (UiCallPhone); off for the desktop view. stage_join: Join Stage in place of Join Voice;
    // invite: the header offers an invite to the channel; invite_nudge: Discord's floating "Add people to Voice Chat"
    // row (alone in a server's channel): the drawer's width, 56 high, 16 over the drawer and moving with it, its
    // 24 glyph in a 32 box 12 in, the title (body-md) over "Let the group know you are here!" (12/16), a chevron.
    UiCallPhone phone;
    bool chrome_hidden, stage_join, invite, invite_nudge;
    // The title's shaped width (DIPs, one line): the header gives the title that much, up to the room before the
    // buttons on its right, then draws the title's chevron after it.
    float title_width;
    // The call page's motion (the host's springs; zero is at rest, shown and lowered): chrome_fade how far the header
    // and drawer faded out (0 shown, 1 gone), header_lift how far the header slid up, drawer_drop how far the drawer
    // slid down, drawer_rise how far it is raised (DIPs), drawer_scroll how far its rows scrolled.
    float chrome_fade, header_lift, drawer_drop, drawer_rise, drawer_scroll;
    u16 drawer_rows, drawer_on; // UiCallDrawerRow
    // The floating tile's morph to and from the call page (recording 49): floating_grow 0 at rest, where the tile is
    // the viewport; above 0 the viewport is the page, the tile on its way from its rest (floating_tile) to the page's
    // tile (floating_from, at 1), over the page's black backdrop at floating_shade opacity.
    float floating_grow, floating_shade;
    UiRect floating_tile, floating_from;
    // The system bars above and below the viewport (DIPs) that the page's surface continues under, edge to edge: the
    // call page's black and the preview sheet's.
    float bars_top, bars_bottom;
    // Your camera's zoom (UiCallZoom), its pill on your own tile while that shows your camera.
    UiCallZoom zoom;
#endif
#if defined(MAICORD_CAMERA_SEND)
    UiCallCamera camera; // the bar's camera button
#endif
};
struct UiCallTile {
    u64 user_id;
    UiRect target;  // Settled layout (visibility, video extent).
    UiRect display; // Spring-morphed rectangle used for paint and input.
    UiRect from;
    UiRect clip; // Stage or filmstrip viewport.
    u16 participant;
    bool focused, strip;
};
struct UiCallHit {
    UiCallControl control;
    u64 user_id; // Tile under the point (also for tile_fullscreen).
};
struct UiCallTileMedia {
    u64 user_id;
    u32 video_ssrc;     // Nonzero: draw the video picture if resident.
    UiRect video, clip; // Picture rectangle (contain/cover) and its clip.
    UiRect avatar;      // Avatar circle when no picture is drawn (empty on stream tiles).
    UiRect rounded_clip;
    float radius;
    MediaAssetKey preview; // Stream preview behind the scrim when no picture is drawn.
    bool dim;              // Preview sits under a state scrim (dimmed further by the host).
};

struct UiCallScene {
    UiWidgetManager widgets;
    UiWidget widget_storage[1];
    UiLayoutNode layout_storage[1];
    UiWidgetReference owner;
    UiRect viewport, header, stage, strip, bar;
    // Slot of the host's search field in the header (empty: no field). It is
    // the search's own surface: not part of the call view for input.
    UiRect search_field;
    float search_width;
    UiRect controls[kUiCallControlCount];
    UiCallParticipant participants[kUiCallMaximumTiles];
    char names[kUiCallMaximumTiles][kUiCallNameBytes];
    char effects[kUiCallMaximumTiles][kUiCallEffectBytes];
    char title[kUiCallTitleBytes];
    u32 title_bytes;
    UiCallTile tiles[kUiCallMaximumTiles];
    u32 participant_count, tile_count;
    float scroll, content_height, strip_scroll, strip_content_width, gap;
    u64 focus_user, hovered_user;
    UiCallControl hovered, pressed;
    bool fullscreen, connected, self_mute, self_deaf, server_mute, server_deaf;
    bool active;
    bool chat_available, chat_open;
    bool soundboard_available, soundboard_open;
    UiCallShare share;
#if defined(MAICORD_TOUCH_SHELL)
    UiIcon route_icon;
    bool route, picture_in_picture;
    UiCallPhone phone;
    bool chrome_hidden, stage_join, invite, invite_nudge;
    float title_width;
    UiRect handle; // the phone drawer's handle band (its top 16 DIPs)
    // The call page's motion (UiCallContent), and the raised drawer: its share of the way to its middle rest
    // (`raised`), where its rows show (`rows_clip`), each row's place (scrolled; empty when not listed), its cards
    // and group title, and how far its rows may scroll.
    float chrome_fade, header_lift, drawer_drop, drawer_rise, drawer_scroll, raised, drawer_scroll_max;
    u16 drawer_rows, drawer_on;
    UiTouchSwitchMotion drawer_flip; // the drawer switches' latest flip, keyed by UiCallDrawerRow bit
    UiRect rows_clip, rows[kUiCallDrawerRows], cards[4], group_title;
    float floating_grow, floating_shade;
    UiRect floating_tile, floating_from;
    float bars_top, bars_bottom;
    // The zoom's stops, their labels and the stop in use (UiCallZoom); no stops without zoom.
    UiCallZoom zoom;
    float zoom_stops[kUiCallZoomStops];
    char zoom_labels[kUiCallZoomStops][kUiCallZoomLabelBytes];
    u8 zoom_label_bytes[kUiCallZoomStops];
    u32 zoom_count, zoom_active;
#endif
#if defined(MAICORD_CAMERA_SEND)
    UiCallCamera camera;
#endif
    // Stage (content.stage) copy and geometry; empty rectangles when hidden.
    bool stage_active, stage_live, stage_hand;
    u64 stage_hovered; // Hand-raise row under the pointer (user ID).
    u32 stage_actions, stage_audience_count, stage_request_count, stage_audience_shown, stage_request_shown;
    UiCallStagePerson stage_people[kUiCallStageAudienceShown + kUiCallStageRequestsShown]; // Audience, then requests.
    char stage_names[kUiCallStageAudienceShown + kUiCallStageRequestsShown][kUiCallNameBytes];
    char stage_topic[kUiCallStageTopicBytes], stage_notice[kUiCallStageNoticeBytes];
    u32 stage_topic_bytes, stage_notice_bytes;
    char stage_text[3][32]; // "Audience · N", "+K", "Requests to speak · N"
    u8 stage_text_bytes[3];
    UiRect stage_banner, stage_audience, stage_requests, stage_speakers;
    UiMotionTransition morph;
    u64 morph_generation, layout_key, content_hash;
    u32 revision;
    u8 spinner_phase; // Host frame clock (paint only; part of the paint stamp).
};
// The participant a tile shows (tiles are placed from the participants: never past them).
inline const UiCallParticipant* ui_call_tile_participant(const UiCallScene& s, const UiCallTile& tile) noexcept {
    return &s.participants[tile.participant];
}

// Header toolbar, right to left: close, the host's search field, then the text
// chat toggle, 8 DIP apart. The search slot is dropped (empty) when it would
// leave the title less than kUiCallHeaderTitleMinimum or be narrower than
// kUiCallHeaderSearchMinimum.
inline constexpr float kUiCallHeaderControl = 32, kUiCallHeaderGap = 8, kUiCallHeaderSearchHeight = 32,
                       kUiCallHeaderSearchMinimum = 120, kUiCallHeaderTitleMinimum = 96;
struct UiCallHeaderLayout {
    UiRect close, chat, search;
};
UiCallHeaderLayout ui_call_header_layout(const UiRect& header, bool chat, float search_width) noexcept;

// Projects content into viewport. now_ms/reduced_motion drive the tile morph
// started by a layout change (focus, fullscreen, membership, viewport).
bool ui_call_scene_update(UiCallScene*, const UiCallContent&, const UiRect& viewport, u64 now_ms,
                          bool reduced_motion) noexcept;
void ui_call_scene_release(UiCallScene*) noexcept;
u64 ui_call_scene_next_wake(const UiCallScene&, bool reduced_motion) noexcept;
bool ui_call_scene_contains(const UiCallScene&, float x, float y) noexcept;
// Whether the call view hides the chat under it, so that keys do not edit its composer and its messages are not read:
// beside its text chat it does not, and on a phone neither does the floating tile.
inline bool ui_call_scene_covers_chat(const UiCallScene& s) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (s.phone == UiCallPhone::floating) return false;
#endif
    return s.active && !s.chat_open;
}
UiCallHit ui_call_scene_hit_test(const UiCallScene&, float x, float y) noexcept;
// Hover state for paint; true when it changed.
bool ui_call_scene_set_hover(UiCallScene*, float x, float y) noexcept;
bool ui_call_scene_set_pressed(UiCallScene*, UiCallControl) noexcept;
// Scrolls the grid (or the filmstrip under the point); true when it moved.
bool ui_call_scene_scroll(UiCallScene*, float x, float y, float delta) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The point lies on your own tile while its zoom pill shows: a pinch there zooms your camera.
bool ui_call_scene_zoom_tile(const UiCallScene&, float x, float y) noexcept;
#endif
bool ui_call_control_enabled(const UiCallScene&, UiCallControl) noexcept;
// Bar grouping: controls sharing a group sit kUiCallGroupGap apart.
u32 ui_call_control_group(UiCallControl) noexcept;
// Identity colour for a participant (stable per user): the avatar-less
// initials disc, and at a low alpha (ui_call_tile_tint of it) the tint over
// an avatar tile's plate.
Color ui_call_identity_color(const Theme&, u64 user_id) noexcept;
Color ui_call_tile_tint(const Theme&, Color identity) noexcept;
// Toggled controls (muted, deafened, fullscreen) paint in their active style.
bool ui_call_control_active(const UiCallScene&, UiCallControl) noexcept;
// Tooltip text for a control at its current state.
Utf8View ui_call_control_label(const UiCallScene&, UiCallControl) noexcept;
// The screen-share button's label for what it offers (the call bar and the voice card).
Utf8View ui_call_share_label(UiCallShare share) noexcept;
Utf8View ui_call_scene_tooltip(const UiCallScene&, float x, float y, UiRect* anchor, u32* identity) noexcept;
// A tile whose settled rectangle intersects its viewport.
bool ui_call_scene_tile_visible(const UiCallScene&, u32 tile) noexcept;
const UiCallTile* ui_call_scene_find_tile(const UiCallScene&, u64 user_id) noexcept;
bool ui_call_scene_tile_media(const UiCallScene&, u32 tile, UiCallTileMedia* output) noexcept;
// Stage avatars outside the tiles (audience band, then hand-raise rows):
// output->avatar is the circle; false past the last one.
bool ui_call_scene_stage_avatar(const UiCallScene&, u32 index, UiCallTileMedia* output) noexcept;
// True while a visible stream tile paints a loading spinner.
bool ui_call_scene_spinner_visible(const UiCallScene&) noexcept;
// Rectangle of a tile control (stream_* or tile_fullscreen) for anchoring
// menus and tooltips; empty when that tile does not show it now.
UiRect ui_call_scene_tile_control(const UiCallScene&, u64 user_id, UiCallControl) noexcept;
// Background, tile plates and avatar placeholders (below media).
bool ui_call_scene_paint(const UiCallScene&, const Theme&, PaintStream*) noexcept;
// Speaking rings, name pills, badges, hover buttons and the control bar (above media).
bool ui_call_scene_paint_foreground(const UiCallScene&, const Theme&, PaintStream*) noexcept;
bool ui_call_scene_text_output(const UiCallScene&, const Theme&, UiTextOutput*) noexcept;
} // namespace maicord
