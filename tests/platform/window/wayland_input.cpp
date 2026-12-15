#include "maicord/core/shared_library.hpp"
#include "maicord/platform/dbus/file_chooser.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/window/wayland/keymap.hpp"
#include "maicord/platform/window/wayland/uri.hpp"
#include "maicord/platform/window/wayland/xkb.hpp"
#include "wayland_protocols.hpp"
#include "xkb_test_api.hpp"
#include "../../support/test_check.hpp"
#include "../../../src/platform/window/wayland/backend.hpp"

// The Wayland backend against the real libraries (src/platform/window/wayland): the generated protocol tables against
// libwayland-client's own, the key table over real xkb keymaps (US, German, French, Dvorak, Russian, Japanese), and the
// file URIs another client drops.
// The first two need libwayland-client and libxkbcommon with xkeyboard-config; without them they report SKIP.

namespace maicord {
namespace {

using namespace wayland;
using dbus::file_uri_to_path;

bool text_equal(const char* left, const char* right) noexcept {
    if (!left || !right) return left == right;
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

bool path_of(const char* uri, const char* expected) noexcept {
    char output[64];
    return file_uri_to_path(uri, c_string_length(uri), output, sizeof(output)) && text_equal(output, expected);
}

bool rejected(const char* uri) noexcept {
    char output[64];
    return !file_uri_to_path(uri, c_string_length(uri), output, sizeof(output));
}

bool wide_equals(const DroppedFiles* files, u32 index, const wchar_t* expected) noexcept {
    wchar_t buffer[128];
    const u32 length = dropped_files_path(files, index, Slice<wchar_t>{buffer, 128});
    u32 expected_length = 0;
    while (expected[expected_length]) ++expected_length;
    if (length != expected_length) return false;
    for (u32 i = 0; i < length; ++i)
        if (buffer[i] != expected[i]) return false;
    return true;
}

void test_uri() noexcept {
    check(path_of("file:///a%20b", "/a b") && path_of("file:///%C3%A9", "/\xC3\xA9") && path_of("file:///%2f%2F", "///"),
          "percent decoding");
    check(rejected("file:///%zz") && rejected("file:///%4") && rejected("file:///a%") && rejected("file:///%00"),
          "malformed and NUL escapes are refused");
    char output[8];
    check(!file_uri_to_path("file:///0123456789", 18, output, sizeof(output)), "a result that does not fit is refused");

    check(path_of("file:///tmp/a%20b.txt", "/tmp/a b.txt") && path_of("file://localhost/x/y", "/x/y") && path_of("file:///", "/") &&
              path_of("FILE://LocalHost/up", "/up"),
          "file URIs become local paths");
    check(rejected("http://example.org/x") && rejected("file://otherhost/x") && rejected("file://") && rejected("/tmp/plain") &&
              rejected("file://localhost") && rejected("file:///bad%zz"),
          "other schemes, hosts and malformed URIs are refused");

    const char list[] = "# a comment\r\nfile:///tmp/a%20b.txt\r\n\r\nfile://otherhost/skipped\nfile:///tmp/c%C3%A9.png\nhttp://nope\n";
    DroppedFiles* files = uri_list_files(reinterpret_cast<const u8*>(list), sizeof(list) - 1);
    check(files && dropped_files_count(files) == 2 && wide_equals(files, 0, L"/tmp/a b.txt") &&
              wide_equals(files, 1, L"/tmp/c\u00E9.png"),
          "a uri-list gives its local files, comments, blank lines and remote hosts skipped");
    wchar_t small[4];
    check(dropped_files_path(files, 0, Slice<wchar_t>{small, 4}) == 0, "a path that does not fit gives nothing");
    dropped_files_release(files);

    const char gnome[] = "copy\nfile:///tmp/g.txt\nfile:///tmp/h.txt";
    files = uri_list_files(reinterpret_cast<const u8*>(gnome), sizeof(gnome) - 1);
    check(files && dropped_files_count(files) == 2 && wide_equals(files, 0, L"/tmp/g.txt") && wide_equals(files, 1, L"/tmp/h.txt"),
          "GNOME's list skips its leading copy line");
    dropped_files_release(files);
    const char cut[] = "cut\r\nfile:///x";
    files = uri_list_files(reinterpret_cast<const u8*>(cut), sizeof(cut) - 1);
    check(files && dropped_files_count(files) == 1, "and its cut line");
    dropped_files_release(files);

    const char none[] = "# nothing\nhttp://a\n";
    check(uri_list_files(reinterpret_cast<const u8*>(none), sizeof(none) - 1) == nullptr && uri_list_files(nullptr, 0) == nullptr,
          "a list without a local file gives none");

    // More lines than a drop holds: the first kMaxDroppedFiles.
    static char many[400 * 16];
    u32 used = 0;
    for (u32 i = 0; i < 300; ++i) {
        const char line[] = "file:///f";
        for (const char c : line)
            if (c) many[used++] = c;
        many[used++] = static_cast<char>('0' + i % 10);
        many[used++] = '\n';
    }
    files = uri_list_files(reinterpret_cast<const u8*>(many), used);
    check(files && dropped_files_count(files) == kMaxDroppedFiles, "a drop holds at most kMaxDroppedFiles files");
    dropped_files_release(files);
}

u32 signature_arguments(const char* signature) noexcept {
    u32 count = 0;
    for (; *signature; ++signature)
        count += !((*signature >= '0' && *signature <= '9') || *signature == '?');
    return count;
}

bool same_messages(const Message* ours, const Message* theirs, int count) noexcept {
    for (int i = 0; i < count; ++i) {
        if (!text_equal(ours[i].name, theirs[i].name) || !text_equal(ours[i].signature, theirs[i].signature))
            return false;
        const u32 arguments = signature_arguments(ours[i].signature);
        for (u32 j = 0; j < arguments; ++j) {
            const Interface* a = ours[i].types ? ours[i].types[j] : nullptr;
            const Interface* b = theirs[i].types ? theirs[i].types[j] : nullptr;
            if ((a == nullptr) != (b == nullptr) || (a && !text_equal(a->name, b->name))) return false;
        }
    }
    return true;
}

const Message* find_message(const Interface& interface, bool request, const char* name) noexcept {
    const Message* messages = request ? interface.methods : interface.events;
    const int count = request ? interface.method_count : interface.event_count;
    for (int i = 0; i < count; ++i)
        if (text_equal(messages[i].name, name)) return &messages[i];
    return nullptr;
}

void test_protocol_tables() noexcept {
    // What the other tables can be compared with by hand.
    check(wl_registry_interface.method_count == 1 && text_equal(wl_registry_interface.methods[0].signature, "usun"),
          "wl_registry.bind carries the interface name and version");
    const Message* title = find_message(xdg_toplevel_interface, true, "set_title");
    check(title && text_equal(title->signature, "s"), "xdg_toplevel.set_title");
    const Message* surface = find_message(xdg_wm_base_interface, true, "get_xdg_surface");
    check(surface && text_equal(surface->signature, "no") && surface->types[0] == &xdg_surface_interface &&
              surface->types[1] == &wl_surface_interface,
          "xdg_wm_base.get_xdg_surface names its interfaces");
    const Message* shape = find_message(wp_cursor_shape_manager_v1_interface, true, "get_tablet_tool_v2");
    check(shape && shape->types[1] == &zwp_tablet_tool_v2_interface, "cursor-shape reaches the tablet tool");
    const Message* since = find_message(wl_pointer_interface, false, "axis_value120");
    check(since && text_equal(since->signature, "8ui"),
          "wl_pointer.axis_value120 is since version 8");
    check(g_protocol_interface_count >= 55, "all protocols are generated");

    // The core tables against the ones libwayland-client carries.
    SharedLibrary library{};
    if (!shared_library_open(&library, "libwayland-client.so.0")) {
        test_write_line("SKIP protocol tables against libwayland-client: not installed");
        return;
    }
    u32 compared = 0;
    for (u32 i = 0; i < g_protocol_interface_count; ++i) {
        const Interface& ours = *g_protocol_interfaces[i];
        char symbol[96];
        u32 length = 0;
        const char* const parts[] = {ours.name, "_interface"};
        for (const char* part : parts)
            for (; *part && length + 1 < sizeof(symbol); ++part)
                symbol[length++] = *part;
        symbol[length] = 0;
        const Interface* theirs = static_cast<const Interface*>(dlsym(library.handle, symbol));
        if (!theirs) continue;
        ++compared;
        const int requests = minimum(ours.method_count, theirs->method_count);
        const int events = minimum(ours.event_count, theirs->event_count);
        // A newer library may add messages; the ones both know are the same, in the same order.
        if (!text_equal(ours.name, theirs->name) || !same_messages(ours.methods, theirs->methods, requests) ||
            !same_messages(ours.events, theirs->events, events)) {
            check(false, "generated table differs from libwayland-client's");
            test_write_line(ours.name);
        }
    }
    check(compared >= 20, "the core interfaces were compared with libwayland-client's");
    shared_library_close(&library);
}

struct Layout {
    XkbKeymap* keymap;
    XkbState* state;
};

Layout make_layout(const XkbApi& api, XkbContext* context, const char* layout, const char* variant) noexcept {
    const XkbRuleNames names{"evdev", "pc105", layout, variant, nullptr};
    Layout result{};
    const XkbTestApi* extra = xkb_test_api();
    result.keymap = extra ? extra->keymap_new_from_names(context, &names, 0) : nullptr;
    if (result.keymap) result.state = api.state_new(result.keymap);
    return result;
}

void release_layout(const XkbApi& api, Layout* layout) noexcept {
    if (layout->state) api.state_unref(layout->state);
    if (layout->keymap) api.keymap_unref(layout->keymap);
}

struct Press {
    Key key;
    u32 text;
};

Press press(const XkbApi& api, const Layout& layout, u32 evdev, const char* modifier = nullptr) noexcept {
    u32 mask = 0;
    if (modifier) {
        const u32 index = api.keymap_mod_get_index(layout.keymap, modifier);
        if (index != kXkbModifierInvalid) mask = 1u << index;
    }
    api.state_update_mask(layout.state, mask, 0, 0, 0, 0, 0);
    u32 active = 0;
    Press result{};
    result.key = xkb_key_for(api, layout.keymap, layout.state, evdev, &active);
    result.text = api.state_key_get_utf32(layout.state, evdev + kEvdevToXkb);
    return result;
}

void test_xkb_layouts() noexcept {
    const XkbApi* api = xkb_api();
    XkbContext* context = api ? api->context_new(0) : nullptr;
    if (!context) {
        test_write_line("SKIP xkb layouts: libxkbcommon is not installed");
        return;
    }
    api->context_set_log_level(context, kXkbLogLevelCritical);
    Layout us = make_layout(*api, context, "us", nullptr);
    if (!us.keymap) {
        test_write_line("SKIP xkb layouts: no keyboard layout data (xkeyboard-config)");
        api->context_unref(context);
        return;
    }
    Layout de = make_layout(*api, context, "de", nullptr);
    Layout fr = make_layout(*api, context, "fr", nullptr);
    Layout dvorak = make_layout(*api, context, "us", "dvorak");
    Layout ru = make_layout(*api, context, "ru", nullptr);
    check(de.keymap && fr.keymap && dvorak.keymap && ru.keymap, "layouts compile");
    if (de.keymap && fr.keymap && dvorak.keymap && ru.keymap) {
        Press p = press(*api, us, 30);
        check(p.key == 'A' && p.text == 'a', "xkb us a");
        p = press(*api, us, 30, "Control");
        check(p.key == 'A' && p.text == 0x01, "xkb us ctrl+a types the control code");
        p = press(*api, us, 111);
        check(p.key == key::del && p.text == 0x7F && !is_message_character(p.text), "xkb delete types no text");
        p = press(*api, us, 79);
        check(p.key == key::end, "xkb keypad 1 without Num Lock is End");
        p = press(*api, us, 79, "Mod2");
        check(p.key == key::numpad1 && p.text == '1', "xkb keypad 1 with Num Lock");
        p = press(*api, de, 21);
        check(p.key == 'Z' && p.text == 'z', "xkb de y position types z");
        p = press(*api, de, 26);
        check(p.key == key::left_bracket && p.text == 0xFC, "xkb de u-umlaut");
        p = press(*api, fr, 2);
        check(p.key == '1' && p.text == '&', "xkb fr digit row unshifted");
        p = press(*api, dvorak, 12);
        check(p.key == key::left_bracket && p.text == '[', "xkb dvorak left bracket");
        p = press(*api, ru, 30);
        check(p.key == 'A' && p.text == 0x444, "xkb ru ef on the a key");
    }
    release_layout(*api, &us);
    release_layout(*api, &de);
    release_layout(*api, &fr);
    release_layout(*api, &dvorak);
    release_layout(*api, &ru);
    api->context_unref(context);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_wayland_input_entry) {
    maicord::test_protocol_tables();
    maicord::test_xkb_layouts();
    maicord::test_uri();
    maicord::test_exit(maicord::g_failures, "wayland_input");
}
