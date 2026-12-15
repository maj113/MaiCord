#include "maicord/platform/nodeinfo/map.hpp"

namespace maicord::nodeinfo {
namespace {

constexpr u32 role_set(UiAccessRole role) noexcept { return ui_access_role_bit(role); }

// Roles a tap acts on even without an action of the snapshot's.
constexpr u32 kClickRoles = role_set(UiAccessRole::button) | role_set(UiAccessRole::toggle_button) |
                            role_set(UiAccessRole::check_box) | role_set(UiAccessRole::radio_button) |
                            role_set(UiAccessRole::combo_box) | role_set(UiAccessRole::link) |
                            role_set(UiAccessRole::tab) | role_set(UiAccessRole::menu_item) |
                            role_set(UiAccessRole::edit);
constexpr u32 kCheckRoles = role_set(UiAccessRole::check_box) | role_set(UiAccessRole::toggle_button) |
                            role_set(UiAccessRole::radio_button);

const char* class_for(UiAccessRole role) noexcept {
    switch (role) {
    case UiAccessRole::button:
    case UiAccessRole::tab: return "android.widget.Button";
    case UiAccessRole::toggle_button: return "android.widget.Switch";
    case UiAccessRole::check_box: return "android.widget.CheckBox";
    case UiAccessRole::radio_button: return "android.widget.RadioButton";
    case UiAccessRole::combo_box: return "android.widget.Spinner";
    case UiAccessRole::list:
    case UiAccessRole::tree:
    case UiAccessRole::menu: return "android.widget.ListView";
    case UiAccessRole::tab_list: return "android.widget.TabWidget";
    case UiAccessRole::list_item:
    case UiAccessRole::menu_item: return "android.view.View";
    case UiAccessRole::text:
    case UiAccessRole::header:
    case UiAccessRole::link:
    case UiAccessRole::status: return "android.widget.TextView";
    case UiAccessRole::edit: return "android.widget.EditText";
    case UiAccessRole::slider: return "android.widget.SeekBar";
    case UiAccessRole::image: return "android.widget.ImageView";
    default: return "android.view.ViewGroup";
    }
}

// The window's part of a node's visible rectangle.
UiRect on_window(const UiAccessTree& tree, const UiAccessNode& node) noexcept {
    const UiRect& window = tree.nodes[0].rectangle;
    const UiRect& v = node.visible;
    return {maximum(v.left, window.left), maximum(v.top, window.top), minimum(v.right, window.right),
            minimum(v.bottom, window.bottom)};
}

bool on_screen(const UiAccessTree& tree, const UiAccessNode& node) noexcept {
    const UiRect r = on_window(tree, node);
    return !(node.state & ui_access_offscreen) && r.left < r.right && r.top < r.bottom;
}

// The top-level node (a child of the window) a node lies in.
u32 branch_of(const UiAccessTree& tree, u32 node) noexcept {
    while (node && tree.nodes[node].parent != 0) node = tree.nodes[node].parent;
    return node;
}

// A node a screen reader puts its focus on: it acts, takes the input focus, has a name or is an edit.
bool focus_stop(const UiAccessNode& node) noexcept {
    return node.actions || (node.state & ui_access_focusable) || node.name_bytes || node.role == UiAccessRole::edit;
}

i32 floor_int(float value) noexcept {
    const i32 whole = static_cast<i32>(value);
    return static_cast<float>(whole) > value ? whole - 1 : whole;
}

i32 ceil_int(float value) noexcept {
    const i32 whole = static_cast<i32>(value);
    return static_cast<float>(whole) < value ? whole + 1 : whole;
}

u32 bucket_of(i32 id, u32 mask) noexcept { return (static_cast<u32>(id) * 0x9E37'79B1u) & mask; }

// The node an id was given to, 0 for none.
u32 find(const IdMap& map, i32 id) noexcept {
    const u32 mask = static_cast<u32>(map.table.count) - 1;
    for (u32 bucket = bucket_of(id, mask), probe = 0; probe <= mask; ++probe, bucket = (bucket + 1) & mask) {
        const u32 entry = map.table[bucket];
        if (!entry) return 0;
        if (map.ids[entry - 1] == id) return entry - 1;
    }
    return 0;
}

u32 utf8_length(u8 lead) noexcept { return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4; }

} // namespace

NodeView view_for(const UiAccessNode& node, bool context_menu) noexcept {
    const UiAccessRole role = node.role;
    const u16 state = node.state, actions = node.actions;
    const bool enabled = !(state & ui_access_disabled), edit = role == UiAccessRole::edit;
    NodeView view{class_for(role), 0, 0, NameAs::description, nullptr};
    if (role == UiAccessRole::toggle_button) view.state = (state & ui_access_checked) ? "On" : "Off";
    if (role == UiAccessRole::text || role == UiAccessRole::header || role == UiAccessRole::link ||
        role == UiAccessRole::status)
        view.name_as = NameAs::text;
    else if (edit) view.name_as = NameAs::hint;
    u32 flags = enabled ? flag_enabled : 0u;
    u32 acts = 0;
    if (role == UiAccessRole::header) flags |= flag_heading;
    if (role == UiAccessRole::status || (state & ui_access_live)) flags |= flag_live;
    if (role == UiAccessRole::dialog) flags |= flag_pane;
    if (edit && !(state & ui_access_read_only)) flags |= flag_editable;
    if (state & ui_access_password) flags |= flag_password;
    if (state & ui_access_multiline) flags |= flag_multi_line;
    if ((state & ui_access_toggleable) || (kCheckRoles & role_set(role))) flags |= flag_checkable;
    if (state & ui_access_checked) flags |= flag_checked;
    if (state & ui_access_selected) flags |= flag_selected;
    const bool focusable = (state & ui_access_focusable) || edit;
    if (focusable) flags |= flag_focusable;
    if (state & ui_access_focused) flags |= flag_focused;
    if (enabled && ((actions & (ui_access_action_invoke | ui_access_action_toggle | ui_access_action_select |
                                ui_access_action_expand)) ||
                    (kClickRoles & role_set(role)))) {
        flags |= flag_clickable;
        acts |= action_click;
    }
    if (enabled && context_menu) {
        flags |= flag_long_clickable;
        acts |= action_long_click;
    }
    if (enabled && focusable && !(state & ui_access_focused)) acts |= action_focus;
    if (enabled && (state & ui_access_collapsed)) acts |= action_expand;
    if (enabled && (state & ui_access_expanded)) acts |= action_collapse;
    if (enabled && (flags & flag_editable) && (actions & ui_access_action_value)) acts |= action_set_text;
    if (enabled && edit && (actions & ui_access_action_text)) acts |= action_set_selection;
    if ((actions & ui_access_action_scroll) && node.scroll.vertical_percent >= 0) {
        flags |= flag_scrollable;
        if (enabled && node.scroll.vertical_percent < 99.5f) acts |= action_scroll_forward;
        if (enabled && node.scroll.vertical_percent > 0.5f) acts |= action_scroll_backward;
    }
    if (actions & ui_access_action_range) {
        flags |= flag_range;
        if (enabled && node.range.value < node.range.maximum) acts |= action_scroll_forward;
        if (enabled && node.range.value > node.range.minimum) acts |= action_scroll_backward;
    }
    view.flags = flags;
    view.actions = acts;
    return view;
}

u32 named_actions(const UiAccessNode& node, NamedAction (&out)[kNamedActionMaximum]) noexcept {
    if (!(node.actions & ui_access_action_message)) return 0;
    out[0] = {kActionReply, "Reply", UiAccessAction::reply};
    out[1] = {kActionReply + 1, "View Profile", UiAccessAction::view_profile};
    out[2] = {kActionReply + 2, "Add Reaction", UiAccessAction::add_reaction};
    return 3;
}

u32 front_branch(const UiAccessTree& tree, u32 modal_surfaces) noexcept {
    u32 front = 1;
    for (u32 node = 1; node < tree.count; ++node) {
        const UiAccessNode& n = tree.nodes[node];
        const bool modal_surface = n.parent == 0 && n.surface < 32 && (modal_surfaces & (1u << n.surface));
        if (modal_surface || (n.state & ui_access_modal)) front = maximum(front, branch_of(tree, node));
    }
    return front;
}

bool shown(const UiAccessTree& tree, u32 node, u32 front) noexcept {
    return node && node < tree.count && branch_of(tree, node) >= front && on_screen(tree, tree.nodes[node]);
}

u32 shown_parent(const UiAccessTree& tree, u32 node, u32 front) noexcept {
    u32 parent = node < tree.count ? tree.nodes[node].parent : 0;
    while (parent && parent != kUiAccessNone && !shown(tree, parent, front))
        parent = tree.nodes[parent].parent;
    return parent == kUiAccessNone ? 0 : parent;
}

u32 shown_children(const UiAccessTree& tree, u32 node, u32 front, u32* out, u32 capacity) noexcept {
    if (node >= tree.count) return 0;
    u32 count = 0;
    for (u32 child = tree.nodes[node].first_child; child != kUiAccessNone; child = tree.nodes[child].next_sibling) {
        if (shown(tree, child, front)) {
            if (count < capacity) out[count] = child;
            ++count;
        } else if (tree.nodes[child].first_child != kUiAccessNone) {
            const u32 written = count < capacity ? count : capacity;
            count += shown_children(tree, child, front, out + written, capacity - written);
        }
    }
    return count;
}

u32 explore_target(const UiAccessTree& tree, float x, float y, u32 front) noexcept {
    if (!tree.count || !ui_rect_contains(tree.nodes[0].rectangle, x, y)) return 0;
    u32 current = 0;
    for (u32 depth = 0; depth < 256; ++depth) {
        u32 found = kUiAccessNone;
        for (u32 child = tree.nodes[current].last_child; child != kUiAccessNone;
             child = tree.nodes[child].previous_sibling) {
            const UiAccessNode& node = tree.nodes[child];
            if ((current != 0 || child >= front) && !(node.state & ui_access_offscreen) &&
                ui_rect_contains(node.visible, x, y)) {
                found = child;
                break;
            }
        }
        if (found == kUiAccessNone) break;
        current = found;
    }
    while (current && !(shown(tree, current, front) && focus_stop(tree.nodes[current])))
        current = tree.nodes[current].parent;
    return current;
}

i32 id_for_key(u64 key) noexcept {
    const u32 folded = (static_cast<u32>(key) ^ static_cast<u32>(key >> 32)) & 0x7FFF'FFFFu;
    return folded ? static_cast<i32>(folded) : 1;
}

bool id_map_build(IdMap* map, const UiAccessTree& tree) noexcept {
    const usize slots = map->table.count;
    if (map->ids.count < tree.count || slots < static_cast<usize>(tree.count) * 2 || (slots & (slots - 1)))
        return false;
    for (usize i = 0; i < slots; ++i) map->table[i] = 0;
    const u32 mask = static_cast<u32>(slots) - 1;
    if (tree.count) map->ids[0] = -1;
    for (u32 node = 1; node < tree.count; ++node) {
        i32 id = id_for_key(tree.nodes[node].key);
        // A taken id passes to the next one, in tree order, so that the same tree gives the same ids.
        while (find(*map, id)) id = id == 0x7FFF'FFFF ? 1 : id + 1;
        map->ids[node] = id;
        u32 bucket = bucket_of(id, mask);
        while (map->table[bucket]) bucket = (bucket + 1) & mask;
        map->table[bucket] = node + 1;
    }
    return true;
}

u32 id_map_node(const IdMap& map, const UiAccessTree& tree, i32 id) noexcept {
    if (id <= 0 || !map.table.count) return 0;
    const u32 node = find(map, id);
    return node < tree.count ? node : 0;
}

PixelRect screen_bounds(const UiAccessTree& tree, u32 node, float scale, i32 origin_x, i32 origin_y) noexcept {
    if (node >= tree.count) return {};
    const UiRect r = on_window(tree, tree.nodes[node]);
    if (!(r.left < r.right && r.top < r.bottom)) return {};
    return {floor_int(r.left * scale) + origin_x, floor_int(r.top * scale) + origin_y,
            ceil_int(r.right * scale) + origin_x, ceil_int(r.bottom * scale) + origin_y};
}

u32 utf16_offset(Utf8View text, u32 byte_offset) noexcept {
    u32 units = 0;
    for (u32 at = 0; at < byte_offset && at < text.bytes;) {
        const u32 length = utf8_length(static_cast<u8>(text.data[at]));
        units += length == 4 ? 2 : 1;
        at += length;
    }
    return units;
}

u32 utf8_offset(Utf8View text, u32 units) noexcept {
    u32 at = 0;
    for (u32 counted = 0; at < text.bytes;) {
        const u32 length = utf8_length(static_cast<u8>(text.data[at]));
        const u32 width = length == 4 ? 2 : 1;
        if (counted + width > units) break;
        counted += width;
        at += length;
    }
    return minimum(at, text.bytes);
}

TextChange text_change(Utf8View before, Utf8View now) noexcept {
    const auto inside = [](Utf8View text, u32 at) noexcept {
        return at < text.bytes && (static_cast<u8>(text.data[at]) & 0xC0u) == 0x80u;
    };
    u32 head = 0;
    while (head < now.bytes && head < before.bytes && now.data[head] == before.data[head]) ++head;
    while (head && (inside(now, head) || inside(before, head))) --head;
    u32 tail = 0;
    while (tail < now.bytes - head && tail < before.bytes - head &&
           now.data[now.bytes - 1 - tail] == before.data[before.bytes - 1 - tail])
        ++tail;
    while (tail && (inside(now, now.bytes - tail) || inside(before, before.bytes - tail))) --tail;
    const u32 went = before.bytes - head - tail, came = now.bytes - head - tail;
    return {utf16_offset(now, head), utf16_offset({before.data + head, went}, went),
            utf16_offset({now.data + head, came}, came)};
}

} // namespace maicord::nodeinfo
