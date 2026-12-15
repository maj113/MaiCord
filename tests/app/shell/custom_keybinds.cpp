#include "maicord/app/shell/shortcut_registry.hpp"
#include "maicord/platform/window/key.hpp"

namespace maicord {

// Issue 25: the Keybinds page records the middle and side mouse buttons, and the check refused every one of them
// ("That key can't be used for a keybind."). The keybinds file is checked again entry by entry when it loads.
void test_custom_keybind_buttons(void (*check)(bool, const char*) noexcept) noexcept {
    CustomKeybinds keybinds{};
    check(custom_keybinds_add(&keybinds, {CustomKeybindAction::toggle_mute, {key::xbutton1, 0}}),
          "Mouse 4 alone toggles mute");
    check(custom_keybinds_add(&keybinds, {CustomKeybindAction::toggle_deafen, {key::xbutton2, shortcut_ctrl}}),
          "Ctrl+Mouse 5 toggles deafen");
    check(custom_keybinds_add(&keybinds, {CustomKeybindAction::toggle_streamer_mode, {key::mbutton, 0}}),
          "the middle button toggles Streamer Mode");
    u8 record[kCustomKeybindsMaximumBytes];
    const u32 bytes = custom_keybinds_encode(keybinds, {record, sizeof(record)});
    CustomKeybinds loaded{};
    check(custom_keybinds_decode({record, bytes}, &loaded) && loaded.count == 3 &&
              loaded.items[0].chord.key == key::xbutton1 && loaded.items[1].chord.key == key::xbutton2 &&
              loaded.items[1].chord.modifiers == shortcut_ctrl && loaded.items[2].chord.key == key::mbutton,
          "the mouse keybinds load back from the keybinds file");
}

} // namespace maicord
