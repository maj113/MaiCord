#pragma once

#include "maicord/ui/text/secure_edit.hpp"
#include "maicord/ui/text/composition.hpp"

#include "maicord/platform/window/event.hpp"
#include "maicord/platform/window/window.hpp"

namespace maicord {

// Semantic hints exposed through ITfInputScope. These guide Windows text
// services; validation remains owned by the bound model and its policy.
enum class SecureTextInputScope : u8 { text, login_name, digits };

// Client-space pixels of the window the store is attached to (origin: top-left of the client area, caption rows
// included). The platform's text service turns them into what it needs (the Windows store makes screen rectangles,
// a Wayland input method wants surface-local ones).
struct SecureTextRect {
    i32 left, top, right, bottom;
};
struct SecureTextPoint {
    i32 x, y;
};
struct SecureTextStoreGeometry {
    SecureTextRect text;
    SecureTextRect window;  // the area the text may appear in
};

// Geometry, range and point callbacks always receive non-null output pointers.
using SecureTextStoreGeometryFunction = bool (*)(void* context, SecureTextStoreGeometry* geometry) noexcept;
using SecureTextStoreChangedFunction = void (*)(void* context) noexcept;
using SecureTextStoreRangeGeometryFunction = bool (*)(void* context, u32 first, u32 last,
    SecureTextRect* rectangle, bool* clipped) noexcept;

// Client point to model UTF-16. Outside text, return the nearest edge and inside=false.
using SecureTextStorePointFunction = bool (*)(void*, SecureTextPoint, bool round_nearest,
    u32* position, bool* inside) noexcept;

struct SecureTextStoreConfig {
    Window window;  // the application's window: each system's store finds its native handle from it
    SecureTextStoreGeometryFunction geometry;
    SecureTextStoreChangedFunction changed;
    void* context;
    SecureTextStoreRangeGeometryFunction range_geometry;
    SecureTextStorePointFunction point;
};

// The COM implementation is hidden from the retained UI and the rest of the
// application. Only this pointer-sized handle crosses that boundary.
struct SecureTextStore {
    void* implementation;
};

// Native TSF composition state. ACP offsets are UTF-16 code-unit positions in
// the currently bound text target. Spans carry no TSF/COM types and may be
// projected into any widget or renderer presentation.
struct SecureTextComposition {
    TextCompositionSpan spans[kTextCompositionSpanCapacity];
    u32 start;
    u32 end;
    u32 span_count;
    u32 revision;
    bool active;
    bool complete;
};

bool secure_text_store_initialize(SecureTextStore* store, SecureTextStoreConfig config) noexcept;
void secure_text_store_release(SecureTextStore* store) noexcept;
// UI-thread boundary only, after external TSF calls and message dispatch return.
// Reentrant release/rebind clears borrowed targets immediately and keeps the native
// context alive until this drain. Failed cleanup is retried.
bool secure_text_store_process_deferred() noexcept;

// Attaches the store to the calling UI thread's TSF manager/document/context.
// The implementation loads system DLLs dynamically, so the login path's
// imports and startup are unaffected.
bool secure_text_store_attach(SecureTextStore* store) noexcept;
void secure_text_store_detach(SecureTextStore* store) noexcept;
// Call with a key_down or key_up event before the application handles it (WindowPumpHooks::key_prefilter).
// Consumed key events must not also reach application editing or generate a second character event. Only a
// text service that sees keys first (TSF) consumes any; the Windows store reads the
// system message in event.native, the others return false.
bool secure_text_store_filter_key(SecureTextStore* store, const WindowEvent& event) noexcept;
// An input method's transaction (ime_preedit, ime_commit, ime_delete_surrounding): applied to the store that holds the
// window's text input (the bound, attached, focused one) and shown through secure_text_store_composition like a TSF
// composition; that store's `changed` callback runs. True when a store took the event. Only platforms whose input
// method talks through events have one; the Windows store never takes any.
bool secure_text_store_ime_event(const WindowEvent& event) noexcept;
// Android's input connection (src/app/android/adapter.cpp) edits the store that holds the window's text input
// directly, as Android's editor model has it: the composition is a range of the text that keeps its text when it ends,
// and positions are UTF-16 units of the whole text. Each call tells the store's owner (`changed`) and the input method
// (the text-input calls) at once, or at the end of the outermost batch. False when no store holds the text input.
// replace: the composition, or the selection without one, becomes `text`, which stays the composition when `compose`
// (and is not empty); the caret goes to `new_cursor` past the text's end when it is positive, else `new_cursor` from
// its start (setComposingText, commitText).
bool secure_text_store_ime_replace(ConstSlice<u16> text, i32 new_cursor, bool compose) noexcept;
// The text in [start, end) becomes the composition; an empty range ends the composition and keeps its text
// (setComposingRegion, finishComposingText).
bool secure_text_store_ime_region(u32 start, u32 end) noexcept;
// The keyboard's Enter key in a field of lines: the composition ends and keeps its text, then a line break replaces the
// selection, with the caret after it. False when no field holds the text input or the field refuses the break.
bool secure_text_store_ime_break_line() noexcept;
// Removes `before` units before the selection and the composition and `after` units after them, or code points with
// `code_points` (deleteSurroundingText, deleteSurroundingTextInCodePoints). The composition keeps its text.
bool secure_text_store_ime_delete(u32 before, u32 after, bool code_points) noexcept;
bool secure_text_store_ime_select(u32 start, u32 end) noexcept;
// beginBatchEdit (true) and endBatchEdit (false). True while a batch stays open.
bool secure_text_store_ime_batch(bool begin) noexcept;
// The field of the store that holds the window's text input: its target, its scope, the composition (start equal
// to end without one), and whether its text changed since the input connection last had it (`stale`: the client
// changed it itself, which the input method learns only from a restart of the connection).
struct SecureTextImeField {
    TextInputTarget target;
    SecureTextInputScope scope;
    u32 start, end;
    bool stale;
};
bool secure_text_store_ime_field(SecureTextImeField* field) noexcept;
// The input connection has the field's text as it is now: after a restart, or after a key the client applied itself
// (Android's key events: the input method is told of the selection only, as an EditText's key listener does).
bool secure_text_store_ime_known() noexcept;
// The geometry callbacks of the store that holds the window's text input (client pixels; the point rounds to the
// nearest position). False without one, or when its owner gives none.
bool secure_text_store_ime_geometry(SecureTextStoreGeometry* geometry) noexcept;
bool secure_text_store_ime_range(u32 first, u32 last, SecureTextRect* rectangle, bool* clipped) noexcept;
bool secure_text_store_ime_point(SecureTextPoint point, u32* position, bool* inside) noexcept;

// Binding a different windowless field rebuilds the TSF context. This ends any
// prior composition and makes the new ITfInputScope value current.
bool secure_text_store_bind(SecureTextStore* store, SecureEdit* edit, SecureTextInputScope scope) noexcept;
bool secure_text_store_bind_target(SecureTextStore* store, TextInputTarget target, SecureTextInputScope scope) noexcept;
void secure_text_store_unbind(SecureTextStore* store) noexcept;
void secure_text_store_set_window_focus(SecureTextStore* store, bool focused) noexcept;

// Compare the bound SecureEdit with the last state observed by TSF and emit
// external text/selection notifications. Mutations initiated by TSF update the
// observation internally and are never echoed back to its sink.
void secure_text_store_synchronize(SecureTextStore* store) noexcept;
void secure_text_store_notify_layout(SecureTextStore* store) noexcept;
bool secure_text_store_composition(const SecureTextStore& store,
                                   SecureTextComposition* composition) noexcept;
// Whether a composition is active; false without a store. Skips the span copy.
bool secure_text_store_composing(const SecureTextStore& store) noexcept;

} // namespace maicord
