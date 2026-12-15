#pragma once
#include "maicord/ui/text/edit_menu.hpp"
namespace maicord::app_detail {
bool application_composer_edit_command(TextEditCommand command) noexcept;
// spell_offset: model byte offset under the pointer for spelling suggestions;
// the caret when opened from the keyboard.
inline constexpr u32 kComposerEditMenuAtCaret = 0xFFFFFFFFu;
bool application_composer_edit_menu_open(UiRect anchor, u32 spell_offset = kComposerEditMenuAtCaret) noexcept;
bool application_composer_edit_menu_action(u32 action) noexcept;
bool application_composer_edit_menu_synchronize() noexcept;
}
