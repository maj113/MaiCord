// User theme files (version 2 theme documents, persisted under the themes folder): colour and reference syntax,
// cycles and bounds refused without publication, partial themes, the canonical writer, the shipped example, and the
// installed catalog scan.
#include "maicord/app/settings/client_theme_storage.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
u32 scratch[8192];
char exported[kClientThemeDocumentMaximumBytes];
ClientThemeDocumentResult parse(Utf8View input, ClientThemeDocument* output,
                                ClientThemeBase base = ClientThemeBase::dark) noexcept {
    return client_theme_document_parse(input, client_theme_document_defaults(base), {scratch, 8192}, output);
}
bool same(Color a, Color b) noexcept {
    return a.red == b.red && a.green == b.green && a.blue == b.blue && a.alpha == b.alpha;
}
bool approx(Color a, Color b) noexcept {
    const auto close = [](float x, float y) noexcept { return x - y < .002f && y - x < .002f; };
    return close(a.red, b.red) && close(a.green, b.green) && close(a.blue, b.blue) && close(a.alpha, b.alpha);
}
bool text_equal_bytes(const char* data, u32 bytes, Utf8View text) noexcept {
    return bytes == text.bytes && bytes_equal(data, text.data, bytes);
}
} // namespace
void test_theme_files(void (*check)(bool, const char*) noexcept) noexcept {
    ClientThemeDocument output{};
    const auto hex = parse(utf8_literal("{\"version\":\"2.0\",\"colors\":{\"accent\":\"#5865F2\","
                                        "\"text_primary\":\"#fff\",\"notification\":\"#f2333380\"}}"),
                           &output);
    check(hex.ok() && approx(output.theme.accent, {88 / 255.f, 101 / 255.f, 242 / 255.f, 1}) &&
              same(output.theme.text_primary, {1, 1, 1, 1}) && approx(output.theme.notification, {.949f, .2f, .2f, .502f}) &&
              same(output.theme.tokens.text.link, output.theme.accent) &&
              same(output.theme.tokens.mention.background, ui_theme_color_alpha(output.theme.accent, .12f)),
          "theme document v2: #rgb/#rrggbb/#rrggbbaa colours and derived semantic tokens follow core overrides");
    const auto refs = parse(
        utf8_literal("{\"semantic\":{\"text\":{\"muted\":\"{semantic.state.hover}\",\"link\":\"{palette.sky}@0.5\"},"
                     "\"state\":{\"hover\":\"{colors.accent}@0.25\"},\"border\":{\"focus\":\"{semantic.text.link}\"}},"
                     "\"palette\":{\"sky\":\"#00a8fc\"},\"colors\":{\"accent\":\"{palette.sky}\"},\"version\":\"2.7\"}"),
        &output);
    const Color sky = output.theme.accent; // hex conversion is /fp:fast runtime arithmetic
    check(refs.ok() && approx(sky, {0, 168 / 255.f, 252 / 255.f, 1}) &&
              same(output.theme.tokens.state.hover, ui_theme_color_alpha(sky, .25f)) &&
              same(output.theme.tokens.text.muted, output.theme.tokens.state.hover) &&
              same(output.theme.tokens.text.link, ui_theme_color_alpha(sky, .5f)) &&
              same(output.theme.tokens.border.focus, output.theme.tokens.text.link),
          "theme document v2: palette/core/semantic references resolve forward, independent of member order, "
          "with alpha suffixes and any 2.x minor");
    const auto cycle = parse(utf8_literal("{\"version\":\"2\",\"semantic\":{\"text\":{\"normal\":\"{semantic.text.muted}\","
                                          "\"muted\":\"{semantic.text.normal}\"}}}"),
                             &output);
    char chain[1024];
    u32 used{};
    const auto append = [&](Utf8View text) noexcept {
        copy_bytes(chain + used, text.data, text.bytes);
        used += text.bytes;
    };
    // overlay.* tokens chain eleven references deep: beyond the depth bound.
    append(utf8_literal("{\"version\":\"2.1\",\"semantic\":{\"syntax\":{"
                        "\"keyword\":\"{semantic.syntax.type}\",\"type\":\"{semantic.syntax.string}\","
                        "\"string\":\"{semantic.syntax.number}\",\"number\":\"{semantic.syntax.comment}\","
                        "\"comment\":\"{semantic.syntax.operator}\",\"operator\":\"{semantic.syntax.builtin}\","
                        "\"builtin\":\"{semantic.syntax.preprocessor}\",\"preprocessor\":\"{semantic.status.online}\"},"
                        "\"status\":{\"online\":\"{semantic.status.idle}\",\"idle\":\"{semantic.status.dnd}\"}}}"));
    const auto deep = parse({chain, used}, &output);
    check(!cycle.ok() && cycle.error == ClientThemeDocumentError::cycle && !deep.ok() &&
              deep.error == ClientThemeDocumentError::cycle,
          "theme document v2: reference cycles and chains deeper than the bound fail atomically");
    auto before = client_theme_document_defaults();
    output = before;
    check(!parse(utf8_literal("{\"version\":\"2.0\",\"semantic\":{\"text\":{\"muted\":\"{semantic.text.nope}\"}}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"semantic\":{\"text\":{\"muted\":\"{palette.missing}\"}}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"colors\":{\"accent\":\"{semantic.text.muted}\"}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"colors\":{\"accent\":\"#12345\"}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"colors\":{\"accent\":\"{colors.accent}@2\"}}"), &output).ok() &&
              parse(utf8_literal("{\"version\":\"3.0\"}"), &output).error == ClientThemeDocumentError::unsupported_version &&
              parse(utf8_literal("{\"version\":1}"), &output).error == ClientThemeDocumentError::unsupported_version &&
              !parse(utf8_literal("{\"version\":\"2.x\"}"), &output).ok() &&
              bytes_equal(&output, &before, sizeof(output)),
          "theme document v2: unknown/misdirected references, bad hex, other majors and integer versions are refused "
          "without publication");
    const auto partial = parse(utf8_literal("{\"version\":\"2.3\",\"future\":1,\"semantic\":{\"future\":{},"
                                            "\"overlay\":{\"scrim\":[0,0,0,0.4],\"future\":\"#fff\"}},"
                                            "\"scale\":{\"radius_md\":10,\"future\":1},"
                                            "\"motion\":{\"fast\":{\"duration_ms\":90,\"curve\":\"spring\"}}}"),
                               &output, ClientThemeBase::light);
    check(partial.ok() && partial.unsupported_fields == 4 && output.base == ClientThemeBase::light &&
              same(output.theme.tokens.overlay.scrim, {0, 0, 0, .4f}) &&
              same(output.theme.tokens.text.normal, kLightTheme.text_primary) &&
              same(output.theme.tokens.border.subtle, kLightTheme.tokens.border.subtle) &&
              output.theme.scale.radius_md == 10 && output.theme.scale.space_4 == 8 &&
              output.theme.motion.fast.duration_ms == 90 && output.theme.motion.fast.curve == UiMotionCurve::spring,
          "theme document v2: partial themes inherit the base, count unknown keys and edit scales and motion");
    check(!parse(utf8_literal("{\"version\":\"2.0\",\"scale\":{\"radius_md\":99}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"motion\":{\"fast\":5000}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"motion\":{\"fast\":{\"curve\":\"bounce\"}}}"), &output).ok(),
          "theme document v2: scale and motion values are bounded");
    const auto components = parse(
        utf8_literal("{\"version\":\"2.0\",\"semantic\":{\"text\":{\"link\":\"#00ff00\"}},\"components\":{"
                     "\"icons\":{\"muted\":\"{semantic.text.link}@0.5\",\"weight\":1.5,\"future\":1},"
                     "\"settings\":{\"focus_ring\":\"#ff0000\",\"modal_radius\":16,\"switch_ms\":250}}}"),
        &output);
    check(components.ok() && components.unsupported_fields == 1 && output.icons.colors[1] == 0x00ff0080u &&
              output.icons.weight == 1.5f && output.settings.focus_ring == 0xff0000ffu &&
              output.settings.modal_radius == 16 && output.settings.switch_ms == 250 && !output.settings.scrim &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"components\":{\"icons\":{\"weight\":9}}}"), &output).ok() &&
              !parse(utf8_literal("{\"version\":\"2.0\",\"components\":{\"settings\":{\"modal_viewport_ratio\":5}}}"),
                     &output)
                   .ok(),
          "theme document v2: component icon/settings tokens resolve references after the semantic tier and stay "
          "bounded");
    parse(utf8_literal("{\"version\":\"2.0\",\"components\":{\"icons\":{\"danger\":\"#123456\"},"
                       "\"settings\":{\"modal_radius\":20,\"scrim\":\"{semantic.overlay.scrim}\"}}}"),
          &output);
    auto authored = output;
    authored.theme.tokens.state.hover = {.2f, .3f, .4f, .5f};
    authored.theme.scale.radius_xl = 20;
    u32 bytes{};
    ClientThemeDocument roundtrip{};
    check(client_theme_document_write(authored, {exported, sizeof(exported)}, &bytes).ok() &&
              parse({exported, bytes}, &roundtrip).ok() &&
              client_theme_document_equal(authored, roundtrip) && bytes_equal(exported, "{\"version\":\"2.0\"", 15),
          "theme document v2: canonical writer emits version 2.0 with resolved semantic, scale and motion values");

#ifdef MAICORD_THEME_EXAMPLE_PATH
    {
        const HANDLE file = CreateFileW(MAICORD_THEME_EXAMPLE_PATH, GENERIC_READ, FILE_SHARE_READ, nullptr,
                                        OPEN_EXISTING, 0, nullptr);
        DWORD read{};
        const bool loaded = file != INVALID_HANDLE_VALUE &&
                            ReadFile(file, exported, sizeof(exported), &read, nullptr) && read && read < sizeof(exported);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        ClientThemeDocument example{};
        const auto parsed = loaded ? parse({exported, read}, &example) : ClientThemeDocumentResult{};
        auto defaults = client_theme_document_defaults();
        copy_bytes(defaults.name, example.name, sizeof(defaults.name));
        defaults.name_bytes = example.name_bytes;
        check(loaded && parsed.ok() && !parsed.unsupported_fields && client_theme_document_equal(example, defaults),
              "theme example: the generated example lists every token and parses to exactly the built-in defaults");
    }
#endif
    {
        wchar_t directory[kClientThemeIoMaximumPathUnits]{};
        const DWORD temp = GetTempPathW(kClientThemeIoMaximumPathUnits - 64, directory);
        constexpr wchar_t leaf[] = L"maicord-theme-catalog";
        copy_bytes(directory + temp, leaf, sizeof(leaf));
        const u32 base = temp + sizeof(leaf) / sizeof(wchar_t) - 1;
        CreateDirectoryW(directory, nullptr);
        struct Fixture {
            const wchar_t* file;
            Utf8View text;
        };
        const Fixture files[]{
            {L"\\b.json", utf8_literal("{\"version\":\"2.0\",\"name\":\"Beta\",\"base\":\"light\"}")},
            {L"\\a.json", utf8_literal("{\"version\":\"2.0\",\"colors\":{\"accent\":[1,0,0,1]}}")},
            {L"\\corrupt.json", utf8_literal("{\"version\":\"2.0\",\"colors\":{")},
            {L"\\notes.txt", utf8_literal("{\"version\":1}")},
        };
        wchar_t path[kClientThemeIoMaximumPathUnits]{};
        const auto join = [&](const wchar_t* file) noexcept {
            copy_bytes(path, directory, base * sizeof(wchar_t));
            u32 i{};
            for (; file[i]; ++i) path[base + i] = file[i];
            path[base + i] = 0;
            return path;
        };
        bool written = true;
        for (const auto& fixture : files) {
            const HANDLE file = CreateFileW(join(fixture.file), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            DWORD wrote{};
            written = written && file != INVALID_HANDLE_VALUE &&
                      WriteFile(file, fixture.text.data, fixture.text.bytes, &wrote, nullptr);
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        }
        CreateDirectoryW(join(L"\\folder.json"), nullptr);
        auto* catalog = static_cast<ClientThemeCatalog*>(
            VirtualAlloc(nullptr, sizeof(ClientThemeCatalog), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        u32 units{};
        const bool scanned = catalog && client_theme_catalog_scan(directory, catalog).ok();
        const bool listed =
            scanned && catalog->count == 2 && catalog->skipped == 1 &&
            text_equal_bytes(catalog->entries[0].name, catalog->entries[0].name_bytes, utf8_literal("a")) &&
            text_equal_bytes(catalog->entries[1].name, catalog->entries[1].name_bytes, utf8_literal("Beta")) &&
            catalog->entries[1].base == ClientThemeBase::light && catalog->entries[1].identity.bytes > 0 &&
            client_theme_catalog_path(directory, catalog->entries[1], {path, kClientThemeIoMaximumPathUnits}, &units) &&
            units == base + 7 && path[units - 6] == L'b';
        for (const auto& fixture : files) DeleteFileW(join(fixture.file));
        RemoveDirectoryW(join(L"\\folder.json"));
        RemoveDirectoryW(directory);
        const bool empty = catalog && client_theme_catalog_scan(directory, catalog).ok() && !catalog->count;
        if (catalog) VirtualFree(catalog, 0, MEM_RELEASE);
        check(written && listed && empty,
              "theme catalog: installed *.json themes are parsed and sorted, corrupt files skipped, folders and "
              "other files ignored, and a missing folder is an empty catalog");
    }
}
} // namespace maicord
