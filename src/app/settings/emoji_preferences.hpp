#pragma once
#include "maicord/model/chat/reaction_preferences.hpp"

namespace maicord::app_detail {
inline constexpr u32 kApplicationEmojiUseCapacity = 16;
struct ApplicationEmojiUse {
    ReactionEmojiRef emoji[kApplicationEmojiUseCapacity];
    u32 count;
};
// Settings sync for the account's ReactionPreferenceStore (favorites plus
// reaction and composer frecency in settings-proto/2).
bool application_emoji_preferences_toggle_favorite(ReactionEmojiRef) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Whether the emoji is among the account's favorites, and the preferences' revision (the emoji sheet shows the
// favorite button for it and follows a change).
bool application_emoji_preferences_favorite(ReactionEmojiRef) noexcept;
u32 application_emoji_preferences_revision() noexcept;
#endif
void application_emoji_preferences_track_reaction(ReactionEmojiRef) noexcept;
// Unique custom and Unicode emoji in outgoing content, scanned before the
// composer is cleared and recorded once the send was queued.
ApplicationEmojiUse application_emoji_preferences_scan(Utf8View content) noexcept;
void application_emoji_preferences_track_message(const ApplicationEmojiUse&) noexcept;
// Picker open: refresh a stale snapshot.
void application_emoji_preferences_open() noexcept;
// A feature that ranks by the account's frecency (':' suggestions in the composer) wants the snapshot: fetches it
// when none is current, on the failure backoff, and keeps a rate-limit stop.
void application_emoji_preferences_load() noexcept;
void application_emoji_preferences_synchronize() noexcept;
// The account's synced sticker frecency group (settings-proto/2 field 4) for
// emoji_preferences_visit_frecency; empty when not loaded for this account.
ConstSlice<u8> application_emoji_preferences_sticker_frecency() noexcept;
void application_emoji_preferences_release() noexcept;
}
