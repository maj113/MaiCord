#include "../account/account_presentation.hpp"
#include "../chat/composer/composer.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_messages.hpp"
#include "../shell/window_runtime.hpp"
#include "android.hpp"
#include "maicord/os/text.hpp"
#include "maicord/platform/window/clipboard.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "maicord/ui/text/secure_text_store.hpp"
#include "maicord/ui/text/touch_selection.hpp"

namespace maicord::app_detail {
namespace {

// The most text Copy and Paste carry, in UTF-16 units (a message is at most 4,000 characters).
constexpr u32 kClipboardUnits = 8192;

struct TouchText {
    UiTouchSelectionLayout layout;
    u64 caret_until_us;      // the caret's handle shows until then; 0 hides it
    u32 caret_length;        // the field's length when the caret's handle showed: typing hides it (the keyboard's
                             // composing mark of the word at the caret does not)
    u32 fixed;               // the selection's end that stays while a handle drags
    float grab_x, grab_y;    // the finger's offset from the dragged handle's text point
    UiTouchHandle dragging;
    bool selecting;          // a long press, a double tap or Select all showed the selection's handles
    bool toolbar;
    bool styles;             // Format was tapped: the toolbar shows the styles (until it hides)
    UiRect viewport;         // the window (DIPs) the handles and the toolbar were placed in
};
TouchText g;

float pixels_per_dip() noexcept {
    return static_cast<float>(g_app.renderer.dpi ? g_app.renderer.dpi : 96) / 96.f;
}

UiRect dips(const SecureTextRect& r) noexcept {
    const float scale = pixels_per_dip();
    return {static_cast<float>(r.left) / scale, static_cast<float>(r.top) / scale, static_cast<float>(r.right) / scale,
            static_cast<float>(r.bottom) / scale};
}

// The field that holds the text input: its selection (low, high) and length.
bool field(SecureTextImeField* ime, u32* low, u32* high, u32* length) noexcept {
    TextInputSelection selection{};
    if (!secure_text_store_ime_field(ime) ||
        text_input_selection(ime->target, &selection) == TextInputResult::invalid_input ||
        text_input_length(ime->target, length) == TextInputResult::invalid_input)
        return false;
    *low = minimum(selection.anchor, selection.caret);
    *high = maximum(selection.anchor, selection.caret);
    return true;
}

bool in_field(float x, float y) noexcept {
    SecureTextStoreGeometry geometry{};
    return secure_text_store_ime_geometry(&geometry) && ui_rect_contains(dips(geometry.text), x, y);
}

// The composer's edit, which a click focuses first (its field holds the text input only from then on).
bool on_composer_edit(float x, float y) noexcept {
    return g_app.message_composer_scene.active &&
           message_composer_scene_hit_test(g_app.message_composer_scene, x, y) == MessageComposerControl::edit;
}

// The text of [from, to) of the field around its caret, for its word; a window's edge inside a surrogate pair leaves
// the pair out.
bool around(const TextInputTarget& target, u32* from, u32* to, u32 length, u16* units, u32* written) noexcept {
    u32 next = 0;
    if (text_input_copy(target, *from, *to, {units, kUiTouchWordUnits}, written, &next) == TextInputResult::unchanged)
        return true;
    *from += *from != 0;
    *to -= *to != length;
    return text_input_copy(target, *from, *to, {units, kUiTouchWordUnits}, written, &next) ==
           TextInputResult::unchanged;
}

// The word at a DIP point; its handles and the toolbar show (the toolbar alone when nothing was selected: an empty
// field, an empty line). The field's double click places the caret there, and the composer's selects its word with
// its mentions and emoji whole; any other field's word is the store's (ui_touch_text_word, the desktop's policy).
void select_word(float x, float y) noexcept {
    application_android_pointer(EventType::pointer_down, x, y, ev_double_click);
    application_android_pointer(EventType::pointer_up, x, y);
    SecureTextImeField ime{};
    u32 low = 0, high = 0, length = 0;
    if (field(&ime, &low, &high, &length) && low == high && length) {
        u16 units[kUiTouchWordUnits];
        u32 from = low - minimum(low, kUiTouchWordUnits / 2), to = minimum(length, from + kUiTouchWordUnits);
        u32 written = 0, first = 0, last = 0;
        if (around(ime.target, &from, &to, length, units, &written) && low >= from &&
            ui_touch_text_word({units, written}, low - from, &first, &last))
            secure_text_store_ime_select(from + first, from + last);
    }
    g.selecting = field(&ime, &low, &high, &length) && low != high;
    g.toolbar = true;
    g.caret_until_us = 0;
    application_touch_messages_long_press_haptic();
    application_request_frame();
}

void drag(float x, float y) noexcept {
    SecureTextImeField ime{};
    u32 low = 0, high = 0, length = 0, position = 0;
    bool inside = false;
    const float scale = pixels_per_dip();
    const SecureTextPoint point{static_cast<i32>((x - g.grab_x) * scale), static_cast<i32>((y - g.grab_y) * scale)};
    if (!field(&ime, &low, &high, &length) || !secure_text_store_ime_point(point, &position, &inside))
        return;
    // A selection keeps at least one unit: a handle stops short of the other end.
    if (g.dragging == UiTouchHandle::caret) secure_text_store_ime_select(position, position);
    else if (g.dragging == UiTouchHandle::start)
        secure_text_store_ime_select(g.fixed, minimum(position, g.fixed ? g.fixed - 1 : 0));
    else secure_text_store_ime_select(g.fixed, minimum(maximum(position, g.fixed + 1), length));
    application_request_frame();
}

bool handle_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    if (event.kind == UiGestureKind::pan_start || event.kind == UiGestureKind::pan) drag(event.x, event.y);
    if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel ||
        event.kind == UiGestureKind::release) {
        SecureTextImeField ime{};
        u32 low = 0, high = 0, length = 0;
        if (g.dragging == UiTouchHandle::caret && field(&ime, &low, &high, &length)) {
            g.caret_until_us = now_us + kUiTouchCaretHandleUs;
            g.caret_length = length;
        }
        g.dragging = UiTouchHandle::none;
        g.toolbar = g.selecting;
        application_request_frame();
    }
    return true;
}

__declspec(noinline) bool paste() noexcept {
    char bytes[3 * kClipboardUnits];
    u16 units[kClipboardUnits];
    const ClipboardTextResult read = clipboard_read_utf8({bytes, sizeof(bytes)});
    if (!read.ok() || !read.bytes) return false;
    const u32 count = utf8_to_utf16(bytes, read.bytes, reinterpret_cast<wchar_t*>(units), kClipboardUnits, false);
    return count && secure_text_store_ime_replace({units, count}, 1, false);
}

__declspec(noinline) bool copy(const TextInputTarget& target, u32 low, u32 high) noexcept {
    u16 units[kClipboardUnits];
    char bytes[3 * kClipboardUnits];
    u32 written = 0, next = 0;
    if (text_input_copy(target, low, minimum(high, low + kClipboardUnits), {units, kClipboardUnits}, &written,
                        &next) == TextInputResult::invalid_input)
        return false;
    const u32 count = utf16_to_utf8(reinterpret_cast<const wchar_t*>(units), written, bytes, sizeof(bytes), false);
    return count && clipboard_write_utf8({bytes, count});
}

// Whether the field that holds the text input is the composer's, which takes Markdown (Discord's Format).
bool composer_field(const SecureTextImeField& ime) noexcept {
    return ime.target == message_composer_input_target(&g_app.message_composer);
}

// A style of Format toggled around the composer's selection, as one change of the draft: the markers after the
// selection, then those before it, then the selection over the styled text.
__declspec(noinline) bool style(UiTouchTextAction action) noexcept {
    MessageComposer& composer = g_app.message_composer;
    const u32 low = minimum(composer.anchor, composer.caret), high = maximum(composer.anchor, composer.caret);
    const UiTouchStyleEdit edit = ui_touch_text_style(message_composer_text(composer), low, high, action);
    if (!edit.marker) return false;
    const char markers[]{edit.marker, edit.marker, edit.marker};
    const auto apply = [&](u32 at, u32 remove, u32 insert) noexcept {
        return remove + insert == 0 ||
               message_composer_replace_range(&composer, at, at + remove, {markers, insert}) ==
                   MessageComposerResult::changed;
    };
    const bool done = apply(edit.right, edit.right_remove, edit.right_insert) &&
                      apply(edit.left, edit.left_remove, edit.left_insert) &&
                      message_composer_set_selection(&composer, edit.low, edit.high) !=
                          MessageComposerResult::invalid_input;
    g.selecting = done && edit.low != edit.high;
    return composer_apply_result(MessageComposerResult::changed, true) && done;
}

}

bool application_android_text_command(TextEditCommand command) noexcept {
    SecureTextImeField ime{};
    u32 low = 0, high = 0, length = 0;
    if (!field(&ime, &low, &high, &length)) return false;
    bool done = false;
    switch (command) {
    case TextEditCommand::select_all:
        done = length && secure_text_store_ime_select(0, length);
        g.selecting = g.toolbar = done;
        break;
    case TextEditCommand::copy:
        done = low != high && copy(ime.target, low, high);
        g.toolbar = false;
        break;
    case TextEditCommand::cut:
        done = low != high && copy(ime.target, low, high) && secure_text_store_ime_replace({}, 1, false);
        g.selecting = g.toolbar = false;
        break;
    case TextEditCommand::paste:
        done = paste();
        g.selecting = g.toolbar = false;
        break;
    default: break;
    }
    application_request_frame();
    return done;
}

bool application_android_touch_text_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    if (g.dragging != UiTouchHandle::none) return handle_gesture(event, now_us);
    switch (event.kind) {
    case UiGestureKind::pan_start: {
        const float x = event.x - event.dx, y = event.y - event.dy;
        const UiTouchHandle handle = ui_touch_selection_hit_handle(g.layout, x, y);
        SecureTextImeField ime{};
        u32 low = 0, high = 0, length = 0;
        if (handle == UiTouchHandle::none || !field(&ime, &low, &high, &length)) return false;
        const UiPoint point = ui_touch_selection_handle_point(g.layout, handle);
        g.grab_x = x - point.x;
        g.grab_y = y - point.y;
        g.fixed = handle == UiTouchHandle::start ? high : low;
        g.dragging = handle;
        g.toolbar = false;
        return handle_gesture(event, now_us);
    }
    case UiGestureKind::tap: {
        const UiTouchTextAction action = ui_touch_selection_hit_action(g.layout, event.x, event.y);
        if (action == UiTouchTextAction::format) {
            // Discord's Format: the styles take the toolbar's commands' place.
            g.styles = true;
            application_request_frame();
            return true;
        }
        if (action >= UiTouchTextAction::bold) {
            style(action);
            g.toolbar = g.styles = false;
            application_request_frame();
            return true;
        }
        if (action != UiTouchTextAction::none) {
            application_android_text_command(ui_touch_text_command(action));
            return true;
        }
        g.selecting = g.toolbar = false;
        g.caret_until_us = 0;
        if (event.count < 2 || !in_field(event.x, event.y)) return false;
        select_word(event.x, event.y);
        return true;
    }
    case UiGestureKind::long_press: {
        // In the field, or on the composer's edit that a click focuses first; elsewhere the long press is the shell's.
        if (!in_field(event.x, event.y)) {
            if (!on_composer_edit(event.x, event.y)) return false;
            application_android_pointer(EventType::pointer_down, event.x, event.y);
            application_android_pointer(EventType::pointer_up, event.x, event.y);
        }
        select_word(event.x, event.y);
        return true;
    }
    default: return false;
    }
}

bool application_android_touch_text_field_at(float x, float y) noexcept {
    return in_field(x, y) || on_composer_edit(x, y);
}

void application_android_touch_text_tapped(float x, float y, u64 now_us) noexcept {
    SecureTextImeField ime{};
    u32 low = 0, high = 0, length = 0;
    if (!in_field(x, y) || !field(&ime, &low, &high, &length) || !length || low != high) return;
    g.caret_until_us = now_us + kUiTouchCaretHandleUs;
    g.caret_length = length;
    application_request_frame();
}

void application_android_touch_text_turn(u64 now_us) noexcept {
    SecureTextImeField ime{};
    u32 low = 0, high = 0, length = 0;
    const bool active = field(&ime, &low, &high, &length);
    // A new window size (a rotation, a split screen's divider) ends the handles and the toolbar, as a configuration
    // change ends Android's own text selection mode: the next tap or long press places them again.
    const UiRect viewport = application_viewport_dips();
    if (!ui_rect_equal(viewport, g.viewport)) {
        g.viewport = viewport;
        g.selecting = g.toolbar = false;
        g.caret_until_us = 0;
        g.dragging = UiTouchHandle::none;
    }
    // Typing hides the caret's handle, and its time runs out; a collapsed selection has no handles; a field that lost
    // the text input shows nothing.
    if (!active || now_us >= g.caret_until_us || low != high || length != g.caret_length)
        g.caret_until_us = 0;
    if (!active || (low == high && g.dragging == UiTouchHandle::none)) g.selecting = false;
    if (!active) g.toolbar = false, g.dragging = UiTouchHandle::none;
    const bool caret = g.caret_until_us != 0 || g.dragging == UiTouchHandle::caret;
    UiTouchSelectionInput input{};
    SecureTextStoreGeometry geometry{};
    SecureTextRect start{}, end{};
    bool clipped = false;
    if ((caret || g.selecting || g.toolbar) && secure_text_store_ime_geometry(&geometry) &&
        secure_text_store_ime_range(low, low, &start, &clipped) &&
        secure_text_store_ime_range(high, high, &end, &clipped)) {
        input.start = dips(start);
        input.end = dips(end);
        input.field = dips(geometry.text);
        input.viewport = viewport;
        input.caret_handle = caret;
        input.toolbar = g.toolbar;
        // The clipboard is asked only while the toolbar shows.
        input.edit = {false, false, g.selecting, length != 0, g.toolbar && clipboard_has_text(), true, true, false};
        input.format = composer_field(ime);
        input.styles = g.styles;
    }
    g.styles = g.styles && g.toolbar;
    g.layout = ui_touch_selection_layout(input);
    PaintQuad quads[kUiTouchSelectionQuads];
    const Theme& theme = application_theme();
    const u32 count = ui_touch_selection_paint(g.layout, theme.tokens.emphasis.outline, theme.surface_high,
                                               theme.text_primary, quads);
    if (renderer_set_touch_selection(&g_app.renderer, quads, count)) application_request_frame();
}

u64 application_android_touch_text_deadline_us() noexcept { return g.caret_until_us; }

void application_android_pointer(EventType type, float x, float y, u8 flags) noexcept {
    const float scale = pixels_per_dip();
    WindowEvent event{};
    event.type = type;
    event.flags = flags;
    event.button = static_cast<u8>(PointerButton::left);
    event.pointer = {x * scale, y * scale,
                     type == EventType::pointer_down || type == EventType::pointer_move
                         ? pointer_button_bit(PointerButton::left)
                         : u8{0}};
    WindowEventResult result{};
    application_window_event(event, &result);
}

}
