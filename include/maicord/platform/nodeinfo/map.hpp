#pragma once

#include "maicord/core/base.hpp"
#include "maicord/ui/accessibility/accessibility.hpp"

// How an accessibility snapshot (ui/accessibility/accessibility.hpp) shows itself to Android's accessibility services
// (TalkBack, Switch Access, Voice Access): as virtual AccessibilityNodeInfo objects under the host view's
// AccessibilityNodeProvider. Which nodes are shown and in what tree, their virtual view ids, their class, flags and
// actions, their bounds on the screen and the text offsets. Pure functions; src/app/android/accessibility.cpp makes the
// Java objects from them.
//
// The numbers are the framework's: AccessibilityNodeInfo.ACTION_* (an AccessibilityAction's id equals its bit) and the
// android.R.id values of the actions that have no bit.

namespace maicord::nodeinfo {

enum Action : u32 {
    action_focus = 0x1,
    action_click = 0x10,
    action_long_click = 0x20,
    action_accessibility_focus = 0x40,
    action_clear_accessibility_focus = 0x80,
    action_scroll_forward = 0x1000,
    action_scroll_backward = 0x2000,
    action_set_selection = 0x20000,
    action_expand = 0x40000,
    action_collapse = 0x80000,
    action_set_text = 0x200000,
};
// android.R.id.accessibilityActionSetProgress: a slider's value (its argument ACTION_ARGUMENT_PROGRESS_VALUE).
inline constexpr i32 kActionSetProgress = 0x0102003D;

enum Flag : u32 {
    flag_enabled = 1u << 0,
    flag_clickable = 1u << 1,
    flag_long_clickable = 1u << 2,
    flag_focusable = 1u << 3,
    flag_focused = 1u << 4,
    flag_checkable = 1u << 5,
    flag_checked = 1u << 6,
    flag_selected = 1u << 7,
    flag_scrollable = 1u << 8,
    flag_editable = 1u << 9,
    flag_password = 1u << 10,
    flag_multi_line = 1u << 11,
    flag_heading = 1u << 12,
    // A live region (ACCESSIBILITY_LIVE_REGION_POLITE): a change of its text is read out.
    flag_live = 1u << 13,
    // A dialog: its name is the pane title, which is read when it appears.
    flag_pane = 1u << 14,
    // A slider: RangeInfo and the set-progress action.
    flag_range = 1u << 15,
};

// Where a node's name goes: the content description, the text (a text view: TalkBack reads it and can move through it),
// or the hint of an edit, whose text is its value.
enum class NameAs : u8 { description, text, hint };

struct NodeView {
    const char* class_name;
    u32 flags;
    u32 actions;  // Action bits
    NameAs name_as;
    // The state a switch says, as Android's Switch does ("On", "Off"; its state description); null for any other node.
    const char* state;
};

// The class, flags and actions of a shown node. `context_menu`: a long press opens a sheet for it (a channel, a
// message, a member), which the host knows from the node's surface.
NodeView view_for(const UiAccessNode& node, bool context_menu) noexcept;

// The actions a node offers by name (an AccessibilityAction with a label: TalkBack's Actions menu): a message's Reply,
// View Profile and Add Reaction (ui_access_action_message), as Discord's app offers them. Their ids are the app's own,
// from kActionReply up (above the framework's bits and android.R.id values); at most kNamedActionMaximum written, the
// number of them returned.
struct NamedAction {
    i32 id;
    const char* label;
    UiAccessAction action;
};
inline constexpr i32 kActionReply = 0x7F00'0001;
inline constexpr u32 kNamedActionMaximum = 3;
u32 named_actions(const UiAccessNode& node, NamedAction (&out)[kNamedActionMaximum]) noexcept;

// What is shown. The window node is the host view itself and never a virtual node. A node is shown when it is on the
// screen (not offscreen, with a visible area) and belongs to the front: while a modal surface shows (a sheet, a dialog,
// the media viewer: a top-level node whose surface bit is in `modal_surfaces`, or a node marked modal), the top-level
// branches before the last such branch are covered by it and hidden.
//
// `front` is the first top-level branch shown (the root's first child when nothing is modal).
u32 front_branch(const UiAccessTree& tree, u32 modal_surfaces) noexcept;
bool shown(const UiAccessTree& tree, u32 node, u32 front) noexcept;
// The shown node above a shown node, 0 (the host) at the top. Hidden nodes in between are skipped.
u32 shown_parent(const UiAccessTree& tree, u32 node, u32 front) noexcept;
// The shown children of a node (0: the host's) in reading order, a hidden child's shown descendants in its place;
// at most `capacity` of them written, the number of them returned.
u32 shown_children(const UiAccessTree& tree, u32 node, u32 front, u32* out, u32 capacity) noexcept;
// The node a touch-exploring finger at a DIP point lands on: the deepest shown node under it that a screen reader can
// put its focus on (it acts, has a name or is an edit), else 0.
u32 explore_target(const UiAccessTree& tree, float x, float y, u32 front) noexcept;

// Virtual view ids. A node's id follows from its key, so that it stays the same across snapshots while the node stays
// (the screen reader keeps its focus by id); two keys of one snapshot that meet take the next free id. Ids are
// positive (the host view is -1).
struct IdMap {
    Slice<i32> ids;     // by node; tree.count of them are written
    Slice<u32> table;   // power-of-two count, at least twice the nodes: node + 1, or 0 for free
};
i32 id_for_key(u64 key) noexcept;
// False when the slices are too small for the tree.
bool id_map_build(IdMap* map, const UiAccessTree& tree) noexcept;
// The node of an id, or 0 (no node: the host's id, a node of an earlier snapshot that is gone).
u32 id_map_node(const IdMap& map, const UiAccessTree& tree, i32 id) noexcept;

// A node's visible rectangle on the screen in pixels, within the window's (the root node's): DIPs times `scale` from the
// window's origin on the screen, the fractions rounded outward.
struct PixelRect {
    i32 left, top, right, bottom;
};
PixelRect screen_bounds(const UiAccessTree& tree, u32 node, float scale, i32 origin_x, i32 origin_y) noexcept;

// Text offsets: the snapshot's are UTF-8 bytes, Android's UTF-16 units.
u32 utf16_offset(Utf8View text, u32 byte_offset) noexcept;
u32 utf8_offset(Utf8View text, u32 units) noexcept;

// An edit's text change as TYPE_VIEW_TEXT_CHANGED tells it: where it starts and how many UTF-16 units went and came.
// The text both share at the start and at the end stays; neither part cuts a character.
struct TextChange {
    u32 from, removed, added;
};
TextChange text_change(Utf8View before, Utf8View now) noexcept;

} // namespace maicord::nodeinfo
