#pragma once
#include "probe_present.hpp"
#include "maicord/ui/media/download_scene.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/theme/presets.hpp"
#include "maicord/core/log.hpp"

namespace maicord {
namespace download_probe_detail {
struct Source { UiDownloadRow rows[kUiDownloadMaximumRows]{}; u32 calls{}; bool current{true}; };
inline bool current(void* context) noexcept { return static_cast<Source*>(context)->current; }
inline bool resolve(void* context,u32 index,UiDownloadRow* row) noexcept {
    auto& s = *static_cast<Source*>(context); ++s.calls; *row = s.rows[index]; return true;
}
}
inline bool download_ui_probe(D3D11Renderer& renderer,bool (*capture)(const wchar_t*,const Theme&) noexcept) noexcept {
    if (!renderer.content_text || !renderer.dpi) return false;
    UiDownloadScene scene{}; download_probe_detail::Source fixture{};
    fixture.rows[0] = {100,utf8_literal("interface-study.png"),utf8_literal("MaiCord Lab • release-planning"),{},
        262144,1048576,UiDownloadPhase::downloading,false,true};
    fixture.rows[1] = {101,utf8_literal("prototype-walkthrough.mp4"),utf8_literal("MaiCord Lab • design-studio"),
        utf8_literal("Waiting for the current download"),0,20971520,UiDownloadPhase::queued,false,true};
    fixture.rows[2] = {102,utf8_literal("research-notes.zip"),utf8_literal("Workshop • project-notes • Forwarded attachment"),
        utf8_literal("Connection lost. Try again."),524288,2097152,UiDownloadPhase::failed,false,false,true,false,true};
    fixture.rows[3] = {103,utf8_literal("ui-colors.webp"),utf8_literal("MaiCord Lab • release-planning"),{},
        81920,81920,UiDownloadPhase::saved,false,false,false,true,true};
    fixture.rows[4] = {104,utf8_literal("agenda.txt"),utf8_literal("Direct conversation • Avery Chen"),
        utf8_literal("Cancelled • No file was saved"),0,4096,UiDownloadPhase::cancelled,false,false,false,false,true};
    fixture.rows[5] = {105,utf8_literal("review-report.pdf"),utf8_literal("MaiCord Lab • project-notes"),{},
        131072,131072,UiDownloadPhase::committing,false,true};
    fixture.rows[6] = {106,utf8_literal("original-recording.mp4"),utf8_literal("Workshop • Native UI study group"),{},
        327680,0,UiDownloadPhase::downloading,true,true};
    fixture.rows[7] = {107,utf8_literal("inline-document.png"),utf8_literal("MaiCord Lab • Forwarded attachment"),{},
        0,24000,UiDownloadPhase::preparing,false,true};
    UiDownloadSource source{&fixture,8,1,download_probe_detail::resolve,download_probe_detail::current};
    UiDownloadContent content{}; content.revision = 1;
    struct Restore {
        D3D11Renderer& renderer; UiDownloadScene& scene;
        const UiDownloadScene* old_scene; const UiWidgetManager* focus;
        ~Restore() noexcept {
            renderer.download_scene = old_scene; renderer.focus_owner = focus;
            renderer.retained_presentation.valid = false;
            content_text_retention_invalidate(&renderer.content_text_retention);
            ui_download_scene_release(&scene);
        }
    } restore{renderer,scene,renderer.download_scene,renderer.focus_owner};
    Theme theme = kDefaultTheme;
    const auto show = [&](const wchar_t* name) noexcept {
        const UiRect v{0,0,renderer.width * 96.f / renderer.dpi,renderer.height * 96.f / renderer.dpi};
        if (!ui_download_scene_update(&scene,&source,&content,v)) return false;
        renderer.download_scene = &scene; renderer.focus_owner = &scene.widgets;
        return renderer_rebuild_content_text(&renderer,theme) && probe_present(&renderer,theme) &&
            (!capture || capture(name,theme));
    };
    const auto warm = [&]() noexcept {
        const u32 calls = fixture.calls,layout = scene.widgets.layout.revision,builds = renderer.content_text->rebuilds,
            raster = renderer.glyph_text.cache_builds,paint_uploads = renderer.paint_instance_uploads,
            text_uploads = renderer.text_instance_uploads,media_uploads = renderer.media_instance_uploads,
            painted = renderer.painted_frames;
        for (u32 i = 0; i < 8; ++i)
            if (!ui_download_scene_update(&scene,&source,&content,scene.viewport) ||
                !renderer_rebuild_content_text(&renderer,theme) || !probe_present(&renderer,theme)) return false;
        return fixture.calls == calls && scene.widgets.layout.revision == layout && renderer.content_text->rebuilds == builds &&
            renderer.glyph_text.cache_builds == raster && renderer.paint_instance_uploads == paint_uploads &&
            renderer.text_instance_uploads == text_uploads && renderer.media_instance_uploads == media_uploads &&
            renderer.painted_frames == painted;
    };
    if (!show(L"download-active.bmp") || !warm()) return false;
    log_write(LogLevel::info,"probe","download_zero_resolve_layout_shape_raster_upload_draw_passed");
    // A bright accent: the Retry label takes the accent's dark foreground.
    theme = kLightTheme;
    theme.accent = {.95f,.85f,.4f,1};
    theme = ui_theme_resolve_defaults(theme); // semantic tokens follow the core accent
    if (!show(L"download-light-bright-accent.bmp")) return false;
    UiTextCommand commands[64]{}; UiTextCommandStream stream{}; UiTextOutput output{&stream,nullptr};
    if (!ui_text_command_stream_initialize(&stream,{commands,64}) || !ui_download_scene_text_output(scene,theme,&output)) return false;
    const auto foreground = ui_surface_foreground(theme,theme.accent);
    bool contrast = false;
    for (u32 i = 0; i < stream.count; ++i) if (commands[i].owner.manager == &scene.widgets &&
        commands[i].owner.handle.slot == scene.primary[2].slot) {
        const auto color = commands[i].color;
        contrast = color.red == foreground.red && color.green == foreground.green && color.blue == foreground.blue;
    }
    if (!contrast) return false;
    log_write(LogLevel::info,"probe","download_retained_frames_and_bright_accent_passed");
    return true;
}
} // namespace maicord
