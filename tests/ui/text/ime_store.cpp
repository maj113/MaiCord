// The text store of platforms whose input method talks through events (src/ui/text/linux/secure_text_store.cpp, over
// the headless window's text input log): what it tells the method about the field, and how preedit, commit and
// delete-surrounding events change the bound edit and the composition the widgets read. Then Android's input
// connection (secure_text_store_ime_*) with the call sequences real keyboards make.
#include "../../support/test_check.hpp"
#include "maicord/core/memory.hpp"
#include "../../support/window_null.hpp"
#include "maicord/platform/window/wayland.hpp"
#include "maicord/ui/text/secure_text_store.hpp"

namespace maicord {
namespace ime_store_test {
namespace {

u32 changes;
char window_marker;

void changed(void*) noexcept { ++changes; }

// Each unit is eight pixels wide, from x = 10.
bool range_geometry(void*, u32 first, u32 last, SecureTextRect* rectangle, bool* clipped) noexcept {
    *rectangle = {static_cast<i32>(10 + first * 8), 20, static_cast<i32>(10 + last * 8), 40};
    *clipped = false;
    return true;
}

bool equals(const SecureEdit& edit, Utf8View text) noexcept {
    return edit.storage.bytes == text.bytes && bytes_equal(edit.storage.data, text.data, text.bytes);
}

bool surrounding_is(Utf8View text) noexcept {
    const NullWindowProbe& probe = null_window_probe();
    return probe.text_surrounding_bytes == text.bytes && bytes_equal(probe.text_surrounding, text.data, text.bytes);
}

WindowEvent ime(EventType type, const u16* text, u32 count, i32 begin = -1, i32 end = -1) noexcept {
    WindowEvent event{};
    event.type = type;
    event.ime.text = text;
    event.ime.count = count;
    event.ime.cursor_begin = begin;
    event.ime.cursor_end = end;
    return event;
}

WindowEvent delete_around(u32 before, u32 after) noexcept {
    WindowEvent event = ime(EventType::ime_delete_surrounding, nullptr, 0);
    event.ime.delete_before = before;
    event.ime.delete_after = after;
    return event;
}

void run() noexcept {
    null_window_reset();
    null_window_set_text_input_available(true);
    SecureEdit edit{};
    SecureTextStore store{};
    check(secure_edit_initialize(&edit, 256, false) && secure_edit_assign(&edit, utf8_literal("hello")) ==
                                                           SecureEditResult::changed,
          "ime store: the edit holds its text");
    check(secure_text_store_initialize(&store, {reinterpret_cast<Window>(&window_marker), nullptr, changed, nullptr, range_geometry, nullptr}),
          "ime store: initializes");
    check(!secure_text_store_ime_event(ime(EventType::ime_commit, nullptr, 0)),
          "ime store: no field holds the text input before one is bound");

    // Binding and attaching tells the method about the field.
    check(secure_text_store_bind(&store, &edit, SecureTextInputScope::text) && secure_text_store_attach(&store),
          "ime store: a field binds and attaches");
    {
        const NullWindowProbe& probe = null_window_probe();
        check(probe.text_input_enabled && probe.text_input_enables == 1 && surrounding_is(utf8_literal("hello")) &&
                  probe.text_cursor_byte == 5 && probe.text_anchor_byte == 5 &&
                  probe.text_purpose == static_cast<u8>(TextInputPurpose::normal) && !probe.text_sensitive &&
                  probe.text_x == 50 && probe.text_y == 20 && probe.text_height == 20,
              "ime store: the method is told the text, the caret and where it is");
    }
    secure_text_store_synchronize(&store);
    check(null_window_probe().text_input_enables == 1, "ime store: unchanged state is not told again");

    // A preedit sits in the text between the caret and its end.
    static const u16 ni[] = {'n', 'i'};
    check(secure_text_store_ime_event(ime(EventType::ime_preedit, ni, 2, 2, 2)) && changes == 1 &&
              equals(edit, utf8_literal("helloni")) && edit.caret == 7 && secure_text_store_composing(store),
          "ime store: a preedit is shown in the text and notifies the owner");
    SecureTextComposition composition{};
    check(secure_text_store_composition(store, &composition) && composition.active && composition.start == 5 &&
              composition.end == 7 && composition.span_count == 1 && composition.spans[0].start == 5 &&
              composition.spans[0].end == 7 && composition.spans[0].attribute == TextCompositionAttribute::input,
          "ime store: one input span covers the preedit");
    check(surrounding_is(utf8_literal("hello")) && null_window_probe().text_cursor_byte == 5,
          "ime store: the preedit is not part of the surrounding text");
    // The owner binds its field again on each refresh (the sign-in view does): the same field keeps the preedit.
    check(secure_text_store_bind(&store, &edit, SecureTextInputScope::text) && secure_text_store_composing(store) &&
              equals(edit, utf8_literal("helloni")),
          "ime store: binding the bound field again keeps the composition");

    // The method replaces the preedit and marks a converted segment.
    static const u16 candidate[] = {0x4F60};
    check(secure_text_store_ime_event(ime(EventType::ime_preedit, candidate, 1, 0, 1)) &&
              equals(edit, utf8_literal("hello\xE4\xBD\xA0")) && secure_text_store_composition(store, &composition) &&
              composition.end == 6 && composition.span_count == 1 &&
              composition.spans[0].attribute == TextCompositionAttribute::target_converted,
          "ime store: a new preedit replaces the old one with its converted segment");

    // Commit replaces the composition; the composition ends.
    static const u16 committed[] = {0x4F60, 0x597D};
    check(secure_text_store_ime_event(ime(EventType::ime_commit, committed, 2)) &&
              equals(edit, utf8_literal("hello\xE4\xBD\xA0\xE5\xA5\xBD")) && edit.caret == 11 && edit.anchor == 11 &&
              !secure_text_store_composing(store) && secure_text_store_composition(store, &composition) &&
              !composition.active && composition.span_count == 0,
          "ime store: a commit replaces the preedit and ends the composition");
    check(surrounding_is(utf8_literal("hello\xE4\xBD\xA0\xE5\xA5\xBD")) && null_window_probe().text_cursor_byte == 11,
          "ime store: the method is told the new text and caret");

    // A supplementary scalar is two units, committed without a composition.
    static const u16 emoji[] = {0xD83D, 0xDE00};
    check(secure_text_store_ime_event(ime(EventType::ime_commit, emoji, 2)) &&
              equals(edit, utf8_literal("hello\xE4\xBD\xA0\xE5\xA5\xBD\xF0\x9F\x98\x80")) && edit.caret == 15,
          "ime store: a commit without a preedit inserts at the caret");

    // The method removes text around the caret.
    check(secure_text_store_ime_event(delete_around(2, 0)) &&
              equals(edit, utf8_literal("hello\xE4\xBD\xA0\xE5\xA5\xBD")) && edit.caret == 11,
          "ime store: delete-surrounding removes units before the caret");
    check(secure_text_store_ime_event(delete_around(0, 0)) && equals(edit, utf8_literal("hello\xE4\xBD\xA0\xE5\xA5\xBD")),
          "ime store: deleting nothing changes nothing");
    check(!secure_text_store_ime_event(WindowEvent{}), "ime store: other events are not its own");

    // A selection is replaced by the first preedit.
    secure_edit_select_all(&edit);
    check(secure_text_store_ime_event(ime(EventType::ime_preedit, ni, 2, 2, 2)) && equals(edit, utf8_literal("ni")) &&
              secure_text_store_composing(store),
          "ime store: a preedit replaces the selection");
    // Unbinding while composing removes the preedit text.
    secure_text_store_unbind(&store);
    check(!secure_text_store_composing(store) && equals(edit, utf8_literal("")) && !null_window_probe().text_input_enabled,
          "ime store: unbinding discards the preedit and turns the method off");
    check(!secure_text_store_ime_event(ime(EventType::ime_commit, committed, 2)),
          "ime store: an unbound store takes no events");

    // A password edit refuses text operations: it takes no input method. A lost window focus turns the method off.
    secure_text_store_unbind(&store);
    secure_edit_release(&edit);
    check(secure_edit_initialize(&edit, 64, true) && secure_edit_assign(&edit, utf8_literal("secret")) ==
                                                         SecureEditResult::changed,
          "ime store: a password edit");
    check(secure_text_store_bind(&store, &edit, SecureTextInputScope::text) && secure_text_store_attach(&store) &&
              !null_window_probe().text_input_enabled && !secure_text_store_ime_event(ime(EventType::ime_commit, committed, 2)),
          "ime store: a password field gets no text input");
    secure_text_store_unbind(&store);
    secure_edit_release(&edit);
    check(secure_edit_initialize(&edit, 64, false) && secure_edit_assign(&edit, utf8_literal("12")) ==
                                                          SecureEditResult::changed &&
              secure_text_store_bind(&store, &edit, SecureTextInputScope::digits) && secure_text_store_attach(&store) &&
              null_window_probe().text_input_enabled &&
              null_window_probe().text_purpose == static_cast<u8>(TextInputPurpose::digits),
          "ime store: a digits field asks for a digits input");
    secure_text_store_set_window_focus(&store, false);
    check(!null_window_probe().text_input_enabled && !secure_text_store_ime_event(ime(EventType::ime_commit, committed, 2)),
          "ime store: a blurred window has no text input");
    secure_text_store_set_window_focus(&store, true);
    check(null_window_probe().text_input_enabled, "ime store: focus brings it back");
    secure_text_store_detach(&store);
    check(!null_window_probe().text_input_enabled, "ime store: detaching turns it off");

    // Without the protocol the store stays out of the way.
    null_window_set_text_input_available(false);
    check(secure_text_store_attach(&store) && !null_window_probe().text_input_enabled &&
              !secure_text_store_ime_event(ime(EventType::ime_commit, committed, 2)),
          "ime store: without text input support no event applies");

    secure_text_store_release(&store);
    secure_edit_release(&edit);
}

// The caret (no selection) and the composition (0, 0 without one) in UTF-16 units, as the input connection sees them.
bool field_is(u32 caret, u32 start, u32 end) noexcept {
    SecureTextImeField field{};
    TextInputSelection selection{};
    return secure_text_store_ime_field(&field) &&
           text_input_selection(field.target, &selection) != TextInputResult::invalid_input &&
           selection.anchor == caret && selection.caret == caret && field.start == start && field.end == end;
}

bool replace(const u16* text, u32 count, i32 new_cursor, bool compose) noexcept {
    return secure_text_store_ime_replace({text, count}, new_cursor, compose);
}

void run_android() noexcept {
    null_window_reset();
    null_window_set_text_input_available(true);
    SecureEdit edit{};
    SecureTextStore store{};
    static const u16 hello[] = {'h', 'e', 'l', 'l', 'o', ' '};
    check(!replace(hello, 1, 1, true), "android ime: no field holds the text input before one is bound");
    check(secure_edit_initialize(&edit, 256, false) &&
              secure_text_store_initialize(&store, {reinterpret_cast<Window>(&window_marker), nullptr, changed, nullptr,
                                                    range_geometry, nullptr}) &&
              secure_text_store_bind(&store, &edit, SecureTextInputScope::login_name) && secure_text_store_attach(&store),
          "android ime: a field binds");
    SecureTextImeField field{};
    check(secure_text_store_ime_field(&field) && field.scope == SecureTextInputScope::login_name && field.start == 0 &&
              field.end == 0,
          "android ime: the field gives its scope and no composition");

    // Gboard types a word: each key replaces the composition in a batch of its own, and the owner hears of each batch
    // once.
    changes = 0;
    for (u32 count = 1; count <= 5; ++count) {
        secure_text_store_ime_batch(true);
        replace(hello, count, 1, true);
        secure_text_store_ime_batch(false);
    }
    check(changes == 5 && equals(edit, utf8_literal("hello")) && field_is(5, 0, 5) &&
              secure_text_store_composing(store),
          "android ime: the composition grows key by key");
    // The space commits the word, then itself, in one batch.
    secure_text_store_ime_batch(true);
    replace(hello, 5, 1, false);
    replace(hello + 5, 1, 1, false);
    check(changes == 5, "android ime: nothing is told inside a batch");
    check(!secure_text_store_ime_batch(false) && changes == 6 && equals(edit, utf8_literal("hello ")) &&
              field_is(6, 0, 0) && !secure_text_store_composing(store),
          "android ime: a commit ends the composition and puts the caret after the text");

    // Autocorrect: the keyboard marks the misspelt word as the composition, then commits the correction over it.
    secure_edit_assign(&edit, utf8_literal("helo "));
    secure_text_store_ime_select(5, 5);
    check(secure_text_store_ime_region(0, 4) && equals(edit, utf8_literal("helo ")) && field_is(5, 0, 4),
          "android ime: setComposingRegion marks the text without a change");
    check(replace(hello, 5, 1, false) && equals(edit, utf8_literal("hello ")) && field_is(5, 0, 0),
          "android ime: the correction replaces the marked word");

    // finishComposingText keeps the composed text.
    secure_text_store_ime_select(6, 6);
    replace(hello, 3, 1, true);
    check(secure_text_store_ime_region(9, 9) && equals(edit, utf8_literal("hello hel")) && field_is(9, 0, 0) &&
              !secure_text_store_composing(store),
          "android ime: an empty region ends the composition and keeps its text");

    // Pinyin: the letters compose, the characters commit over them.
    static const u16 pinyin[] = {'n', 'i', 'h', 'a', 'o'};
    static const u16 nihao[] = {0x4F60, 0x597D};
    secure_edit_assign(&edit, utf8_literal(""));
    replace(pinyin, 2, 1, true);
    check(replace(pinyin, 5, 1, true) && field_is(5, 0, 5), "android ime: the pinyin is the composition");
    check(replace(nihao, 2, 1, false) && equals(edit, utf8_literal("\xE4\xBD\xA0\xE5\xA5\xBD")) && field_is(2, 0, 0),
          "android ime: the characters replace the pinyin");

    // An emoji is two units: one code point or two units delete it.
    static const u16 emoji[] = {0xD83D, 0xDE00};
    check(replace(emoji, 2, 1, false) && field_is(4, 0, 0) && secure_text_store_ime_delete(1, 0, true) &&
              equals(edit, utf8_literal("\xE4\xBD\xA0\xE5\xA5\xBD")) && field_is(2, 0, 0),
          "android ime: one code point before the caret is the whole emoji");
    check(replace(emoji, 2, 1, false) && secure_text_store_ime_delete(2, 0, false) &&
              equals(edit, utf8_literal("\xE4\xBD\xA0\xE5\xA5\xBD")) && field_is(2, 0, 0),
          "android ime: two units before the caret are the emoji");

    // Deleting around a composition keeps it and moves it.
    static const u16 cd[] = {'c', 'd'};
    secure_edit_assign(&edit, utf8_literal("ab"));
    secure_text_store_ime_select(2, 2);
    replace(cd, 2, 1, true);
    check(secure_text_store_ime_delete(1, 0, false) && equals(edit, utf8_literal("acd")) && field_is(3, 1, 3),
          "android ime: the text before the composition goes and the composition stays");
    secure_text_store_ime_region(0, 0);

    // newCursorPosition: past the text's end when positive, from its start otherwise, inside the field.
    static const u16 letters[] = {'a', 'b', 'c', 'd', 'e'};
    secure_edit_assign(&edit, utf8_literal("xy"));
    secure_text_store_ime_select(1, 1);
    check(replace(letters, 2, 2, false) && equals(edit, utf8_literal("xaby")) && field_is(4, 0, 0),
          "android ime: newCursorPosition 2 is one past the text's end");
    check(replace(letters + 2, 1, 0, false) && equals(edit, utf8_literal("xabyc")) && field_is(4, 0, 0),
          "android ime: newCursorPosition 0 is the text's start");
    check(replace(letters + 3, 1, -1, false) && equals(edit, utf8_literal("xabydc")) && field_is(3, 0, 0),
          "android ime: a negative newCursorPosition is before the text");
    check(replace(letters + 4, 1, 100, true) && equals(edit, utf8_literal("xabeydc")) && field_is(7, 3, 4),
          "android ime: the caret stays in the field");

    // Batches nest; selecting keeps the composition.
    check(secure_text_store_ime_batch(true) && secure_text_store_ime_batch(true) && secure_text_store_ime_batch(false) &&
              !secure_text_store_ime_batch(false),
          "android ime: a batch ends with the outermost end");
    check(secure_text_store_ime_select(1, 1) && field_is(1, 3, 4), "android ime: setSelection moves the caret only");

    secure_text_store_unbind(&store);
    check(equals(edit, utf8_literal("xabeydc")) && !secure_text_store_composing(store),
          "android ime: unbinding ends the composition and keeps its text");
    check(!replace(hello, 1, 1, false) && !secure_text_store_ime_field(&field),
          "android ime: an unbound store takes no edits");
    secure_text_store_release(&store);
    secure_edit_release(&edit);
}

// The text area is 400 x 20 pixels at (10, 20); a point is the unit boundary nearest to it.
bool text_geometry(void*, SecureTextStoreGeometry* geometry) noexcept {
    *geometry = {{10, 20, 410, 40}, {0, 0, 420, 60}};
    return true;
}

bool point_position(void*, SecureTextPoint point, bool, u32* position, bool* inside) noexcept {
    *position = point.x <= 10 ? 0 : static_cast<u32>(point.x - 10 + 4) / 8;
    *inside = point.y >= 20 && point.y < 40;
    return true;
}

// Gboard's sequences, recorded from its input connection calls on an Android 17 emulator (Gboard 2026) and in a
// Perfetto trace of a Galaxy S24 Ultra (the InputConnection# slices of the owner's held backspace).
void run_gboard() noexcept {
    null_window_reset();
    null_window_set_text_input_available(true);
    SecureEdit edit{};
    SecureTextStore store{};
    check(secure_edit_initialize(&edit, 256, false) &&
              secure_text_store_initialize(&store, {reinterpret_cast<Window>(&window_marker), text_geometry, changed,
                                                    nullptr, range_geometry, point_position}) &&
              secure_text_store_bind(&store, &edit, SecureTextInputScope::text) && secure_text_store_attach(&store),
          "gboard: a field binds");
    SecureTextImeField field{};

    // Held backspace: each repeat is a KEYCODE_DEL down and up through sendKeyEvent (repeatCount 0, flags 0x6), which
    // the client applies itself. Its connection keeps the text, as an EditText's key listener does: the input method
    // hears of the selection only, and no repeat is lost to a restart of the connection.
    static const u16 wert[] = {'W', 'e', 'r', 't', 'w', 'e'};
    for (u32 index = 0; index < 6; ++index) replace(wert + index, 1, 1, false);
    check(equals(edit, utf8_literal("Wertwe")) && secure_text_store_ime_field(&field) && !field.stale,
          "gboard: committed letters are the connection's text");
    for (u32 repeat = 0; repeat < 4; ++repeat) {
        secure_edit_backspace(&edit);
        check(secure_text_store_ime_field(&field) && field.stale, "gboard: a key the client applies is not the connection's");
        secure_text_store_ime_known();
    }
    check(equals(edit, utf8_literal("We")) && secure_text_store_ime_field(&field) && !field.stale && field_is(2, 0, 0),
          "gboard: four repeats delete four letters and the connection has the text");

    // Held backspace in a composition: the composition shrinks to nothing, then the repeats delete around the caret
    // (deleteSurroundingText), each in a batch of its own.
    static const u16 word[] = {'w', 'o', 'r', 'd'};
    secure_edit_assign(&edit, utf8_literal("a "));
    secure_text_store_ime_select(2, 2);
    replace(word, 4, 1, true);
    for (u32 count = 4; count-- > 0;) {
        secure_text_store_ime_batch(true);
        replace(word, count, 1, true);
        secure_text_store_ime_batch(false);
    }
    check(equals(edit, utf8_literal("a ")) && field_is(2, 0, 0) && !secure_text_store_composing(store),
          "gboard: an empty composition ends at the caret");
    for (u32 repeat = 0; repeat < 3; ++repeat) {
        secure_text_store_ime_batch(true);
        secure_text_store_ime_delete(1, 0, false);
        secure_text_store_ime_batch(false);
    }
    check(edit.storage.bytes == 0 && field_is(0, 0, 0) && secure_text_store_ime_field(&field) && !field.stale,
          "gboard: repeats past the start of the text change nothing");

    // Word delete (a long hold speeds up to words): the word before the caret becomes the composition and goes.
    secure_edit_assign(&edit, utf8_literal("hello world"));
    secure_text_store_ime_select(11, 11);
    secure_text_store_ime_batch(true);
    secure_text_store_ime_region(6, 11);
    replace(word, 0, 1, true);
    secure_text_store_ime_batch(false);
    check(equals(edit, utf8_literal("hello ")) && field_is(6, 0, 0), "gboard: the word before the caret goes");
    check(secure_text_store_ime_delete(6, 0, false) && edit.storage.bytes == 0 && field_is(0, 0, 0),
          "gboard: then the word before it with its space");

    // Cursor control (a swipe on the space bar): setSelection one unit at a time, then the word at the caret becomes
    // the composition for its suggestions.
    secure_edit_assign(&edit, utf8_literal("one two"));
    secure_text_store_ime_select(7, 7);
    for (u32 caret = 7; caret-- > 5;) secure_text_store_ime_select(caret, caret);
    check(field_is(5, 0, 0), "gboard: setSelection moves the caret unit by unit");
    check(secure_text_store_ime_region(4, 7) && field_is(5, 4, 7) && equals(edit, utf8_literal("one two")),
          "gboard: the word at the caret is marked, not changed");
    secure_text_store_ime_select(0, 0);
    check(field_is(0, 4, 7), "gboard: a caret moved out of the word keeps the mark until the keyboard ends it");
    secure_text_store_ime_region(0, 0);

    // Glide typing: a swipe composes its whole word at once; the next swipe commits it with a space and composes its
    // own word, in one batch.
    static const u16 hello[] = {'h', 'e', 'l', 'l', 'o'};
    static const u16 world[] = {'w', 'o', 'r', 'l', 'd'};
    static const u16 space[] = {' '};
    secure_edit_assign(&edit, utf8_literal(""));
    check(replace(hello, 5, 1, true) && field_is(5, 0, 5), "gboard: a swipe composes its word");
    changes = 0;
    secure_text_store_ime_batch(true);
    secure_text_store_ime_region(0, 0);
    replace(space, 1, 1, false);
    replace(world, 5, 1, true);
    secure_text_store_ime_batch(false);
    check(changes == 1 && equals(edit, utf8_literal("hello world")) && field_is(11, 6, 11),
          "gboard: the next swipe commits the word and a space and composes its own, told once");
    // A suggestion picked from the strip replaces the composing word with the word and a space.
    static const u16 worlds[] = {'w', 'o', 'r', 'l', 'd', 's', ' '};
    check(replace(worlds, 7, 1, false) && equals(edit, utf8_literal("hello worlds ")) && field_is(13, 0, 0),
          "gboard: the suggestion commits over the composition");

    // The geometry of the field that holds the text input, for the selection handles.
    SecureTextStoreGeometry geometry{};
    SecureTextRect rectangle{};
    bool clipped = true, inside = false;
    u32 position = 0;
    check(secure_text_store_ime_geometry(&geometry) && geometry.text.left == 10 && geometry.text.right == 410,
          "gboard: the field gives its text area");
    check(secure_text_store_ime_range(2, 2, &rectangle, &clipped) && rectangle.left == 26 && !clipped,
          "gboard: the field gives a position's rectangle");
    check(secure_text_store_ime_point({43, 30}, &position, &inside) && position == 4 && inside,
          "gboard: the field gives the position nearest to a point");

    secure_text_store_unbind(&store);
    check(!secure_text_store_ime_known() && !secure_text_store_ime_geometry(&geometry),
          "gboard: an unbound store has no field");
    secure_text_store_release(&store);
    secure_edit_release(&edit);

    // The message holds lines: the keyboard's Enter (a KEYCODE_ENTER through sendKeyEvent) ends the word being
    // composed, which keeps its text, and breaks the line at the caret.
    SecureEdit lines{};
    SecureTextStore message{};
    static const u16 hi[] = {'h', 'i'};
    check(secure_edit_initialize(&lines, 256, false, {256, true}) &&
              secure_text_store_initialize(&message, {reinterpret_cast<Window>(&window_marker), text_geometry,
                                                      changed, nullptr, range_geometry, point_position}) &&
              secure_text_store_bind(&message, &lines, SecureTextInputScope::text) &&
              secure_text_store_attach(&message) && replace(hi, 2, 1, true) && field_is(2, 0, 2),
          "gboard: a message composes its word");
    check(secure_text_store_ime_break_line() && equals(lines, utf8_literal("hi\n")) && field_is(3, 0, 0),
          "gboard: Enter keeps the word and breaks the line after it");
    check(replace(hi, 2, 1, false) && equals(lines, utf8_literal("hi\nhi")) && field_is(5, 0, 0),
          "gboard: the next line takes the typing");
    secure_text_store_ime_select(0, 2);
    check(secure_text_store_ime_break_line() && equals(lines, utf8_literal("\n\nhi")) && field_is(1, 0, 0),
          "gboard: Enter over a selection replaces it with the break");
    secure_text_store_unbind(&message);
    check(!secure_text_store_ime_break_line(), "gboard: no field, no break");
    secure_text_store_release(&message);
    secure_edit_release(&lines);
}

} // namespace
} // namespace ime_store_test
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_ime_store_entry) {
    maicord::ime_store_test::run();
    maicord::ime_store_test::run_android();
    maicord::ime_store_test::run_gboard();
    maicord::test_exit(maicord::g_failures, "ime store");
}
