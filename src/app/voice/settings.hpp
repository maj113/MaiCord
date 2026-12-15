#pragma once
#include "../settings/catalog.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/ui/settings/scene.hpp"

namespace maicord::app_detail {
bool application_voice_settings_project(SettingBinding binding, UiSettingsControl* control,
                                        UiSettingsControlPresentation* presentation) noexcept;
bool application_voice_settings_activate(SettingBinding binding, bool checked, u32 choice, bool commit) noexcept;
// The voice page became visible or hidden: opens the microphone for the meter. On Android only with its permission,
// which the page asks for the first time it opens (src/app/android/permissions.hpp).
void application_voice_settings_visible(bool visible) noexcept;
#if defined(__ANDROID__)
// The microphone's permission came while the page shows: its meter opens the microphone now.
void application_voice_settings_microphone_granted() noexcept;
#endif
// One meter entry per projected control (kUiSettingsNoMeter except the sensitivity slider).
const u16* application_voice_settings_meters(ConstSlice<UiSettingsControl> controls) noexcept;
bool application_voice_settings_recording() noexcept;
// While recording a push-to-talk shortcut, takes the next key; true when consumed.
bool application_voice_settings_capture(UiInputKind kind, u32 code) noexcept;
void application_voice_settings_tick() noexcept;
}
