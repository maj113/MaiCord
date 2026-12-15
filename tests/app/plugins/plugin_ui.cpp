// The actions a plugin takes through the application (tests/fixtures/plugin_ui_fixture.c): only http and https links
// open, and only through the link trust confirmation; copies, toasts, channels and profiles go through the
// application; and a disabled plugin leaves no banner, modal, menu item or command behind.
#include "maicord/app/plugins/binding.hpp"
#include "maicord/app/plugins/dispatch.hpp"
#include "maicord/app/plugins/ui.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/messages/application_commands.hpp"
#include "../../support/test_check.hpp"
#include "plugin_fixture.hpp"
#include "fake_ui_host.hpp"

namespace maicord::plugin_ui_tests {
using namespace plugin_fixture;

constexpr u64 kOwner = 0x4D43525455494658ull;

// The fixture's state block (tests/fixtures/plugin_ui_fixture.c).
struct FixtureState {
    i32 banner_status, modal_status, url_status, copy_status, channel_status, profile_status, bad_status;
    i32 toast_status, toast_flags_status;
    u32 completions;
};

Utf8View view(const char* text) noexcept { return {text, length(text)}; }

plugin_fake_ui::Recorded& host_state = plugin_fake_ui::recorded;

FixtureState* state_of(PluginBinding* binding) noexcept {
    return static_cast<FixtureState*>(binding->ctx.state);
}

PluginMenuTarget target(PluginMenuKind kind) noexcept {
    PluginMenuTarget t{};
    t.kind = kind;
    t.user_id = 11;
    t.channel_id = 22;
    t.guild_id = 33;
    t.message_id = 44;
    return t;
}

u32 collect(const PluginMenuTarget& t, PluginMenuRow (&rows)[8]) noexcept {
    return plugin_menu_collect(t, {rows, 8});
}

char g_json[65536];
u32 g_scratch[16384];
CommandIndex g_index;

const ApplicationCommand* find_command(const char* name) noexcept {
    for (u32 i = 0; i < g_index.command_count; ++i)
        if (same(g_index.commands[i].name, name)) return g_index.commands + i;
    return nullptr;
}

PluginCommandResult run_json(const char* name, const char* options) noexcept {
    const ApplicationCommand* command = find_command(name);
    if (!command) return {PluginCommandOutcome::gone, 0, 0, {}};
    return plugin_command_run(command->application_id, command->id, 77, 88, view(options), {g_scratch, 16384});
}

bool reload_index() noexcept {
    command_index_release(&g_index);
    const u32 bytes = plugin_command_index_json({g_json, sizeof(g_json)});
    return bytes && command_index_decode({g_json, bytes}, &g_index);
}

void test_actions(PluginBinding* binding) noexcept {
    FixtureState& state = *state_of(binding);
    host_state.status = PluginUiStatus::ok;
    run_json("link", "[{\"name\":\"text\",\"type\":3,\"value\":\"https://example.com/a?b=c\"}]");
    check(state.url_status == MC_OK && host_state.urls == 1 && same(view(host_state.url), "https://example.com/a?b=c"),
          "a link goes to the application's trust confirmation");
    host_state.status = PluginUiStatus::busy;
    run_json("link", "[{\"name\":\"text\",\"type\":3,\"value\":\"HTTP://example.com\"}]");
    check(state.url_status == MC_E_BUSY && host_state.urls == 2, "schemes are case-insensitive and statuses map back");
    host_state.status = PluginUiStatus::denied;
    run_json("link", "[{\"name\":\"text\",\"type\":3,\"value\":\"https://example.com\"}]");
    check(state.url_status == MC_E_DENIED, "a refused link reports denied");
    host_state.status = PluginUiStatus::ok;
    const u32 urls = host_state.urls;
    run_json("link", "[{\"name\":\"text\",\"type\":3,\"value\":\"javascript:alert(1)\"}]");
    check(state.url_status == MC_E_INVALID, "only http and https links are opened");
    run_json("link", "[{\"name\":\"text\",\"type\":3,\"value\":\"https://exa mple.com\"}]");
    check(state.url_status == MC_E_INVALID && host_state.urls == urls, "a link with a space is invalid");

    run_json("copy", "[{\"name\":\"text\",\"type\":3,\"value\":\"some text\"}]");
    check(state.copy_status == MC_OK && host_state.copies == 1 && same(view(host_state.copy), "some text"),
          "copying reaches the clipboard through the application");
    check(state.toast_status == MC_OK && host_state.toasts == 1 && same(view(host_state.toast), "some text") &&
              host_state.toast_tone == MC_TONE_ACCENT && state.toast_flags_status == MC_E_INVALID,
          "a toast reaches the application's host; flags must stay zero");

    run_json("goto", "[{\"name\":\"where\",\"type\":7,\"value\":\"4242\"},{\"name\":\"who\",\"type\":6,\"value\":\"9\"}]");
    check(state.channel_status == MC_OK && host_state.channel == 4242 && state.profile_status == MC_OK &&
              host_state.user == 9 && host_state.guild == 55 && state.bad_status == MC_E_INVALID,
          "channels and profiles open through the application; an unknown target is invalid");
}

void test_disable(PluginRuntime* runtime, PluginBinding* binding, u32 revision) noexcept {
    host_state.accept_modal = true;
    run_json("banner", "[]");
    run_json("confirm", "[]");
    const u32 closes = host_state.modal_closes, changes = host_state.banner_changes;
    PluginBannerView shown{};
    check(plugin_banner_current(&shown) && plugin_modal_current(), "a banner and a modal are up");
    check(plugin_runtime_disable(runtime, binding) && !plugin_banner_current(&shown) && !plugin_modal_current() &&
              host_state.modal_closes == closes + 1 && host_state.banner_changes == changes + 1,
          "disabling the plugin takes its banner and modal down and tells the application");
    PluginMenuRow rows[8];
    check(collect(target(PluginMenuKind::user), rows) == 0 && !plugin_menu_present(PluginMenuKind::user) &&
              plugin_menu_activate(target(PluginMenuKind::user), kOwner, 0) == PluginMenuRun::gone &&
              plugin_command_count() == 0 && plugin_command_index_json({g_json, sizeof(g_json)}) == 0 &&
              run_json("ping", "[]").outcome == PluginCommandOutcome::gone && plugin_ui_revision() != revision,
          "a disabled plugin has no items or commands and the revision moved");
    check(!plugin_modal_resolve(true, {}, false, 0), "its modal cannot be answered");
}

void run() noexcept {
    Root root;
    if (!make_root(&root, L"mcu")) {
        check(false, "temporary directory");
        return;
    }
    static PluginRuntime runtime;
    static PluginCallLedger ledger;
    PluginCallMarker leftover{};
    plugin_call_ledger_open(&ledger, nullptr, &leftover);
    // No test here is about call budgets: give every class one no loaded machine reaches, so no call strikes.
    ledger.decorate_budget_us = ledger.pre_budget_us = ledger.event_budget_us = ledger.budget_us = 10'000'000;
    host_state.accept_modal = true;
    const PluginLoadResult opened =
        plugin_runtime_open(&runtime, {root.plugins, length(root.plugins)}, {root.data, length(root.data)}, &ledger);
    check(opened.ok() && install(root, L"MaiCordPluginUiFixture.dll", L"ui.dll"), "the fixture is installed");
    if (opened.ok()) {
        const wchar_t leaf[] = L"ui.dll";
        const PluginEnableResult enabled = plugin_runtime_enable(&runtime, {leaf, length(leaf)}, MC_PERM_KNOWN);
        check(enabled.ok() && enabled.binding && reload_index(), "the plugin is enabled with its commands");
        if (enabled.ok()) {
            const u32 revision = plugin_ui_revision();
            test_actions(enabled.binding);
            test_disable(&runtime, enabled.binding, revision);
        }
        check(runtime.binding_count == 0, "the test left no plugin enabled");
        plugin_runtime_close(&runtime);
    }
    command_index_release(&g_index);
    remove_tree(root.base);
}

} // namespace maicord::plugin_ui_tests

extern "C" __declspec(noreturn) void WINAPI maicord_plugin_ui_tests_entry() noexcept {
    using namespace maicord;
    plugin_ui_tests::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
