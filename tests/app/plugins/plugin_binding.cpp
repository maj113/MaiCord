#include "maicord/app/plugins/binding.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "plugins/binding_internal.hpp"
#include "../../support/test_check.hpp"
#include "plugin_fixture.hpp"
#include "fake_ui_host.hpp"

#include "maicord/core/win32_kernel.hpp"
#if defined(_WIN32)
#include "maicord/core/win32_process_launch.hpp"
#else
#include "maicord/core/data_path.hpp"
#include "maicord/os/process.hpp"
#endif

namespace maicord::plugin_binding_tests {
using namespace plugin_runtime_detail;
using namespace plugin_fixture;

#if defined(_WIN32)
constexpr wchar_t kChildVariable[] = L"MAICORD_PLUGIN_BINDING_CHILD";
#endif
constexpr u64 kFullOwner = 0x4D43525446554C4Cull, kSlowOwner = 0x4D4352545357464Cull,
              kCrashOwner = 0x4D43525443525348ull;

// What the full fixture records and reads; the layouts of tests/fixtures/plugin_runtime_fixture.c.
struct FixtureState {
    u32 starts, stops, sends, start_flags;
    i32 toast_status, setting_status, store_set_status, store_get_status, store_missing_status, store_truncated_status;
    u32 label_before, label_during, store_bytes, count;
};
struct FixtureSettings {
    u8 enabled;
    u8 reserved[3];
    i32 limit;
    mc_str label;
    mc_list words;
    u32 mode;
    u32 reserved2;
};

ConstSlice<wchar_t> leaf(const wchar_t* name) noexcept { return {name, length(name)}; }
using plugin_fixture::same;
bool same(mc_str text, const char* expected) noexcept { return same(Utf8View{text.data, text.bytes}, expected); }
bool patch(const Root& root, const wchar_t* name, u64 offset, const void* bytes, u32 count) noexcept {
    wchar_t path[MAX_PATH];
    join(path, root.plugins, name);
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    Win32LargeInteger position{static_cast<LONGLONG>(offset)};
    DWORD written = 0;
    const bool ok = SetFilePointerEx(file, *position.native(), nullptr, FILE_BEGIN) &&
                    WriteFile(file, bytes, count, &written, nullptr) && written == count;
    CloseHandle(file);
    return ok;
}
bool read_head(const Root& root, const wchar_t* name, u8* output, u32 count) noexcept {
    wchar_t path[MAX_PATH];
    join(path, root.plugins, name);
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD read = 0;
    const bool ok = ReadFile(file, output, count, &read, nullptr) && read == count;
    CloseHandle(file);
    return ok;
}
bool write_file(const Root& root, const wchar_t* name, const u8* bytes, u32 count) noexcept {
    wchar_t path[MAX_PATH];
    join(path, root.plugins, name);
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = !count || (WriteFile(file, bytes, count, &written, nullptr) && written == count);
    CloseHandle(file);
    return ok;
}
#if defined(_WIN32)
bool loaded(const wchar_t* name) noexcept { return GetModuleHandleW(name) != nullptr; }
#else
// Whether the plugin installed as name is still mapped: the loader maps a sealed copy it names
// "maicord-plugin:<name>", which /proc/self/maps lists as "/memfd:maicord-plugin:<name> (deleted)".
bool loaded(const wchar_t* name) noexcept {
    static char maps[1 << 20];
    HANDLE file = CreateFileW(L"/proc/self/maps", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    u32 used = 0;
    for (DWORD got = 1; got && used < sizeof(maps);) {
        got = 0;
        if (!ReadFile(file, maps + used, static_cast<DWORD>(sizeof(maps) - used), &got, nullptr)) break;
        used += got;
    }
    CloseHandle(file);
    char needle[160] = "maicord-plugin:";
    u32 length = 15;
    for (u32 i = 0; name[i] && length < sizeof(needle) - 1; ++i) needle[length++] = static_cast<char>(name[i]);
    for (u32 at = 0; at + length <= used; ++at)
        if (bytes_equal(maps + at, needle, length) && (at + length == used || maps[at + length] == ' ' || maps[at + length] == '\n'))
            return true;
    return false;
}
#endif

PluginDraftResult send(const char* text, PluginHook hook = PluginHook::pre_send) noexcept {
    return plugin_dispatch_draft(hook, {77, 88, hook == PluginHook::pre_edit ? 99u : 0u, 0, {text, length(text)}});
}
PluginDraftResult edit(const char* text) noexcept { return send(text, PluginHook::pre_edit); }

PluginEnableResult enable(PluginRuntime* runtime, const wchar_t* name, u64 approved = MC_PERM_MESSAGE_SEND) noexcept {
    return plugin_runtime_enable(runtime, leaf(name), approved);
}

void test_no_plugins() noexcept {
    const PluginDraftResult sent = send("hello"), edited = edit("hello");
    check(!plugin_hook_subscribed(PluginHook::pre_send) && !plugin_hook_subscribed(PluginHook::pre_edit) &&
              sent.verdict == PluginDraftVerdict::keep && edited.verdict == PluginDraftVerdict::keep,
          "nothing is subscribed before a plugin is enabled, and dispatching keeps the draft");
}

void test_api_table() noexcept {
    const auto* entries = reinterpret_cast<void* const*>(reinterpret_cast<const u8*>(&kApi) + 8);
    const u32 count = (sizeof(mc_api) - 8) / sizeof(void*);
    u32 missing = 0;
    for (u32 i = 0; i < count; ++i) missing += entries[i] == nullptr;
    check(kApi.size == sizeof(mc_api) && kApi.level == MC_API_LEVEL && missing == 0,
          "the host table implements every mc_api entry");
}

// The PE refusals. Linux checks the same refusals against ELF images in tests/app/plugins/loader_elf.cpp.
void test_loader_failures(PluginRuntime* runtime, const Root& root) noexcept {
#if defined(_WIN32)
    struct Case {
        const wchar_t* built;
        PluginLoadError error;
        const char* label;
    };
    const Case cases[]{
        {L"MaiCordPluginRuntimeEntryFixture.dll", PluginLoadError::entry_point, "a DLL with an entry point is refused"},
        {L"MaiCordPluginRuntimeTlsFixture.dll", PluginLoadError::tls, "a DLL with a TLS directory is refused"},
        {L"MaiCordPluginRuntimeExtraFixture.dll", PluginLoadError::exports, "a DLL with a second export is refused"},
        {L"MaiCordPluginRuntimeBadFixture.dll", PluginLoadError::descriptor, "an invalid descriptor is refused"},
        {L"MaiCordPluginRuntimeLevelFixture.dll", PluginLoadError::api_level, "a plugin needing a newer api level is refused"},
    };
    for (const Case& test : cases) {
        install(root, test.built, L"candidate.dll");
        PluginImage image{};
        const PluginLoadResult result = plugin_image_load(&image, runtime->directory, leaf(L"candidate.dll"),
                                                          MC_PERM_MESSAGE_SEND);
        check(result.error == test.error && !image.module && !loaded(L"candidate.dll"), test.label);
        if (test.error == PluginLoadError::descriptor)
            check(result.problem == PluginDescriptorProblem::text, "the invalid descriptor names the rule it broke");
        wchar_t path[MAX_PATH];
        join(path, root.plugins, L"candidate.dll");
        DeleteFileW(path);
    }
#endif
    PluginImage image{};
    check(plugin_image_load(&image, runtime->directory, leaf(L"missing.dll"), MC_PERM_MESSAGE_SEND).error ==
              PluginLoadError::open,
          "a missing file is an open failure");
#if defined(_WIN32)
    install(root, L"MaiCordPluginRuntimeFullFixture.dll", L"damaged.dll");
    u8 head[1024];
    read_head(root, L"damaged.dll", head, sizeof(head));
    const u32 nt = byte_load_le32(head + 0x3C);
    const u32 table = nt + 24 + byte_load_le16(head + nt + 20);
    const u16 other_machine = 0x14c;
    patch(root, L"damaged.dll", nt + 4, &other_machine, 2);
    check(plugin_image_load(&image, runtime->directory, leaf(L"damaged.dll"), MC_PERM_MESSAGE_SEND).error ==
              PluginLoadError::machine,
          "a non-x64 image is refused");
    patch(root, L"damaged.dll", nt + 4, head + nt + 4, 2);
    const u32 writable_code = byte_load_le32(head + table + 36) | 0x80000000u;
    patch(root, L"damaged.dll", table + 36, &writable_code, 4);
    check(plugin_image_load(&image, runtime->directory, leaf(L"damaged.dll"), MC_PERM_MESSAGE_SEND).error ==
              PluginLoadError::sections,
          "a section that is writable and executable is refused");
    patch(root, L"damaged.dll", table + 36, head + table + 36, 4);
    const u8 junk[16]{'M', 'Z'};
    write_file(root, L"truncated.dll", head, 1024);
    write_file(root, L"junk.dll", junk, sizeof(junk));
    write_file(root, L"empty.dll", junk, 0);
    check(plugin_image_load(&image, runtime->directory, leaf(L"truncated.dll"), MC_PERM_MESSAGE_SEND).error ==
                  PluginLoadError::sections &&
              plugin_image_load(&image, runtime->directory, leaf(L"junk.dll"), MC_PERM_MESSAGE_SEND).error ==
                  PluginLoadError::not_pe &&
              plugin_image_load(&image, runtime->directory, leaf(L"empty.dll"), MC_PERM_MESSAGE_SEND).error ==
                  PluginLoadError::open &&
              !loaded(L"damaged.dll") && !image.module,
          "a file cut off inside its sections, one that is not a PE image and an empty one are refused unloaded");
#endif

    install(root, L"MaiCordPluginRuntimeFullFixture.dll", L"full.dll");
    check(plugin_image_load(&image, runtime->directory, leaf(L"full.dll"), 0).error == PluginLoadError::permissions &&
              !loaded(L"full.dll"),
          "missing approval for a hook's permission refuses the plugin");
    const PluginEnableResult denied = enable(runtime, L"full.dll", 0);
    check(denied.error == PluginEnableError::load && denied.load.error == PluginLoadError::permissions &&
              !runtime->binding_count && !loaded(L"full.dll"),
          "enable reports the refusal and leaves nothing behind");
    check(plugin_image_load(&image, runtime->directory, leaf(L"full.dll"), MC_PERM_MESSAGE_SEND).ok() &&
              image.owner_id == kFullOwner && image.permissions == MC_PERM_MESSAGE_SEND &&
              same(Utf8View{image.info.name, image.info.name_bytes}, "Runtime fixture") &&
              same(Utf8View{image.info.version, image.info.version_bytes}, "1.0.0") && image.executable_count >= 1,
          "a good DLL is mapped and its descriptor text is kept");
    check(plugin_image_unload(&image).ok() && !image.module && !loaded(L"full.dll"), "unload frees the DLL");
}

void test_full_plugin(PluginRuntime* runtime, const Root& root) noexcept {
    const PluginEnableResult enabled = enable(runtime, L"full.dll");
    check(enabled.ok() && enabled.binding && runtime->binding_count == 1, "a valid plugin is enabled");
    if (!enabled.ok()) return;
    PluginBinding* binding = enabled.binding;
    const auto* state = static_cast<const FixtureState*>(binding->ctx.state);
    const auto* settings = static_cast<const FixtureSettings*>(binding->ctx.settings);
    check(state->starts == 1 && state->start_flags == MC_CTX_FIRST_START &&
              binding->ctx.call == 0 && binding->ctx.api->level == MC_API_LEVEL && binding->ctx.api->size == sizeof(mc_api),
          "start ran once with a zeroed state and the first-start flag");
    check(settings->enabled == 1 && settings->limit == 10 && same(settings->label, "hello") &&
              settings->words.count == 2 && same(settings->words.items[0], "a") && same(settings->words.items[1], "b") &&
              settings->mode == 2,
          "the settings block holds each setting's default");
    check(binding->permissions == MC_PERM_MESSAGE_SEND && plugin_hook_subscribed(PluginHook::pre_send) &&
              plugin_hook_subscribed(PluginHook::pre_edit),
          "the hooks are published and imply their permission");

    const PluginDraftResult cancelled = send("cancel"), replaced = send("replace");
    check(cancelled.verdict == PluginDraftVerdict::cancel && cancelled.owner_id == kFullOwner &&
              replaced.verdict == PluginDraftVerdict::replace && same(replaced.text, "replaced"),
          "cancel names its plugin and replace returns the new text");
    check(send("invalid").verdict == PluginDraftVerdict::keep && send("fail").verdict == PluginDraftVerdict::keep &&
              send("hello").verdict == PluginDraftVerdict::keep && state->sends == 5,
          "an invalid UTF-8 replacement, output of a failed call and an unchanged text keep the draft");
    const PluginDraftResult edited = edit("abc");
    check(edited.verdict == PluginDraftVerdict::replace && same(edited.text, "abc!") && state->sends == 5,
          "pre_edit runs its own hook");
    char large[4100];
    for (char& c : large) c = 'a';
    const PluginDraft too_long{1, 0, 0, 0, {large, sizeof(large)}};
    check(plugin_dispatch_draft(PluginHook::pre_send, too_long).verdict == PluginDraftVerdict::keep && state->sends == 5,
          "text beyond the draft limit is not offered to plugins");

    send("toast");
    const auto& toast = plugin_fake_ui::recorded;
    check(state->toast_status == MC_OK && toast.toasts == 1 && bytes_equal(toast.toast, "hello", 6) &&
              toast.toast_owner == kFullOwner && toast.toast_tone == MC_TONE_ACCENT,
          "a toast reaches the application with its owner and tone");
    send("setting");
    check(state->setting_status == MC_OK && state->label_before == 5 && state->label_during == 5 &&
              same(settings->label, "new label"),
          "a setting changed during a call applies when the call returns");
    send("store");
    check(state->store_set_status == MC_OK && state->store_get_status == MC_OK && state->store_bytes == 5 &&
              state->store_missing_status == MC_E_NOT_FOUND && state->store_truncated_status == MC_E_TRUNCATED,
          "the store sets, gets, reports missing keys and refuses to truncate");
    for (u32 i = 0; i < 3; ++i) send("count");
    check(state->count == 3, "store values accumulate across calls");

    const i32 fifty = 50, over = 101;
    const u8 two = 2;
    const u32 choice_outside = 3, choice_first = 0;
    check(plugin_binding_set_setting(binding, 1, &over, 4) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 1, &fifty, 4) == MC_OK && settings->limit == 50 &&
              plugin_binding_set_setting(binding, 0, &two, 1) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 99, &two, 1) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 1, &fifty, 3) == MC_E_INVALID,
          "integer and toggle settings are range-checked");
    check(plugin_binding_set_setting(binding, 2, "0123456789abcdefg", 17) == MC_E_CAPACITY &&
              plugin_binding_set_setting(binding, 2, "a\0b", 3) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 2, "\xff", 1) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 2, "", 0) == MC_OK && settings->label.bytes == 0 &&
              plugin_binding_set_setting(binding, 2, "again", 5) == MC_OK && same(settings->label, "again"),
          "text settings are length- and UTF-8-checked");
    check(plugin_binding_set_setting(binding, 3, "x\n\ny\n", 5) == MC_OK && settings->words.count == 2 &&
              same(settings->words.items[0], "x") && same(settings->words.items[1], "y") &&
              plugin_binding_set_setting(binding, 3, "0123456789", 10) == MC_E_CAPACITY &&
              plugin_binding_set_setting(binding, 4, &choice_outside, 4) == MC_E_INVALID &&
              plugin_binding_set_setting(binding, 4, &choice_first, 4) == MC_OK && settings->mode == 0,
          "list and choice settings keep non-empty items and valid indexes");
    check(plugin_binding_set_setting(binding, 2, "new label", 9) == MC_OK, "the label is restored for the persistence check");

    wchar_t store_file[MAX_PATH], settings_file[MAX_PATH], owner_directory[MAX_PATH];
    wchar_t owner_name[17];
    for (u32 i = 0; i < 16; ++i) owner_name[i] = L"0123456789abcdef"[(kFullOwner >> (60 - 4 * i)) & 15];
    owner_name[16] = 0;
    join(owner_directory, root.data, owner_name);
    join(store_file, owner_directory, L"store.bin");
    join(settings_file, owner_directory, L"settings.bin");
    const u64 now = clock_monotonic_milliseconds();
    check(plugin_runtime_poll(runtime, now) == 0 && !exists(store_file) && !exists(settings_file),
          "changes wait out the flush delay");
    check(plugin_runtime_poll(runtime, now + kPluginFlushDelayMilliseconds + 500) == 0 && exists(store_file) &&
              exists(settings_file),
          "changes older than the delay are written");

    check(plugin_runtime_disable(runtime, binding) && !runtime->binding_count && !loaded(L"full.dll") &&
              !plugin_hook_subscribed(PluginHook::pre_send) && !plugin_hook_subscribed(PluginHook::pre_edit) &&
              send("replace").verdict == PluginDraftVerdict::keep,
          "disable unpublishes the hooks and frees the DLL");

    const PluginEnableResult again = enable(runtime, L"full.dll");
    check(again.ok(), "the plugin can be enabled again");
    if (!again.ok()) return;
    binding = again.binding;
    state = static_cast<const FixtureState*>(binding->ctx.state);
    settings = static_cast<const FixtureSettings*>(binding->ctx.settings);
    check(state->starts == 1 && settings->limit == 50 && same(settings->label, "new label") && settings->mode == 0 &&
              settings->words.count == 2 && same(settings->words.items[0], "x"),
          "persisted settings are applied at the next enable");
    u32 stops = 0, bytes = 0;
    const PluginKeyValue* store = store_table(binding);
    check(store && kv_get(*store, {"stops", 5, 0}, &stops, 4, &bytes) == MC_OK && stops == 1 && bytes == 4,
          "stop ran before the plugin was unloaded");
    send("count");
    check(state->count == 4 && plugin_runtime_disable(runtime, binding),
          "the persisted store is read at the next enable");
}

void test_start_failure_and_duplicates(PluginRuntime* runtime, const Root& root) noexcept {
    install(root, L"MaiCordPluginRuntimeFailStartFixture.dll", L"failstart.dll");
    const PluginEnableResult failed = enable(runtime, L"failstart.dll");
    check(failed.error == PluginEnableError::start_failed && !failed.binding && !runtime->binding_count &&
              !loaded(L"failstart.dll") && !plugin_hook_subscribed(PluginHook::pre_send),
          "a start that fails leaves nothing enabled");
    install(root, L"MaiCordPluginRuntimeFullFixture.dll", L"full2.dll");
    const PluginEnableResult first = enable(runtime, L"full.dll");
    const PluginEnableResult second = enable(runtime, L"full2.dll");
    check(first.ok() && second.error == PluginEnableError::duplicate_owner && runtime->binding_count == 1 &&
              !loaded(L"full2.dll"),
          "a second plugin with the same owner id is refused");
    check(first.ok() && plugin_runtime_disable(runtime, first.binding), "the first plugin is disabled");
}

void test_budget(PluginRuntime* runtime, PluginCallLedger* ledger, const Root& root) noexcept {
    install(root, L"MaiCordPluginRuntimeSlowFixture.dll", L"slow.dll");
    ledger->pre_budget_us = 1000;
    const PluginEnableResult enabled = enable(runtime, L"slow.dll");
    check(enabled.ok(), "the slow plugin is enabled");
    if (!enabled.ok()) {
        ledger->pre_budget_us = kPluginCallPreBudgetUs;
        return;
    }
    PluginBinding* binding = enabled.binding;
    check(send("hi").verdict == PluginDraftVerdict::keep && binding->strikes == 1 && !binding->struck_out,
          "an overrun leaves the draft unchanged and costs a strike");
    send("hi");
    send("hi");
    check(binding->strikes == 3 && binding->struck_out && plugin_call_ledger_disable_requested(ledger, kSlowOwner),
          "the third strike flags the plugin");
    // Every call of the slow plugin overruns: a call would cost a fourth strike.
    check(send("hi").verdict == PluginDraftVerdict::keep && binding->strikes == 3,
          "a flagged plugin is skipped at once");
    check(plugin_runtime_poll(runtime, clock_monotonic_milliseconds()) == kSlowOwner && !runtime->binding_count &&
              !plugin_hook_subscribed(PluginHook::pre_send) && !loaded(L"slow.dll") &&
              !plugin_call_ledger_disable_requested(ledger, kSlowOwner),
          "the next poll disables a plugin that kept overrunning, and its accounting starts fresh");
    ledger->pre_budget_us = kPluginCallPreBudgetUs;
    check(plugin_runtime_poll(runtime, clock_monotonic_milliseconds()) == 0, "nothing else is flagged");
}

// A call that took elapsed_us, without waiting: the ticket's start moves back by that many ticks. The test sets the
// ledger's tick frequency so high that the real time between begin and finish adds at most a few microseconds,
// even on a loaded machine, so the outcome depends only on elapsed_us.
PluginCallOutcome timed_call(PluginCallLedger* ledger, u64 owner, PluginCallKind kind, PluginCallClass call_class,
                             u64 elapsed_us) noexcept {
    PluginCallTicket ticket = plugin_call_begin(ledger, owner, kind, call_class);
    ticket.started -= static_cast<i64>(elapsed_us * (static_cast<u64>(ledger->frequency) / 1'000'000ull));
    return plugin_call_finish(ledger, ticket);
}

void test_ledger_classes(const Root& root) noexcept {
    PluginCallLedger ledger{};
    PluginCallMarker leftover{};
    check(plugin_call_ledger_open(&ledger, nullptr, &leftover) && ledger.decorate_budget_us == 1000 &&
              ledger.pre_budget_us == 10'000 && ledger.event_budget_us == 10'000 && ledger.budget_us == 50'000 &&
              ledger.lifecycle_budget_us == 500'000,
          "every call class starts with its documented budget");
    ledger.frequency = 10'000'000'000'000ll;
    PluginCallOutcome outcome = timed_call(&ledger, 7, PluginCallKind::decorate, PluginCallClass::decorate, 1'500);
    check(outcome.overran && !outcome.disable && outcome.elapsed_us >= 1'500 &&
              !timed_call(&ledger, 7, PluginCallKind::decorate, PluginCallClass::decorate, 500).overran,
          "a decorate call past 1 ms is a strike, one within it is not");
    check(!timed_call(&ledger, 8, PluginCallKind::menu, PluginCallClass::gesture, 40'000).overran &&
              timed_call(&ledger, 8, PluginCallKind::menu, PluginCallClass::gesture, 60'000).overran,
          "a gesture call keeps the 50 ms budget");
    for (u32 i = 0; i < 2; ++i)
        outcome = timed_call(&ledger, 7, PluginCallKind::decorate, PluginCallClass::decorate, 8'000);
    check(outcome.overran && outcome.disable && plugin_call_ledger_disable_requested(&ledger, 7),
          "three strikes request a disable");

    // The watchdog flags a call that outlasts its limit in the marker, so a killed process is attributed.
    PluginCallLedger watched{};
    wchar_t copy[MAX_PATH];
    join(copy, root.base, L"marker-copy.bin");
    const bool watched_open = plugin_call_ledger_open(&watched, root.marker, &leftover);
    watched.hang_limit_ms = 40;
    check(watched_open && plugin_call_watchdog_start(&watched), "the watchdog starts on an open marker");
    const PluginCallTicket ticket = plugin_call_begin(&watched, 0x77, PluginCallKind::pre_send, PluginCallClass::pre);
    // The watchdog flags the call within two of its 40 ms looks. The deadline only bounds a failure.
    const volatile u8* view = watched.view;
    for (const u64 deadline = clock_monotonic_milliseconds() + 5000;
         view[21] != 1 && clock_monotonic_milliseconds() < deadline;)
        Sleep(1);
    const bool flagged = view[21] == 1;
    u8 record[32];
    HANDLE marker = CreateFileW(root.marker, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD count = 0;
    const bool read = marker != INVALID_HANDLE_VALUE && ReadFile(marker, record, sizeof(record), &count, nullptr) &&
                      count == sizeof(record);
    if (marker != INVALID_HANDLE_VALUE) CloseHandle(marker);
    HANDLE out = CreateFileW(copy, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool copied = read && out != INVALID_HANDLE_VALUE && WriteFile(out, record, sizeof(record), &written, nullptr);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    plugin_call_finish(&watched, ticket);
    check(flagged && watched.view[21] == 0, "the watchdog marks a long call, and the mark clears when it ends");
    PluginCallLedger reader{};
    PluginCallMarker hung{};
    check(copied && plugin_call_ledger_open(&reader, copy, &hung) && hung.present && hung.hung && hung.owner_id == 0x77 &&
              hung.kind == PluginCallKind::pre_send,
          "a process killed during a long call is reported as hung with its owner");
    plugin_call_ledger_close(&reader);
    plugin_call_ledger_close(&watched);
}

#if !defined(_WIN32)
// The launched program gets this process's own environment, so the crash child is told where the test's folder is
// by a note in the data root instead of an environment variable. The child takes the note (and removes it).
bool child_note(wchar_t (&path)[MAX_PATH]) noexcept {
    wchar_t root[MAX_PATH];
    if (!local_data_root(root, MAX_PATH) || !directory_ensure(root)) return false;
    join(path, root, L"plugin-binding-child.note");
    return true;
}
bool write_note(const wchar_t* path, const wchar_t* base) noexcept {
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD bytes = (length(base) + 1) * sizeof(wchar_t);
    const bool ok = WriteFile(file, base, bytes, &written, nullptr) && written == bytes;
    return CloseHandle(file) && ok;
}
bool take_child_note(wchar_t (&base)[MAX_PATH]) noexcept {
    wchar_t path[MAX_PATH];
    if (!child_note(path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const bool ok = ReadFile(file, base, sizeof(base) - sizeof(wchar_t), &got, nullptr) && got >= sizeof(wchar_t);
    CloseHandle(file);
    DeleteFileW(path);
    base[got / sizeof(wchar_t)] = 0;
    return ok;
}
// The first bytes of the file at path (the marker, which the child owns and holds open).
bool read_head_path(const wchar_t* path, u8* output, u32 count) noexcept {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0;
    const bool ok = ReadFile(file, output, count, &got, nullptr) && got == count;
    CloseHandle(file);
    return ok;
}
#endif

// The child of the crash test: loads the crash fixture and runs its hook, which faults.
u32 run_crash_child(const wchar_t* base) noexcept {
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#else
    sys_prctl(4, 0); // PR_SET_DUMPABLE: the fault leaves no core file
#endif
    Root root;
    make_paths(&root, base);
    static PluginRuntime runtime;
    static PluginCallLedger ledger;
    PluginCallMarker leftover{};
    if (!plugin_call_ledger_open(&ledger, root.marker, &leftover) ||
        !plugin_runtime_open(&runtime, {root.plugins, length(root.plugins)}, {root.data, length(root.data)}, &ledger).ok())
        return 2;
    if (!enable(&runtime, L"crash.dll").ok()) return 3;
    send("boom");
    return 4;
}

void test_crash(const Root& root) noexcept {
    install(root, L"MaiCordPluginRuntimeCrashFixture.dll", L"crash.dll");
#if defined(_WIN32)
    wchar_t executable[MAX_PATH], command[MAX_PATH + 4];
    const DWORD count = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (!count || count >= MAX_PATH) {
        check(false, "the test executable's path");
        return;
    }
    command[0] = L'"';
    for (u32 i = 0; i < count; ++i) command[i + 1] = executable[i];
    command[count + 1] = L'"';
    command[count + 2] = 0;
    SetEnvironmentVariableW(kChildVariable, root.base);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const bool started = CreateProcessW(executable, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                                        &process) != 0;
    SetEnvironmentVariableW(kChildVariable, nullptr);
    check(started, "the crash child starts");
    if (!started) return;
    const bool exited = WaitForSingleObject(process.hProcess, 30'000) == 0;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    check(exited, "the crash child ends");
#else
    wchar_t executable[MAX_PATH], note[MAX_PATH];
    check(executable_path(executable, MAX_PATH) && child_note(note) && write_note(note, root.base),
          "the crash child's note is written");
    u32 error = 0;
    const bool started = process_launch_detached(executable, &error);
    check(started, "the crash child starts");
    if (!started) {
        DeleteFileW(note);
        return;
    }
    // The child is not waited for: the marker names the call from the moment it begins, and the child dies in it.
    bool in_call = false;
    for (u32 waited = 0; waited < 30'000 && !in_call; waited += 20) {
        u8 record[32]{};
        in_call = read_head_path(root.marker, record, sizeof(record)) && record[20] == 1;
        if (!in_call) Sleep(20);
    }
    check(in_call, "the crash child enters the plugin's call");
    Sleep(500);
#endif
    PluginCallLedger reader{};
    PluginCallMarker leftover{};
    check(plugin_call_ledger_open(&reader, root.marker, &leftover) && leftover.present && leftover.owner_id == kCrashOwner &&
              leftover.kind == PluginCallKind::pre_send && !leftover.hung,
          "the call marker attributes the crash to the plugin and hook that faulted");
    plugin_call_ledger_close(&reader);
}

void run() noexcept {
    Root root;
    if (!make_root(&root, L"mcb")) {
        check(false, "temporary directory");
        return;
    }
    static PluginRuntime runtime;
    static PluginCallLedger ledger;
    PluginCallMarker leftover{};
    wchar_t ledger_path[MAX_PATH];
    join(ledger_path, root.base, L"ledger.bin");
    const bool ledger_ready = plugin_call_ledger_open(&ledger, ledger_path, &leftover) && !leftover.present;
    // Ordinary calls get budgets no loaded machine reaches, so they never strike. test_budget lowers the pre-send
    // budget around its slow plugin; test_ledger_classes checks the real budgets on its own ledger.
    constexpr u64 kRelaxedBudgetUs = 10'000'000;
    ledger.decorate_budget_us = ledger.pre_budget_us = ledger.event_budget_us = ledger.budget_us = kRelaxedBudgetUs;
    const PluginLoadResult opened =
        plugin_runtime_open(&runtime, {root.plugins, length(root.plugins)}, {root.data, length(root.data)}, &ledger);
    check(ledger_ready && opened.ok(), "the plugins directory is pinned once");
    if (opened.ok()) {
        test_no_plugins();
        test_api_table();
        test_loader_failures(&runtime, root);
        test_full_plugin(&runtime, root);
        test_start_failure_and_duplicates(&runtime, root);
        test_budget(&runtime, &ledger, root);
        ledger.pre_budget_us = kRelaxedBudgetUs;
        test_ledger_classes(root);
        check(runtime.binding_count == 0, "every test left its plugin disabled");
        check(plugin_runtime_close(&runtime).ok(), "closing the runtime unpins the directory");
        test_crash(root);
    }
    plugin_call_ledger_close(&ledger);
    remove_tree(root.base);
}

} // namespace maicord::plugin_binding_tests

extern "C" __declspec(noreturn) void WINAPI maicord_plugin_binding_tests_entry() noexcept {
    using namespace maicord;
    wchar_t base[MAX_PATH];
#if defined(_WIN32)
    const DWORD count = GetEnvironmentVariableW(plugin_binding_tests::kChildVariable, base, MAX_PATH);
    if (count && count < MAX_PATH) maicord::test_process_exit(plugin_binding_tests::run_crash_child(base));
#else
    if (plugin_binding_tests::take_child_note(base)) maicord::test_process_exit(plugin_binding_tests::run_crash_child(base));
#endif
    plugin_binding_tests::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
