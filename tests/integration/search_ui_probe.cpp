#include "search_ui_probe.hpp"
#include "probe_present.hpp"
#include "ui_probe_internal.hpp"
#include "maicord/core/log.hpp"
#include "../../src/app/shell/state.hpp"
#include "../../src/app/chat/search/search.hpp"
#include "../support/search_rows.hpp"

namespace maicord {
namespace {
struct SearchProbeSource {
    u32 calls;
};
bool search_probe_resolve(void* context, u32 index, UiSearchRow* row) noexcept {
    ++static_cast<SearchProbeSource*>(context)->calls;
    const Utf8View authors[] = {utf8_literal("Aster"),   utf8_literal("Mira"), utf8_literal("Aster"),
                                utf8_literal("Juniper"), utf8_literal("Mira"), utf8_literal("Juniper")};
    const Utf8View bodies[] = {
        utf8_literal("The release notes are ready for review."),
        utf8_literal("Native search keeps the original match inside its conversation context."),
        utf8_literal("That makes the next step easier to find."),
        utf8_literal("A second release result has its own channel and message identity."),
        utf8_literal("This is an original, synthetic fixture. No account or network is attached."),
        utf8_literal("Search cards wrap text within the pane and keep context rows distinct.")};
    *row = {index < 3 ? 71u : 72u,
            index + 101,
            authors[index % 6],
            index < 3 ? utf8_literal("# release-planning") : utf8_literal("# native-ui"),
            bodies[index % 6],
            index % 3 == 1 ? utf8_literal("Match 2026-10-03 12:30")
                           : utf8_literal("Context 2026-10-03 12:29"),
            index % 3 == 1,
            9000 + index};
    return true;
}
} // namespace
bool search_ui_probe(D3D11Renderer& renderer, bool (*capture)(const wchar_t*) noexcept) noexcept {
    if (!renderer.ui_scene || !renderer.content_text || !renderer.dpi)
        return false;
    UiSearchScene scene{};
    SearchProbeSource fixture{};
    UiSearchSource source{&fixture, 6, 1, search_probe_resolve};
    // The client publishes a page without results as a source without rows or timeline.
    UiSearchSource empty{&fixture, 0, 1, search_probe_resolve};
    const UiSearchSource* shown = &source;
    static SearchRows rows;
    UiSearchContent content{};
    content.edit = {utf8_literal("release has:image"), 0, 17, true, false, false};
    content.panel = true;
    content.next = true;
    content.total = 64;
    content.phase = UiSearchPhase::ready;
    content.status = utf8_literal("Click a message to jump to its conversation.");
    content.revision = 1;
    const auto* old_scene = renderer.search_scene;
    const auto* old_focus = renderer.focus_owner;
    const u32 width = renderer.width, height = renderer.height;
    const auto original_content = ui_scene_content_rectangle(*renderer.ui_scene, UiSemantic::content);
    const float original_width_dips = static_cast<float>(width) * 96.f / renderer.dpi;
    // Match the native minimum: preserve rail, navigation and member panes,
    // leaving the application minimum message width between them.
    const float compact_width_dips = original_content.left +
                                     maximum(0.f, original_width_dips - original_content.right) +
                                     app_detail::kMinimumAccountMessageWidthDips;
    u32 failure_stage = 0, capture_stage = 0;
    bool valid = search_rows_publish(&rows, &source);
    const auto show = [&](const wchar_t* name) noexcept {
        const u32 stage = ++capture_stage * 10;
        const auto* title =
            ui_scene_node(*renderer.ui_scene, UiSemantic::title_bar);
        if (!title) {
            failure_stage = stage + 1;
            return false;
        }
        auto viewport = ui_scene_content_rectangle(*renderer.ui_scene, UiSemantic::content);
        viewport.right = static_cast<float>(renderer.width) * 96.f / renderer.dpi;
        if (!ui_search_scene_update(&scene, shown, &content, viewport, title->rectangle)) {
            failure_stage = stage + 2;
            return false;
        }
        const float header_y = (scene.field.top + scene.field.bottom) * .5f;
        const auto* submit = ui_widget_manager_layout_node(scene.widgets, scene.buttons[0]);
        if (ui_search_scene_hit_test(scene, scene.field.left + 8, header_y).action !=
                UiSearchAction::edit ||
            ui_search_scene_hit_test(scene, scene.field.right - 8, header_y).action !=
                UiSearchAction::submit ||
            !submit || !ui_rect_has_area(ui_rect_intersection(submit->rectangle, submit->clip_rectangle))) {
            failure_stage = stage + 6;
            return false;
        }
        renderer.search_scene = &scene;
        renderer.retained_presentation.valid = false;
        if (!renderer_rebuild_content_text(&renderer, kDefaultTheme) || !renderer.search_layout.active) {
            failure_stage = stage + 3;
            return false;
        }
        if (!probe_present(&renderer, kDefaultTheme)) {
            failure_stage = stage + 4;
            return false;
        }
        if (capture && name && !capture(name)) {
            failure_stage = stage + 5;
            return false;
        }
        return true;
    };
    // The brightest pixel of three rows across the header search field (its text and icon), ~0u if unread.
    const auto field_brightest = [&]() noexcept {
        constexpr u32 kColumns = 48;
        UiPoint points[3 * kColumns];
        const float step = (ui_rect_width(scene.field) - 16) / (kColumns - 1);
        for (u32 row = 0; row < 3; ++row)
            for (u32 i = 0; i < kColumns; ++i)
                points[row * kColumns + i] = {scene.field.left + 8 + step * static_cast<float>(i),
                                              (scene.field.top + scene.field.bottom) * .5f - 3 + 3 * row};
        u8 pixels[3 * kColumns][4]{};
        if (!probe_read_pixels(kDefaultTheme, {points, 3 * kColumns}, pixels))
            return ~0u;
        u32 brightest = 0;
        for (const auto& pixel : pixels)
            brightest = maximum(brightest, static_cast<u32>(maximum(pixel[0], maximum(pixel[1], pixel[2]))));
        return brightest;
    };
    if (!valid)
        failure_stage = 1;
    // A full-screen media page (a video, its chrome hidden while it plays) covers the whole window: its scrim dims
    // the shell beneath, the header search field (its text and icon) included.
    if (valid) {
        content.panel = false;
        ++content.revision;
        valid = show(nullptr);
        const u32 bright = valid ? field_brightest() : ~0u;
        const float to_dips = 96.f / static_cast<float>(renderer.dpi);
        UiImageViewer page{};
        const auto* old_page = renderer.media_page;
        valid = valid && bright != ~0u && bright > 96 && ui_image_viewer_set_dpi(&page, renderer.dpi) &&
                ui_image_viewer_open(&page, {0, 0, renderer.width * to_dips, renderer.height * to_dips}, {16, 9}) &&
                ui_image_viewer_set_page(&page, {utf8_literal("launch-day.mp4"), utf8_literal("cdn.example"),
                                                 UiIcon::video, UiImageViewerPageKind::video, true, false});
        u32 dimmed = ~0u;
        if (valid) {
            ui_image_viewer_set_fullscreen(&page, true);
            ui_image_viewer_set_chrome(&page, 0);
            renderer.media_page = &page;
            renderer.media_page_key = {};
            renderer.retained_presentation.valid = false;
            if (renderer_rebuild_content_text(&renderer, kDefaultTheme) && probe_present(&renderer, kDefaultTheme))
                dimmed = field_brightest();
        }
        renderer.media_page = old_page;
        renderer.retained_presentation.valid = false;
        log_u64(LogLevel::info, "probe", "search_field_brightest", bright);
        log_u64(LogLevel::info, "probe", "search_field_brightest_under_full_screen_page", dimmed);
        valid = valid && dimmed != ~0u && dimmed * 2 < bright;
        content.panel = true;
        ++content.revision;
        if (!valid && !failure_stage)
            failure_stage = 2;
    }
    valid = valid && show(L"search-results-native.bmp");
    if (valid) {
        content.filters = true;
        ++content.revision;
        valid = show(L"search-filters-native.bmp");
        if (!valid && !failure_stage)
            failure_stage = 26;
    }
    content.filters = false;
    content.next = false;
    shown = &empty;
    content.total = 0;
    content.phase = UiSearchPhase::loading;
    content.status = utf8_literal("Searching…");
    ++content.revision;
    if (valid)
        valid = show(L"search-loading-native.bmp");
    content.phase = UiSearchPhase::indexing;
    content.status = utf8_literal("Indexing messages…");
    ++content.revision;
    if (valid)
        valid = show(L"search-indexing-native.bmp");
    content.phase = UiSearchPhase::ready;
    content.status = utf8_literal("No messages matched this search.");
    ++content.revision;
    if (valid)
        valid = show(L"search-empty-native.bmp");
    shown = &source;
    ++source.revision;
    content.total = 64;
    content.phase = UiSearchPhase::loading;
    content.stale = true;
    content.status = utf8_literal("Updating results…");
    ++content.revision;
    if (valid)
        valid = show(L"search-stale-native.bmp");
    renderer.search_scene = nullptr;
    if (valid) {
        const float scale = static_cast<float>(renderer.dpi) / 96;
        valid =
            probe_resize_surface(static_cast<u32>(compact_width_dips * scale + 0.999f),
                                 static_cast<u32>(app_detail::kMinimumClientHeightDips * scale + 0.999f));
        if (!valid)
            failure_stage = 81;
    }
    content.phase = UiSearchPhase::ready;
    content.stale = false;
    content.status = utf8_literal("Results remain available while you jump.");
    ++content.revision;
    if (valid) {
        valid = show(L"search-compact-native.bmp") && scene.overlay && ui_rect_width(scene.panel) <= 360;
        const auto scrollbar = ui_scrollbar_geometry(scene.body, scene.scroll_dips,
                                                      scene.row_offsets[scene.measured_count]);
        bool painted_thumb = false;
        for (u32 i = 0; i < renderer.paint_stream.count; ++i) {
            const auto& q = renderer.paint_stream.quads[i];
            painted_thumb |= ui_rect_equal({q.left, q.top, q.right, q.bottom},
                                           {scrollbar.thumb.right - 4, scrollbar.thumb.top, scrollbar.thumb.right,
                                            scrollbar.thumb.bottom});
        }
        valid = valid && scrollbar.visible && painted_thumb;
        if (!valid && !failure_stage)
            failure_stage = 76;
    }
    renderer.search_scene = nullptr;
    const bool restored_size = probe_resize_surface(width, height);
    renderer.search_scene = old_scene;
    renderer_bind_focus_owner(&renderer, old_focus);
    renderer.retained_presentation.valid = false;
    const bool restored = restored_size && renderer_rebuild_content_text(&renderer, kDefaultTheme) &&
                          probe_present(&renderer, kDefaultTheme);
    if (!restored && !failure_stage)
        failure_stage = 91;
    ui_search_scene_release(&scene);
    log_u64(LogLevel::info, "probe", "search_native_source_resolutions", fixture.calls);
    log_u64(LogLevel::info, "probe", "search_native_compact_width_dips",
            static_cast<u64>(compact_width_dips));
    if (!valid || !restored)
        log_u64(LogLevel::error, "probe", "search_native_failure_stage", failure_stage);
    return valid && restored;
}
} // namespace maicord
