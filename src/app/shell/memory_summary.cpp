#include "memory_summary.hpp"
#include "state.hpp"
#include "maicord/core/arena.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/core/time.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#if defined(__ANDROID__)
#include "maicord/app/media/account_media.hpp"
#endif

namespace maicord::app_detail {
namespace {
constexpr u64 kMemorySummaryIntervalMs = 10ull * 60ull * 1000ull;
constexpr u64 kMemorySummaryMinimumGapMs = 60ull * 1000ull;
constexpr u32 kMemorySummaryTopTags = 4;
u64 g_last_summary_ms;

inline u64 kib(i64 bytes) noexcept { return bytes > 0 ? static_cast<u64>(bytes) >> 10 : 0; }

inline u64 gpu_atlas_bytes(const D3D11Renderer& r) noexcept {
    const GpuPagedTexture* const surfaces[] = {r.media_gpu.surface,  r.media_gpu.preview_surface,
                                               r.media_gpu.backup,   r.media_gpu.preview_backup,
                                               r.animation_gpu.surface, r.preview_animation_gpu.surface,
                                               r.glyph_text.gpu.surface};
    u64 bytes = 0;
    for (const GpuPagedTexture* surface : surfaces) bytes += gpu_paged_texture_bytes(surface);
    return bytes;
}

#if defined(__ANDROID__)
// The GPU line follows a change of at least this much in the textures or buffers, a second after the previous one.
constexpr u64 kGpuSummaryStepBytes = 1ull << 20;
constexpr u64 kGpuSummaryGapMs = 1000;
bool g_gpu_summarized;
u64 g_gpu_summary_ms, g_gpu_summary_textures, g_gpu_summary_buffers;

inline u64 difference(u64 a, u64 b) noexcept { return a > b ? a - b : b - a; }

// "[memory] gpu window_width=N window_height=N <surface>_kib=N ... textures_kib=N textures=N buffers_kib=N buffers=N
// other_kib=N": each surface the renderer holds, the GLES backend's live totals, and the texture bytes no named surface
// accounts for. window_kib counts the window buffers the surface made itself and, with them, the window's own buffer
// (width x height x 2 bytes); with the EGL window surface, the window's own buffers belong to the compositor instead
// (each window width x height x 4 bytes, uncounted here).
void gpu_summary(u64 now_ms) noexcept {
    const D3D11Renderer& r = g_app.renderer;
    if (!g_app.renderer_ready || !r.has_presented || !r.graphics.device ||
        (g_gpu_summarized && now_ms - g_gpu_summary_ms < kGpuSummaryGapMs))
        return;
    const GpuMemoryTotals totals = gpu_memory_totals(r.graphics.device);
    if (g_gpu_summarized && difference(totals.texture_bytes, g_gpu_summary_textures) < kGpuSummaryStepBytes &&
        difference(totals.buffer_bytes, g_gpu_summary_buffers) < kGpuSummaryStepBytes)
        return;
    g_gpu_summarized = true;
    g_gpu_summary_ms = now_ms;
    g_gpu_summary_textures = totals.texture_bytes;
    g_gpu_summary_buffers = totals.buffer_bytes;
    struct Surface {
        const char* name;
        u64 bytes;
    };
    // The window buffers MaiCord made itself (window buffers presentation), else the offscreen frame.
    const u64 window = gpu_surface_window_bytes(&r.graphics.surface);
    const Surface surfaces[]{
        {"window_kib", window},
        {"frame_kib", window ? 0 : gpu_texture_bytes(gpu_surface_target_texture(&r.graphics.surface))},
        {"effect_kib", d3d11_effect_target_bytes(r.effect)},
        {"backdrop_kib", gpu_texture_bytes(r.settings_backdrop)},
        {"ghost_kib", gpu_texture_bytes(r.sheet_ghost)},
        {"glyph_kib", gpu_paged_texture_bytes(r.glyph_text.gpu.surface) + gpu_texture_bytes(r.glyph_text.gpu.scratch)},
        {"color_kib", gpu_paged_texture_bytes(d3d11_glyph_text_color_surface(r.glyph_text))},
        {"icon_kib", gpu_texture_bytes(r.icon_atlas.gpu.texture) + gpu_paged_texture_bytes(r.icon_atlas.gpu.surface) +
                         gpu_texture_bytes(r.icon_atlas.gpu.scratch)},
        {"media_kib", gpu_paged_texture_bytes(r.media_gpu.surface)},
        {"preview_kib", gpu_paged_texture_bytes(r.media_gpu.preview_surface)},
        {"backup_kib",
         gpu_paged_texture_bytes(r.media_gpu.backup) + gpu_paged_texture_bytes(r.media_gpu.preview_backup)},
        {"animation_kib", gpu_paged_texture_bytes(r.animation_gpu.surface) +
                              gpu_paged_texture_bytes(r.preview_animation_gpu.surface)},
    };
    LogEvent line("gpu");
    line.field("window_width", static_cast<u64>(r.width)).field("window_height", static_cast<u64>(r.height));
    u64 named = 0;
    for (const Surface& surface : surfaces) {
        line.field(surface.name, surface.bytes >> 10);
        named += surface.bytes;
    }
    line.field("textures_kib", totals.texture_bytes >> 10)
        .field("textures", static_cast<u64>(totals.textures))
        .field("buffers_kib", totals.buffer_bytes >> 10)
        .field("buffers", static_cast<u64>(totals.buffers))
        .field("other_kib", totals.texture_bytes > named ? (totals.texture_bytes - named) >> 10 : 0);
    line.write(LogLevel::info, "memory");
}
#endif
}

void application_memory_summary(const char* reason) noexcept {
    const u64 now_ms = clock_monotonic_milliseconds();
    const bool startup = !g_last_summary_ms;
    if (!startup && now_ms - g_last_summary_ms < kMemorySummaryMinimumGapMs) return;
    g_last_summary_ms = now_ms ? now_ms : 1;
    constexpr u32 tag_count = static_cast<u32>(ArenaTag::count);
    ArenaAccount accounts[tag_count];
    ArenaAccount total{};
    for (u32 tag = 0; tag < tag_count; ++tag) {
        accounts[tag] = arena_account(static_cast<ArenaTag>(tag));
        total.arenas += accounts[tag].arenas;
        total.reserved += accounts[tag].reserved;
        total.committed += accounts[tag].committed;
    }
    LogEvent line("summary");
    line.field("reason", reason)
        .field("arenas", static_cast<u64>(total.arenas))
        .field("committed_kib", kib(total.committed))
        .field("reserved_kib", kib(total.reserved));
    // The largest tags by committed bytes, "tag:committed_kib/peak_kib".
    line.append(" top=");
    bool listed[tag_count]{};
    for (u32 rank = 0; rank < kMemorySummaryTopTags; ++rank) {
        u32 best = tag_count;
        for (u32 tag = 0; tag < tag_count; ++tag)
            if (!listed[tag] && accounts[tag].committed > 0 &&
                (best == tag_count || accounts[tag].committed > accounts[best].committed))
                best = tag;
        if (best == tag_count) break;
        listed[best] = true;
        char number[24];
        if (rank) line.append(",");
        // Each name in kArenaTagNames ends with its own NUL.
        line.append(name_list_at(kArenaTagNames, best).data);
        line.append(":");
        number[decimal_write(number, kib(accounts[best].committed))] = 0;
        line.append(number);
        line.append("/");
        number[decimal_write(number, kib(accounts[best].peak_committed))] = 0;
        line.append(number);
    }
    if (g_app.renderer_ready) line.field("gpu_atlas_kib", gpu_atlas_bytes(g_app.renderer) >> 10);
#if defined(__ANDROID__)
    // The read documents of the picker's stickers (account_media_fetch.cpp): now, and the most they held.
    usize sticker_documents_peak = 0;
    const usize sticker_documents = account_media_picker_document_bytes(&sticker_documents_peak);
    line.field("sticker_documents_kib", static_cast<u64>(sticker_documents) >> 10)
        .field("sticker_documents_peak_kib", static_cast<u64>(sticker_documents_peak) >> 10);
#endif
    line.write(LogLevel::info, "memory");
}

void application_memory_summary_tick(u64 now_ms) noexcept {
    if (g_last_summary_ms && now_ms - g_last_summary_ms >= kMemorySummaryIntervalMs)
        application_memory_summary("periodic");
#if defined(__ANDROID__)
    gpu_summary(now_ms);
#endif
}

}
