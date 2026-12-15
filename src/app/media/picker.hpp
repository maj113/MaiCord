#pragma once

#include "maicord/model/chat/message_composer.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord {
struct RestClientResponse;

enum class UiMediaPickerKind : u8;
struct UiRect;

struct AccountMediaCatalogPreviewRequest;
struct MediaAssetKey;

struct GatewayClientEvent;
struct UiScrollBinding;
struct UiGestureEvent;
}

namespace maicord::app_detail {

bool application_media_picker_open(UiMediaPickerKind kind) noexcept;
#if defined(__ANDROID__)
// The composer add button's media sheet (src/app/android/media_sheet.cpp) as the gallery variant; it closes any other
// picker, and the button closes it again.
bool application_media_picker_open_gallery() noexcept;
#endif
// The composer's Stickers tab scrolled to a pack once it has loaded (the
// sticker popout's View More Stickers).
bool application_media_picker_open_sticker_pack(u64 pack_id) noexcept;
// The composer's inline /gif strip or /sticker list for query, above anchor
// (the commands popup, else the composer); it lasts while the command's option
// bar shows. Results: a 300 ms debounced GET
// /gifs/search (animated WebP, 20 results; a query answered this session
// shows again without a request), or the eight best sendable stickers. An
// empty query hides them; the open expression picker suppresses them.
// autocomplete: the sticker list of the composer's ':' emoji query instead, which lasts while that query does
// (application_composer_emoji_query_active); sending a sticker from it clears the query.
bool application_media_picker_inline(UiMediaPickerKind kind, Utf8View query, UiRect anchor,
                                     bool autocomplete = false) noexcept;
void application_media_picker_inline_close() noexcept;
// While inline results show: Up/Down step the selection (wrapping) and Tab
// inserts a GIF's link (sends a sticker). Enter sends the keyboard-selected
// result, else the one under the pointer, else the first sendable one; while
// the results load it waits and sends the same way once they show (the query
// changing or the results closing cancels the wait), and a wait that ends
// without a result is the command's refusal (application_commands_results_refused).
// *handled is false when the key keeps its composer meaning.
bool application_media_picker_inline_key(u32 key, bool* handled) noexcept;
// Why the inline results have nothing to send: none matched, or the search failed.
Utf8View application_media_picker_inline_message() noexcept;
// The joined server whose session sticker list holds the sticker; zero when none.
u64 application_media_picker_sticker_server(u64 sticker_id) noexcept;
// The official client's reaction popout: the Emoji tab without the GIF/Sticker/Emoji
// selector, beside the anchor, adding the chosen emoji as a reaction to the
// message (Shift keeps it open). Opening on the open message toggles it shut.
bool application_media_picker_open_reaction(u64 message_id, UiRect anchor) noexcept;
// The profile popout's message field emoji button: the Emoji tab alone beside the anchor (as the reaction popout),
// putting the chosen emoji into the field (application_profile_insert_message_text) and closing; owner is the
// profile's user. Opening it again toggles it shut.
bool application_media_picker_open_field(UiRect anchor, u64 owner) noexcept;
#if defined(__ANDROID__)
// The message sheet nudge's Edit: the Emoji tab as the field popout, saving the chosen emoji as the double tap's
// reaction (application_user_settings_set_double_tap_emoji) and closing, as Discord's "Choose double tap emoji".
bool application_media_picker_open_double_tap(UiRect anchor) noexcept;
#endif
// Closes the field popout (its profile popout closed); other pickers stay.
void application_media_picker_close_field() noexcept;
// Reaction admission/status changed; refreshes an open reaction popout.
void application_media_picker_reaction_changed() noexcept;
void application_media_picker_close() noexcept;
// Also drops the session's server sticker lists.
void application_media_picker_release() noexcept;
// Keeps each server's sticker list (READY guilds, GUILD_CREATE,
// GUILD_STICKERS_UPDATE) for the Stickers tab; READY starts over.
void application_media_picker_gateway(const GatewayClientEvent&, Utf8View body) noexcept;
bool application_media_picker_active() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The picker's list a finger holds at a DIP point (its grid or its category rail), for the touch shell's finger
// scroll; none off them or without a picker.
UiScrollBinding application_media_picker_scroll_list(float x, float y) noexcept;
// A fling of the picker's grid started that will land `landing` DIPs down its content (the touch shell knows it from
// the fling's distance): the rows it lands on load first, their emoji decoded and their custom emoji fetched ahead.
void application_media_picker_fling(double landing) noexcept;
#endif
#if defined(__ANDROID__)
// The composer's picker shows as the expression keyboard, in the soft keyboard's place (a phone): the composer keeps
// its text input while the picker's search field has none.
bool application_media_picker_docked() noexcept;
// The expression keyboard's host (android/picker_keyboard.cpp): the panel along the window's bottom at the soft
// keyboard's last height (the reaction picker at its full height), dragged up to the window less the top inset and
// 56 DIP, closed below its rest; the composer rides on it as on the soft keyboard (keyboard_inset gives the bottom
// inset to lay the pages out with, from the system's). place: the panel's rectangle and the navigation bar under it,
// for the picker's layout. return: back to the soft keyboard (the chat bar's keyboard button, a tap on the composer's
// field): the panel goes at once and the composer keeps its place while the keyboard rises. dismiss: a GIF or sticker
// sent, the panel and the soft keyboard go, as Discord's do; a tap on the composer's field brings the keyboard back.
void application_media_picker_keyboard_place(UiRect* panel, float* bar_inset) noexcept;
void application_media_picker_keyboard_return() noexcept;
void application_media_picker_keyboard_dismiss() noexcept;
bool application_media_picker_keyboard_gesture(UiGestureEvent* event, u64 now_us) noexcept;
bool application_media_picker_keyboard_frame(u64 present_us) noexcept;
bool application_media_picker_keyboard_back(u64 now_us) noexcept;
bool application_media_picker_keyboard_shown() noexcept;
// The panel covers the point (DIPs): the messages under it take no gesture there.
bool application_media_picker_keyboard_covers(float x, float y) noexcept;
float application_media_picker_keyboard_inset(float bottom) noexcept;
#endif
bool application_media_picker_synchronize() noexcept;
void application_media_picker_favorites_changed() noexcept;
// Re-projects open emoji sections after a favorites/frecency snapshot.
void application_media_picker_emoji_preferences_changed() noexcept;
bool application_media_picker_window_event(const WindowEvent& event) noexcept;
bool application_media_picker_input(UiInputKind kind, u32 key, bool repeated) noexcept;
void application_media_picker_tick(u64 now_ms) noexcept;
// Moves a dragged thumb to the latest pointer row; called once per frame that
// is about to present, so a 1 kHz mouse cannot re-project the pane faster.
void application_media_picker_drag_tick() noexcept;
u64 application_media_picker_next_wake() noexcept;
u64 application_media_picker_caret_wake() noexcept;

// The account's ordinary primary REST worker handles submission and completion.
// Closing cancels queued requests but keeps the in-flight request until it completes.
bool application_media_picker_pending(u64 now_ms) noexcept;
bool application_media_picker_submit(u64 request_id, u64 now_ms) noexcept;
bool application_media_picker_response(const RestClientResponse&, Utf8View body) noexcept;

MessageComposer* application_media_picker_edit_model() noexcept;
TextInputTarget application_media_picker_edit_target() noexcept;
UiRect application_media_picker_edit_bounds() noexcept;
bool application_media_picker_edit_focused() noexcept;
bool application_media_picker_edit_changed(bool content = true) noexcept;
void application_media_picker_edit_cancel_native_group(const TextInputTarget&) noexcept;

// Resolve only against the currently shown picker and its visible cells.
// Catalog keys never stand in for attachment IDs or provider URL hashes.
bool application_media_picker_preview_owner_current(MediaAssetKey key, u64 scope, u32 generation) noexcept;
bool application_media_picker_preview_current(const MediaAssetKey& key, u64 scope, u32 generation) noexcept;
bool application_media_picker_preview_request(u32 visible_cell,
                                              AccountMediaCatalogPreviewRequest* output) noexcept;
bool application_media_picker_preview_visible(MediaAssetKey key) noexcept;
bool application_media_picker_preview_rejected(MediaAssetKey key,u64 scope,u32 generation) noexcept;

}
