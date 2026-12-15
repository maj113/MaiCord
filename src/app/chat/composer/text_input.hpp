#pragma once
#include "maicord/core/base.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/ui/core/geometry.hpp"

#include "maicord/platform/window/event.hpp"
#if defined(__ANDROID__)
#include "../../android/editor_info.hpp"
#endif
namespace maicord::app_detail {
bool application_composer_text_input_synchronize() noexcept;
void application_composer_text_input_notify_layout() noexcept;
void application_composer_text_input_suspend() noexcept;
void application_composer_text_input_release() noexcept;
bool application_composer_text_input_filter(const WindowEvent& event) noexcept;
bool application_composer_text_input_composing() noexcept;
// Client-DIP bounds of bytes [begin, end) of the edit that owns native text
// input, when its text equals text (UI Automation text ranges).
bool application_composer_text_input_range_bounds(Utf8View text, u32 begin, u32 end, UiRect* output) noexcept;
#if defined(__ANDROID__)
// The soft keyboard's kind of the field that holds the text input through this store (src/app/android/adapter.cpp):
// the composer's message; a Settings editor's one line or lines; one line for the forward dialog's caption and the
// profile's message; else a search field (Settings', the store page's, the forward dialog's, the quick switcher's,
// the friends', the expression keyboard's and the messages'). Only while this store holds the text input.
ImeField application_composer_text_input_field() noexcept;
// Whether that field lies on the touch shell's pages (the message, the friends' and the messages' search, the
// expression keyboard's search), not on a dialog over them (forward, the quick switcher, Settings, a profile).
bool application_composer_text_input_page() noexcept;
#endif
}
