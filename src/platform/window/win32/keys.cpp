// Key state on Windows: what the calling thread's input state says is down (GetKeyState, as of the message being
// handled), and the physical keys of the whole desktop (GetAsyncKeyState) for GlobalKeys, with the middle and side
// mouse buttons from the mouse's raw input.
#include "maicord/core/module.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/core/win32_user.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/window/global_keys.hpp"
#include "maicord/platform/window/win32.hpp"

namespace maicord {
namespace {

// The middle and side buttons held, bit (key - key::mbutton), as the mouse's raw input reported them while the watch
// is set. A button's raw input arrives before GetAsyncKeyState changes, so these bits are the input's own.
u32 g_buttons;
// The message-only window of the button thread, once that thread runs (it runs until the process ends), and the
// window whose loop a change wakes (the button thread's only).
HWND g_button_sink;
HWND g_button_target;
constexpr UINT kButtonsWatchMessage = kWindowMessageApp;
constexpr wchar_t kButtonSinkClass[] = L"MaiCordButtons";

u32 buttons_after(u32 held, USHORT flags) noexcept {
    if (flags & RI_MOUSE_MIDDLE_BUTTON_DOWN) held |= 1u;
    if (flags & RI_MOUSE_MIDDLE_BUTTON_UP) held &= ~1u;
    if (flags & RI_MOUSE_BUTTON_4_DOWN) held |= 2u;
    if (flags & RI_MOUSE_BUTTON_4_UP) held &= ~2u;
    if (flags & RI_MOUSE_BUTTON_5_DOWN) held |= 4u;
    if (flags & RI_MOUSE_BUTTON_5_UP) held &= ~4u;
    return held;
}

// Each move also brings WM_INPUT here: this thread wakes for it, and the target's loop wakes only for a button.
// DefWindowProcW frees the input's data.
LRESULT CALLBACK button_sink(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    if (message == WM_INPUT && g_button_target) {
        struct {
            RAWINPUTHEADER header;
            RAWMOUSE mouse;
        } input;
        UINT bytes = sizeof(input);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &bytes, sizeof(input.header)) !=
                ~0u &&
            input.header.dwType == RIM_TYPEMOUSE) {
            const u32 held = __atomic_load_n(&g_buttons, __ATOMIC_RELAXED);
            const u32 next = buttons_after(held, input.mouse.usButtonFlags);
            if (next != held) {
                __atomic_store_n(&g_buttons, next, __ATOMIC_RELEASE);
                PostMessageW(g_button_target, WM_NULL, 0, 0);
            }
        }
    }
    if (message == kButtonsWatchMessage) {
        const bool watch = wparam != 0;
        g_button_target = watch ? reinterpret_cast<HWND>(lparam) : nullptr;
        __atomic_store_n(&g_buttons, 0u, __ATOMIC_RELEASE);
        const RAWINPUTDEVICE device{1, 2, static_cast<DWORD>(watch ? RIDEV_INPUTSINK : RIDEV_REMOVE),
                                    watch ? window : nullptr};
        return RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

u32 button_thread(void* ready) noexcept {
    const HINSTANCE module = module_instance();
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = module;
    type.lpfnWndProc = button_sink;
    type.lpszClassName = kButtonSinkClass;
    if (RegisterClassExW(&type) || thread_last_error() == ERROR_CLASS_ALREADY_EXISTS)
        g_button_sink =
            CreateWindowExW(0, kButtonSinkClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, module, nullptr);
    event_set(static_cast<Waitable>(ready));
    MSG message;
    while (g_button_sink && GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

} // namespace

bool window_key_down(Key key_code) noexcept { return (GetKeyState(key_code) & 0x8000) != 0; }

bool window_toggle_state(Key key_code) noexcept { return (GetKeyState(key_code) & 1) != 0; }

u8 window_modifiers() noexcept {
    u32 modifiers = 0;
    if (GetKeyState(key::ctrl) & 0x8000) modifiers |= mod_ctrl;
    if (GetKeyState(key::alt) & 0x8000) modifiers |= mod_alt;
    if (GetKeyState(key::shift) & 0x8000) modifiers |= mod_shift;
    if ((GetKeyState(key::left_super) & 0x8000) || (GetKeyState(key::right_super) & 0x8000))
        modifiers |= mod_super;
    // AltGr is the right Alt together with the Ctrl the system synthesises for it. ctrl and alt stay set: the
    // physical keys, as Windows reports them.
    if ((GetKeyState(key::right_alt) & 0x8000) && (GetKeyState(key::left_ctrl) & 0x8000))
        modifiers |= mod_altgr;
    if (GetKeyState(key::caps_lock) & 1) modifiers |= mod_caps;
    if (GetKeyState(key::num_lock) & 1) modifiers |= mod_num;
    return static_cast<u8>(modifiers);
}

bool window_layout_types_text(Key key_code, u8 modifiers) noexcept {
    BYTE state[256]{};
    if (modifiers & mod_ctrl) state[key::ctrl] = state[key::left_ctrl] = 0x80;
    if (modifiers & (mod_alt | mod_altgr)) state[key::alt] = state[key::right_alt] = 0x80;
    if (modifiers & mod_shift) state[key::shift] = 0x80;
    wchar_t output[4];
    // Flag 4: leave the keyboard's dead-key state untouched.
    const int produced = ToUnicodeEx(key_code, MapVirtualKeyW(key_code, MAPVK_VK_TO_VSC), state, output, 4, 4,
                                     GetKeyboardLayout(0));
    return produced < 0 || (produced > 0 && output[0] >= 0x20);
}

bool global_key_down(Key key_code) noexcept { return (GetAsyncKeyState(key_code) & 0x8000) != 0; }

// The keyboard's raw input (generic desktop page 1, usage 6) goes to the window also in the background
// (RIDEV_INPUTSINK). win32k posts it after the async key state changes (xxxUpdateGlobalsAndSendKeyEvent calls
// UpdateAsyncKeyState before HandleRawInput), so the loop turn that WM_INPUT starts reads the new state. The window
// procedure leaves WM_INPUT to DefWindowProcW, which frees its data. A removal names no window.
bool global_keys_watch(Window window, bool watch) noexcept {
    const RAWINPUTDEVICE device{1, 6, static_cast<DWORD>(watch ? RIDEV_INPUTSINK : RIDEV_REMOVE),
                                watch ? win32_hwnd(window) : nullptr};
    return RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;
}

bool global_button_down(Key key_code) noexcept {
    const u32 bit = static_cast<u32>(key_code) - key::mbutton;
    return bit < 3 && ((__atomic_load_n(&g_buttons, __ATOMIC_ACQUIRE) >> bit) & 1) != 0;
}

// The first watch starts the button thread and waits for its window. The thread then sits in GetMessageW until the
// next watch or removal, which it makes itself: the raw input goes to its window.
bool global_buttons_watch(Window window, bool watch) noexcept {
    if (!g_button_sink && watch) {
        const Waitable ready = event_create(false, false);
        if (!ready) return false;
        if (Thread* thread = thread_start(button_thread, ready, 64 * 1024, nullptr)) {
            wait_one(ready, INFINITE);
            thread_close(thread);
        }
        waitable_close(ready);
    }
    if (!g_button_sink) return !watch;
    return SendMessageW(g_button_sink, kButtonsWatchMessage, watch, reinterpret_cast<LPARAM>(win32_hwnd(window))) != 0;
}

} // namespace maicord
