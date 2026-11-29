#pragma once
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/protocol/user/social.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/widgets/button.hpp"
#include "profile_commands.hpp"

namespace maicord {
struct RestClientResponse;
} // namespace maicord
namespace maicord::app_detail {
enum class ProfileAnchor : u8 {
    point,
    member,
    account
};
enum class ProfileRoleChange : u8 {
    none,
    add,
    remove
};
enum class ProfileRequest : u8 {
    profile,
    effect,
    roles,
    applications,
    metadata
};
inline constexpr u32 kProfileApplicationCapacity = 16;
// Public applications whose icons stand in for missing activity art, fetched
// once per session (oldest replaced first), and the batch in flight. One for the popout, one for the DM panel;
// their bodies are shared (profile_card.cpp).
struct ProfileApplicationCache {
    ProfileApplication entries[kProfileApplicationCapacity];
    u32 count, next, asked_count;
    u64 asked[kUserActivityMaximum];
    ConstSlice<ProfileApplication> view() const noexcept {
        return {entries, count};
    }
};
inline bool profile_application_known(const ProfileApplicationCache& cache, u64 id) noexcept {
    for (u32 i = 0; i < cache.count; ++i)
        if (cache.entries[i].id == id)
            return true;
    return false;
}
// Stores the icon of an application (empty: it has none) and shows the cache to scene.
void profile_application_remember(ProfileApplicationCache& cache, ProfileScene& scene, u64 id,
                                  const Utf8View& icon) noexcept;
// True when a laid-out card of scene would show an icon the cache does not know.
bool profile_application_missing(const ProfileApplicationCache& cache, const ProfileScene& scene) noexcept;
// GET /applications/public for those icons (the batch). A refused request remembers them without an icon (they
// are not asked for again this session); a busy client keeps them missing.
RestClientSubmitResult profile_application_request(ProfileApplicationCache& cache, ProfileScene& scene, u64 user,
                                                   u64 request_id) noexcept;
// The batch's answer: the icons it names, then the rest of the batch without an icon. True on a rate limit, which
// remembers nothing more (the batch is asked for again later).
bool profile_application_answer(ProfileApplicationCache& cache, ProfileScene& scene,
                                const RestClientResponse& response, Utf8View body) noexcept;
struct ApplicationProfile {
    ProfileAnchor anchor_kind;
    MessageComposer message, pending_message;
    u64 pending_recipient;
    u32 pending_message_revision;
    u64 message_user, message_blink_at;
    bool message_dragging, message_pending;
    UserProfile data;
    ProfileEffect effect;
    // The open profile menu (Edit Profile, Friend Actions or the role picker).
    u64 menu_user, menu_guild;
    u64 menu_roles[100];
    u32 menu_role_count;
    PopupItem menu_items[100];
    u64 requested_effect;
    bool effect_pending;
    ProfileScene scene;
    u64 requested_user, requested_guild, loaded_at, retry_at;
    u64 mutation_role;
    ProfileRoleChange mutation;
    ProfileRequest submitted_request;
    bool pending;
    // The applications the open card knows; the batch in flight.
    ProfileApplicationCache applications;
    // A custom activity button waiting for its URL (activity metadata).
    bool metadata_pending;
    u8 metadata_button;
    u64 metadata_user, metadata_application;
    ProfileString<64> metadata_session;
    // The note field: its editor while editing and the text the card shows.
    MessageComposer note;
    u64 note_user;
    u32 note_text_revision;
    char note_display[kUserNoteMaximumBytes];
    // A bot's Commands in the popout and the full profile.
    ProfileCommandSet commands;
    // The game cache's revision the card's games were last laid out with.
    u32 games_revision;
    // The popout's card stack parting while hovered (scene.stack_shift); one lifetime per scene.opens.
    UiMotionTransition stack_motion;
};
bool application_profile_open(u64 user, const UiRect& anchor, ProfileAnchor kind = ProfileAnchor::point) noexcept;
// Edit Profile for the signed-in user: the profile editor's Main Profile.
bool application_profile_open_edit(u64 user) noexcept;
// The open popout for user becomes the full profile on a tab (the first
// shown, the Board else Activity, by default); false when not shown.
bool application_profile_expand(u64 user, ProfileTab tab = ProfileTab::widgets) noexcept;
// View Full Profile from a profile card's menu: the card showing user becomes
// their full profile (a card for someone else, the DM panel's, opens theirs
// first); it never reopens the popout. False when it cannot be shown.
bool application_profile_view_full(u64 user, const UiRect& anchor) noexcept;
// Popup rows of the profile card's menus.
bool application_profile_menu_action(u32 action) noexcept;
bool application_profile_menu_activate(u32 action) noexcept;
bool application_profile_close() noexcept;
void application_profile_release() noexcept;
bool application_profile_pointer(UiButtonPointerEvent event, UiPoint point) noexcept;
// The spoilers and links of a profile's bio (the popout's, the DM panel's): a press on one arms it and captures the
// pointer, a release over the same one reveals the spoiler (the bio lays out again) or opens the link, and a cancel
// disarms. True when the press or release was the bio's (profile_bio.cpp).
bool application_profile_bio_pointer(ProfileScene* s, UiButtonPointerEvent event, UiPoint point) noexcept;
// What the stores know of user before the profile arrives, in a cleared profile: the names, the avatar and the
// appearance, and in a server the member's nickname and cached roles (the popout's and the DM panel's card).
void application_profile_seed(UserProfile* profile, u64 user, u64 guild) noexcept;
bool application_profile_double_click(UiPoint point) noexcept;
bool application_profile_key(u32 key, bool down, bool repeated) noexcept;
bool application_profile_character(u32 character) noexcept;
void application_profile_tick(u64 now) noexcept;
bool application_profile_conversation_ready() noexcept;
bool application_profile_refresh_message() noexcept;
bool application_profile_submit(u64 now) noexcept;
bool application_profile_response(const RestClientResponse& response, Utf8View body) noexcept;
void application_profile_layout(UiRect viewport) noexcept;
// Each frame: a landed command index lays out a bot's Commands again.
void application_profile_synchronize() noexcept;
u64 application_profile_next_wake() noexcept;
// The editor that owns keyboard and IME input: the note while it is edited,
// else the message field.
MessageComposer* application_profile_edit_model() noexcept;
bool application_profile_edit_focused() noexcept;
// Replaces the popout message field's selection with text (the emoji picker's choice) and focuses the field.
bool application_profile_insert_message_text(Utf8View text) noexcept;
// A note load, save or USER_NOTE_UPDATE for the shown user.
void application_profile_note_changed() noexcept;
} // namespace maicord::app_detail
