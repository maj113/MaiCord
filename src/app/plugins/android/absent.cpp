// Android loads no plugin: a plugin is an x86-64 image (src/app/plugins/loader.cpp), which an arm64 phone cannot run.
// Its runtime, its hooks, menus, surfaces, commands and settings dialog are not built (rules/android.txt),
// and these answers stand in for them as for a client with no plugin enabled. Settings shows no Plugins page
// (settings_panel_touch) and a plugin's catalog link is refused (src/app/packages/link.cpp). The catalog of effects and
// themes stays: its plugin steps meet a runtime that never opens and an image that never loads.
#include "../pipeline_host.hpp"
#include "../plugins.hpp"
#include "../settings_dialog.hpp"
#include "../surface_host.hpp"
#include "../../chat/messages/interaction.hpp"
#include "../../settings/settings.hpp"
#include "../../shell/state.hpp"
#include "maicord/app/plugins/binding.hpp"
#include "maicord/app/plugins/call_ledger.hpp"
#include "maicord/app/plugins/consent.hpp"
#include "maicord/app/plugins/loader.hpp"
#include "maicord/app/plugins/ui.hpp"

namespace maicord {

PluginLoadResult plugin_image_load(PluginImage*, const PluginDirectory&, const ConstSlice<wchar_t>&, u64,
                                   const u8*) noexcept {
    return {PluginLoadError::machine, {}, 0, 0};
}
PluginLoadResult plugin_image_unload(PluginImage*) noexcept { return {}; }
PluginLoadResult plugin_runtime_open(PluginRuntime*, ConstSlice<wchar_t>, ConstSlice<wchar_t>,
                                     PluginCallLedger*) noexcept {
    return {PluginLoadError::machine, {}, 0, 0};
}
PluginLoadResult plugin_runtime_close(PluginRuntime*) noexcept { return {}; }
PluginEnableResult plugin_runtime_enable(PluginRuntime*, ConstSlice<wchar_t>, u64, u32, const u8*) noexcept {
    PluginEnableResult result{};
    result.error = PluginEnableError::load;
    result.load.error = PluginLoadError::machine;
    return result;
}
bool plugin_runtime_disable(PluginRuntime*, PluginBinding*) noexcept { return true; }
bool plugin_runtime_keep_state(PluginRuntime*, const PluginBinding*) noexcept { return false; }
u64 plugin_runtime_poll(PluginRuntime*, u64) noexcept { return 0; }
PluginConsentRequest plugin_consent_request(const PluginImage&, Utf8View (&)[MC_NETWORK_HOSTS_MAX]) noexcept {
    return {};
}
bool plugin_call_ledger_open(PluginCallLedger*, const wchar_t*, PluginCallMarker*) noexcept {
    return false;
}
void plugin_call_ledger_close(PluginCallLedger*) noexcept {}
bool plugin_call_watchdog_start(PluginCallLedger*) noexcept { return false; }

u32 plugin_ui_revision() noexcept { return 0; }
u32 plugin_command_index_json(Slice<char>) noexcept { return 0; }
u32 plugin_command_count() noexcept { return 0; }
PluginCommandResult plugin_command_run(u64, u64, u64, u64, Utf8View, Slice<u32>) noexcept {
    return {PluginCommandOutcome::gone, 0, 0, {}};
}
bool plugin_banner_current(PluginBannerView*) noexcept { return false; }
bool plugin_banner_resolve(bool) noexcept { return false; }
bool plugin_host_local_notice(u64, Utf8View, u64*) noexcept { return false; }
void plugin_host_toast(u64, Utf8View, u32) noexcept {}

}

namespace maicord::app_detail {

void application_plugins_account_scope_invalidated() noexcept {
    plugin_ui_scope_invalidate(&g_app.plugin_account_scope_serial);
    application_settings_choice_account_invalidated();
    if (g_app.popup_scene.active &&
        (g_app.popup_owner_kind == PopupOwnerKind::channel ||
         g_app.popup_owner_kind == PopupOwnerKind::private_channel || g_app.popup_owner_kind == PopupOwnerKind::guild))
        dismiss_popup();
}
u32 application_plugins_menu_items(ApplicationPluginMenuSurface, u64, Slice<PopupItem>, u64,
                                   const ApplicationPluginMenuExtra*) noexcept {
    return 0;
}
bool application_plugins_menu_bind() noexcept { return true; }
void application_plugins_menu_dismissed() noexcept {}
bool application_plugins_menu_action(u32) noexcept { return false; }
bool application_plugins_menu_action_id(u32) noexcept { return false; }
bool application_plugins_compose(bool* handled) noexcept {
    *handled = false;
    return true;
}
Utf8View application_plugins_composer_notice() noexcept { return {}; }
bool application_plugins_keybind_input(UiInputKind, u32, bool) noexcept { return false; }
bool application_plugins_surface_hit(float, float, ApplicationPluginSurfaceHit*) noexcept { return false; }
bool application_plugins_surface_click(float, float) noexcept { return false; }
bool application_plugins_surface_hover(float, float) noexcept { return false; }
bool application_plugins_hover_activate(u32, u64) noexcept { return false; }
Utf8View application_plugins_hover_label(u32) noexcept { return {}; }

void application_plugins_pipeline_gateway(const GatewayClientEvent&, ConstSlice<u8>) noexcept {}
void application_plugins_poll() noexcept {}
u32 application_plugins_wait_timeout(u64) noexcept { return INFINITE; }
bool application_plugins_message_click(const WindowEvent&, bool, u32) noexcept { return false; }
bool application_plugins_typing_suppressed(u64) noexcept { return false; }
bool application_plugins_take_suppress_embeds() noexcept { return false; }
void application_plugins_own_removal(PluginOwnRemoval, u64) noexcept {}

void application_plugin_surfaces_prepare() noexcept {}
bool application_plugin_surfaces_stale() noexcept { return false; }
void application_plugin_surfaces_rendered() noexcept {}
void application_plugin_surfaces_hover(u64) noexcept {}
bool application_plugin_surfaces_activate(u64, const PluginSurfaceTarget&, u64) noexcept { return false; }
bool application_plugin_surfaces_text_click(const MessageTextHit&) noexcept { return false; }

bool application_plugin_settings_open(PluginBinding*) noexcept { return false; }
bool application_plugin_settings_active() noexcept { return false; }
void application_plugin_settings_close(bool) noexcept {}
void application_plugin_settings_release() noexcept {}
bool application_plugin_settings_synchronize() noexcept { return true; }
SettingsLayer* application_plugin_settings_settings_layer() noexcept { return nullptr; }

}
