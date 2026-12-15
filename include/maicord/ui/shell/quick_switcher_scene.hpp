#pragma once
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {
enum class UiPresence : u8;
struct ChatStateStore;
inline constexpr u32 kUiQuickSwitcherMaximumRows = 100;
#if defined(MAICORD_TOUCH_SHELL)
// The touch New Message page shows a screen of rows under its link card and section titles.
inline constexpr u32 kUiQuickSwitcherVisibleRows = 20;
// The page's back (the close widget), its two link rows (New Group, Add a Friend) besides the others.
inline constexpr u32 kUiQuickSwitcherWidgetCapacity = 7 + kUiQuickSwitcherVisibleRows;
#else
inline constexpr u32 kUiQuickSwitcherVisibleRows = 12;
inline constexpr u32 kUiQuickSwitcherWidgetCapacity = 5 + kUiQuickSwitcherVisibleRows;
#endif
inline constexpr float kUiQuickSwitcherRowHeight = 56.f;
// The order of QuickSwitcherKind (app/shell/quick_switcher_controller.hpp): the app casts its kind to this one.
enum class UiQuickSwitcherKind : u8 { text_channel, private_channel, group_private, guild, user, voice_channel };
enum class UiQuickSwitcherPhase : u8 { empty, ready, no_matches, unavailable };
#if defined(MAICORD_TOUCH_SHELL)
enum class UiQuickSwitcherAction : u8 { none, edit, activate, close, confirm, new_group, add_friend };
#else
enum class UiQuickSwitcherAction : u8 { none, edit, activate, close, confirm };
#endif
struct UiQuickSwitcherRow {
    u64 key, guild_id, channel_id, user_id;
    UiQuickSwitcherKind kind;
    Utf8View label, detail, metadata, avatar_hash;
    bool enabled{true};
    // People and DMs: the peer's status on the avatar, unknown for none;
    // mobile draws the phone status (online on mobile only).
    UiPresence presence;
    bool mobile;
};
// The rows of one revision have distinct keys.
struct UiQuickSwitcherSource {
    void* context;
    u32 count, revision;
    bool (*resolve)(void*, u32, UiQuickSwitcherRow*) noexcept;
    bool (*current)(void*) noexcept;
};
struct UiQuickSwitcherContent {
    UiEditView edit;
    Utf8View heading, hint, status;
    u32 revision;
    UiQuickSwitcherPhase phase;
    // People picker: rows toggle a checkbox for keys in checked, and the
    // footer carries the action button instead of keyboard hints.
    bool picker, can_confirm;
    Utf8View action;
    ConstSlice<u64> checked;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page (Discord's New Message): the whole viewport, its content clear of `insets` (the system bars and
    // the keyboard); a header with back and the heading centred, the "To:" field, then the rows on table cards: with
    // `links` the New Group and Add a Friend card first, the first `suggested` rows under "Suggested", and the rest
    // under the first letter of their label.
    bool page, links;
    u32 suggested;
    UiInsets insets;
#endif
};
struct UiQuickSwitcherTarget {
    UiQuickSwitcherAction action;
    u64 key, guild_id, channel_id, user_id;
    u32 index, source_revision;
    UiQuickSwitcherKind kind;
};
enum class UiQuickSwitcherMove : u8 { next, previous, first, last, page_next, page_previous };
// The row a move lands on from `selected` among `count` accepted rows: the first enabled one in the move's direction
// (a page is `page_rows` rows), ~0u when there is none.
template <class Row>
u32 ui_quick_switcher_move_target(const Row* accepted, u32 count, u32 selected, float page_rows,
                                  UiQuickSwitcherMove move) noexcept {
    const bool reverse = move == UiQuickSwitcherMove::previous || move == UiQuickSwitcherMove::page_previous ||
                         move == UiQuickSwitcherMove::last;
    const u32 step = move == UiQuickSwitcherMove::page_next || move == UiQuickSwitcherMove::page_previous
                         ? maximum(1u, static_cast<u32>(page_rows)) : 1u;
    u32 index = selected;
    if (move == UiQuickSwitcherMove::first || index >= count) index = 0;
    else if (move == UiQuickSwitcherMove::last) index = count - 1;
    else if (reverse) index = step > index ? 0 : index - step;
    else index = minimum(count - 1, index + step);
    for (u32 i = 0; i < count; ++i) {
        if (accepted[index].enabled) return index;
        if (reverse) {
            if (!index) break;
            --index;
        } else {
            if (index + 1 == count) break;
            ++index;
        }
    }
    return ~0u;
}
struct UiQuickSwitcherScene {
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    const UiQuickSwitcherSource* source;
    const UiQuickSwitcherContent* content;
    UiQuickSwitcherRow* accepted;
    UiRect viewport, panel, field, text, body, footer, hint, confirm_rectangle;
    UiWidgetHandle root, edit, close, body_owner, confirm, rows[kUiQuickSwitcherVisibleRows];
    UiRect row_rectangles[kUiQuickSwitcherVisibleRows];
    UiQuickSwitcherRow visible[kUiQuickSwitcherVisibleRows];
    u32 first, count, accepted_count, selected{~0u};
    u32 source_revision, content_revision, revision;
    float scroll_dips;
    bool active;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page (UiQuickSwitcherContent::page): its link rows, the links' card (body coordinates at scroll 0),
    // each accepted row's top in the body's content and the content's height.
    UiWidgetHandle new_group, add_friend;
    UiRect links;
    float row_top[kUiQuickSwitcherMaximumRows];
    float extent;
#endif
};
// Borrowed descriptors/strings remain valid under revision + current fences.
// Native editor handles stay stable while query results are republished.
bool ui_quick_switcher_scene_update(UiQuickSwitcherScene*, const UiQuickSwitcherSource*,
                                    const UiQuickSwitcherContent*, const UiRect& viewport) noexcept;
void ui_quick_switcher_scene_release(UiQuickSwitcherScene*) noexcept;
bool ui_quick_switcher_scene_current(const UiQuickSwitcherScene&) noexcept;
bool ui_quick_switcher_scene_contains(const UiQuickSwitcherScene&, float x, float y) noexcept;
UiQuickSwitcherTarget ui_quick_switcher_scene_target(const UiQuickSwitcherScene&, UiWidgetHandle) noexcept;
UiQuickSwitcherTarget ui_quick_switcher_scene_hit_test(const UiQuickSwitcherScene&, float x, float y) noexcept;
UiQuickSwitcherTarget ui_quick_switcher_scene_selected(const UiQuickSwitcherScene&) noexcept;
bool ui_quick_switcher_scene_select(UiQuickSwitcherScene*, u32 index, bool reveal = true) noexcept;
bool ui_quick_switcher_scene_move(UiQuickSwitcherScene*, UiQuickSwitcherMove) noexcept;
bool ui_quick_switcher_scene_set_hover(UiQuickSwitcherScene*, float x, float y, bool* changed) noexcept;
float ui_quick_switcher_scene_scroll_maximum(const UiQuickSwitcherScene&) noexcept;
bool ui_quick_switcher_scene_scroll(UiQuickSwitcherScene*, float offset) noexcept;
bool ui_quick_switcher_scene_paint(const UiQuickSwitcherScene&, const Theme&, PaintStream*,
                                  const UiEditGeometry* = nullptr, u32 dpi = 96) noexcept;
bool ui_quick_switcher_scene_text_output(const UiQuickSwitcherScene&, const Theme&, UiTextOutput*,
                                        const UiEditGeometry* = nullptr) noexcept;
// Identity image of a visible row: the user's avatar for people and direct
// messages (the DM picker too), the server icon for servers. It covers the
// kind glyph, which stays as the placeholder while loading or without an image.
// hash borrows the row (avatar) or the state store (icon).
struct UiQuickSwitcherMedia {
    MediaAssetKey key;
    Utf8View hash;
    UiRect rectangle, clip;
};
bool ui_quick_switcher_scene_media(const UiQuickSwitcherScene&, u32 slot, const ChatStateStore* state,
                                   UiQuickSwitcherMedia*) noexcept;
// Above the row avatars (drawn after their media): status dots of people and
// direct messages at the avatar's lower right, as the DM list draws them.
UiRect ui_quick_switcher_scene_status_rectangle(const UiQuickSwitcherScene&, u32 slot) noexcept;
bool ui_quick_switcher_scene_presence_paint(const UiQuickSwitcherScene&, const Theme&, PaintStream*) noexcept;
// Modal backdrops dismiss on click but stay an arrow.
inline UiCursor ui_quick_switcher_scene_cursor(const UiQuickSwitcherScene& scene, float x, float y) noexcept {
    if (!ui_rect_contains(scene.panel, x, y)) return UiCursor::arrow;
    const auto action = ui_quick_switcher_scene_hit_test(scene, x, y).action;
    return ui_action_cursor(action != UiQuickSwitcherAction::none, action == UiQuickSwitcherAction::edit);
}
} // namespace maicord
