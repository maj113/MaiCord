// The renderer (src/render/d3d11, the D3D11Renderer logic over the gpu_* API) driven through scenes the way the UI probes
// drive it: on Linux over the OpenGL ES backend against an offscreen GpuSurface, on Windows over a hidden popup window
// (host_surface). The frame is read back through gpu_readback from the surface's target texture.
//
// MAICORD_RENDER_DUMP=<prefix> writes every captured frame to <prefix>.<scene> as raw RGBA bytes.
#include "maicord/core/log.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "render/d3d11/renderer_text_internal.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/theme/theme.hpp"
#include "render/d3d11/renderer_draw.hpp"
#include "../gpu/capture_io.hpp"
#include "../integration/standalone_title_geometry.hpp"
#include "render/d3d11/renderer_caption.hpp"
#include "maicord/ui/shell/caption_bar.hpp"
#include "../support/test_output.hpp"
#include "maicord/gpu/api.hpp"

#if defined(_WIN32)
#include "../integration/probe_surface.hpp"
#endif
namespace maicord {
namespace {

constexpr u32 kWidth = 640, kHeight = 360;
constexpr UiCaptionTitle kNativeLab{utf8_literal("Native Lab"), UiIcon::count, {}};

u32 g_failures = 0;
char g_dump[512];
D3D11Renderer g_renderer;
UiScene g_shell_scene;
u8 g_pixels[kWidth * kHeight * 4];

void check(bool condition, const char* label) noexcept {
    test_check(&g_failures, condition, label);
}

bool read_frame(D3D11Renderer& renderer, u8* pixels) noexcept {
    GpuTexture* frame = gpu_surface_target_texture(&renderer.graphics.surface);
    return frame && gpu_ok(gpu_readback(renderer.graphics.device, renderer.graphics.context, frame,
                                        {0, 0, renderer.width, renderer.height + renderer.caption_height}, pixels,
                                        renderer.width * 4));
}

void dump(const char* scene) noexcept {
    if (!g_dump[0])
        return;
    char path[640];
    u32 at = 0;
    for (const char* c = g_dump; *c; ++c)
        path[at++] = *c;
    path[at++] = '.';
    for (const char* c = scene; *c; ++c)
        path[at++] = *c;
    path[at] = 0;
    check(capture_io::write_file(path, g_pixels, g_renderer.width * (g_renderer.height + g_renderer.caption_height) * 4),
          "a dump file is written");
}

// Pixels that differ from the first one: the scene drew something.
u32 ink_pixels(const u8* pixels, u32 count) noexcept {
    u32 ink = 0;
    for (u32 i = 1; i < count; ++i)
        ink += pixels[i * 4] != pixels[0] || pixels[i * 4 + 1] != pixels[1] || pixels[i * 4 + 2] != pixels[2];
    return ink;
}

bool same_pixels(const u8* a, const u8* b, u32 bytes) noexcept {
    return bytes_equal(a, b, bytes);
}

// The bootstrap title (the wordmark the shell shows before an account binds): drawn at three DPIs through the standalone
// path, as ui_probe's probe_bootstrap_title does.
void test_bootstrap_title() noexcept {
    auto& renderer = g_renderer;
    check(ui_scene_initialize_bootstrap(&g_shell_scene), "the bootstrap scene is made");
    const auto draw = [&]() noexcept {
        if (!standalone_title_layout(&g_shell_scene, static_cast<float>(renderer.width) * 96 / renderer.dpi,
                                     static_cast<float>(renderer.height) * 96 / renderer.dpi) ||
            !renderer_bind_ui_scene(&renderer, &g_shell_scene))
            return false;
        const float clear[]{0, 0, 0, 1};
        gpu_clear_rtv(renderer.graphics.context, gpu_surface_target(&renderer.graphics.surface), clear);
        return d3d11_renderer_draw_stream(&renderer, kDefaultTheme, true, true, nullptr, 10000);
    };
    static constexpr struct {
        u32 dpi;
        const char* name;
    } kDpis[]{{144, "bootstrap-144"}, {192, "bootstrap-192"}, {96, "bootstrap-96"}};
    for (const auto& step : kDpis) {
        renderer_set_dpi(&renderer, step.dpi);
        check(renderer.glyph_text.ready && draw() && renderer.glyph_text.title_quad_count, step.name);
        const u32 total = renderer.width * (renderer.height + renderer.caption_height);
        check(read_frame(renderer, g_pixels), "the frame is read back");
        check(ink_pixels(g_pixels, total) > total / 400, "the wordmark inks the frame");
        dump(step.name);
        // A second draw of the same scene builds nothing new and paints the same pixels.
        const u32 builds = renderer.glyph_text.cache_builds;
        static u8 again[kWidth * kHeight * 4];
        check(draw() && renderer.glyph_text.cache_builds == builds && read_frame(renderer, again) &&
                  same_pixels(g_pixels, again, total * 4),
              "a repeated draw is the same picture without cache builds");
    }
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

// The colour a source-over blend of `top` onto opaque `base` leaves.
Color over(Color top, Color base) noexcept {
    const float a = top.alpha;
    return {top.red * a + base.red * (1 - a), top.green * a + base.green * (1 - a), top.blue * a + base.blue * (1 - a),
            1};
}

bool matches(Pixel pixel, Color color, i32 tolerance = 3) noexcept {
    const auto channel = [&](u8 value, float expected) noexcept {
        const i32 delta = static_cast<i32>(value) - static_cast<i32>(expected * 255.0f + .5f);
        return delta <= tolerance && -delta <= tolerance;
    };
    return channel(pixel.r, color.red) && channel(pixel.g, color.green) && channel(pixel.b, color.blue);
}

// The window caption through the real renderer, as caption_ui_probe checks it: the band above the content, the minimize
// stroke, the close and maximize fills (hover and pressed), the update badge's progress track and ready fill, and the
// title's ink. Every colour is the theme's own, so the checks hold on any font.
void test_caption() noexcept {
    auto& r = g_renderer;
    const Theme& theme = kDefaultTheme;
    const auto& tokens = theme.tokens.caption;
    renderer_set_dpi(&r, 96);
    const float scale = 1.0f;
    const u32 client_height = r.height + r.caption_height;
    const u32 caption = static_cast<u32>(ui_caption_bar_height(theme) * scale + .5f);
    renderer_set_caption_height(&r, caption);
    check(renderer_resize(&r, r.width, client_height - caption) && r.target_origin_y == caption &&
              r.height == client_height - caption,
          "the content moves down by the caption height");
    const auto draw = [&]() noexcept {
        if (!standalone_title_layout(&g_shell_scene, static_cast<float>(r.width), static_cast<float>(r.height)) ||
            !renderer_bind_ui_scene(&r, &g_shell_scene))
            return false;
        const float black[4]{0, 0, 0, 1};
        gpu_clear_rtv(r.graphics.context, gpu_surface_target(&r.graphics.surface), black);
        d3d11_renderer_caption_invalidate(&r);
        if (!d3d11_renderer_draw_stream(&r, theme, true, true, nullptr))
            return false;
        r.present_full = true;
        d3d11_renderer_caption_pending(&r, theme);
        const bool drawn = d3d11_renderer_caption_draw(&r, theme);
        r.present_full = false;
        return drawn;
    };
    const float width = static_cast<float>(r.width) / scale, height = static_cast<float>(caption) / scale;
    const UiCaptionBarLayout layout = ui_caption_bar_layout(theme, width, {}, height, scale);
    const auto px = [&](float dips) noexcept { return static_cast<u32>(dips * scale); };
    const UiRect minimize = layout.buttons[0];
    const u32 fill_y = caption / 2;
    const u32 glyph_x = px((minimize.left + minimize.right) * .5f);
    const Color background = over(tokens.background, theme.base_lowest);
    check(renderer_set_caption(&r, {}, kNativeLab), "the caption title is set");
    struct Shot {
        const char* name;
        UiCaptionBarState state;
    };
    constexpr auto none = UiCaptionPart::none;
    const Shot shots[]{
        {"caption-focused", {none, none, true, false, UiCaptionUpdate::hidden, false, 0}},
        {"caption-unfocused", {none, none, false, false, UiCaptionUpdate::hidden, false, 0}},
        {"caption-close-hover", {UiCaptionPart::close, none, true, false, UiCaptionUpdate::hidden, false, 0}},
        {"caption-maximized-pressed",
         {UiCaptionPart::maximize, UiCaptionPart::maximize, true, true, UiCaptionUpdate::hidden, false, 0}},
        {"caption-update-downloading", {none, none, true, false, UiCaptionUpdate::downloading, false, .42f}},
        {"caption-update-ready-hover", {UiCaptionPart::update, none, true, false, UiCaptionUpdate::ready, false, 1}},
    };
    u32 title_ink[2]{};
    for (u32 shot = 0; shot < sizeof(shots) / sizeof(shots[0]); ++shot) {
        const UiCaptionBarState& state = shots[shot].state;
        check(renderer_set_caption(&r, state, kNativeLab) && draw() && read_frame(r, g_pixels),
              shots[shot].name);
        dump(shots[shot].name);
        // The band's leading edge, clear of the title.
        check(matches(pixel_at(r, g_pixels, 1, caption - 1), background), "the band has the caption colour");
        // The minimize stroke: the strongest ink on its button's centre column.
        Pixel stroke = pixel_at(r, g_pixels, glyph_x, 0);
        i32 contrast = -1;
        for (u32 y = 0; y < caption; ++y) {
            const Pixel p = pixel_at(r, g_pixels, glyph_x, y);
            const i32 c = static_cast<i32>(p.r) + p.g + p.b;
            if (c > contrast)
                contrast = c, stroke = p;
        }
        const Color ink = state.active ? tokens.icon : over(tokens.icon_inactive, background);
        check(matches(stroke, ink, 8), "the minimize glyph has the icon colour");
        if (shot == 2)
            check(matches(pixel_at(r, g_pixels, px(layout.fills[2].left) + 2, fill_y), over(tokens.close_hover, background)),
                  "the close hover fill");
        if (shot == 3)
            check(matches(pixel_at(r, g_pixels, px(layout.fills[1].left) + 2, fill_y), over(tokens.pressed, background)),
                  "the maximize pressed fill");
        if (shot < 2) {
            for (u32 y = caption / 4; y < caption * 3 / 4; ++y)
                for (u32 x = px(layout.title.left); x < px(layout.title.right); ++x)
                    title_ink[shot] += matches(pixel_at(r, g_pixels, x, y), background, 12) ? 0u : 1u;
        }
        const UiCaptionBarLayout items = ui_caption_bar_layout(theme, width, state, height, scale);
        if (state.update == UiCaptionUpdate::downloading) {
            // Progress fill at 20% of the track, the bare track at 90%.
            const float icon_px = theme.scale.caption_icon;
            const float left = (items.update.left + items.update.right - icon_px) * .5f;
            const float bar = (items.update.top + items.update.bottom + icon_px) * .5f + theme.scale.space_1 + .5f;
            check(matches(pixel_at(r, g_pixels, px(left + icon_px * .2f), px(bar)), tokens.badge_progress, 12) &&
                      matches(pixel_at(r, g_pixels, px(left + icon_px * .9f), px(bar)),
                              over(tokens.badge_track, background), 12),
                  "the update progress track");
        }
        if (state.update == UiCaptionUpdate::ready)
            check(matches(pixel_at(r, g_pixels, px(items.update_fill.left) + 2, fill_y),
                          over(tokens.hover, over(tokens.badge_ready_fill, background)), 6),
                  "the update ready fill");
    }
    check(title_ink[0] >= 20 && title_ink[1] >= 20, "the title is drawn focused and unfocused");
    // Redrawing an unchanged caption builds nothing new.
    const u32 builds = d3d11_renderer_caption_builds(r);
    check(renderer_set_caption(&r, shots[0].state, kNativeLab) && draw() &&
              renderer_set_caption(&r, shots[0].state, kNativeLab) && draw() &&
              d3d11_renderer_caption_builds(r) <= builds + 2,
          "an unchanged caption is reused");
    // The caption goes away with its height.
    renderer_set_caption_height(&r, 0);
    check(renderer_resize(&r, r.width, client_height) && r.target_origin_y == 0, "the caption can be removed");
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
#if defined(_WIN32)
    const auto surface_holds = [&](u32 w, u32 h) noexcept {
        return gpu_surface_width(&r.graphics.surface) >= w && gpu_surface_height(&r.graphics.surface) >= h + caption;
    };
    check(grown && surface_holds(width + 100, height + 30), "a live resize keeps a surface that holds the client");
    check(renderer_resize(&r, width - 50, height - 20) && surface_holds(width + 100, height + 30),
          "a smaller client keeps the reserved surface");
#else
    check(grown && surface_is(width + 100, height + 30), "a live resize gives the surface the client size");
    check(renderer_resize(&r, width - 50, height - 20) && surface_is(width - 50, height - 20),
          "a smaller client gives the surface its size too");
#endif
    check(renderer_finish_resize(&r, width, height) && !r.live_resize && surface_is(width, height),
          "the end of a live resize gives the surface the client size");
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
    if (!r.content_text)
        return;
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
            if (region.semantic_index >= text.content_semantic_count)
                continue;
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
    if (!window)
        return false;
    *desc = probe_window_surface(window);
    return true;
#else
    *desc = GpuSurfaceDesc{nullptr, kWidth, kHeight, 96};
    return true;
#endif
}

void run() noexcept {
    capture_io::environment("MAICORD_RENDER_DUMP", g_dump, sizeof(g_dump));
    GpuSurfaceDesc surface{};
    check(host_surface(&surface), "the host surface is made");
    const bool initialized = renderer_initialize(&g_renderer, surface, true);
    check(initialized, "the renderer initializes on an offscreen surface");
    if (!initialized)
        return;
    check(g_renderer.width == kWidth && g_renderer.height == kHeight, "the renderer takes the surface size");
    test_bootstrap_title();
    test_caption();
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
