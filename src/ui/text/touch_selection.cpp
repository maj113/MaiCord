#include "maicord/ui/text/touch_selection.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/ui/widgets/icon.hpp"

namespace maicord {
namespace {

constexpr float kRadius = kUiTouchHandleSize * .5f;
// The caret handle's stem between the caret and its disc.
constexpr float kStem = 4, kStemWidth = 3;
constexpr UiTouchTextAction kEdits[] = {UiTouchTextAction::cut, UiTouchTextAction::copy, UiTouchTextAction::paste,
                                        UiTouchTextAction::select_all};
constexpr UiTouchTextAction kStyles[kUiTouchToolbarButtons] = {
    UiTouchTextAction::bold,          UiTouchTextAction::italic,  UiTouchTextAction::underline,
    UiTouchTextAction::strikethrough, UiTouchTextAction::spoiler, UiTouchTextAction::code};
// By UiTouchTextAction, from cut; the spoiler is Discord's crossed eye.
constexpr UiIcon kIcons[] = {UiIcon::cut,           UiIcon::copy,    UiIcon::paste,  UiIcon::select_all,
                             UiIcon::format,        UiIcon::bold,    UiIcon::italic, UiIcon::underline,
                             UiIcon::strikethrough, UiIcon::eye_off, UiIcon::code};
static_assert(sizeof(kIcons) == static_cast<u32>(UiTouchTextAction::code));
// Each style's marker and count, from bold.
constexpr char kMarkers[] = "**_~|`";
constexpr u8 kCounts[] = {2, 1, 2, 2, 2, 1};

// A caret rectangle shows a handle when its line is in the field (a field that scrolled it away hides it).
bool shown(const UiRect& line, const UiRect& field) noexcept {
    return ui_rect_has_area(field) && line.left >= field.left - 1 && line.left <= field.right + 1 &&
           (line.top + line.bottom) * .5f >= field.top && (line.top + line.bottom) * .5f <= field.bottom;
}

PaintQuad quad(float left, float top, float right, float bottom, Color fill, float radius) noexcept {
    return PaintQuad{left, top, right, bottom, fill, {}, radius, 0, 0, 0};
}

// The length of the run of `marker` from `at` stepping by `step`, while `at` stays inside [bound, end).
u32 run(Utf8View text, i64 at, i64 step, i64 bound, i64 end, char marker) noexcept {
    u32 count = 0;
    for (; at >= bound && at < end && text.data[at] == marker; at += step) ++count;
    return count;
}

} // namespace

TextEditCommand ui_touch_text_command(UiTouchTextAction action) noexcept {
    switch (action) {
    case UiTouchTextAction::cut: return TextEditCommand::cut;
    case UiTouchTextAction::copy: return TextEditCommand::copy;
    case UiTouchTextAction::paste: return TextEditCommand::paste;
    case UiTouchTextAction::select_all: return TextEditCommand::select_all;
    default: return TextEditCommand::none;
    }
}

UiTouchSelectionLayout ui_touch_selection_layout(const UiTouchSelectionInput& input) noexcept {
    UiTouchSelectionLayout layout{};
    const bool selection = input.edit.selection;
    const auto add = [&](UiTouchHandle kind, const UiRect& line, float left, float right, float height) noexcept {
        layout.lines[layout.handle_count] = line;
        layout.kinds[layout.handle_count] = kind;
        layout.handles[layout.handle_count++] = {left, line.bottom, right, line.bottom + height};
    };
    if (!selection && input.caret_handle && shown(input.start, input.field))
        add(UiTouchHandle::caret, input.start, input.start.left - kRadius, input.start.left + kRadius,
            kStem + kUiTouchHandleSize);
    if (selection && shown(input.start, input.field))
        add(UiTouchHandle::start, input.start, input.start.left - kUiTouchHandleSize, input.start.left,
            kUiTouchHandleSize);
    if (selection && shown(input.end, input.field))
        add(UiTouchHandle::end, input.end, input.end.left, input.end.left + kUiTouchHandleSize, kUiTouchHandleSize);
    if (!input.toolbar) return layout;
    if (input.format && input.styles) {
        for (const UiTouchTextAction style : kStyles) layout.actions[layout.button_count++] = style;
    } else {
        for (const UiTouchTextAction edit : kEdits)
            if (text_edit_command_enabled(ui_touch_text_command(edit), input.edit))
                layout.actions[layout.button_count++] = edit;
        if (input.format) layout.actions[layout.button_count++] = UiTouchTextAction::format;
    }
    if (!layout.button_count) return layout;
    // Centred over the selection (or the caret), above its first line; below its handles when that is off the top.
    const float width = static_cast<float>(layout.button_count) * kUiTouchToolbarButton + 2 * kUiTouchToolbarPadding;
    const float height = kUiTouchToolbarButton;
    const float centre = selection && input.start.top == input.end.top ? (input.start.left + input.end.left) * .5f
                         : selection ? (input.field.left + input.field.right) * .5f
                                     : input.start.left;
    float top = minimum(input.start.top, input.end.top) - kUiTouchToolbarGap - height;
    if (top < input.viewport.top + kUiTouchToolbarGap)
        top = maximum(input.start.bottom, input.end.bottom) + kStem + kUiTouchHandleSize + kUiTouchToolbarGap;
    const float left = clamp_value(centre - width * .5f, input.viewport.left + kUiTouchToolbarGap,
                             input.viewport.right - kUiTouchToolbarGap - width);
    layout.toolbar = {left, top, left + width, top + height};
    for (u32 index = 0; index < layout.button_count; ++index) {
        const float x = left + kUiTouchToolbarPadding + static_cast<float>(index) * kUiTouchToolbarButton;
        layout.buttons[index] = {x, top, x + kUiTouchToolbarButton, top + height};
    }
    return layout;
}

UiTouchHandle ui_touch_selection_hit_handle(const UiTouchSelectionLayout& layout, float x, float y) noexcept {
    UiTouchHandle hit = UiTouchHandle::none;
    float nearest = kUiTouchHandleHit * kUiTouchHandleHit;
    for (u32 index = 0; index < layout.handle_count; ++index) {
        const UiRect& handle = layout.handles[index];
        const float dx = x - (handle.left + handle.right) * .5f, dy = y - (handle.top + handle.bottom) * .5f;
        const float reach = kUiTouchHandleHit * .5f;
        if (dx < -reach || dx > reach || dy < -reach || dy > reach || dx * dx + dy * dy >= nearest)
            continue;
        nearest = dx * dx + dy * dy;
        hit = layout.kinds[index];
    }
    return hit;
}

UiTouchTextAction ui_touch_selection_hit_action(const UiTouchSelectionLayout& layout, float x, float y) noexcept {
    for (u32 index = 0; index < layout.button_count; ++index)
        if (ui_rect_contains(layout.buttons[index], x, y)) return layout.actions[index];
    return UiTouchTextAction::none;
}

UiPoint ui_touch_selection_handle_point(const UiTouchSelectionLayout& layout, UiTouchHandle handle) noexcept {
    for (u32 index = 0; index < layout.handle_count; ++index)
        if (layout.kinds[index] == handle)
            return {layout.lines[index].left, (layout.lines[index].top + layout.lines[index].bottom) * .5f};
    return {};
}

u32 ui_touch_selection_paint(const UiTouchSelectionLayout& layout, Color handle, Color fill, Color ink,
                             PaintQuad* quads) noexcept {
    u32 count = 0;
    for (u32 index = 0; index < layout.handle_count; ++index) {
        const UiRect& r = layout.handles[index];
        // A teardrop is a disc and the square quarter that points at the text; the caret's is a disc on a stem.
        switch (layout.kinds[index]) {
        case UiTouchHandle::caret: {
            const float x = (r.left + r.right) * .5f, half = kStemWidth * .5f;
            quads[count++] = quad(x - half, r.top, x + half, r.top + kStem + kRadius, handle, 0);
            quads[count++] = quad(r.left, r.top + kStem, r.right, r.bottom, handle, kRadius);
            break;
        }
        case UiTouchHandle::start:
            quads[count++] = quad(r.left, r.top, r.right, r.bottom, handle, kRadius);
            quads[count++] = quad(r.left + kRadius, r.top, r.right, r.top + kRadius, handle, 0);
            break;
        default:
            quads[count++] = quad(r.left, r.top, r.right, r.bottom, handle, kRadius);
            quads[count++] = quad(r.left, r.top, r.left + kRadius, r.top + kRadius, handle, 0);
            break;
        }
    }
    if (!layout.button_count) return count;
    const UiRect& bar = layout.toolbar;
    PaintQuad pill = quad(bar.left, bar.top, bar.right, bar.bottom, fill, (bar.bottom - bar.top) * .5f);
    pill.border = ui_theme_color_alpha(ink, .12f);
    pill.border_width = 1;
    quads[count++] = pill;
    for (u32 index = 0; index < layout.button_count; ++index) {
        const UiRect& button = layout.buttons[index];
        const float x = (button.left + button.right) * .5f, y = (button.top + button.bottom) * .5f;
        const UiIcon icon = kIcons[static_cast<u32>(layout.actions[index]) - 1];
        const Color icon_id{static_cast<float>(icon), 0, 0, 0};
        quads[count++] = PaintQuad{x - 12, y - 12, x + 12, y + 12, ink, icon_id, 0, kPaintIconMode, -1, -1};
    }
    return count;
}

UiTouchStyleEdit ui_touch_text_style(Utf8View text, u32 low, u32 high, UiTouchTextAction style) noexcept {
    const u32 index = static_cast<u32>(style) - static_cast<u32>(UiTouchTextAction::bold);
    if (index >= sizeof(kCounts) || low > high || high > text.bytes) return {};
    const char marker = kMarkers[index];
    const u32 count = kCounts[index], length = text.bytes;
    // The runs: just outside the selection on each side, and inside it from each end (the inner one stops where the
    // left's run inside ended, so a selection of markers alone counts on the left).
    const u32 outside_left = run(text, i64{low} - 1, -1, 0, length, marker);
    const u32 outside_right = run(text, high, 1, 0, length, marker);
    const u32 inside_left = run(text, low, 1, 0, high, marker), inner_low = low + inside_left;
    const u32 inside_right = run(text, i64{high} - 1, -1, inner_low, length, marker);
    const u32 left = inside_left + outside_left, right = inside_right + outside_right;
    const u32 new_left = left ^ count, new_right = right ^ count;
    // The right run starts at right_start; new markers go at its outer end, removed ones from its start.
    const u32 right_start = high - inside_right, left_start = low - outside_left;
    UiTouchStyleEdit edit{};
    edit.marker = marker;
    if (new_right > right) edit.right = right_start + right, edit.right_insert = new_right - right;
    else edit.right = right_start, edit.right_remove = right - new_right;
    if (new_left > left) edit.left = left_start + left, edit.left_insert = new_left - left;
    else edit.left = left_start, edit.left_remove = left - new_left;
    // The text between the runs, moved by the left side's change; a selection grows over the markers it gained.
    const u32 inner_start = inner_low + new_left - left, inner_end = right_start + new_left - left;
    if (inner_start == inner_end) {
        edit.low = edit.high = inner_start;
    } else {
        edit.low = inner_start - (new_left > outside_left ? new_left - outside_left : 0);
        edit.high = inner_end + (new_right > outside_right ? new_right - outside_right : 0);
    }
    return edit;
}

bool ui_touch_text_word(ConstSlice<u16> text, u32 position, u32* first, u32* last) noexcept {
    if (text.count > kUiTouchWordUnits || position > text.count) return false;
    // The text as UTF-8 for the desktop's word policy, at most three bytes a unit (a pair's four bytes are two units').
    char bytes[3 * kUiTouchWordUnits];
    u32 count = 0;
    for (u32 i = 0; i < text.count; ++i) {
        u32 scalar = text[i];
        if (scalar >= 0xd800 && scalar < 0xdc00 && i + 1 < text.count && text[i + 1] >= 0xdc00 && text[i + 1] < 0xe000)
            scalar = 0x10000 + ((scalar - 0xd800) << 10) + (text[++i] - 0xdc00);
        else if (scalar >= 0xd800 && scalar < 0xe000) scalar = 0xfffd;
        count += utf8_encode(scalar, bytes + count);
    }
    const Utf8View view{bytes, count};
    u32 byte = 0, low = 0, high = 0;
    return utf8_byte_offset_for_utf16_position(view, position, &byte) && utf8_word_range_near(view, byte, &low, &high) &&
           low != high && utf8_utf16_position_for_byte_offset(view, low, first) &&
           utf8_utf16_position_for_byte_offset(view, high, last);
}

} // namespace maicord
