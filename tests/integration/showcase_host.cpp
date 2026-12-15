// The window, renderer and text storage the website screenshots (showcase_probe.cpp) and the effect authors' previews
// (effect_samples_probe.cpp, with MAICORD_UI_BACKGROUND_THEME_PROBE=1) draw with: a hidden probe window, the renderer
// over it, the content text storage, a message text presentation and a measure cache, as the client binds them before
// an account's first page. Each probe builds its own world over them.
#include "maicord/core/log.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/text/secure_text_store.hpp"
#include "probe_surface.hpp"
#include "../support/test_output.hpp"

namespace maicord::app_detail {
// What the pages the probes draw would call in the application, which the probes never do.
void application_settings_refresh_pages() noexcept {}
void application_content_page_close() noexcept {}
bool application_navigate_known_message(u64, u64) noexcept { return false; }
bool application_thread_browser_open(u64) noexcept { return false; }
} // namespace maicord::app_detail

namespace maicord {
bool showcase_ui_probe(D3D11Renderer& renderer, MessageTextPresentation& presentation) noexcept;
namespace effect_samples_detail {
bool effect_samples_probe(D3D11Renderer& r) noexcept;
}
namespace {

struct Host {
    D3D11Renderer renderer;
    RendererTextStorage text;
    MessageTextPresentation presentation;
    UiTextMeasureCache measure;
    GlyphQuad quads[kRendererContentGlyphCapacity];
    GlyphDrawBatch batches[kRendererContentBatchCapacity];
    TextGlyph glyphs[kRendererContentTextUnitCapacity];
    TextRun runs[kRendererContentRunCapacity];
    u16 clusters[kRendererContentTextUnitCapacity];
    TextHitSpan hit_spans[kTextHitSpanMaximum];
    TextHitRegion hit_scratch[kRendererContentHitRegionCapacity];
    TextDecoration decorations[kRendererTextDecorationCapacity];
    MessageTextSemantic semantics[kRendererContentSemanticCapacity];
    TextHitRegion hit_regions[kRendererContentHitRegionCapacity];
    MessageTextCommand commands[kMaximumMessageTextCommands];
    char utf8[kMaximumMessageTextUtf8Bytes];
    TextStyleSpan styles[kMaximumMessageTextStyleSpans];
    MessageMarkdownSemantic markdown[kMaximumMessageTextSemantics];
    MessageTextMeasurement measurements[kMaximumMessageTextMeasurements];
    MessageTextSpoilerReveal reveals[kMaximumMessageTextSpoilerReveals];
    u32 byte_styles[kMessageTextByteStyleScratchCapacity];
    UiTextMeasureRecord records[kMaximumMessageTextMeasureCacheRecords];
};
Host g_host;

bool bind_text(D3D11Renderer& r) noexcept {
    Host& h = g_host;
    h.text = {h.quads, h.batches, h.glyphs, h.runs, h.clusters, h.hit_spans, h.hit_scratch, h.decorations, h.semantics,
              h.hit_regions, kRendererContentGlyphCapacity, kRendererContentBatchCapacity,
              kRendererContentTextUnitCapacity, kRendererContentRunCapacity, kRendererContentTextUnitCapacity,
              kTextHitSpanMaximum, kRendererContentHitRegionCapacity, kRendererTextDecorationCapacity,
              kRendererContentSemanticCapacity, kRendererContentHitRegionCapacity};
    message_text_presentation_initialize(
        &h.presentation, {h.commands, kMaximumMessageTextCommands}, {h.utf8, kMaximumMessageTextUtf8Bytes},
        {h.styles, kMaximumMessageTextStyleSpans}, {h.markdown, kMaximumMessageTextSemantics},
        {h.measurements, kMaximumMessageTextMeasurements}, {h.reveals, kMaximumMessageTextSpoilerReveals},
        {h.byte_styles, kMessageTextByteStyleScratchCapacity});
    if (!renderer_bind_text_storage(&r, &h.text) ||
        !ui_text_measure_cache_initialize(&h.measure, {h.records, kMaximumMessageTextMeasureCacheRecords},
                                          renderer_text_measure_backend, &r) ||
        !renderer_bind_message_text_presentation(&r, &h.presentation))
        return false;
    r.message_measure_cache = &h.measure;
    return true;
}

int run() noexcept {
    (void)log_open();
    const HWND window = probe_open_window(L"MaiCordShowcaseProbe", 1200, 970);
    D3D11Renderer& r = g_host.renderer;
    if (!window || !renderer_initialize(&r, probe_window_surface(window))) return 2;
    const bool effects = GetEnvironmentVariableW(L"MAICORD_UI_BACKGROUND_THEME_PROBE", nullptr, 0) != 0;
    const bool shot = bind_text(r) && (effects ? effect_samples_detail::effect_samples_probe(r)
                                               : showcase_ui_probe(r, g_host.presentation));
    log_write(shot ? LogLevel::info : LogLevel::error, "probe", shot ? "probe_passed" : "probe_failed");
    secure_text_store_process_deferred();
    renderer_shutdown(&r);
    DestroyWindow(window);
    log_close();
    return shot ? 0 : 1;
}

} // namespace
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_showcase_probe_entry() noexcept {
    maicord::test_process_exit(static_cast<UINT>(maicord::run()));
}
