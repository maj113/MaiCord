// Input on Android: the activity's input queue, attached to the main thread's looper, becomes WindowEvents in the
// ring. Every contact of a touch screen is a touch event of its own, its history (the samples between two frames)
// included; a mouse stays a pointer. The activity glue turns touches into gestures (src/app/android).
#include "backend.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/os/wait.hpp"

namespace maicord::android_window {
namespace {

u8 modifiers_of(i32 meta) noexcept {
    return static_cast<u8>(((meta & kMetaCtrl) ? mod_ctrl : 0) | ((meta & kMetaAlt) ? mod_alt : 0) |
                           ((meta & kMetaShift) ? mod_shift : 0) | ((meta & kMetaMeta) ? mod_super : 0) |
                           ((meta & kMetaCapsLock) ? mod_caps : 0) | ((meta & kMetaNumLock) ? mod_num : 0));
}

u32 event_ms(i64 nanoseconds) noexcept { return static_cast<u32>(nanoseconds / 1'000'000); }

void add_touch(EventType type, const AInputEvent* motion, size_t pointer, size_t history) noexcept {
    const bool now = history == static_cast<size_t>(-1);
    const i64 time = now ? AMotionEvent_getEventTime(motion) : AMotionEvent_getHistoricalEventTime(motion, history);
    WindowEvent& event = ring_add(type, event_ms(time));
    event.modifiers = g.modifiers;
    event.touch.x = now ? AMotionEvent_getX(motion, pointer) : AMotionEvent_getHistoricalX(motion, pointer, history);
    event.touch.y = now ? AMotionEvent_getY(motion, pointer) : AMotionEvent_getHistoricalY(motion, pointer, history);
    event.touch.id = static_cast<u32>(AMotionEvent_getPointerId(motion, pointer));
    event.touch.time_ns = time;
}

void add_touches(const AInputEvent* motion, i32 action) noexcept {
    const i32 kind = action & kMotionActionMask;
    const size_t index = static_cast<size_t>(action) >> kMotionActionPointerIndexShift;
    const size_t count = AMotionEvent_getPointerCount(motion);
    switch (kind) {
    case kMotionActionDown:
    case kMotionActionPointerDown:
        add_touch(EventType::touch_down, motion, kind == kMotionActionDown ? 0 : index, static_cast<size_t>(-1));
        return;
    case kMotionActionUp:
    case kMotionActionPointerUp:
        add_touch(EventType::touch_up, motion, kind == kMotionActionUp ? 0 : index, static_cast<size_t>(-1));
        return;
    case kMotionActionCancel:
        for (size_t pointer = 0; pointer < count; ++pointer)
            add_touch(EventType::touch_cancel, motion, pointer, static_cast<size_t>(-1));
        return;
    case kMotionActionMove: {
        const size_t history = AMotionEvent_getHistorySize(motion);
        for (size_t sample = 0; sample <= history; ++sample)
            for (size_t pointer = 0; pointer < count; ++pointer)
                add_touch(EventType::touch_move, motion, pointer, sample == history ? static_cast<size_t>(-1) : sample);
        return;
    }
    // Touch exploration: the finger's hover (the system holds its touches) goes to the accessibility listener.
    case kMotionActionHoverEnter:
    case kMotionActionHoverMove:
    case kMotionActionHoverExit:
        if (g.explore)
            g.explore(AMotionEvent_getX(motion, 0), AMotionEvent_getY(motion, 0), kind == kMotionActionHoverExit);
        return;
    default: return;
    }
}

u8 buttons_of(i32 state) noexcept {
    return static_cast<u8>(((state & kMotionButtonPrimary) ? pointer_button_bit(PointerButton::left) : 0) |
                           ((state & kMotionButtonSecondary) ? pointer_button_bit(PointerButton::right) : 0) |
                           ((state & kMotionButtonTertiary) ? pointer_button_bit(PointerButton::middle) : 0));
}

void add_mouse(const AInputEvent* motion, i32 action) noexcept {
    const i32 kind = action & kMotionActionMask;
    const u32 time = event_ms(AMotionEvent_getEventTime(motion));
    const float x = AMotionEvent_getX(motion, 0), y = AMotionEvent_getY(motion, 0);
    static u8 held;
    const u8 buttons = buttons_of(AMotionEvent_getButtonState(motion));
    if (kind == kMotionActionScroll) {
        WindowEvent& event = ring_add(EventType::wheel, time);
        event.modifiers = g.modifiers;
        event.wheel = {x, y, static_cast<i32>(AMotionEvent_getAxisValue(motion, kMotionAxisHorizontalScroll, 0) * 120),
                       static_cast<i32>(AMotionEvent_getAxisValue(motion, kMotionAxisVerticalScroll, 0) * 120)};
        return;
    }
    if (kind == kMotionActionHoverExit) {
        ring_add(EventType::pointer_leave, time);
        return;
    }
    if (kind != kMotionActionHoverMove && kind != kMotionActionMove && kind != kMotionActionButtonPress &&
        kind != kMotionActionButtonRelease)
        return;
    for (u8 button = 0; button < 3; ++button) {
        const u8 bit = pointer_button_bit(static_cast<PointerButton>(button));
        if ((held ^ buttons) & bit) {
            WindowEvent& event = ring_add((buttons & bit) ? EventType::pointer_down : EventType::pointer_up, time);
            event.modifiers = g.modifiers;
            event.button = button;
            event.pointer = {x, y, buttons};
        }
    }
    if (held == buttons) {
        WindowEvent& event = ring_add(EventType::pointer_move, time);
        event.pointer = {x, y, buttons};
    }
    held = buttons;
}

// The keys a text field and the shortcuts need; letters and digits are their ASCII codes, as on Windows.
Key key_of(i32 code) noexcept {
    if (code >= kKeycodeA && code <= kKeycodeZ) return static_cast<Key>('A' + (code - kKeycodeA));
    if (code >= kKeycode0 && code <= kKeycode9) return static_cast<Key>('0' + (code - kKeycode0));
    switch (code) {
    case kKeycodeDel: return key::backspace;
    case kKeycodeForwardDel: return key::del;
    case kKeycodeEnter: return key::enter;
    case kKeycodeTab: return key::tab;
    case kKeycodeEscape: return key::escape;
    case kKeycodeSpace: return key::space;
    case kKeycodeDpadLeft: return key::left;
    case kKeycodeDpadRight: return key::right;
    case kKeycodeDpadUp: return key::up;
    case kKeycodeDpadDown: return key::down;
    case kKeycodeMoveHome: return key::home;
    case kKeycodeMoveEnd: return key::end;
    case kKeycodePageUp: return key::page_up;
    case kKeycodePageDown: return key::page_down;
    default: return key::none;
    }
}

// The character a key types with its meta state: KeyCharacterMap.get through JNI (the NDK has no key character map).
// The map of the last keyboard is kept.
u32 key_character(const AInputEvent* key_event, i32 code, i32 meta) noexcept {
    static jmethodID get;
    static jobject map;
    static i32 map_device;
    JniScope jni;
    const i32 device = AInputEvent_getDeviceId(key_event);
    // The virtual keyboard of injected keys is device -1 (KeyCharacterMap.VIRTUAL_KEYBOARD).
    if (!map || device != map_device) {
        jobject loaded = jni.call_static("android/view/KeyCharacterMap", "load", "(I)Landroid/view/KeyCharacterMap;",
                                         device);
        if (!loaded || !jni.ok()) return 0;
        jni_drop(jni.env, &map);
        map = jni_global(jni, loaded);
        map_device = device;
    }
    const jint character = jni.call_cached<jint>(get, map, "android/view/KeyCharacterMap", "get", "(II)I", code, meta);
    return !jni.ok() || character < 0x20 ? 0 : static_cast<u32>(character);
}

// False leaves the key to the system: Back, and every key that is no WindowEvent and types no character (volume,
// media, camera and brightness keys: the system changes the volume and shows its panel).
bool add_key(const AInputEvent* key_event) noexcept {
    const i32 code = AKeyEvent_getKeyCode(key_event);
    if (code == kKeycodeBack) return false;
    const i32 action = AKeyEvent_getAction(key_event);
    if (action != kKeyActionDown && action != kKeyActionUp) return true;
    const i32 meta = AKeyEvent_getMetaState(key_event);
    g.modifiers = modifiers_of(meta);
    const u32 time = event_ms(AKeyEvent_getEventTime(key_event));
    bool used = false;
    if (const Key key_code = key_of(code)) {
        WindowEvent& event = ring_add(action == kKeyActionDown ? EventType::key_down : EventType::key_up, time);
        event.modifiers = g.modifiers;
        event.flags = AKeyEvent_getRepeatCount(key_event) > 0 ? ev_repeat : 0;
        event.key.key = key_code;
        used = true;
    }
    if (action == kKeyActionDown && !(g.modifiers & (mod_ctrl | mod_alt)))
        if (u32 character = key_character(key_event, code, meta)) {
            // A character beyond the BMP is its two UTF-16 units.
            if (character > 0xFFFF) {
                character -= 0x10000;
                ring_add(EventType::character, time).character.unit = 0xD800 + (character >> 10);
                character = 0xDC00 + (character & 0x3FF);
            }
            ring_add(EventType::character, time).character.unit = character;
            used = true;
        }
    return used;
}

int read_queue(int, int, void*) noexcept {
    AInputEvent* event = nullptr;
    bool added = false;
    while (g.queue && AInputQueue_getEvent(g.queue, &event) >= 0) {
        // The input method may take a key first (its own answer comes back through the queue).
        if (AInputQueue_preDispatchEvent(g.queue, event)) continue;
        bool handled = true;
        if (AInputEvent_getType(event) == kInputEventKey) {
            handled = add_key(event);
        } else if (AInputEvent_getType(event) == kInputEventMotion) {
            const i32 action = AMotionEvent_getAction(event);
            g.modifiers = modifiers_of(AMotionEvent_getMetaState(event));
            if (AInputEvent_getSource(event) == kInputSourceMouse) add_mouse(event, action);
            else add_touches(event, action);
        }
        AInputQueue_finishEvent(g.queue, event, handled ? 1 : 0);
        added = true;
    }
    if (added) loop_wake();
    return 1;
}

} // namespace

} // namespace maicord::android_window

namespace maicord {

using namespace android_window;

void window_android_set_input_queue(AInputQueue* queue) noexcept {
    if (g.queue) AInputQueue_detachLooper(g.queue);
    g.queue = queue;
    if (queue)
        AInputQueue_attachLooper(queue, ALooper_forThread(), kLooperPollCallback, read_queue, nullptr);
}

void window_android_input_queue_destroyed(AInputQueue* queue) noexcept {
    if (queue == g.queue) window_android_set_input_queue(nullptr);
}

} // namespace maicord
