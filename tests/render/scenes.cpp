// The renderer (src/render/d3d11, the D3D11Renderer logic over the gpu_* API) through the scenes of bugs that shipped:
// on Linux over the OpenGL ES backend against an offscreen GpuSurface, on Windows over a hidden popup window
// (host_surface). The frame is read back through test_readback from the surface's target texture.
#include "maicord/core/log.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "render/d3d11/renderer_text_internal.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/theme/theme.hpp"
#include "maicord/ui/account/login_scene.hpp"
#include "maicord/ui/account/login_view.hpp"
#include "maicord/render/d3d11/glyph_text.hpp"
#include "maicord/core/time.hpp"
#include "render/d3d11/renderer_draw.hpp"
#include "../support/test_check.hpp"
#include "maicord/gpu/api.hpp"

#include "../support/test_readback.hpp"
#if defined(_WIN32)
#include "../integration/probe_surface.hpp"
#endif
namespace maicord {
namespace {

constexpr u32 kWidth = 640, kHeight = 360;

D3D11Renderer g_renderer;
u8 g_pixels[kWidth * kHeight * 4];

bool read_frame(D3D11Renderer& renderer, u8* pixels) noexcept {
    GpuTexture* frame = gpu_surface_target_texture(&renderer.graphics.surface);
    return frame && gpu_ok(test_readback(renderer.graphics.device, renderer.graphics.context, frame,
                                         {0, 0, renderer.width, renderer.height + renderer.caption_height}, pixels,
                                         renderer.width * 4));
}

struct Pixel {
    u8 r, g, b;
};

Pixel pixel_at(const D3D11Renderer& renderer, const u8* pixels, u32 x, u32 y) noexcept {
    const u8* at = pixels + (static_cast<usize>(y) * renderer.width + x) * 4;
    // The frame is in the surface's own texel order.
    return gpu_surface_format(&renderer.graphics.surface) == GpuFormat::bgra8 ? Pixel{at[2], at[1], at[0]}
                                                                             : Pixel{at[0], at[1], at[2]};
}

// An interactive resize (live_resize). Windows keeps a growth reserve, and DirectComposition clips it to the client. A
// Wayland compositor shows the whole EGL buffer scaled to the window. So on Linux the surface takes the client size at
// every step: a larger surface showed the frame shrunk into a corner, beside pixels that nothing drew.
void test_live_resize() noexcept {
    D3D11Renderer& r = g_renderer;
    const u32 width = r.width, height = r.height, caption = r.caption_height;
    const auto surface_is = [&](u32 w, u32 h) noexcept {
        return gpu_surface_width(&r.graphics.surface) == w && gpu_surface_height(&r.graphics.surface) == h + caption;
    };
    renderer_set_live_resize(&r, true);
    const bool grown = renderer_resize(&r, width + 100, height + 30) && r.width == width + 100 && r.height == height + 30;
#if !defined(_WIN32)
    check(grown && surface_is(width + 100, height + 30), "a live resize gives the surface the client size");
#endif
    const bool shrunk = renderer_resize(&r, width - 50, height - 20) && r.width == width - 50;
#if !defined(_WIN32)
    check(shrunk && surface_is(width - 50, height - 20), "a smaller client gives the surface its size too");
#endif
    check(grown && shrunk && renderer_finish_resize(&r, width, height) && !r.live_resize && surface_is(width, height),
          "the end of a live resize gives the surface the client size");
}

// The sign-in quads of the frame drawn now that are stale (their atlas corner is no resident glyph's) or draw no ink
// (every pixel of the quad as its top-left one); ~0u when nothing is drawn or the readback fails.
u32 undrawn_signin_quads(D3D11Renderer& r) noexcept {
    const GlyphAtlasAllocator& atlas = r.glyph_text.allocator;
    const float clear[]{0, 0, 0, 1};
    gpu_clear_rtv(r.graphics.context, gpu_surface_target(&r.graphics.surface), clear);
    if (!d3d11_renderer_draw_stream(&r, kDefaultTheme, true, true, nullptr) || !read_frame(r, g_pixels)) return ~0u;
    const float scale = static_cast<float>(r.dpi) / 96.0f;
    u32 quads = 0, undrawn = 0;
    for (u32 i = 0; i < r.glyph_text.title_quad_count; ++i) {
        const GlyphQuad& q = r.glyph_text.title_quads[i];
        // Mono tiles take u in [0, 1), colour tiles [2, 3); decorations and masks sample no tile.
        const float u = q.u0 >= 2.0f ? q.u0 - 2.0f : q.u0;
        if (!(u >= 0 && u < 1)) continue;
        ++quads;
        const u32 x = static_cast<u32>(u * atlas.width + .5f), y = static_cast<u32>(q.v0 * atlas.height + .5f);
        bool resident = false;
        for (u32 j = 0; !resident && j < atlas.entry_capacity; ++j)
            resident = atlas.entries[j].occupied && atlas.entries[j].x == x && atlas.entries[j].y == y;
        const u32 left = static_cast<u32>(maximum(0.0f, q.left * scale));
        const u32 top = r.caption_height + static_cast<u32>(maximum(0.0f, q.top * scale));
        const u32 right = minimum(r.width, static_cast<u32>(maximum(0.0f, q.right * scale)));
        const u32 bottom = minimum(r.height + r.caption_height,
                                   r.caption_height + static_cast<u32>(maximum(0.0f, q.bottom * scale)));
        bool ink = false;
        if (left < right && top < bottom) {
            const Pixel corner = pixel_at(r, g_pixels, left, top);
            for (u32 py = top; !ink && py < bottom; ++py)
                for (u32 px = left; !ink && px < right; ++px) {
                    const Pixel p = pixel_at(r, g_pixels, px, py);
                    const auto apart = [](u8 a, u8 b) noexcept { return (a > b ? a - b : b - a) > 32; };
                    ink = apart(p.r, corner.r) || apart(p.g, corner.g) || apart(p.b, corner.b);
                }
        } else ink = true; // clipped away: nothing to see
        undrawn += !resident || !ink;
    }
    return quads ? undrawn : ~0u;
}

// The sign-in screen as the client starts it, then the main loop's first glyph maintenance and an idle trim. Its quads
// are retained (nothing builds them again), so every glyph they name must stay resident. v0.6 showed a blank sign-in
// screen: the atlas had no clock before its first trim check, so that check evicted the first screen's glyphs, and an
// idle trim evicted the glyphs of the retained sign-in quads.
void test_signin_glyph_trim() noexcept {
    auto& r = g_renderer;
    renderer_set_dpi(&r, 96);
    static LoginScene scene;
    LoginView view{};
    view.status = LoginStatus::idle;
    view.visible = true;
    check(login_scene_layout(&scene, static_cast<float>(r.width), static_cast<float>(r.height)), "the sign-in scene is laid out");
    view.focus = scene.focus;
    check(renderer_set_login_view(&r, &scene, view, kDefaultTheme) && r.glyph_text.title_quad_count,
          "the sign-in screen is set");
    check(undrawn_signin_quads(r) == 0, "the first sign-in frame draws every glyph");
    const u32 entries = r.glyph_text.allocator.entry_count;
    const u64 now = clock_monotonic_milliseconds();
    renderer_media_maintain(&r, now);
    check(r.glyph_text.allocator.entry_count == entries && undrawn_signin_quads(r) == 0,
          "the first glyph maintenance keeps the sign-in glyphs");
    renderer_media_maintain(&r, now + kRendererGlyphIdleTrimMs + kRendererGlyphProtectMs);
    check(undrawn_signin_quads(r) == 0, "an idle trim keeps the glyphs of the retained sign-in quads");
    check(renderer_set_login_view(&r, nullptr, LoginView{}, kDefaultTheme), "the sign-in screen is hidden");
    login_scene_release(&scene);
}

bool same_color(const Color& a, const Color& b) noexcept {
    return a.red == b.red && a.green == b.green && a.blue == b.blue && a.alpha == b.alpha;
}

// A bio in the DM panel (a ProfileScene other than the popout) as profile_scene_text_output emits it: "secret 😀 ￼",
// the last character a custom emoji's cell, all in one spoiler. Hidden, the spoiler draws only its cover in the theme's
// spoiler colour and is published for the click that reveals it; its colour emoji draws no quad and its custom emoji is
// published as hidden. Revealed, both draw (the colour emoji where the system has an emoji font). GitHub issue #28.
void test_profile_bio_spoiler() noexcept {
    auto& r = g_renderer;
    const Theme& theme = kDefaultTheme;
    renderer_set_dpi(&r, 96);
    // The text storage a client binds after renderer_initialize, small: one bio.
    static GlyphQuad quads[256];
    static GlyphDrawBatch batches[16];
    static TextGlyph glyphs[256];
    static TextRun runs[32];
    static u16 clusters[256];
    static TextHitSpan hit_spans[16];
    static TextHitRegion hit_scratch[32], hit_regions[32];
    static TextDecoration decorations[32];
    static MessageTextSemantic semantics[16];
    static RendererTextStorage storage;
    storage = {quads, batches, glyphs, runs, clusters, hit_spans, hit_scratch, decorations, semantics, hit_regions,
               256, 16, 256, 32, 256, 16, 32, 32, 16, 32};
    check(renderer_bind_text_storage(&r, &storage), "the content text storage binds");
    if (!r.content_text) return;
    static ProfileScene panel;
    panel.active = true;
    panel.presentation = ProfilePresentation::panel;
    panel.bio_widget = {3, 1};
    panel.bio_semantics[0] = {0, 0, 15, 0, 22, MessageMarkdownSemanticKind::spoiler, 0};
    panel.bio_semantics[1] = {111, 12, 3, 13, 9, MessageMarkdownSemanticKind::custom_emoji, 0};
    panel.bio_semantic_count = 2;
    r.dm_profile_panel = &panel;
    constexpr auto bio = utf8_literal("secret \xF0\x9F\x98\x80 \xEF\xBF\xBC");
    UiTextCommand command{};
    command.text = bio;
    command.owner = {&panel.widgets, panel.bio_widget};
    command.rectangle = command.clip = {20, 20, 420, 60};
    command.color = theme.tokens.text.normal;
    command.wrapping = TextWrapping::wrap;
    command.overflow = TextOverflow::ellipsis;
    struct Drawn {
        u32 cover, text_cover, color_glyphs;
        bool spoiler, emoji, emoji_hidden;
    };
    const auto draw = [&](bool hidden) noexcept {
        // As size_biography gives them: every byte spanned, at text-sm.
        const u32 spoiler = hidden ? text_style_spoiler : 0u, emoji = spoiler | text_style_custom_emoji;
        const TextStyleSpan spans[]{{0, 12, text_style_fold_size(spoiler, text_size_sm), 0, {}},
                                    {12, 3, text_style_fold_size(emoji, text_size_sm), 0, {}}};
        command.styles = {spans, 2};
        Drawn drawn{};
        auto& text = *r.content_text;
        bool appended = false;
        for (u32 attempt = 0; attempt < 2 && !appended; ++attempt) {
            text.quad_count = text.batch_count = text.content_semantic_count = text.content_hit_region_count = 0;
            bool invalidated = false;
            appended = renderer_text_detail::append_content_text_command(&r, command, theme, &invalidated, true);
        }
        check(appended, "the bio text is appended");
        for (u32 i = 0; i < text.quad_count; ++i) {
            const auto& quad = text.quads[i];
            drawn.cover += quad.u0 < 0 && same_color(quad.color, theme.interactive);
            drawn.text_cover += quad.u0 < 0 && same_color(quad.color, command.color);
            drawn.color_glyphs += quad.u0 >= 2;
        }
        for (u32 i = 0; i < text.content_hit_region_count; ++i) {
            const auto& region = text.content_hit_regions[i];
            if (region.semantic_index >= text.content_semantic_count) continue;
            const auto& semantic = text.content_semantics[region.semantic_index];
            drawn.spoiler |= !semantic.message_id && semantic.kind == MessageMarkdownSemanticKind::spoiler;
            if (semantic.kind == MessageMarkdownSemanticKind::custom_emoji && semantic.target == 111) {
                drawn.emoji = true;
                drawn.emoji_hidden = (semantic.reserved & 2u) != 0;
            }
        }
        return drawn;
    };
    check(!same_color(theme.interactive, command.color), "the spoiler colour differs from the text colour");
    const Drawn hidden = draw(true);
    check(hidden.cover && !hidden.text_cover, "a DM panel bio's hidden spoiler is covered in the spoiler colour");
    check(hidden.spoiler, "a DM panel bio's spoiler is published for its click");
    check(!hidden.color_glyphs, "a hidden spoiler draws no colour emoji");
    check(hidden.emoji && hidden.emoji_hidden, "a hidden spoiler's custom emoji is published hidden");
    const Drawn shown = draw(false);
    check(!shown.cover && shown.spoiler && shown.emoji && !shown.emoji_hidden,
          "a revealed spoiler has no cover and shows its custom emoji");
#if defined(_WIN32)
    // Segoe UI Emoji ships with Windows; a Linux host may have no colour emoji font.
    check(shown.color_glyphs, "a revealed spoiler draws its colour emoji");
#endif
    r.dm_profile_panel = nullptr;
    renderer_unbind_text_storage(&r);
}

// The surface the scenes draw into: offscreen on Linux (the GLES backend draws to a frame texture of its own), a hidden
// popup window of the same client size on Windows (the swap chain needs one).
bool host_surface(GpuSurfaceDesc* desc) noexcept {
#if defined(_WIN32)
    const HWND window = CreateWindowExW(0, L"STATIC", L"maicord_render_scenes", WS_POPUP, 0, 0, static_cast<int>(kWidth),
                                        static_cast<int>(kHeight), nullptr, nullptr, nullptr, nullptr);
    if (!window) return false;
    *desc = probe_window_surface(window);
    return true;
#else
    *desc = GpuSurfaceDesc{nullptr, kWidth, kHeight, 96};
    return true;
#endif
}

void run() noexcept {
    GpuSurfaceDesc surface{};
    check(host_surface(&surface), "the host surface is made");
    const bool initialized = renderer_initialize(&g_renderer, surface);
    check(initialized, "the renderer initializes on an offscreen surface");
    if (!initialized) return;
    check(g_renderer.width == kWidth && g_renderer.height == kHeight, "the renderer takes the surface size");
    test_signin_glyph_trim();
    test_live_resize();
    test_profile_bio_spoiler();
    // The buffers the settings page and the text effects make on first use: shutdown releases them through the GPU seam.
    // It once released them as COM objects, which crashed every Linux run that had opened Settings when it closed.
    const GpuBufferDesc lazy{64, GpuUsage::dynamic, gpu_bind_vertex, false};
    check(gpu_ok(gpu_buffer_create(g_renderer.graphics.device, lazy, nullptr, &g_renderer.settings_backdrop_quad)) &&
              gpu_ok(gpu_buffer_create(g_renderer.graphics.device, lazy, nullptr, &g_renderer.text_effect_buffer)),
          "the lazily made buffers are created");
    renderer_shutdown(&g_renderer);
    check(!g_renderer.settings_backdrop_quad && !g_renderer.text_effect_buffer, "shutdown releases the lazily made buffers");
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_render_scenes_entry) {
    maicord::log_open();
    maicord::run();
    maicord::test_exit(maicord::g_failures, "maicord_render_scenes");
}
