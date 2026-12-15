#pragma once

#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/model/user/profile_connection.hpp"
#include "maicord/ui/account/activity_card.hpp"
#include "maicord/ui/plugins/slots.hpp"

namespace maicord::profile_scene_detail {

// Enough for a full profile's card beside a Board of every game widget.
constexpr u32 capacity = 448;
// One widget per part and the root.
constexpr u32 kWidgets = capacity + 1;
// Connected accounts a card lists (the profile model keeps as many).
constexpr u32 kConnectionMaximum = 16;
// Chips a card holds: the bot tag, the server tag and the plugin chips.
constexpr u32 kBadges = 12;
// Text variants as size codes (1rem = the body size).
constexpr u32 kXs = kTextStyleSizeCodeXs, kSm = kTextStyleSizeCodeSm, kMd = kTextStyleSizeCodeMd,
              kLg = text_style_heading_2, kXl = text_style_heading_1;
constexpr float kPopoutWidth = 300, kPopoutBanner = 105, kModalBanner = 140;
// The DM profile panel (the official sidebar redesign): a card inset in its slot with a
// border (a Nitro theme's gradient), a banner, the avatar and a "View Full Profile" bar.
constexpr float kPanelInset = 8, kPanelBorder = 2, kPanelBanner = 105, kPanelAvatarTop = 57 - kPanelBorder,
                kPanelFooter = 44;
#if defined(MAICORD_TOUCH_SHELL)
// The touch You page (the official mobile client's You screen): the banner, close button, avatar in its ring on
// the banner's edge, Edit Profile button, tab row, the floating dock and the Friends row's faces.
constexpr float kPageBanner = 144, kPageClose = 32, kPageAvatar = 80, kPageButton = 40, kPageTabs = 44,
                kPageDockItem = 72, kPageDockHeight = 68, kPageFace = 24;
bool page(const ProfileScene& s) noexcept;
// The touch profile sheet (ProfileScene::sheet), laid out by layout_page like the You page.
bool sheet(const ProfileScene& s) noexcept;
bool layout_page(ProfileScene* s, const UiRect& viewport) noexcept;
#else
constexpr bool page(const ProfileScene&) noexcept { return false; }
constexpr bool sheet(const ProfileScene&) noexcept { return false; }
#endif
constexpr u16 kNoPart = 0xFFFF;
// A card's changing parts (indices into parts): the timer chip's label and
// glyph, the progress bar's ends and track.
struct ActivityTimer {
    u16 clock, glyph, elapsed, total, bar;
    u8 item, card;
};
// A connected account's owned text: its "Member since" line, its statistics and its link's accessible name.
struct ConnectionLabels {
    ProfileString<64> since;
    ProfileConnectionChip chips[kProfileConnectionChipMaximum];
    ProfileString<192> access;
};
struct Storage {
    UiWidget widgets[kWidgets];
    UiLayoutNode nodes[kWidgets];
    ProfilePart parts[capacity];
    // Owned labels; other parts borrow profile text.
    ProfileString<64> mutual_text[2], tab_text[2], member_since[2], friends_since;
    // An empty tab's heading ("Name has no activity to show").
    ProfileString<192> empty_heading;
    // The Board's game tag rows' "+N".
    ProfileString<8> tags_more[kProfileWidgetGameMaximum];
    // The username line: a bot's "name#1234".
    ProfileString<136> username_tag;
    // The badge box's "+N" (badges past the first six); the game collection's "+N"; the roles' "+N".
    ProfileString<8> badges_more, games_more, roles_more;
    // The panel's command chips: "/name".
    ProfileString<132> command_label[kProfileCommandMaximum];
    ConnectionLabels connection[kConnectionMaximum];
    // The laid-out activities and their cards (the store changes under them).
    UserActivitySet activity_set;
    UiActivityCard activity_card[kUserActivityMaximum];
    ActivityTimer timers[kUserActivityMaximum];
    u32 timer_count;
    // The voice card's channel name, "in <server>", its members' names (the
    // avatars' tooltips) and the collage's "+N".
    ProfileString<104> voice_channel;
    ProfileString<112> voice_guild;
    ProfileString<64> voice_names[4];
    ProfileString<8> voice_more;
    // A tick's time while it lays the cards out again (0: the clock).
    u64 tick_ms;
    // Set when a part cannot be added; the layout reports it once, at its end.
    bool failed;
    // The chips of parts that draw one (ProfilePart::badge indexes it).
    UiBadgeWidget badges[kBadges];
    u32 badge_count;
    struct {
        u32 words[1024];
        TextStyleSpan spans[128];
    } bio_work;
};
static_assert(sizeof(Storage::connection) / sizeof(ConnectionLabels) ==
              sizeof(UserProfile::connections) / sizeof(ProfileConnection));
// Rich presence cards: a header line, then the artwork (the small image on its
// corner) beside the title, text lines, chips (party, timer, episode) and the
// progress bar. Buttons follow the card's body in the popout and the text in
// the full profile, whose cards use the larger metrics.
struct CardMetrics {
    float pad, image, small, gap, ring;
};

Storage& labels(ProfileScene* s) noexcept;
const Storage& labels(const ProfileScene& s) noexcept;
bool interactive(const ProfileScene& s) noexcept;
bool modal(const ProfileScene& s) noexcept;
bool panel(const ProfileScene& s) noexcept;
UiSize measure(ProfileScene* s, const Utf8View& text, float width, bool wrap, u32 flags = 0,
               UiTextFace face = UiTextFace::normal) noexcept;
float text_width(ProfileScene* s, const Utf8View& text, float limit, u32 flags,
                 UiTextFace face = UiTextFace::normal) noexcept;
ProfilePart* add(ProfileScene* s, UiWidgetHandle parent, const UiRect& r, const Utf8View& label = {},
                 ProfileAction action = ProfileAction::none, u32 flags = 0,
                 ProfileLook look = ProfileLook::plain, ProfileTone tone = ProfileTone::normal,
                 bool clip = false) noexcept;
ProfilePart* blank(ProfileScene* s, UiWidgetHandle parent, const UiRect& r,
                   ProfileAction action = ProfileAction::none, ProfileLook look = ProfileLook::plain) noexcept;
ProfilePart* icon(ProfileScene* s, UiWidgetHandle parent, const UiRect& r, UiIcon glyph, ProfileAction action,
                  ProfileTone tone = ProfileTone::subtle, ProfileLook look = ProfileLook::icon) noexcept;
ProfilePart* caption(ProfileScene* s, UiWidgetHandle parent, const UiRect& r, const Utf8View& label, u32 flags,
                     ProfileTone tone = ProfileTone::normal) noexcept;
void place(ProfileScene* s, UiWidgetHandle handle, const UiRect& r) noexcept;
void mutual_count(ProfileString<64>* text, u32 n, bool servers) noexcept;
Utf8View plus_count(ProfileString<8>* text, u32 n) noexcept;
const UserAppearanceRecord* appearance(const ProfileScene& s, u32 field) noexcept;
// The name's font and effect: the drafted one on the editor's preview, else the stored one.
const NameStyle* name_style(const ProfileScene& s) noexcept;
float nameplate_row(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width) noexcept;
bool bot(const ProfileScene& s) noexcept;
bool self(const ProfileScene& s) noexcept;
u64 activity_now(ProfileScene& s) noexcept;
CardMetrics card_metrics(bool large) noexcept;
// Keeps a part out of keyboard focus (it only carries a tooltip).
void unfocusable(ProfileScene* s, const ProfilePart* part) noexcept;
float activity_card(ProfileScene* s, UiWidgetHandle owner, float left, float top, float right, u32 card, u32 item,
                    u64 now_ms, ProfileAction action) noexcept;
u32 activity_cards(ProfileScene* s, u8* order) noexcept;
// The voice card ("In voice", "In a call", "In a stage"): the user's channel
// with its members and Join; its height, 0 when the user is in no channel
// this account can see (or an activity of theirs runs in it).
float voice_card(ProfileScene* s, UiWidgetHandle owner, float left, float top, float right,
                 ProfileAction action) noexcept;
bool voice_card_shown(const ProfileScene& s) noexcept;
float status_bubble(ProfileScene* s, UiWidgetHandle owner, float left, float top, float max_width) noexcept;
bool roles_shown(const ProfileScene& s) noexcept;
float roles(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width, bool clamp) noexcept;
float plugin_section(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width) noexcept;
float name_block(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width, bool large) noexcept;
float button(ProfileScene* s, UiWidgetHandle owner, float left, float top, const Utf8View& label, UiIcon glyph,
             ProfileAction action, bool primary, float width = 0) noexcept;
float notices(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width, bool large) noexcept;
Utf8View peer_name(const ProfileScene& s, bool friends, const ProfilePeer& peer) noexcept;
void peer_row(ProfileScene* s, UiWidgetHandle owner, bool friends, u32 index, const UiRect& row_rect,
              const UiRect& face_rect) noexcept;
float mutuals(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width) noexcept;
float biography(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width, bool clamp,
                bool view_bio = true) noexcept;
float game_collection(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width) noexcept;
void header_geometry(ProfileScene* s, const UiRect& banner, float avatar_left, float avatar_top, float size) noexcept;
void header_parts(ProfileScene* s, ProfileAction avatar_action) noexcept;
void resolve_theme(ProfileScene* s) noexcept;
UiWidgetHandle text_field(ProfileScene* s, const ProfilePart* part) noexcept;
bool can_message(const ProfileScene& s) noexcept;
bool finish(ProfileScene* s, const UiRect& viewport) noexcept;
void header_to_screen(ProfileScene* s, float dx, float dy) noexcept;
void header_buttons(ProfileScene* s, float bx, float by) noexcept;
bool layout_popout(ProfileScene* s, const UiRect& viewport) noexcept;
bool layout_modal(ProfileScene* s, const UiRect& viewport) noexcept;
float commands_section(ProfileScene* s, UiWidgetHandle owner, float left, float top, float width) noexcept;
bool layout_panel(ProfileScene* s, const UiRect& viewport) noexcept;
// Appends what fits of the text (cut on a character boundary); true when all of it did. One body for every size.
bool append_truncated(char* data, u16* used, u32 capacity, const char* text, u32 bytes) noexcept;
template <u32 N> bool append(ProfileString<N>* s, const Utf8View& text) noexcept {
    return append_truncated(s->data, &s->bytes, N, text.data, text.bytes);
}
template <u32 N, u32 L> bool append(ProfileString<N>* s, const char (&text)[L]) noexcept {
    return append_truncated(s->data, &s->bytes, N, text, L - 1);
}

} // namespace maicord::profile_scene_detail
