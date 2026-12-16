#include "maicord/ui/store/store_scene.hpp"
#include "renderer_layout_internal.hpp"
#include "maicord/render/d3d11/raster_clip.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/ui/account/friends_media.hpp"
#include "maicord/ui/chat/search/avatar_media.hpp"
#include "maicord/ui/chat/pinned_messages_avatar_media.hpp"
#include "maicord/ui/chat/threads/forum_channel_media.hpp"
#include "maicord/ui/chat/inbox_avatar_media.hpp"
#include "maicord/ui/chat/polls/voters_avatar_media.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/ui/chat/messages/action_bar_presentation.hpp"
#include "maicord/ui/media/picker_presentation.hpp"
#include "maicord/ui/chat/messages/reaction_viewer_presentation.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/voice/channel_rows.hpp"
#include "maicord/ui/voice/panel.hpp"
#include "maicord/text/layout/pill_extent.hpp"
#include "maicord/ui/text/regional_flag.hpp"
#include "maicord/ui/guild/banner.hpp"
#include "maicord/ui/chat/game_media.hpp"
#include "maicord/ui/chat/threads/header.hpp"
#include "renderer_draw.hpp"
#include "renderer_caption.hpp"
#include "renderer_edit.hpp"
#include "renderer_login_form.hpp"
#include "maicord/gpu/api.hpp"

namespace maicord {
namespace {
// The source line whose layout step rejected the last build (0: a return
// without a tag), logged with the layout failure.
u32 g_layout_failed_line = 0;
} // namespace
namespace renderer_layout_detail {
// Out of line: the failure sites of a build then end in one shared call, not each in a store of its own.
__declspec(noinline) bool layout_step_failed(u32 line) noexcept {
    g_layout_failed_line = line;
    return false;
}

static_assert(sizeof(PaintQuad) == 64);
static_assert(sizeof(PaintBatch) == 12);
static_assert(sizeof(PaintStream) < 8 * 1'024);
static_assert(sizeof(GlyphQuad) == 48);
static_assert(sizeof(MediaQuad) == 64);
static_assert(sizeof(MediaDrawBatch) == 24);

LayoutScratch* layout_scratch(D3D11Renderer* renderer) noexcept {
    if (!renderer->layout_scratch)
        renderer->layout_scratch =
            commit_pages(sizeof(LayoutScratch));
    return static_cast<LayoutScratch*>(renderer->layout_scratch);
}

MediaAssetKey emoji_key(const MessageTextSemantic& semantic) noexcept {
    return semantic.kind == MessageMarkdownSemanticKind::regional_flag
               ? media_asset_regional_flag(static_cast<u16>(semantic.target))
               : media_asset_custom_emoji(semantic.target, (semantic.reserved & 1u) != 0);
}

// The square the cell draws in: centred on its text region.
UiRect emoji_cell(const TextHitRegion& region, bool flag) noexcept {
    const float height = maximum(1.0f, region.bottom - region.top);
    const float extent =
        flag ? minimum(48.0f, region.right - region.left) : minimum(48.0f, maximum(16.0f, height));
    const float center_x = (region.left + region.right) * 0.5f;
    const float center_y = (region.top + region.bottom) * 0.5f;
    return {center_x - extent * 0.5f, center_y - extent * 0.5f, center_x + extent * 0.5f, center_y + extent * 0.5f};
}

// The icon of each MessageMarkdownChipIcon below count, in its order.
constexpr UiIcon kChipIcons[]{UiIcon::channel,   UiIcon::speaker,    UiIcon::podcast,        UiIcon::lock,
                              UiIcon::thread,    UiIcon::direct_message, UiIcon::message_text, UiIcon::image,
                              UiIcon::megaphone, UiIcon::attachment, UiIcon::chevron_right,  UiIcon::forwarded,
                              UiIcon::ellipsis,  UiIcon::circle_x,   UiIcon::eye};
static_assert(sizeof(kChipIcons) / sizeof(kChipIcons[0]) == static_cast<u32>(MessageMarkdownChipIcon::count));

// A link chip's icon square: the cell's width (an em, or half an em for the
// chevron) centred on its line box.
UiRect chip_icon_cell(const TextHitRegion& region) noexcept {
    const float side = region.right - region.left;
    const float center_y = (region.top + region.bottom) * .5f;
    return {region.left, center_y - side * .5f, region.right, center_y + side * .5f};
}

bool chip_semantic_visible(const MessageTextSemantic& semantic, MessageMarkdownSemanticKind kind,
                           bool search) noexcept {
    return semantic.kind == kind && !(semantic.reserved & 2u) &&
           ((semantic.reserved & kRendererSearchSemanticFlag) != 0) == search;
}

// A game chip's icon (ui/chat/game_media.hpp) and whether the atlas holds it. A value-initialized result reads as ok,
// so a game without an icon answers not_found.
MediaAtlasResult game_icon_allocation(const D3D11Renderer& renderer, u64 game_id) noexcept {
    GameImageMedia media;
    if (!renderer.media_atlas || !game_chip_icon_media(renderer.game_store, game_id, &media)) {
        MediaAtlasResult missing{};
        missing.error = MediaAtlasError::not_found;
        return missing;
    }
    return media_atlas_peek(renderer.media_atlas, media.key);
}

// Link chip icons follow their text (theme icons in the mention colour,
// on-accent while the chip is hovered) and draw above it, so the hovered
// chip's accent pill never covers them. A quoted forward's icon is plain text.
bool paint_chip_icons(D3D11Renderer* renderer, const Theme& theme, bool search) noexcept {
    if (!renderer->content_text || (!search && !renderer->message_scene) || (search && !renderer->search_scene))
        return true;
    const RendererTextStorage& text = *renderer->content_text;
    const Color normal = ui_foreground_color(theme, theme.tokens.mention.text);
    const Color plain = ui_foreground_color(theme, theme.tokens.text.normal);
    for (u32 i = 0; i < text.content_hit_region_count; ++i) {
        const TextHitRegion& region = text.content_hit_regions[i];
        if (region.semantic_index >= text.content_semantic_count) continue;
        const MessageTextSemantic& semantic = text.content_semantics[region.semantic_index];
        // A compact row's role dot: a disc in the role colour (desaturated with user colours), as wide as its cell.
        if (!search && chip_semantic_visible(semantic, MessageMarkdownSemanticKind::role_dot, false)) {
            const float side = minimum(region.right - region.left, region.bottom - region.top);
            const float mid_x = (region.left + region.right) * .5f, mid_y = (region.top + region.bottom) * .5f;
            const UiRect disc{mid_x - side * .5f, mid_y - side * .5f, mid_x + side * .5f, mid_y + side * .5f};
            const UiRect disc_clip = ui_rect_intersection(renderer->message_scene->viewport, disc);
            if (!ui_rect_has_area(disc_clip)) continue;
            const bool cut = !ui_rect_equal(disc_clip, disc);
            const Color dot = message_user_color(color_from_rgb24(static_cast<u32>(semantic.target)),
                                                 renderer->message_scene->display.user_color_desaturation);
            if ((cut && !paint_stream_push_clip(&renderer->paint_stream, disc_clip)) ||
                !paint_stream_push_rounded(&renderer->paint_stream, disc, dot, side * .5f) ||
                (cut && !paint_stream_pop_clip(&renderer->paint_stream)))
                return false;
            continue;
        }
        // A game chip without its icon in the atlas shows the placeholder glyph.
        const bool game = chip_semantic_visible(semantic, MessageMarkdownSemanticKind::game_icon, search);
        if (game ? game_icon_allocation(*renderer, semantic.target).ok()
                 : !chip_semantic_visible(semantic, MessageMarkdownSemanticKind::chip_icon, search) ||
                       semantic.target >= static_cast<u64>(MessageMarkdownChipIcon::count))
            continue;
        const UiRect cell = chip_icon_cell(region);
        const UiRect clip = search ? ui_search_scene_content_clip(*renderer->search_scene, cell)
                                   : ui_rect_intersection(renderer->message_scene->viewport, cell);
        if (!ui_rect_has_area(clip)) continue;
        const bool clipped = !ui_rect_equal(clip, cell);
        const auto icon = game ? MessageMarkdownChipIcon::count : static_cast<MessageMarkdownChipIcon>(semantic.target);
        // The placeholder keeps the default icon colour, as the official client's does.
        const Color color = game ? ui_foreground_color(theme, theme.text_secondary)
                            : icon == MessageMarkdownChipIcon::forward || icon == MessageMarkdownChipIcon::pending_dots
                                ? plain
                            : icon == MessageMarkdownChipIcon::failed ? ui_foreground_color(theme, theme.tokens.text.danger)
                            : icon == MessageMarkdownChipIcon::ephemeral ? ui_foreground_color(theme, theme.text_secondary)
                            : (semantic.reserved & kMessageMarkdownChipHovered) ? theme.tokens.emphasis.text
                                                                                 : normal;
        if (icon == MessageMarkdownChipIcon::pending_dots) {
            // Three dots, stepping on the message scene's dots clock.
            const float x = (region.left + region.right - kUiTypingDotsWidth) * .5f;
            const UiRect dots{x, region.top, x + kUiTypingDotsWidth, region.bottom};
            const UiRect dots_clip = search ? ui_search_scene_content_clip(*renderer->search_scene, dots)
                                            : ui_rect_intersection(renderer->message_scene->viewport, dots);
            const bool cut = !ui_rect_equal(dots_clip, dots);
            if (!ui_rect_has_area(dots_clip)) continue;
            if ((cut && !paint_stream_push_clip(&renderer->paint_stream, dots_clip)) ||
                !ui_typing_dots_paint(&renderer->paint_stream, dots, color,
                                      search ? kUiTypingDotsRest : renderer->message_scene->interaction_phase) ||
                (cut && !paint_stream_pop_clip(&renderer->paint_stream)))
                return false;
            continue;
        }
        if ((clipped && !paint_stream_push_clip(&renderer->paint_stream, clip)) ||
            !ui_icon_paint(&renderer->paint_stream, game ? UiIcon::image : kChipIcons[static_cast<u8>(icon)], cell,
                           color) ||
            (clipped && !paint_stream_pop_clip(&renderer->paint_stream)))
            return false;
    }
    return true;
}

// A width x height picture scaled into the tile (covering it or contained) and centred.
UiRect fit_in(const UiRect& tile, u32 width, u32 height, bool cover) noexcept {
    const float scale_x = ui_rect_width(tile) / width;
    const float scale_y = ui_rect_height(tile) / height;
    const float scale = cover ? maximum(scale_x, scale_y) : minimum(scale_x, scale_y);
    const float scaled_width = width * scale, scaled_height = height * scale;
    const float left = (tile.left + tile.right - scaled_width) * .5f;
    const float top = (tile.top + tile.bottom - scaled_height) * .5f;
    return {left, top, left + scaled_width, top + scaled_height};
}

bool paint_threads_launcher(const D3D11Renderer& renderer, bool selected, const Theme& theme,
                            PaintStream* stream) noexcept {
    const auto* scene = renderer.ui_scene;
    const auto* button =
        scene ? ui_scene_node(*scene, UiSemantic::threads_toggle) : nullptr;
    if (!button || !button->visible) return true;
    const auto rectangle = button->rectangle;
    const Color fill = selected ? theme.tokens.emphasis.fill
                                : ui_button_background(scene->widgets, ui_scene_widget(*scene, UiSemantic::threads_toggle), theme, {},
                                                       UiButtonSurface::palette);
    const Color ink = selected ? theme.tokens.emphasis.text : theme.text_secondary;
    const float extent = ui_icon_button_extent(minimum(ui_rect_width(rectangle), ui_rect_height(rectangle)));
    const float left = (rectangle.left + rectangle.right - extent) * .5f;
    const float top = (rectangle.top + rectangle.bottom - extent) * .5f;
    return paint_stream_push_clip(stream, rectangle.left, rectangle.top, rectangle.right,
                                  rectangle.bottom) &&
           paint_stream_push_rounded(stream, rectangle.left, rectangle.top, rectangle.right,
                                     rectangle.bottom, fill, 4.f) &&
           ui_icon_paint(stream, UiIcon::thread, {left, top, left + extent, top + extent}, ink) &&
           paint_stream_pop_clip(stream);
}

void remove_covered_shell_paint(PaintStream* stream, const UiRect& panel) noexcept {
    u32 count = 0, batches = 0;
    for (u32 i = 0; i < stream->batch_count; ++i) {
        auto batch = stream->batches[i];
        const auto& clip = stream->clips[batch.clip_index];
        const u32 first = count;
        for (u32 j = 0; j < batch.quad_count; ++j) {
            const auto& quad = stream->quads[batch.first_quad + j];
            const auto visible = ui_rect_intersection({quad.left, quad.top, quad.right, quad.bottom},
                                                      {clip.left, clip.top, clip.right, clip.bottom});
            if (ui_rect_covers(panel, visible)) continue;
            stream->quads[count++] = quad;
        }
        if (first == count) continue;
        batch.first_quad = first;
        batch.quad_count = count - first;
        stream->batches[batches++] = batch;
    }
    stream->count = count;
    stream->batch_count = batches;
    stream->sealed_batches = minimum(stream->sealed_batches, batches);
}

// The composition or spelling marks under the composer's text, at most marks.count.
u32 composer_composition_geometry(const D3D11Renderer& renderer, Slice<TextCompositionMark> marks) noexcept {
    const auto* scene = renderer.message_composer_scene;
    if (!scene || !scene->model || !renderer.composer_layout.active) return 0;
    // An active IME composition replaces the spelling marks; those describe one
    // model text revision and are shown without focus.
    const bool composing = scene->model->focused && scene->composition.count;
    const auto spans = composing ? scene->composition
                       : scene->spelling_text_revision == scene->model->text_revision
                           ? scene->spelling
                           : ConstSlice<TextCompositionSpan>{};
    u32 written = 0;
    for (u32 i = 0; i < spans.count; ++i) {
        const auto& span = spans[i];
        u32 first = 0, last = 0;
        if (!message_composer_scene_composition_range(*scene, span, &first, &last)) continue;
        TextEditMetric metrics[kTextEditSelectionCapacity];
        u32 count = 0;
        if (!text_edit_layout_range_geometry(renderer.composer_layout, first, last,
                                               {metrics, kTextEditSelectionCapacity}, &count))
            continue;
        for (u32 j = 0; j < count; ++j) {
            if (written == marks.count) return written;
            const auto& metric = metrics[j];
            marks[written++] = {{metric.left, metric.top, metric.left + metric.width, metric.top + metric.height},
                                span};
        }
    }
    return written;
}
// The selected command's option chips, per line: the name segment and the
// value segment. A value that runs to the end of the draft keeps its end
// padding past the last glyph (the padding before the value is as wide).
u32 composer_chip_geometry(const D3D11Renderer& renderer, Slice<MessageComposerChipGeometry> output) noexcept {
    const auto* scene = renderer.message_composer_scene;
    if (!scene || !scene->model || !renderer.composer_layout.active) return 0;
    u32 written = 0;
    const auto& layout = renderer.composer_layout;
    const float scale = static_cast<float>(maximum(renderer.dpi, 1u)) / 96.0f;
    MessageComposerChipRange ranges[25];
    const u32 count = message_composer_scene_chip_ranges(*scene, {ranges, 25});
    for (u32 i = 0; i < count; ++i) {
        const auto& range = ranges[i];
        TextEditMetric keys[kTextEditSelectionCapacity], values[kTextEditSelectionCapacity], padding[2];
        u32 key_count = 0, value_count = 0, padding_count = 0;
        if (!text_edit_layout_pill_geometry(layout, range.first, range.key_last, scale, kTextChipPillHeight,
                                            {keys, kTextEditSelectionCapacity}, &key_count) ||
            !text_edit_layout_pill_geometry(layout, range.key_last, range.value_last, scale, kTextChipPillHeight,
                                            {values, kTextEditSelectionCapacity}, &value_count) ||
            !text_edit_layout_range_geometry(layout, range.key_last, range.key_last + kMessageComposerChipPadding,
                                             {padding, 2}, &padding_count) ||
            !key_count || !value_count || !padding_count)
            continue;
        const auto rect = [](const TextEditMetric& m) noexcept {
            return UiRect{m.left, m.top, m.left + m.width, m.top + m.height};
        };
        // A long name may wrap: each name line is a chip piece of its own.
        for (u32 k = 0; k + 1 < key_count && written < output.count; ++k)
            output[written++] = {rect(keys[k]), {}, range.flags};
        const UiRect key = rect(keys[key_count - 1]);
        for (u32 v = 0; v < value_count && written < output.count; ++v) {
            UiRect value = rect(values[v]);
            if (range.open_end && v + 1 == value_count) value.right += padding[0].width;
            const bool head = v == 0 && values[v].top == keys[key_count - 1].top;
            if (v == 0 && !head) output[written++] = {key, {}, range.flags};
            if (written < output.count) output[written++] = {head ? key : UiRect{}, value, range.flags};
        }
    }
    return written;
}
RECT physical_damage_rect(const D3D11Renderer& renderer, const PresentationDamageRect& rectangle) noexcept {
    const float pixel_scale = static_cast<float>(maximum(renderer.dpi, 1u)) / 96.0f;
    const RasterClipRect clip =
        raster_clip_rectangle(UiRect{rectangle.left, rectangle.top, rectangle.right, rectangle.bottom},
                              pixel_scale, renderer.width, renderer.height);
    return RECT{clip.left, clip.top, clip.right, clip.bottom};
}

bool physical_rect_has_area(const RECT& rectangle) noexcept {
    return rectangle.left < rectangle.right && rectangle.top < rectangle.bottom;
}

RECT physical_rect_union(const RECT& left, const RECT& right) noexcept {
    return RECT{minimum(left.left, right.left), minimum(left.top, right.top),
                maximum(left.right, right.right), maximum(left.bottom, right.bottom)};
}

PresentationDamageRect media_quad_rectangle(const MediaQuad& quad) noexcept {
    return PresentationDamageRect{quad.left, quad.top, quad.right, quad.bottom};
}

PresentationDamageRect media_batch_clip(const MediaDrawBatch& batch) noexcept {
    return PresentationDamageRect{batch.clip.left, batch.clip.top, batch.clip.right, batch.clip.bottom};
}

bool update_media_quad_source(D3D11Renderer* renderer, const MediaAtlasResult& allocation, u8 domain,
                              MediaQuad* quad, u8* binding, bool* changed) noexcept {
    const bool preview = domain == 1;
    if (!allocation.ok() || domain > 1 ||
        (preview ? (!renderer->preview_media_atlas || !renderer->media_gpu.preview_texture_view)
                 : (!renderer->media_atlas || !renderer->media_gpu.texture_view)))
        return false;
    GlyphAtlasAllocation cached_frame{};
    const bool cached_animation =
        !preview && animation_frame_cache_gpu_resolve(&renderer->animation_gpu, allocation, &cached_frame);
    const float source_x = cached_animation ? cached_frame.x : allocation.x;
    const u32 source_y = cached_animation ? cached_frame.y : allocation.y;
    const float source_width = cached_animation ? cached_frame.width : allocation.width;
    const float source_height = cached_animation ? cached_frame.height : allocation.height;
    // v is in the rows of the page the draw binds (the whole surface on Direct3D 11).
    const GpuPage page = gpu_paged_texture_page(cached_animation ? renderer->animation_gpu.surface
                                                : preview        ? renderer->media_gpu.preview_surface
                                                                 : renderer->media_gpu.surface,
                                                source_y);
    const float inverse_width = 1.0f / (cached_animation ? renderer->animation_gpu.cache.allocations.width
                                        : preview        ? renderer->media_gpu.preview_width
                                                         : renderer->media_gpu.width);
    const float inverse_height = 1.0f / static_cast<float>(page.rows);
    const float local_y = static_cast<float>(source_y - page.first_row);
    float u0 = (source_x + 0.5f) * inverse_width;
    float v0 = (local_y + 0.5f) * inverse_height;
    float u1 = (source_x + source_width - 0.5f) * inverse_width;
    float v1 = (local_y + source_height - 0.5f) * inverse_height;
    if (cached_animation) {
        u0 = -(u0 + 1.0f);
        u1 = -(u1 + 1.0f);
    } else if (preview) {
        v0 = -(v0 + 1.0f);
        v1 = -(v1 + 1.0f);
    }
    *changed = quad->u0 != u0 || quad->v0 != v0 || quad->u1 != u1 || quad->v1 != v1 ||
               *binding != page.binding;
    quad->u0 = u0;
    quad->v0 = v0;
    quad->u1 = u1;
    quad->v1 = v1;
    *binding = static_cast<u8>(page.binding);
    return true;
}

// A frame starts with no media pinned; each quad it keeps pins its picture again.
void begin_media_visibility(D3D11Renderer* renderer) noexcept {
    if (renderer->media_atlas) media_atlas_begin_visibility(renderer->media_atlas);
    if (renderer->preview_media_atlas) media_atlas_begin_visibility(renderer->preview_media_atlas);
    animation_frame_cache_gpu_begin_visibility(&renderer->animation_gpu);
}

bool refresh_media_quad_sources(D3D11Renderer* renderer, bool* changed) noexcept {
    *changed = false;
    begin_media_visibility(renderer);
    renderer_pin_settings_backdrop_media(renderer);
    if (renderer->media_quad_count == 0) return true;
    if (!renderer->media_atlas || !renderer->media_gpu.texture_view) return false;
    u32 visited_quads = 0;
    for (u32 batch_index = 0; batch_index < renderer->media_batch_count; ++batch_index) {
        const MediaDrawBatch& batch = renderer->media_draw.batch_data[batch_index];
        if (batch.quad_count == 0 || batch.first_quad != visited_quads ||
            batch.first_quad > renderer->media_quad_count ||
            batch.quad_count > renderer->media_quad_count - batch.first_quad)
            return false;
        for (u32 offset = 0; offset < batch.quad_count; ++offset) {
            const u32 index = batch.first_quad + offset;
            const u8 domain = renderer->media_draw.domain_data[index];
            MediaAtlas* atlas = domain == 0 ? renderer->media_atlas : renderer->preview_media_atlas;
            MediaAtlasResult allocation{};
            if (!atlas ||
                !media_atlas_resolve_visible(atlas, renderer->media_draw.handle_data[index], &allocation))
                return false;
            bool source_changed = false;
            if (!update_media_quad_source(renderer, allocation, domain, &renderer->media_draw.quad_data[index],
                                          &renderer->media_draw.binding_data[index], &source_changed))
                return false;
            if ((source_changed &&
                 !presentation_damage_add(&renderer->presentation_damage,
                                          media_quad_rectangle(renderer->media_draw.quad_data[index]),
                                          media_batch_clip(batch))) ||
                !presentation_damage_add_media(&renderer->presentation_damage,
                                               renderer->media_draw.handle_data[index],
                                               media_quad_rectangle(renderer->media_draw.quad_data[index]),
                                               media_batch_clip(batch), domain)) {
                return false;
            }
            *changed = *changed || source_changed;
        }
        visited_quads += batch.quad_count;
    }
    if (visited_quads != renderer->media_quad_count) return false;
    return true;
}

bool queue_media_quad(D3D11Renderer* renderer, const MediaAtlasResult& allocation, const UiRect& rectangle,
                      const UiRect& clip, bool rounded_mask, bool force_new_batch,
                      const MediaQuadStyle& style) noexcept {
    // A retained row can intersect the viewport while its media does not.
    // Cull before pinning or reserving draw storage, including on source refreshes.
    if (!ui_rect_intersects(rectangle, clip)) return true;
    const u8 domain = style.domain;
    const bool surface_ready = domain == 0 ? renderer->media_atlas && renderer->media_gpu.texture_view
                                           : domain == 1 && renderer->preview_media_atlas &&
                                                 renderer->media_gpu.preview_texture_view;
    if (!allocation.ok() || !surface_ready || rectangle.left >= rectangle.right ||
        rectangle.top >= rectangle.bottom ||
        renderer->media_quad_count >= kRendererMediaQuadCapacity ||
        !renderer_media_draw_storage_reserve_quads(&renderer->media_draw,
                                                   renderer->media_quad_count + 1u))
        return false;
    MediaAtlas* atlas = domain == 0 ? renderer->media_atlas : renderer->preview_media_atlas;
    MediaAtlasResult visible_allocation{};
    if (!media_atlas_resolve_visible(atlas, allocation.handle, &visible_allocation)) return false;
    MediaDrawBatch* batch = renderer->media_batch_count != 0
                                ? &renderer->media_draw.batch_data[renderer->media_batch_count - 1]
                                : nullptr;
    const bool same_clip = !force_new_batch && batch && ui_rect_equal(batch->clip, clip) &&
                           batch->first_quad + batch->quad_count == renderer->media_quad_count;
    if (!same_clip) {
        if (renderer->media_batch_count >= kRendererMediaBatchCapacity ||
            !renderer_media_draw_storage_reserve_batches(&renderer->media_draw,
                                                         renderer->media_batch_count + 1u))
            return false;
        batch = &renderer->media_draw.batch_data[renderer->media_batch_count++];
        *batch = MediaDrawBatch{clip, renderer->media_quad_count, 0};
    }
    float radius = style.radius;
    if (rounded_mask)
        radius = minimum(rectangle.right - rectangle.left, rectangle.bottom - rectangle.top) * .5f;
    const u32 quad_index = renderer->media_quad_count;
    renderer->media_draw.quad_data[quad_index] = MediaQuad{
        rectangle.left, rectangle.top, rectangle.right, rectangle.bottom,
        0.0f, 0.0f, 0.0f, 0.0f, style.opacity, radius, style.clip_radius, style.blur, style.rounded_clip,
    };
    bool source_changed = false;
    renderer->media_draw.binding_data[quad_index] = 0;
    if (!update_media_quad_source(renderer, allocation, domain, &renderer->media_draw.quad_data[quad_index],
                                  &renderer->media_draw.binding_data[quad_index], &source_changed))
        return false;
    renderer->media_draw.handle_data[quad_index] = allocation.handle;
    renderer->media_draw.domain_data[quad_index] = domain;
    ++renderer->media_quad_count;
    ++batch->quad_count;
    return true;
}

// A rail server icon: the still rendition unless the row animates, when the
// animation replaces it once resident. Either stands in while the other loads.
MediaAtlasResult guild_icon_rail_allocation(MediaAtlas* atlas, const GuildRecord& guild,
                                            bool animate) noexcept {
    const bool animated = asset_hash_animated(chat_state_store_guild_icon_hash(guild));
    const MediaAssetKey still = media_asset_guild_icon(guild.id, guild.icon_variant, false);
    const MediaAssetKey moving = media_asset_guild_icon(guild.id, guild.icon_variant, true);
    // A value-initialized MediaAtlasResult reads as ok (MediaAtlasError::none
    // is zero), so every branch returns a peek, never a default.
    if (animated && animate) {
        const MediaAtlasResult allocation = media_atlas_peek(atlas, moving);
        if (allocation.ok()) return allocation;
    }
    const MediaAtlasResult allocation = media_atlas_peek(atlas, still);
    return allocation.ok() || !animated || animate ? allocation : media_atlas_peek(atlas, moving);
}

// Collapsed folder tiles preview their first four member icons as small
// rounded squares.
bool queue_folder_preview(D3D11Renderer* renderer, const GuildRailRowWidget& row, const UiRect& tile,
                          float radius) noexcept {
    const auto* view = renderer->navigation_view;
    for (u32 k = 0; view && k < 4 && k < row.view.folder_size; ++k) {
        const u32 source = row.source_index + 1 + k;
        if (source >= view->guild_count || renderer->media_quad_count >= kRendererMediaQuadCapacity) break;
        const auto* guild = chat_state_store_find_guild(*renderer->chat_state, view->guild_rows[source].id);
        if (!guild || !guild->icon_variant || !guild->icon_hash_bytes) continue;
        const auto allocation = guild_icon_rail_allocation(renderer->media_atlas, *guild, false);
        if (!allocation.ok()) continue;
        const UiRect mini = guild_rail_folder_preview_rectangle(tile, k);
        if (!queue_media_quad(renderer, allocation, mini, renderer->guild_rail_scene->viewport, false, false,
                              MediaQuadStyle{{}, 1.f, radius, 0.f, 0.f, 0}))
            return false;
    }
    return true;
}
bool find_user_avatar(const D3D11Renderer& renderer, const UserRecord& user,
                      MediaAtlasResult* allocation) noexcept {
    MediaAssetKey key;
    if (!renderer.media_atlas || !avatar_media_key(user.id, user_store_avatar_hash(user), &key))
        return false;
    *allocation = media_atlas_peek(renderer.media_atlas, key);
    return allocation->ok();
}

void reveal_media_underlay(D3D11Renderer& renderer, u32 media_before, const UiRect& rectangle,
                           const Color& fallback) noexcept {
    // Only an accepted native quad replaces a fallback. Keep all retained
    // geometry/batch/clip indices; alpha must reveal the actual surface below
    // the preview, rather than an opaque loading placeholder.
    if (renderer.media_quad_count == media_before) return;
    for (u32 i = renderer.paint_stream.count; i; --i) {
        auto& quad = renderer.paint_stream.quads[i - 1];
        if (quad.border_width < 0 ||
            !ui_rect_equal({quad.left, quad.top, quad.right, quad.bottom}, rectangle) ||
            quad.fill.red != fallback.red || quad.fill.green != fallback.green ||
            quad.fill.blue != fallback.blue || quad.fill.alpha != fallback.alpha)
            continue;
        quad.fill.alpha = 0;
        // Profile avatars retain their real panel-colored border/ring.
        if (!quad.border_width) quad.border.alpha = 0;
        return;
    }
}

// Hides the placeholder quads of paint [first, end) that sit exactly on one of `shapes` (an avatar slot's neutral
// plate and glyph), once a loaded picture covers them.
void clear_placeholder_quads(PaintStream* paint, u32 first, u32 end, const UiRect* shapes, u32 count) noexcept {
    for (u32 q = first; q < end; ++q) {
        auto& quad = paint->quads[q];
        const UiRect bounds{quad.left, quad.top, quad.right, quad.bottom};
        for (u32 s = 0; quad.border_width >= 0 && s < count; ++s)
            if (ui_rect_equal(bounds, shapes[s])) {
                quad.fill.alpha = 0;
                quad.border.alpha = 0;
                break;
            }
    }
}

bool queue_avatar(D3D11Renderer* renderer, const MediaAtlasResult& allocation, const UiRect& r, const UiRect& clip,
                  const Color& placeholder, bool first) noexcept {
    const u32 before = renderer->media_quad_count;
    if (!queue_media_quad(renderer, allocation, r, clip, true, first)) return false;
    reveal_media_underlay(*renderer, before, r, placeholder);
    return true;
}

// A user's avatar over its placeholder once resident (renderer->user_store set); false only when queuing failed. A user
// the store does not hold (an author only the message names) shows the default avatar its id picks, as Discord's.
bool queue_user_avatar(D3D11Renderer* renderer, u64 user_id, const UiRect& r, const UiRect& clip,
                       const Color& placeholder) noexcept {
    const UserRecord* user = user_store_find(*renderer->user_store, user_id);
    MediaAtlasResult allocation{};
    if (!user) {
        if (!user_id || !renderer->media_atlas) return true;
        allocation = media_atlas_peek(renderer->media_atlas, default_avatar_key(default_avatar_index(user_id)));
        return !allocation.ok() || queue_avatar(renderer, allocation, r, clip, placeholder);
    }
    return !find_user_avatar(*renderer, *user, &allocation) || queue_avatar(renderer, allocation, r, clip, placeholder);
}

// A scene's resolved avatar over its placeholder once resident; false only when queuing failed.
bool queue_avatar_media(D3D11Renderer* renderer, const AvatarMedia& media, const Color& placeholder,
                        bool first = false) noexcept {
    const auto allocation = media_atlas_peek(renderer->media_atlas, media.key);
    return !allocation.ok() || queue_avatar(renderer, allocation, media.rectangle, media.clip, placeholder, first);
}

// A header line's server tag icon over its chip. A text command's clip is only its row
// (the text pass adds the scene viewport), so the icon clips to both: a row scrolled
// under the channel header must not draw it above the viewport.
bool queue_header_tag_icon(D3D11Renderer* renderer, const MessageScene& scene, const MessageTextCommand& command,
                           const UserAppearanceRecord& appearance, const UiBadgeWidget& tag) noexcept {
    ProfileMedia media;
    if (!user_guild_badge_media(appearance, ui_badge_geometry(tag, scene.widgets).icon,
                                ui_rect_intersection(scene.viewport, command.clip), &media))
        return true;
    const auto allocation = media_atlas_find(renderer->media_atlas, media.key);
    return !allocation.ok() || queue_media_quad(renderer, allocation, media.rectangle, media.clip, false);
}

// Server icons of link chips: the round CDN icon over its cell. Game mention
// icons: the game's icon over its em cell, corners rounded by radius_sm (the
// official client's 4 px). A compact row's author avatar: round over its em cell.
bool queue_chip_guild_icons(D3D11Renderer* renderer, const Theme& theme, bool search) noexcept {
    if (!renderer->content_text || !renderer->chat_state || !renderer->media_atlas ||
        !renderer->media_gpu.texture_view || (!search && !renderer->message_scene) ||
        (search && !renderer->search_scene))
        return true;
    const RendererTextStorage& text = *renderer->content_text;
    bool first = true;
    for (u32 i = 0; i < text.content_hit_region_count && renderer->media_quad_count < kRendererMediaQuadCapacity;
         ++i) {
        const TextHitRegion& region = text.content_hit_regions[i];
        if (region.semantic_index >= text.content_semantic_count) continue;
        const MessageTextSemantic& semantic = text.content_semantics[region.semantic_index];
        const bool game = chip_semantic_visible(semantic, MessageMarkdownSemanticKind::game_icon, search);
        const bool author = !search && chip_semantic_visible(semantic, MessageMarkdownSemanticKind::author_avatar, false);
        if (!game && !author && !chip_semantic_visible(semantic, MessageMarkdownSemanticKind::guild_icon, search))
            continue;
        MediaAtlasResult allocation{};
        if (author) {
            const UserRecord* user =
                renderer->user_store ? user_store_find(*renderer->user_store, semantic.target) : nullptr;
            if (!user || !find_user_avatar(*renderer, *user, &allocation)) continue;
        } else {
            const GuildRecord* guild =
                game ? nullptr : chat_state_store_find_guild(*renderer->chat_state, semantic.target);
            if (!game && (!guild || !guild->icon_variant || !guild->icon_hash_bytes)) continue;
            allocation = game ? game_icon_allocation(*renderer, semantic.target)
                              : media_atlas_peek(renderer->media_atlas,
                                                 media_asset_guild_icon(guild->id, guild->icon_variant, false));
        }
        if (!allocation.ok()) continue;
        const UiRect cell = chip_icon_cell(region);
        const UiRect clip = search ? ui_search_scene_content_clip(*renderer->search_scene, cell)
                                   : renderer->message_scene->viewport;
        const u32 before = renderer->media_quad_count;
        MediaQuadStyle style = kPlainMediaQuad;
        style.radius = game ? theme.scale.radius_sm : 0.f;
        if (!queue_media_quad(renderer, allocation, cell, clip, !game, first, style)) return false;
        first = first && renderer->media_quad_count == before;
    }
    return true;
}

// The round plate under a chip server's initials; the text pass draws them over it.
bool paint_chip_initial_plates(D3D11Renderer* renderer, const Theme& theme, bool search) noexcept {
    if (!renderer->content_text || (!search && !renderer->message_scene) || (search && !renderer->search_scene))
        return true;
    const RendererTextStorage& text = *renderer->content_text;
    for (u32 i = 0; i < text.content_hit_region_count; ++i) {
        const TextHitRegion& region = text.content_hit_regions[i];
        if (region.semantic_index >= text.content_semantic_count) continue;
        const MessageTextSemantic& semantic = text.content_semantics[region.semantic_index];
        if (!chip_semantic_visible(semantic, MessageMarkdownSemanticKind::guild_icon, search) ||
            !(semantic.reserved & kMessageMarkdownChipInitials))
            continue;
        const UiRect cell = chip_icon_cell(region);
        const UiRect clip = search ? ui_search_scene_content_clip(*renderer->search_scene, cell)
                                   : ui_rect_intersection(renderer->message_scene->viewport, cell);
        if (!ui_rect_has_area(clip)) continue;
        const bool clipped = !ui_rect_equal(clip, cell);
        if ((clipped && !paint_stream_push_clip(&renderer->paint_stream, clip)) ||
            !paint_stream_push_rounded(&renderer->paint_stream, cell, theme.tokens.background.secondary,
                                       ui_rect_width(cell) * .5f) ||
            (clipped && !paint_stream_pop_clip(&renderer->paint_stream)))
            return false;
    }
    return true;
}

// A conversation's picture over `icon`: its custom group icon (`custom`), else the peer's avatar or a group's
// first two members stacked.
bool queue_private_avatars(D3D11Renderer* renderer, u64 channel_id, u8 type, bool custom, const UiRect& icon,
                           const UiRect& clip, const Color& placeholder) noexcept {
    if (custom) {
        const Utf8View hash = ui_private_row_custom_icon(*renderer->chat_state, channel_id);
        const MediaAtlasResult allocation = media_atlas_peek(
            renderer->media_atlas,
            media_asset_channel_icon(channel_id, user_avatar_variant(hash), asset_hash_animated(hash)));
        return !allocation.ok() || queue_avatar(renderer, allocation, icon, clip, placeholder);
    }
    u64 people[2]{};
    const u32 count = ui_private_row_group_members(*renderer->chat_state, channel_id, people);
    for (u32 j = 0; j < count && renderer->media_quad_count < kRendererMediaQuadCapacity; ++j) {
        const auto* user = user_store_find(*renderer->user_store, people[j]);
        MediaAtlasResult allocation{};
        if (!user || !find_user_avatar(*renderer, *user, &allocation)) continue;
        if (!queue_avatar(renderer, allocation, type == 3 ? ui_private_row_group_avatar(icon, j) : icon, clip,
                          placeholder))
            return false;
        if (type != 3) break;
    }
    return true;
}

// A conversation pinned in the server rail draws what its conversation row
// draws: a custom group icon, the peer's avatar or the two-member stack.
bool queue_conversation_pin(D3D11Renderer* renderer, const GuildRailRowWidget& row, const UiRect& icon,
                            const Theme& theme) noexcept {
    const auto* channel = chat_state_store_find_channel(*renderer->chat_state, row.view.id);
    return !channel || !renderer->user_store ||
           queue_private_avatars(renderer, channel->id, channel->type,
                                 row.view.avatar_shape == 1 && channel->type == 3, icon,
                                 renderer->guild_rail_scene->viewport, theme.avatar_placeholder);
}

// A turned image's orientation flags (media_draw.hlsl: 1 swaps axes, 2 and 4
// mirror u and v), carried as a negative blur parameter.
float media_orientation(u16 rotation) noexcept {
    return rotation == 90 ? -5.f : rotation == 180 ? -6.f : rotation == 270 ? -3.f : 0.f;
}

// One profile part's quad. Local images (a picked avatar or banner) come from
// the preview atlas and are masked to their visible region, else to `fallback_mask`.
bool queue_profile_part(D3D11Renderer* renderer, const ProfileMedia& media, const UiRect& fallback_mask,
                        float fallback_radius, bool first) noexcept {
    const bool local = media.domain == 1;
    if (local && (!renderer->preview_media_atlas || !renderer->media_gpu.preview_texture_view)) return true;
    const auto allocation = local ? media_atlas_peek(renderer->preview_media_atlas, media.key)
                                  : media_atlas_find(renderer->media_atlas, media.key);
    if (!allocation.ok()) return true;
    const auto r = media.rectangle;
    const bool masked = ui_rect_has_area(media.mask);
    return queue_media_quad(renderer, allocation, r, media.clip, media.circular && !masked, first,
                            MediaQuadStyle{masked ? media.mask : fallback_mask,
                                           media.opacity > 0 ? media.opacity : 1, 0,
                                           masked ? media.mask_radius : fallback_radius,
                                           media_orientation(media.rotation), static_cast<u8>(local)});
}

// Profile card media (popout, full profile and the profile editor's preview):
// banner, avatar, decoration, badges and activity art, then the profile
// effect layers over the whole card. Local images (a picked avatar or banner)
// come from the preview atlas and are masked to their visible region. The
// banner and effects are masked with the card's own rounded shape, so neither
// shows past its corners (the modal's card included).
bool queue_profile_media(D3D11Renderer* renderer, const ProfileScene& profile, const Theme& theme,
                         u32* effect_first_batch) noexcept {
    bool first = true;
    const ProfileCardMask card = profile_scene_card_mask(profile, theme);
    for (u32 i = 0; i < profile.part_count; ++i) {
        ProfileMedia media;
        if (!profile_media_resolve(profile, i, &media)) continue;
        const u32 media_before = renderer->media_quad_count;
        if (!queue_profile_part(renderer, media, card.rectangle, card.radius, first)) return false;
        if (renderer->media_quad_count == media_before) continue;
        first = false;
        const auto r = media.rectangle;
        const bool masked = ui_rect_has_area(media.mask);
        const auto kind = profile.parts[i].media;
        if (kind == ProfileMediaKind::avatar) {
            const UiRect ring = masked ? media.mask : r;
            reveal_media_underlay(*renderer, media_before, {ring.left - 6, ring.top - 6, ring.right + 6, ring.bottom + 6},
                                  theme.surface_high);
        } else if (kind == ProfileMediaKind::banner) {
            reveal_media_underlay(*renderer, media_before, profile.banner,
                                  profile_scene_banner_color(profile, theme));
        }
    }
    // Effects composite above card glyphs, separately from banner/avatar media.
    *effect_first_batch = renderer->media_batch_count;
    first = true;
    const u64 effect_now_ms = profile.effect && profile.effect_started_ms ? clock_monotonic_milliseconds() : 0;
    for (u32 i = 0; profile.effect && (profile.reduced_motion || profile.effect_started_ms) &&
                    i < maximum<u8>(1, profile.effect->count);
         ++i) {
        ProfileMedia media;
        if (!profile.effect_started_ms || effect_now_ms < profile.effect_started_ms ||
            !profile_effect_media_resolve(profile, i, effect_now_ms, &media))
            continue;
        const auto allocation = media_atlas_find(renderer->media_atlas, media.key);
        auto r = media.rectangle;
        if (allocation.ok() && allocation.width) {
            r.bottom = r.top + ui_rect_width(r) * allocation.height / allocation.width;
            // Hovering the card dims its effect (ProfileMedia::opacity).
            if (!queue_media_quad(renderer, allocation, r, media.clip, false, first,
                                  MediaQuadStyle{card.rectangle, media.opacity > 0 ? media.opacity : 1, 0, card.radius, 0, 0}))
                return false;
            first = false;
        }
    }
    return true;
}

// A server tag card's banner picture, cover-fit and masked to the card's top, in its own batch; clipped to
// `viewport` too when one is given.
bool queue_guild_card_banner(D3D11Renderer* renderer, const UiGuildCardScene& card, const UiRect* viewport) noexcept {
    UiGuildCardMedia media{};
    if (!ui_guild_card_media(card, kUiGuildCardBannerMedia, &media)) return true;
    const MediaAtlasResult allocation = media_atlas_find(renderer->media_atlas, media.key);
    return !allocation.ok() || !allocation.width || !allocation.height ||
           queue_media_quad(renderer, allocation,
                            ui_call_video_fit(media.rectangle, allocation.width, allocation.height, true),
                            viewport ? ui_rect_intersection(media.clip, *viewport) : media.clip, false, true,
                            MediaQuadStyle{media.mask, media.opacity, 0.f, media.mask_radius, 0.f, 0});
}

// A server tag card's icon, tag badge (with `badge`), game pictures and trait emoji, clipped to `viewport` too
// when one is given; the first queued opens a batch while `*first` holds.
bool queue_guild_card_icons(D3D11Renderer* renderer, const UiGuildCardScene& card, const UiRect* viewport, bool badge,
                            bool* first) noexcept {
    UiGuildCardMedia media{};
    for (u32 index = 0; index < kUiGuildCardMediaCount; ++index, media = {}) {
        if ((index == 1 && !badge) || index == kUiGuildCardBannerMedia || !ui_guild_card_media(card, index, &media))
            continue;
        const MediaAtlasResult allocation = media_atlas_find(renderer->media_atlas, media.key);
        if (!allocation.ok()) continue;
        if (!queue_media_quad(renderer, allocation, media.rectangle,
                              viewport ? ui_rect_intersection(media.clip, *viewport) : media.clip, false, *first,
                              MediaQuadStyle{{}, media.opacity, media.radius, 0.f, 0.f, 0}))
            return false;
        *first = false;
    }
    return true;
}

// The profile editor's settings overlays, each in its own clip so its first
// quad opens a batch: paint, media (main or preview atlas), foreground. The
// preview card belongs to the page (below a choice popup); the dialog sits
// above the page and its popup, below text forms.
bool queue_settings_profile_overlays(D3D11Renderer* renderer, const Theme& theme, bool dialog) noexcept {
    auto& paint = renderer->paint_stream;
    u32& paint_first =
        dialog ? renderer->settings_dialog_paint_first_batch : renderer->settings_preview_paint_first_batch;
    u32& foreground = dialog ? renderer->settings_dialog_foreground_first_batch
                             : renderer->settings_preview_foreground_first_batch;
    u32& paint_end =
        dialog ? renderer->settings_dialog_paint_end_batch : renderer->settings_preview_paint_end_batch;
    u32& media_first =
        dialog ? renderer->settings_dialog_media_first_batch : renderer->settings_preview_media_first_batch;
    u32& media_end =
        dialog ? renderer->settings_dialog_media_end_batch : renderer->settings_preview_media_end_batch;
    paint_first = foreground = paint_end = paint.batch_count;
    media_first = media_end = renderer->media_batch_count;
    if (!dialog) {
        renderer->settings_preview_effect_media_first_batch = media_end;
        renderer->settings_preview_controls_first_batch = paint_end;
    }
    if (const auto* store = renderer->settings_store; store && store->active) {
        // The Plugins, Themes and Effects pages: plates, then the pictures, then the pills over them; the dialog
        // is one layer above the pop-up menu.
        if (dialog) {
            if (!store->dialog_open) return true;
            paint_first = paint_stream_seal(&paint);
            if (!ui_store_scene_paint(*store, theme, &paint, 2)) return false;
            foreground = paint_end = paint_stream_seal(&paint);
            return true;
        }
        paint_first = paint_stream_seal(&paint);
        if (!ui_store_scene_paint(*store, theme, &paint, 0)) return false;
        foreground = paint_stream_seal(&paint);
        media_first = renderer->media_batch_count;
        UiStoreMedia picture{};
        bool first = true;
        for (u32 cursor = 0; ui_store_scene_next_media(*store, &cursor, &picture);) {
            const auto allocation = media_atlas_peek(picture.domain ? renderer->preview_media_atlas : renderer->media_atlas, picture.key);
            if (!allocation.ok()) continue;
            const u32 before = renderer->media_quad_count;
            if (!queue_media_quad(renderer, allocation, picture.rect, picture.clip, false, first,
                                  MediaQuadStyle{picture.mask, 1.f, 0, picture.mask_radius, 0, picture.domain}))
                return false;
            first = first && renderer->media_quad_count == before;
        }
        media_end = renderer->media_batch_count;
        renderer->settings_preview_effect_media_first_batch = media_end;
        if (!ui_store_scene_paint(*store, theme, &paint, 1)) return false;
        paint_end = paint_stream_seal(&paint);
        renderer->settings_preview_controls_first_batch = paint_end;
        return true;
    }
    if (!dialog && renderer->settings_scene) {
        // The Server Profile page: its live preview card (a pinned guild card in the aside) and the marks over the
        // page's grid cells (a chosen game's check) and upload tile (its hover shade), and Accessibility's example
        // avatars (their status badges), above the page's media.
        const auto* card = renderer->settings_guild_preview;
        const bool shown = card && card->active;
        bool cells = false;
        const auto& content = renderer->settings_scene->content;
        for (u32 i = 0; !cells && i < content.controls.count; ++i)
            cells = content.controls[i].kind == UiSettingsControlKind::preview ||
                    (content.presentation && (content.presentation[i].more &
                                              (ui_settings_more_cell | ui_settings_more_upload_tile)));
        if (shown || cells || ui_settings_scene_banner(*renderer->settings_scene)) {
            const auto viewport = shown ? card->viewport : renderer->settings_scene->viewport;
            const auto section = [&](auto&& emit) noexcept {
                return paint_stream_push_clip(&paint, viewport.left, viewport.top, viewport.right, viewport.bottom) &&
                       emit() && paint_stream_pop_clip(&paint);
            };
            paint_first = paint_stream_seal(&paint);
            if (shown && !section([&]() noexcept { return ui_guild_card_paint(*card, theme, &paint); }))
                return false;
            foreground = paint_stream_seal(&paint);
            media_first = renderer->media_batch_count;
            const bool atlas = renderer->media_atlas && renderer->media_gpu.texture_view;
            if (shown && atlas && !queue_guild_card_banner(renderer, *card, &viewport)) return false;
            renderer->settings_preview_effect_media_first_batch = renderer->media_batch_count;
            if (!section([&]() noexcept {
                    return (!shown || ui_guild_card_paint_foreground(*card, theme, &paint)) &&
                           ui_settings_scene_paint_cell_marks(*renderer->settings_scene, theme, &paint);
                }))
                return false;
            paint_end = paint_stream_seal(&paint);
            renderer->settings_preview_controls_first_batch = paint_end;
            bool first = true;
            if (shown && atlas && !queue_guild_card_icons(renderer, *card, &viewport, false, &first))
                return false;
            media_end = renderer->media_batch_count;
            return true;
        }
    }
    const auto* preview = renderer->settings_profile_preview;
    const auto* scene = renderer->settings_profile_dialog;
    if (dialog ? !(scene && scene->active) : !(preview && preview->active)) return true;
    // The preview card is laid out in the page's visible area, so it scrolls
    // under the page's edges instead of over them.
    const auto viewport = dialog ? renderer->settings_scene->viewport : preview->viewport;
    const auto section = [&](auto&& emit) noexcept {
        return paint_stream_push_clip(&paint, viewport.left, viewport.top, viewport.right, viewport.bottom) && emit() &&
               paint_stream_pop_clip(&paint);
    };
    if (!section([&]() noexcept {
            return dialog ? ui_profile_dialog_paint(*scene, theme, &paint) : profile_scene_paint(*preview, theme, &paint);
        }))
        return false;
    media_first = renderer->media_batch_count;
    if (dialog) {
        bool first = true;
        ProfileMedia media;
        for (u32 cursor = 0; ui_profile_dialog_next_media(*scene, &cursor, &media);) {
            const u32 before = renderer->media_quad_count;
            if (!queue_profile_part(renderer, media, {}, 0, first)) return false;
            first = first && renderer->media_quad_count == before;
        }
    } else if (!queue_profile_media(renderer, *preview, theme,
                                    &renderer->settings_preview_effect_media_first_batch))
        return false;
    media_end = renderer->media_batch_count;
    foreground = paint.batch_count;
    if (!section([&]() noexcept {
            return dialog ? ui_profile_dialog_foreground(*scene, theme, &paint)
                          : profile_scene_foreground(*preview, theme, &paint, nullptr, renderer->dpi,
                                                     &renderer->settings_preview_controls_first_batch);
        }))
        return false;
    paint_end = paint.batch_count;
    return true;
}

// Go Live preview thumbnails (embed keys): the large preview atlas when the
// image was reduced there, else the primary atlas.
bool find_call_preview(const D3D11Renderer& renderer, const MediaAssetKey& key, MediaAtlasResult* allocation,
                       u8* domain) noexcept {
    if (!media_asset_key_valid(key)) return false;
    if (renderer.preview_media_atlas && renderer.media_gpu.preview_texture_view) {
        *allocation = media_atlas_peek(renderer.preview_media_atlas, key);
        *domain = 1;
        if (allocation->ok()) return true;
    }
    if (renderer.media_atlas && renderer.media_gpu.texture_view) {
        *allocation = media_atlas_peek(renderer.media_atlas, key);
        *domain = 0;
        return allocation->ok();
    }
    return false;
}
} // namespace renderer_layout_detail
using namespace renderer_layout_detail;
namespace {
// The picture a viewer or media page shows: its large tier, the tier it opened from, or the original-tier video
// frames presented into the primary atlas (domain 0).
MediaAtlasResult viewer_media(const D3D11Renderer& renderer, const MediaAssetKey& key, const MediaAssetKey& fallback,
                              u8* domain) noexcept {
    MediaAtlasResult allocation{};
    allocation.error = MediaAtlasError::not_found;
    *domain = 1;
    if (!renderer.preview_media_atlas || !renderer.media_gpu.preview_texture_view) return allocation;
    allocation = media_atlas_peek(renderer.preview_media_atlas, key);
    if (!allocation.ok()) allocation = media_atlas_peek(renderer.preview_media_atlas, fallback);
    if (!allocation.ok() && renderer.media_atlas && renderer.media_gpu.texture_view) {
        allocation = media_atlas_peek(renderer.media_atlas, key);
        *domain = 0;
    }
    return allocation;
}
// The media page's picture on its stage, whose rounded corners clip a zoomed image; then its queue's thumbnails, each
// cropped to its square and clipped to the list.
bool queue_page_media(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const auto& page = *renderer->media_page;
    u8 domain = 1;
    const auto allocation =
        viewer_media(*renderer, renderer->media_page_key, renderer->media_page_fallback, &domain);
    if (allocation.ok() &&
        !queue_media_quad(renderer, allocation,
                          page.video ? ui_call_video_fit(page.display, allocation.width, allocation.height, false)
                                     : page.display,
                          page.body, false, true,
                          MediaQuadStyle{page.body, 1.f, 0.f, theme.scale.radius_md, 0.f, domain}))
        return false;
    const UiRect list = ui_image_viewer_queue_body(page);
    for (u32 n = 0, rows = page.queue ? ui_image_viewer_queue_rows(page) : 0; n < rows; ++n) {
        MediaAtlasResult thumb{};
        const UiRect tile = ui_image_viewer_queue_thumb(page, n);
        if (page.queue->first + n < page.queue->count &&
            find_call_preview(*renderer, page.queue->rows[n].thumb, &thumb, &domain) &&
            !queue_media_quad(renderer, thumb, ui_call_video_fit(tile, thumb.width, thumb.height, true), list, false,
                              false, MediaQuadStyle{tile, 1.f, 0.f, theme.scale.radius_sm, 0.f, domain}))
            return false;
    }
    return true;
}

bool build_layout(D3D11Renderer* renderer, const Theme& theme,
                  const RendererPresentationStamp* stamp = nullptr, bool replay_shell = false) noexcept {
    renderer_record_typing_dots(renderer, {});
    renderer->theme_editor_paint_first_batch = renderer->theme_editor_paint_end_batch = 0;
    renderer->quick_switcher_status_first_batch = renderer->quick_switcher_status_end_batch = 0;
    renderer->settings_modal_paint_first_batch = 0;
    renderer->popup_paint_first_batch = renderer->popup_paint_end_batch = 0;
    renderer->popup_scene_media_first_batch = renderer->popup_scene_media_end_batch = 0;
    renderer->popup_menu_paint_first_batch = renderer->popup_menu_media_first_batch = 0;
    renderer->settings_choice_paint_first_batch = renderer->settings_choice_paint_end_batch = 0;
    renderer->settings_choice_media_first_batch = renderer->settings_choice_media_end_batch = 0;
    renderer->settings_page_media_first_batch = renderer->settings_page_media_end_batch = 0;
    renderer->media_picker_paint_first_batch = renderer->media_picker_paint_end_batch = 0;
    renderer->media_picker_foreground_first_batch = 0;
    renderer->media_picker_media_first_batch = renderer->media_picker_media_end_batch = 0;
    renderer->chip_media_first_batch = renderer->chip_media_end_batch = 0;
    renderer->content_page_foreground_media_first_batch = renderer->content_page_foreground_media_end_batch = 0;
    // Fractional-DIP viewport, as in the retained scene: integer division would disagree at 125%/150%
    // scales and the rectangle guard below would reject valid frames.
    const float width_dip =
        static_cast<float>(renderer->width) * 96.0f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const float height_dip =
        static_cast<float>(renderer->height) * 96.0f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    begin_media_visibility(renderer);
    renderer->paint_stream.filter_scrollbars = true;
    renderer->paint_stream.scrollbar_hot = renderer->scrollbar_hot;
    const u32 shown = d3d11_renderer_frame_surfaces(*renderer);
    MAICORD_TOUCH_LAYOUT(if (d3d11_renderer_active(renderer->qr_scanner))
                             return build_qr_scanner(renderer, shown, theme);)
    if (!renderer->login_visible && (shown & d3d11_surface_settings_page))
        return build_settings_page(renderer, shown, theme);
    renderer->paint_stream.scrollbar_viewport = renderer->scrollbar_viewport;
    if (d3d11_renderer_active(renderer->popup_scene)) {
        renderer->paint_stream.scrollbar_viewport = renderer->popup_scene->rectangle;
    } else if ((d3d11_renderer_active(renderer->image_viewer)) ||
               d3d11_renderer_form_active(*renderer) ||
               d3d11_renderer_active(renderer->reaction_viewer))
        reset_value(&renderer->paint_stream.scrollbar_viewport);
    if (d3d11_renderer_active(renderer->profile_scene) &&
        !ui_rect_equal(renderer->paint_stream.scrollbar_viewport,
                       renderer->profile_scene->scroll_viewport) &&
        !ui_rect_equal(renderer->paint_stream.scrollbar_viewport,
                       renderer->profile_scene->secondary_viewport))
        reset_value(&renderer->paint_stream.scrollbar_viewport);
    renderer->media_quad_count = 0;
    renderer->zoom_lens_source.ready = false;
    renderer->media_batch_count = 0;
    renderer->popup_media_first_batch = 0;
    // Only the fully written prefixes are passed to presentation and hashing.
    LayoutScratch* const scratch = layout_scratch(renderer);
    if (!scratch) return layout_step_failed(__LINE__);
    if (renderer->login_visible) {
        if (!renderer->login_scene || renderer->login_scene->widgets.count == 0)
            return layout_step_failed(__LINE__);
        const LoginScene& login = *renderer->login_scene;
        UiRect* const selections = scratch->login_selections;
        for (u32 index = 0; index < renderer->login_edit.selection_count; ++index) {
            const TextEditMetric& metric = renderer->login_edit.selections[index];
            selections[index] =
                UiRect{metric.left, metric.top, metric.left + metric.width, metric.top + metric.height};
        }
        LoginCompositionGeometry* const composition = scratch->login_composition;
        for (u32 index = 0; index < renderer->login_composition_metric_count; ++index) {
            const RendererLoginCompositionMetric& source = renderer->login_composition_metrics[index];
            composition[index] = LoginCompositionGeometry{UiRect{source.metric.left, source.metric.top,
                                                                 source.metric.left + source.metric.width,
                                                                 source.metric.top + source.metric.height},
                                                          source.span};
        }
        const TextEditMetric& caret = renderer->login_edit.caret;
        const bool form = d3d11_renderer_text_form_active(*renderer);
        const LoginPresentationInput presentation{
            ConstSlice<UiRect>{selections, renderer->login_edit.selection_count},
            ConstSlice<LoginCompositionGeometry>{composition, renderer->login_composition_metric_count},
            UiRect{caret.left, caret.top, caret.left + caret.width, caret.top + caret.height},
            renderer->login_qr_ready ? &renderer->login_qr_code : nullptr,
            !form && renderer->login_edit.active,
            !form && renderer->login_caret_visible};
        if (!login_presentation_build(login, presentation, theme, width_dip, height_dip, renderer->dpi,
                                      &renderer->paint_stream))
            return layout_step_failed(__LINE__);
        const u32 base_quad = renderer->paint_stream.count;
        if (form && (!renderer->text_form->scene->content.confirmation_only ||
                     !text_form_paint(*renderer->text_form->scene, renderer->text_form->geometry, theme,
                                      &renderer->paint_stream)))
            return layout_step_failed(__LINE__);
        u32 base = renderer->paint_stream.batch_count;
        if (!split_paint_quad_boundary(&renderer->paint_stream, base_quad, &base))
            return layout_step_failed(__LINE__);
        renderer->media_overlay_paint_first_batch = renderer->profile_foreground_first_batch =
            renderer->menu_paint_first_batch = renderer->overlay_paint_first_batch =
                renderer->unread_banner_paint_end_batch = renderer->edit_overlay_paint_first_batch =
                    renderer->form_paint_first_batch = renderer->forum_paint_end_batch = base;
        return true;
    }
    if (!renderer->ui_scene || renderer->ui_scene->count == 0) return layout_step_failed(__LINE__);
    if (!renderer->guild_rail_scene || !renderer->shell_navigation_scene)
        return layout_step_failed(__LINE__);
    ShellPresentationRegions shell{};
    const bool friends_active = d3d11_renderer_active(renderer->friends_scene);
    const bool friends_requests_active = d3d11_renderer_active(renderer->friends_requests_scene);
    const bool browser_active = (shown & d3d11_surface_thread_browser) != 0;
    const bool page_active = (shown & d3d11_surface_content_page) != 0;
    const bool content_hidden = friends_active || browser_active || page_active;
    UiRect* const composer_selections = scratch->composer_selections;
    for (u32 index = 0; !content_hidden && index < renderer->composer_layout.selection_count; ++index) {
        const TextEditMetric& metric = renderer->composer_layout.selections[index];
        composer_selections[index] =
            UiRect{metric.left, metric.top, metric.left + metric.width, metric.top + metric.height};
    }
    const TextEditMetric& composer_caret = renderer->composer_layout.caret;
    TextCompositionMark* const composer_marks = scratch->composer_marks;
    const u32 composer_mark_count =
        content_hidden ? 0u : composer_composition_geometry(*renderer, {composer_marks, kTextCompositionSpanCapacity});
    MessageComposerChipGeometry* const composer_chips = scratch->composer_chips;
    const u32 composer_chip_count =
        content_hidden ? 0u : composer_chip_geometry(*renderer, {composer_chips, kMessageComposerChipGeometryCapacity});
    const MessageComposerPresentationInput composer_presentation{
        ConstSlice<UiRect>{composer_selections,
                           content_hidden ? 0u : renderer->composer_layout.selection_count},
        UiRect{composer_caret.left, composer_caret.top, composer_caret.left + composer_caret.width,
               composer_caret.top + composer_caret.height},
        !content_hidden && renderer->composer_layout.active,
        !content_hidden && renderer->composer_layout.active && renderer->message_composer_scene &&
            renderer->message_composer_scene->caret_visible,
        {composer_marks, composer_mark_count},
        {composer_chips, composer_chip_count}};
    // A frame whose inputs differ from the last build only in the message
    // timeline replays everything painted before it (see RendererShellSegment).
    const u64 segment_key =
        stamp && !content_hidden && !friends_requests_active
            ? shell_segment_key(*stamp, composer_presentation, renderer->paint_stream)
            : 0;
    const bool segment_replayed = replay_shell && segment_key &&
                                  shell_segment_replay(renderer, segment_key, width_dip, height_dip, &shell);
    if (!segment_replayed) {
        if (!shell_presentation_build_chrome(
                *renderer->ui_scene, renderer->navigation_view, renderer->guild_rail_scene,
                renderer->shell_navigation_scene, content_hidden ? nullptr : renderer->message_composer_scene,
                content_hidden ? nullptr : renderer->member_list_scene, theme, width_dip, height_dip,
                &renderer->paint_stream, &shell, &composer_presentation,
                browser_active ? renderer->thread_browser_scene->view->parent_id
                : page_active  ? renderer->content_page_row
                               : 0,
                ShellTextMeasure{renderer->chat_state, renderer->message_measure_cache})) {
            return layout_step_failed(__LINE__);
        }
        if (!paint_threads_launcher(*renderer, browser_active, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
        if (browser_active)
            remove_covered_shell_paint(&renderer->paint_stream, renderer->thread_browser_scene->panel);
        else if (page_active) {
            remove_covered_shell_paint(&renderer->paint_stream, renderer->content_page->panel);
            // The page sits on the chat view's backdrop: on a gradient theme the message column's plate (taken
            // away with the column above) dims the gradient, so the page gets one of its own.
            if (ui_background_active(theme) &&
                !ui_background_paint_canvas(&renderer->paint_stream, renderer->content_page->panel, theme,
                                            theme.base_low))
                return layout_step_failed(__LINE__);
        }
    }
    const MessageScene* message_scene = renderer->message_scene;
    const bool messages_visible = !content_hidden && message_scene && message_scene->active;
    // The thread header takes the top of the message view; the shell segment keeps the chrome's regions.
    UiRect message_view = shell.message_view;
    if (!content_hidden && d3d11_renderer_active(renderer->thread_header)) {
        const auto& header = *renderer->thread_header;
        const UiRect& bar = header.geometry.rectangle;
        if (header.manager != &renderer->ui_scene->widgets || !renderer->chat_state ||
            header.view.thread_id != renderer->chat_state->selected_channel_id ||
            ((bar.left != message_view.left) | (bar.top != message_view.top) | (bar.right != message_view.right) |
             (bar.bottom > message_view.bottom)))
            return layout_step_failed(__LINE__);
        message_view.top = bar.bottom;
    }
    if (!content_hidden &&
        (!message_scene || (!message_scene->active && ui_rect_has_area(message_scene->viewport)) ||
         (message_scene->active && !ui_rect_equal(message_scene->viewport, message_view))))
        return layout_step_failed(__LINE__);

    // Shell media (server icons, conversation, voice, account and member
    // avatars) belongs to the shell segment; the block is left unindented.
    PaintStream& paint = renderer->paint_stream;
    if (!segment_replayed) {
    if (renderer->guild_rail_scene->active && renderer->chat_state &&
        renderer->media_atlas && renderer->media_gpu.texture_view) {
        const GuildRailRowWidget* hovered_row =
            guild_rail_scene_resolve(*renderer->guild_rail_scene, renderer->guild_rail_scene->widgets.hovered);
        for (u32 index = 0; index < renderer->guild_rail_scene->count; ++index) {
            if (renderer->media_quad_count >= kRendererMediaQuadCapacity) break;
            const GuildRailRowWidget& row = renderer->guild_rail_scene->rows[index];
            const UiLayoutNode* layout = guild_rail_scene_layout_node(*renderer->guild_rail_scene, row);
            if (layout && row.view.folder_role == GuildFolderRole::header && !row.view.folder_expanded &&
                !queue_folder_preview(renderer, row, guild_rail_icon_rectangle(layout->rectangle), theme.scale.radius_sm))
                return layout_step_failed(__LINE__);
            if (layout && row.view.folder_role == GuildFolderRole::conversation) {
                if (!queue_conversation_pin(renderer, row, guild_rail_icon_rectangle(layout->rectangle), theme))
                    return layout_step_failed(__LINE__);
                continue;
            }
            const GuildRecord* guild =
                chat_state_store_find_guild(*renderer->chat_state, row.view.id);
            if (!guild || !layout || guild->icon_variant == 0 || guild->icon_hash_bytes == 0) continue;
            const bool hovered = hovered_row == &row;
            const MediaAtlasResult allocation = guild_icon_rail_allocation(renderer->media_atlas, *guild, hovered);
            if (!allocation.ok()) continue;
            // Server artwork is a cover surface, not a glyph inset inside a
            // second placeholder. The media takes the rail tile's rounded square.
            const UiRect icon = guild_rail_icon_rectangle(layout->rectangle);
            // Muted servers sit back in the rail until hovered or selected.
            // A dragged server sits back too.
            const auto& drag = renderer->guild_rail_scene->drag;
            const bool dimmed = (drag.active && drag.source_id == row.view.id) ||
                                (row.view.muted && !row.view.selected && !hovered);
            if (!queue_media_quad(renderer, allocation, icon, renderer->guild_rail_scene->viewport, false, false,
                                  MediaQuadStyle{{}, dimmed ? .5f : 1.f,
                                                 guild_rail_tile_radius(icon, theme.scale.radius_lg),
                                                 0.f, 0.f, 0}))
                return layout_step_failed(__LINE__);
        }
    }

    // The selected server's banner over the top of the channel sidebar,
    // header included: cover-fit in its fixed 130 DIP area, clipped by its
    // sliding container and faded with the list's scroll. The header glass is
    // the same picture blurred under the header while scrolled or hovered.
    if (renderer->guild_banner && renderer_guild_banner_drawn(*renderer) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& shell_scene = *renderer->ui_scene;
        const UiLayoutNode* sidebar = ui_scene_node(shell_scene, UiSemantic::channel_sidebar);
        const UiLayoutNode* header = ui_scene_node(shell_scene, UiSemantic::channel_header);
        MediaAtlasResult allocation = media_atlas_find(renderer->media_atlas, renderer->guild_banner->key);
        if (!allocation.ok())
            allocation = media_atlas_find(renderer->media_atlas, renderer->guild_banner->fallback);
        if (sidebar && header && allocation.ok() && allocation.width && allocation.height) {
            const auto& channels = *renderer->shell_navigation_scene;
            const UiGuildBannerGeometry banner = ui_guild_banner_geometry(
                sidebar->rectangle, header->rectangle, channels.scroll_dips, channels.banner_header_hovered);
            const UiRect picture = ui_call_video_fit(banner.image, allocation.width, allocation.height, true);
            const UiRect clip = ui_rect_intersection(banner.clip, sidebar->rectangle);
            const UiRect glass = ui_rect_intersection(
                clip, {banner.header.left, banner.header.top, banner.header.right, banner.header.bottom + 1});
            const float glass_opacity = banner.glass * banner.opacity;
            if ((banner.opacity > 0 && ui_rect_has_area(clip) &&
                 !queue_media_quad(renderer, allocation, picture, clip, false, false,
                                   MediaQuadStyle{{}, banner.opacity, 0.f, 0.f, 0.f, 0})) ||
                (glass_opacity > 0 && ui_rect_has_area(glass) &&
                 !queue_media_quad(renderer, allocation, picture, glass, false, false,
                                   MediaQuadStyle{{}, glass_opacity, 0.f, 0.f, kUiGuildBannerGlassBlur, 0})))
                return layout_step_failed(__LINE__);
        }
    }
    MAICORD_TOUCH_LAYOUT(if (!queue_touch_active_now(renderer, theme)) return layout_step_failed(__LINE__);)
    if (renderer->shell_navigation_scene->active &&
        renderer->chat_state && renderer->user_store && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& scene = *renderer->shell_navigation_scene;
        const auto private_avatars = [&, renderer](u8 type, u64 channel_id, const UiRect& icon,
                                                   const UiRect& clip) noexcept {
            return queue_private_avatars(
                renderer, channel_id, type,
                type == 3 && ui_private_row_custom_icon(*renderer->chat_state, channel_id).bytes, icon, clip,
                theme.avatar_placeholder);
        };
        const auto* rows_source = renderer->navigation_view ? renderer->navigation_view->private_rows : nullptr;
        const u64 selected_private = renderer->navigation_view && !renderer->navigation_view->friends_mode
                                         ? renderer->chat_state->selected_channel_id
                                         : 0;
        for (u32 i = 0; i < scene.count && renderer->media_quad_count < kRendererMediaQuadCapacity; ++i) {
            const auto& row = scene.rows[i];
            if (!channel_is_private(row.view.type)) continue;
            const auto* avatar = ui_widget_manager_layout_node(scene.widgets, row.icon);
            if (!avatar || !ui_rect_intersects(avatar->rectangle, scene.viewport)) continue;
            // A hovered or selected conversation's nameplate (its still under the animation) sits on the highlight.
            ProfileMedia row_media{};
            if (rows_source) {
                const UiPrivateRowMedia plates[]{UiPrivateRowMedia::nameplate_still, UiPrivateRowMedia::nameplate};
                for (const auto layer : plates) {
                    if (!ui_private_row_media(scene, i, *rows_source, selected_private, !renderer->system_animation_off,
                                              layer, &row_media))
                        continue;
                    const auto plate = media_atlas_find(renderer->media_atlas, row_media.key);
                    if (plate.ok() &&
                        !queue_media_quad(renderer, plate, row_media.rectangle, row_media.clip, false, false,
                                          MediaQuadStyle{{}, 1.f, theme.scale.radius_sm, 0.f, 0.f, 0}))
                        return layout_step_failed(__LINE__);
                }
            }
            if (!private_avatars(row.view.type, row.view.id, avatar->rectangle, scene.viewport))
                return layout_step_failed(__LINE__);
            if (rows_source && ui_private_row_media(scene, i, *rows_source, selected_private, false,
                                                    UiPrivateRowMedia::tag, &row_media)) {
                const auto badge = media_atlas_find(renderer->media_atlas, row_media.key);
                if (badge.ok() && !queue_media_quad(renderer, badge, row_media.rectangle, row_media.clip, false))
                    return layout_step_failed(__LINE__);
            }
        }
        const auto* header_channel =
            renderer->ui_scene->view == UiShellView::private_channels
                ? chat_state_store_find_channel(*renderer->chat_state,
                                                   renderer->chat_state->selected_channel_id)
                : nullptr;
        if (header_channel && channel_is_private(header_channel->type)) {
            const auto avatar = ui_private_header_avatar(*renderer->ui_scene);
            const auto* title = ui_scene_node(*renderer->ui_scene, UiSemantic::title_bar);
            if (title && ui_rect_has_area(avatar) &&
                (!ui_private_avatar_placeholder_paint(
                     &renderer->paint_stream,
                     ui_private_avatar_shape(renderer->chat_state, header_channel->id, header_channel->type), avatar,
                     theme) ||
                 !private_avatars(header_channel->type, header_channel->id, avatar, title->rectangle)))
                return layout_step_failed(__LINE__);
        }
        const auto* voice_states = renderer->navigation_view ? renderer->navigation_view->voice_states : nullptr;
        for (u32 i = 0; voice_states && i < scene.count; ++i) {
            const auto& row = scene.rows[i];
            const auto* layout = row.view.voice_count ? shell_navigation_scene_layout_node(scene, row) : nullptr;
            UiVoiceParticipantRow voice{};
            const UiVoiceParticipants users = ui_voice_participants(row.view, *voice_states);
            for (u32 j = 0; layout && renderer->media_quad_count < kRendererMediaQuadCapacity &&
                            ui_voice_participant_row(row.view, layout->rectangle, users, j, &voice);
                 ++j) {
                if (ui_rect_intersects(voice.avatar, scene.viewport) &&
                    !queue_user_avatar(renderer, voice.state->user_id, voice.avatar, scene.viewport,
                                       theme.avatar_placeholder))
                    return layout_step_failed(__LINE__);
            }
        }
    }
    if (renderer->chat_state && renderer->user_store) {
        const auto* footer = ui_scene_node(*renderer->ui_scene, UiSemantic::channel_footer);
        const auto* user =
            user_store_find(*renderer->user_store, renderer->chat_state->self_user_id);
        MediaAtlasResult allocation{};
        if (footer && user) {
            // The name column always reserves this slot: keep a placeholder
            // until the avatar is resident, as member and message rows do.
            const UiRect avatar = ui_account_avatar_rectangle(footer->rectangle);
            if (!ui_account_speaking_ring_paint(&renderer->paint_stream,
                                                renderer->navigation_view ? renderer->navigation_view->voice_panel
                                                                          : nullptr,
                                                avatar, theme))
                return layout_step_failed(__LINE__);
            if (!paint_stream_push_rounded(&renderer->paint_stream, avatar.left, avatar.top, avatar.right,
                                           avatar.bottom, theme.avatar_placeholder, ui_rect_width(avatar) * .5f))
                return layout_step_failed(__LINE__);
            if (find_user_avatar(*renderer, *user, &allocation) &&
                !queue_avatar(renderer, allocation, avatar, footer->rectangle, theme.avatar_placeholder))
                return layout_step_failed(__LINE__);
        }
    }
    if (browser_active &&
        !ui_thread_browser_scene_paint(*renderer->thread_browser_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    // A content page: its plates, then its pictures cover-fit in their rounded shapes. Its top paint layer follows
    // the media overlay seal (build_timeline_media), over the pictures, and its foreground pictures over that.
    renderer->content_page_foreground_media_first_batch = renderer->content_page_foreground_media_end_batch =
        renderer->media_batch_count;
    if (page_active) {
        const auto& page = *renderer->content_page;
        if (!ui_store_scene_paint(page, theme, &renderer->paint_stream, 0))
            return layout_step_failed(__LINE__);
        for (u32 pass = 0; pass < 2; ++pass) {
            UiStoreMedia picture{};
            bool first = pass != 0;
            for (u32 cursor = 0; renderer->media_atlas && ui_store_scene_next_media(page, &cursor, &picture);) {
                if (picture.foreground != (pass != 0)) continue;
                const auto allocation = media_atlas_peek(renderer->media_atlas, picture.key);
                if (!allocation.ok() || !allocation.width || !allocation.height) continue;
                const u32 before = renderer->media_quad_count;
                if (!queue_media_quad(renderer, allocation,
                                      ui_call_video_fit(picture.rect, allocation.width, allocation.height, true),
                                      picture.clip, false, first,
                                      MediaQuadStyle{picture.mask, 1.f, 0.f, picture.mask_radius, 0.f, 0}))
                    return layout_step_failed(__LINE__);
                first = first && renderer->media_quad_count == before;
            }
            if (!pass) renderer->content_page_foreground_media_first_batch = renderer->media_batch_count;
        }
        renderer->content_page_foreground_media_end_batch = renderer->media_batch_count;
    }
    if (browser_active && renderer->thread_browser_scene->forum) {
        const auto& browser = *renderer->thread_browser_scene;
        for (u32 i = 0; i < browser.count && i < kUiThreadBrowserPageCapacity &&
                        renderer->media_quad_count < kRendererMediaQuadCapacity &&
                        renderer->media_batch_count < kRendererMediaBatchCapacity;
             ++i) {
            ForumChannelThumbnailMedia media{};
            MediaAtlasResult allocation{};
            u8 domain = 0;
            if (!forum_channel_thumbnail_resolve(browser, i, renderer->dpi, &media) ||
                !find_call_preview(*renderer, media.key, &allocation, &domain))
                continue;
            const auto r = media.rectangle;
            if (!queue_media_quad(renderer, allocation, r, media.clip, false, false,
                                  MediaQuadStyle{{}, 1.f, 0.f, 0.f, 0.f, domain}))
                return layout_step_failed(__LINE__);
        }
    }
    if (browser_active && renderer->thread_browser_scene->forum && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& browser = *renderer->thread_browser_scene;
        for (u32 i = 0; i < browser.count && i < kUiThreadBrowserPageCapacity &&
                        renderer->media_quad_count < kRendererMediaQuadCapacity &&
                        renderer->media_batch_count < kRendererMediaBatchCapacity;
             ++i) {
            AvatarMedia media;
            if (forum_channel_avatar_media_resolve(browser, i, &media) &&
                !queue_avatar_media(renderer, media, theme.avatar_placeholder))
                return layout_step_failed(__LINE__);
        }
    }
    if (friends_active && !ui_friends_scene_paint(*renderer->friends_scene, theme, &renderer->paint_stream,
                                                  &renderer->friends_search_geometry, renderer->dpi))
        return layout_step_failed(__LINE__);
    if (friends_active && renderer->user_store && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& scene = *renderer->friends_scene;
        const u32 count = friends_avatar_media_count(scene);
        for (u32 i = 0; i < count && renderer->media_quad_count < kRendererMediaQuadCapacity; ++i) {
            AvatarMedia media;
            if (friends_avatar_media_resolve(scene, *renderer->user_store, i, &media) &&
                !queue_avatar_media(renderer, media, theme.interactive))
                return layout_step_failed(__LINE__);
        }
        // Active Now's activity art and badges over their placeholders (the requests dialog dims them away).
        ProfileMedia art;
        for (u32 i = 0; renderer->media_quad_count < kRendererMediaQuadCapacity &&
                        friends_activity_media_resolve(scene, i, &art);
             ++i)
            if (ui_rect_intersects(art.rectangle, art.clip) && !queue_profile_part(renderer, art, art.mask, art.mask_radius, false))
                return layout_step_failed(__LINE__);
    }
    if (!content_hidden && d3d11_renderer_active(renderer->member_list_scene) &&
        renderer->member_list_scene->users && renderer->media_atlas && renderer->media_gpu.texture_view) {
        const MemberListScene& member_scene = *renderer->member_list_scene;
        const MemberListRowWidget* hovered_row =
            member_list_scene_resolve(member_scene, member_scene.widgets.hovered);
        const u64 media_stamp = member_media_scene_stamp(member_scene);
        for (u32 index = 0; index < member_scene.count; ++index) {
            if (renderer->media_quad_count >= kRendererMediaQuadCapacity) break;
            const MemberListRowWidget& row = member_scene.rows[index];
            if (!member_list_scene_row_resident(member_scene, index) ||
                row.kind != MemberListRowKind::member || row.user_id == 0)
                continue;
            // Resolved once per user and moved with its row (member_media_place).
            MemberMediaPlacement placements[kMemberMediaLayerCount];
            const u32 placed_layers = member_media_place(member_scene, media_stamp, index, placements);
            for (u32 layer = 0; layer < 5; ++layer) {
                MemberMediaPlacement media{};
                MediaAtlasResult allocation{};
                if ((placed_layers >> layer) & 1u) {
                    media = placements[layer];
                    allocation = media_atlas_find(renderer->media_atlas, media.key);
                    if (!allocation.ok() && layer == static_cast<u32>(MemberMedia::avatar)) {
                        // A guild avatar still loading falls back to the shared one.
                        const auto* user = user_store_find(*member_scene.users, row.user_id);
                        if (user) find_user_avatar(*renderer, *user, &allocation);
                    }
                    if (!allocation.ok() && (layer == static_cast<u32>(MemberMedia::nameplate) ||
                                             layer == static_cast<u32>(MemberMedia::decoration))) {
                        // A hovered row's animated ornament still loading keeps its still.
                        const u32 still = static_cast<u32>(layer ? MemberMedia::decoration_still
                                                                 : MemberMedia::nameplate_still);
                        if ((placed_layers >> still) & 1u)
                            allocation = media_atlas_find(renderer->media_atlas, placements[still].key);
                    }
                } else if (layer == static_cast<u32>(MemberMedia::avatar)) {
                    if (!member_plain_avatar_place(member_scene, media_stamp, index, &media)) continue;
                    allocation = media_atlas_peek(renderer->media_atlas, media.key);
                } else {
                    continue;
                }
                const auto r = media.rectangle;
                const bool offline = row.source_row.status == GuildMemberStatus::offline;
                const bool hovered = hovered_row == &row;
                const u32 media_before = renderer->media_quad_count;
                if (allocation.ok() &&
                    !queue_media_quad(renderer, allocation, r, media.clip, media.circular, false,
                                      member_media_quad_style(member_scene, index, layer, r,
                                                              offline && !hovered)))
                    return layout_step_failed(__LINE__);
                if (layer == static_cast<u32>(MemberMedia::avatar))
                    reveal_media_underlay(*renderer, media_before, r, theme.avatar_placeholder);
            }
        }
    }
    // The overlays over that media (rail badges, statuses, the banner's header, conversation marks) belong to the
    // segment too, in batches of their own that move above the timeline below.
    shell.overlay_first = paint_stream_seal(&paint);
    if ((!content_hidden &&
         !shell_presentation_build_member_status_overlay(renderer->member_list_scene, theme, &paint)) ||
        !shell_presentation_build_guild_rail_overlay(*renderer->ui_scene, renderer->guild_rail_scene, theme, &paint) ||
        !shell_presentation_build_account_status_overlay(*renderer->ui_scene, renderer->navigation_view, theme,
                                                         &paint) ||
        !shell_presentation_build_guild_banner_overlay(*renderer->ui_scene, renderer->navigation_view,
                                                       renderer->shell_navigation_scene, theme, &paint,
                                                       {renderer->chat_state, renderer->message_measure_cache}))
        return layout_step_failed(__LINE__);
    if (renderer->navigation_view && renderer->navigation_view->private_rows) {
        const auto& rows = *renderer->navigation_view->private_rows;
        const auto* navigation = ui_scene_node(*renderer->ui_scene, UiSemantic::channel_navigation);
        const u64 selected = renderer->chat_state && !renderer->navigation_view->friends_mode
                                 ? renderer->chat_state->selected_channel_id : 0;
        if ((navigation && !ui_private_rows_overlay_paint(*renderer->shell_navigation_scene,
                                                          ui_rect_intersection(navigation->rectangle,
                                                                               renderer->shell_navigation_scene->viewport),
                                                          rows, selected, theme, &paint)) ||
            (renderer->ui_scene->view == UiShellView::private_channels &&
             !ui_private_header_overlay_paint(*renderer->ui_scene, rows, selected, theme, &paint)) ||
            (!content_hidden && renderer->member_list_scene &&
             !ui_private_member_owner_paint(*renderer->member_list_scene, theme, &paint)))
            return layout_step_failed(__LINE__);
    }

    if (segment_key) shell_segment_capture(renderer, segment_key, shell);
    } // !segment_replayed
    const u32 overlays = paint.batch_count - shell.overlay_first;
    CopyMemory(scratch->shell_overlays, paint.batches + shell.overlay_first, overlays * sizeof(PaintBatch));
    paint.batch_count = paint.sealed_batches = shell.overlay_first;

    if (!build_timeline_media(renderer, scratch, shown, theme, messages_visible, content_hidden))
        return false;
    if (friends_active &&
        !ui_friends_scene_presence_paint(*renderer->friends_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((!content_hidden && renderer->thread_header &&
         !ui_thread_header_paint(*renderer->thread_header, theme, &renderer->paint_stream)) ||
        paint.batch_count + overlays > kMaxPaintBatches)
        return layout_step_failed(__LINE__);
    CopyMemory(paint.batches + paint.batch_count, scratch->shell_overlays, overlays * sizeof(PaintBatch));
    paint.batch_count += overlays;

    const auto* focus_owner = d3d11_renderer_visible_focus_owner(*renderer, shown);
    if (focus_owner && !friends_requests_active &&
        !(shown & d3d11_surface_media_picker) &&
        !d3d11_renderer_active(renderer->popup_scene) &&
        !d3d11_renderer_form_active(*renderer) &&
        !d3d11_renderer_active(renderer->reaction_viewer) &&
        !paint_stream_push_focus(&renderer->paint_stream, *focus_owner, theme.tokens.border.focus))
        return layout_step_failed(__LINE__);
    renderer->edit_overlay_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    if (messages_visible && !paint_chip_icons(renderer, theme, false)) return layout_step_failed(__LINE__);
    UiTypingDotsPaint typing_dots{};
    if (!content_hidden &&
        !shell_presentation_build_composer_overlay(renderer->message_composer_scene, composer_presentation,
                                                   theme, &renderer->paint_stream, renderer->dpi, &typing_dots))
        return layout_step_failed(__LINE__);
    renderer_record_typing_dots(renderer, typing_dots); MAICORD_TOUCH_LAYOUT(if (browser_active && !ui_thread_browser_scene_paint_overlay(*renderer->thread_browser_scene, theme, &renderer->paint_stream)) return layout_step_failed(__LINE__);)
    renderer->overlay_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    // Call view: background and tile plates lead the side-panel layer; its
    // media and foreground (pills, rings, controls) follow below.
    const bool call_visible = (shown & d3d11_surface_call) != 0;
    if (call_visible && !ui_call_scene_paint(*renderer->call_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    MAICORD_TOUCH_LAYOUT(renderer->call_paint_end_batch = paint_stream_seal(&renderer->paint_stream);)
    // A media page leads this layer: its plate, header and toolbar here, its picture, state, player and card below.
    const bool page_visible = (shown & d3d11_surface_media_page) != 0;
    if (page_visible && !ui_image_viewer_paint(*renderer->media_page, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_unread_banner) &&
        !ui_unread_banner_paint(*renderer->unread_banner_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    // Its labels draw here (renderer_draw), under the panels that follow.
    renderer->unread_banner_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
    const u32 pins_paint_first = renderer->paint_stream.count;
    if ((shown & d3d11_surface_pinned_messages) &&
        !ui_pinned_messages_scene_paint(*renderer->pinned_messages_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    const u32 pins_paint_end = renderer->paint_stream.count;
    const u32 search_paint_first = renderer->paint_stream.count;
    if (!build_search_media(renderer, scratch, shown, theme)) return false;
    if (friends_requests_active) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_friends_scene_paint(*renderer->friends_requests_scene, theme, &renderer->paint_stream, nullptr,
                                    renderer->dpi))
            return layout_step_failed(__LINE__);
    }
    if (!(shown & d3d11_surface_search))
        renderer->friends_requests_foreground_first_batch = paint_stream_seal(&renderer->paint_stream);
    if ((shown & d3d11_surface_pinned_messages) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& pins = *renderer->pinned_messages_scene;
        bool first = true;
        for (u32 i = 0; i < pins.count && i < kUiPinnedMessagesVisibleRows &&
                        renderer->media_quad_count < kRendererMediaQuadCapacity &&
                        renderer->media_batch_count < kRendererMediaBatchCapacity;
             ++i) {
            AvatarMedia media;
            if (!pinned_messages_avatar_media_resolve(pins, i, &media)) continue;
            const auto allocation = media_atlas_peek(renderer->media_atlas, media.key);
            if (!allocation.ok()) continue;
            const auto r = media.rectangle;
            const u32 before = renderer->media_quad_count;
            if (!queue_media_quad(renderer, allocation, r, media.clip, true, first))
                return layout_step_failed(__LINE__);
            if (renderer->media_quad_count != before) {
                // Clear only the scene's three neutral avatar shapes, once a loaded
                // quad is queued, so transparent image pixels reveal the result card.
                const UiRect shapes[]{r, {r.left + 10, r.top + 6, r.right - 10, r.top + 14},
                                      {r.left + 6, r.top + 16, r.right - 6, r.bottom - 4}};
                clear_placeholder_quads(&renderer->paint_stream, pins_paint_first, pins_paint_end, shapes, 3);
                first = false;
            }
        }
    }
    if ((shown & d3d11_surface_search) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& search = *renderer->search_scene;
        bool first = true;
        for (u32 i = 0; i < kSearchAvatarMediaSlots &&
                        renderer->media_quad_count < kRendererMediaQuadCapacity &&
                        renderer->media_batch_count < kRendererMediaBatchCapacity;
             ++i) {
            AvatarMedia media;
            if (!search_avatar_media_resolve(search, i, &media)) continue;
            const auto allocation = media_atlas_peek(renderer->media_atlas, media.key);
            if (!allocation.ok()) continue;
            const auto r = media.rectangle;
            const u32 before = renderer->media_quad_count;
            if (!queue_media_quad(renderer, allocation, r, media.clip, true, first))
                return layout_step_failed(__LINE__);
            if (renderer->media_quad_count != before) {
                // Clear only the neutral circle/person inside this exact slot.
                // Transparent profile pixels reveal the actual result card.
                const UiRect shapes[]{r, {r.left + 11, r.top + 7, r.left + 21, r.top + 17},
                                      {r.left + 7, r.top + 19, r.left + 25, r.top + 27}};
                clear_placeholder_quads(&renderer->paint_stream, search_paint_first, renderer->paint_stream.count,
                                        shapes, ui_search_scene_message_scene(search) ? 1 : 3);
            }
            first = false;
        }
    }
    if (friends_requests_active && renderer->user_store && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& scene = *renderer->friends_requests_scene;
        const u32 count = ui_friends_scene_visible_count(scene);
        bool first_media = true;
        for (u32 i = 0; i < count && renderer->media_quad_count < kRendererMediaQuadCapacity; ++i) {
            AvatarMedia media;
            if (!friends_avatar_media_resolve(scene, *renderer->user_store, i, &media)) continue;
            const auto allocation = media_atlas_peek(renderer->media_atlas, media.key);
            if (!allocation.ok()) continue;
            if (!queue_avatar(renderer, allocation, media.rectangle, media.clip, theme.interactive,
                              first_media))
                return layout_step_failed(__LINE__);
            first_media = false;
        }
    }
    if (call_visible && !queue_call_media(renderer, theme)) return layout_step_failed(__LINE__);
    if (page_visible && !queue_page_media(renderer, theme)) return layout_step_failed(__LINE__);
    renderer->friends_requests_media_end_batch = renderer->media_batch_count;
    if (call_visible) {
        const u32 call_foreground = renderer->paint_stream.count;
        if (!ui_call_scene_paint_foreground(*renderer->call_scene, theme, &renderer->paint_stream) ||
            !split_paint_quad_boundary(&renderer->paint_stream, call_foreground,
                                       &renderer->friends_requests_foreground_first_batch))
            return layout_step_failed(__LINE__);
        MAICORD_TOUCH_LAYOUT(seal_call_foreground(renderer);)
    }
    if (page_visible) { // Over the picture: the loading or unavailable state, the hosted player and the audio card.
        const u32 page_foreground = renderer->paint_stream.count;
        if (!ui_image_viewer_paint_overlay(*renderer->media_page, theme, &renderer->paint_stream) ||
            ((shown & d3d11_surface_page_video) &&
             !ui_video_scene_paint(*renderer->video_scene, theme, &renderer->paint_stream)) ||
            (d3d11_renderer_page_audio_visible(*renderer, shown) &&
             !ui_audio_scene_paint(*renderer->audio_scene, theme, &renderer->paint_stream)) ||
            !split_paint_quad_boundary(&renderer->paint_stream, page_foreground,
                                       &renderer->friends_requests_foreground_first_batch))
            return layout_step_failed(__LINE__);
    }
    if (friends_requests_active &&
        !ui_friends_scene_presence_paint(*renderer->friends_requests_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if (friends_requests_active && focus_owner == &renderer->friends_requests_scene->widgets &&
        !d3d11_renderer_active(renderer->popup_scene) &&
        !d3d11_renderer_form_active(*renderer) &&
        !paint_stream_push_focus(&renderer->paint_stream, *focus_owner, theme.tokens.border.focus))
        return layout_step_failed(__LINE__);
    renderer->friends_requests_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
    // Search result link chip icons draw above the search text.
    if ((shown & d3d11_surface_search) && !paint_chip_icons(renderer, theme, true))
        return layout_step_failed(__LINE__);
    renderer->media_picker_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    renderer->media_picker_media_first_batch = renderer->media_batch_count;
    if (shown & d3d11_surface_media_picker) {
        const auto& gallery = *renderer->media_picker_scene;
        {
            const UnfilteredPaint scope(&renderer->paint_stream);
            if (!ui_media_picker_scene_paint(gallery, theme, &renderer->paint_stream,
                                             &renderer->media_picker_edit_geometry, renderer->dpi))
                return layout_step_failed(__LINE__);
        }
        bool first_media = true;
        for (u32 i = 0; i <= gallery.cell_count; ++i) {
            UiMediaPickerMediaSlot slot{};
            if (i < gallery.cell_count ? !ui_media_picker_scene_media(gallery, i, &slot)
                                       : !ui_media_picker_scene_footer_media(gallery, &slot))
                continue;
            const bool emoji = slot.kind == UiMediaPickerItemKind::emoji;
            const MediaAssetKey key =
                slot.regional_flag ? media_asset_regional_flag(static_cast<u16>(slot.regional_flag))
                : emoji ? media_asset_custom_emoji(slot.asset_id, (slot.asset_flags & 1u) != 0)
                        : MediaAssetKey{slot.asset_id, slot.variant, picker_asset_kind(slot.kind),
                                        slot.asset_flags};
            auto* atlas = emoji ? renderer->media_atlas : renderer->preview_media_atlas;
            if (!atlas ||
                !(emoji ? renderer->media_gpu.texture_view : renderer->media_gpu.preview_texture_view))
                continue;
            const auto allocation = media_atlas_peek(atlas, key);
            if (!allocation.ok() || !allocation.width || !allocation.height) continue;
            const auto tile = slot.rectangle;
            if (!queue_media_quad(renderer, allocation,
                                  fit_in(tile, allocation.width, allocation.height, slot.fit == UiMediaPickerFit::cover),
                                  ui_rect_intersection(slot.clip, tile), false, first_media,
                                  MediaQuadStyle{tile, slot.opacity, 0.f, slot.radius, 0.f, static_cast<u8>(!emoji)}))
                return layout_step_failed(__LINE__);
            first_media = false;
        }
        for (u32 i = 0; i < gallery.rail_count; ++i) {
            UiMediaPickerRailMediaSlot slot{};
            if (!ui_media_picker_scene_rail_media(gallery, i, &slot)) continue;
            // Sticker pack covers are catalog previews; server icons live in the main atlas.
            const bool preview = slot.asset_id != 0;
            auto* atlas = preview ? renderer->preview_media_atlas : renderer->media_atlas;
            if (!atlas ||
                !(preview ? renderer->media_gpu.preview_texture_view : renderer->media_gpu.texture_view))
                continue;
            const auto allocation = media_atlas_peek(
                atlas, preview ? MediaAssetKey{slot.asset_id, slot.variant, MediaAssetKind::catalog_preview,
                                               slot.asset_flags}
                               : media_asset_guild_icon(slot.guild_id, slot.variant, slot.animated));
            if (!allocation.ok() || !allocation.width || !allocation.height) continue;
            auto r = slot.rectangle;
            if (preview) {
                const float scale =
                    minimum(ui_rect_width(r) / allocation.width, ui_rect_height(r) / allocation.height);
                const float width = allocation.width * scale, height = allocation.height * scale;
                r = {(r.left + r.right - width) * .5f, (r.top + r.bottom - height) * .5f,
                     (r.left + r.right + width) * .5f, (r.top + r.bottom + height) * .5f};
            }
            if (!queue_media_quad(renderer, allocation, r, slot.clip, false, first_media,
                                  MediaQuadStyle{{}, 1.f, preview ? 0.f : slot.radius, 0.f, 0.f, static_cast<u8>(preview)}))
                return layout_step_failed(__LINE__);
            first_media = false;
        }
    }
    renderer->media_picker_foreground_first_batch = paint_stream_seal(&renderer->paint_stream);
    if ((shown & d3d11_surface_media_picker) &&
        !ui_media_picker_scene_paint_foreground(*renderer->media_picker_scene, theme,
                                                &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    renderer->media_picker_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
    renderer->media_picker_media_end_batch = renderer->media_batch_count;
    // Beside a call, its text chat keeps the message hover toolbar; a media page covers it.
    if (!content_hidden && !page_visible && (!call_visible || renderer->call_scene->chat_open) &&
        !d3d11_renderer_active(renderer->profile_scene) &&
        !(shown & d3d11_surface_media_picker) && renderer->message_action_bar &&
        !(shown & d3d11_surface_message_modal) && !kUiTouchShell && renderer->message_action_bar->active &&
        !message_action_bar_presentation_build(*renderer->message_action_bar, theme,
                                               &renderer->paint_stream)) {
        return layout_step_failed(__LINE__);
    }
    renderer->profile_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    if (renderer->profile_scene &&
        !profile_scene_paint(*renderer->profile_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    renderer->profile_foreground_first_batch = renderer->profile_controls_first_batch = ~0u;
    renderer->popup_media_first_batch = renderer->profile_media_first_batch =
        renderer->profile_effect_media_first_batch = renderer->media_batch_count;
    if (d3d11_renderer_active(renderer->profile_scene)) {
        if (!queue_profile_media(renderer, *renderer->profile_scene, theme,
                                 &renderer->profile_effect_media_first_batch))
            return layout_step_failed(__LINE__);
        renderer->profile_foreground_first_batch = paint_stream_seal(&renderer->paint_stream);
        const auto edit = d3d11_renderer_profile_edit_geometry(*renderer);
        if (!profile_scene_foreground(*renderer->profile_scene, theme, &renderer->paint_stream, &edit,
                                      renderer->dpi, &renderer->profile_controls_first_batch))
            return layout_step_failed(__LINE__);
    }
    // The profile layer ends where the menu and popup layers start.
    renderer->profile_paint_end_batch = renderer->menu_paint_first_batch = renderer->popup_paint_first_batch =
        paint_stream_seal(&renderer->paint_stream);
    renderer->profile_media_end_batch = renderer->menu_media_first_batch = renderer->popup_scene_media_first_batch =
        renderer->popup_scene_media_end_batch = renderer->popup_menu_media_first_batch = renderer->media_batch_count;
    if (shown & d3d11_surface_download) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_download_scene_paint(*renderer->download_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    if (kUiGoLiveDialog && (shown & d3d11_surface_go_live)) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_go_live_scene_paint(*renderer->go_live_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    if (shown & d3d11_surface_message_forward) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        const auto popup_edit = d3d11_renderer_popup_edit_geometry(*renderer);
        if (!ui_message_forward_scene_paint(*renderer->message_forward_scene, theme, &renderer->paint_stream,
                                            &renderer->media_picker_edit_geometry, &popup_edit, renderer->dpi))
            return layout_step_failed(__LINE__);
    }
    // Search, pins and forward copies of inline controls ride their surface;
    // timeline ones painted with the message media (build_timeline_media), a
    // media page's card with its page.
    if ((shown & d3d11_surface_audio) && !d3d11_renderer_timeline_audio_visible(*renderer, shown) &&
        !d3d11_renderer_page_audio_visible(*renderer, shown) &&
        !ui_audio_scene_paint(*renderer->audio_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_poll) && !d3d11_renderer_timeline_poll_visible(*renderer, shown) &&
        !ui_poll_scene_paint(*renderer->poll_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_poll_voters) &&
        !ui_poll_voters_scene_paint(*renderer->poll_voters_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if (shown & d3d11_surface_quick_switcher) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_quick_switcher_scene_paint(*renderer->quick_switcher_scene, theme, &renderer->paint_stream,
                                           &renderer->media_picker_edit_geometry, renderer->dpi))
            return layout_step_failed(__LINE__);
    }
    if (shown & d3d11_surface_inbox) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_inbox_scene_paint(*renderer->inbox_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    if ((shown & d3d11_surface_stream_card) &&
        !ui_stream_card_paint(*renderer->stream_card_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_names_card) &&
        !ui_names_card_paint(*renderer->names_card_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_expression_card) &&
        !ui_expression_card_paint(*renderer->expression_card_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    // The server tag popout: card and banner colour, then (after its banner
    // picture, see below) the foreground under its icon and badge.
    renderer->guild_card_foreground_first_batch = renderer->popup_overlay_paint_first_batch = ~0u;
    renderer->guild_card_banner_media_end_batch = 0;
    if (shown & d3d11_surface_guild_card) {
        if (!ui_guild_card_paint(*renderer->guild_card_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
        renderer->guild_card_foreground_first_batch = paint_stream_seal(&renderer->paint_stream);
        if (!ui_guild_card_paint_foreground(*renderer->guild_card_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    if (shown & d3d11_surface_shortcuts) {
        const UnfilteredPaint scope(&renderer->paint_stream);
        if (!ui_shortcuts_scene_paint(*renderer->shortcuts_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    renderer->popup_menu_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    if (d3d11_renderer_active(renderer->popup_scene) &&
        !popup_presentation_build(*renderer->popup_scene, theme, &renderer->paint_stream,
                                  renderer->message_measure_cache))
        return layout_step_failed(__LINE__);
    renderer->popup_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
    if (d3d11_renderer_active(renderer->reaction_viewer) &&
        !reaction_viewer_presentation_build(*renderer->reaction_viewer, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    if (d3d11_renderer_active(renderer->image_viewer)) {
        const auto& viewer = *renderer->image_viewer;
        if (!ui_image_viewer_paint(viewer, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
        u8 domain = 1;
        const auto allocation =
            viewer_media(*renderer, renderer->image_viewer_key, renderer->image_viewer_fallback, &domain);
        if (allocation.ok()) {
            // The open/close motion travels from the inline preview, outside the body.
            const auto r = viewer.video ? ui_call_video_fit(viewer.display, allocation.width, allocation.height, false)
                                        : viewer.display;
            if (!queue_media_quad(renderer, allocation, r, viewer.reveal < 1 ? viewer.viewport : viewer.body,
                                  false, true,
                                  MediaQuadStyle{{}, ui_image_viewer_media_opacity(viewer), 0.f, 0.f, 0.f, domain}))
                return layout_step_failed(__LINE__);
            // The magnifier reads the settled picture, not the open/close motion.
            if (!viewer.video && viewer.reveal >= 1 && renderer->zoom_lens && renderer->zoom_lens->active)
                resolve_zoom_lens(renderer, theme, allocation, r, domain);
        }
#if defined(MAICORD_TOUCH_SHELL)
        if (!queue_touch_viewer_avatar(renderer, viewer)) return layout_step_failed(__LINE__);
#endif
        // This exclusive overlay returns before the normal tail sets these boundaries. The editor layer is empty
        // while the viewer owns the window: it carries the chrome over the media quad (chevrons, video controls).
        renderer->theme_editor_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
        if (!ui_image_viewer_paint_overlay(viewer, theme, &renderer->paint_stream) ||
            ((shown & d3d11_surface_viewer_video) &&
             !ui_video_scene_paint(*renderer->video_scene, theme, &renderer->paint_stream)))
            return layout_step_failed(__LINE__);
        renderer->theme_editor_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
        // The form layer draws above the viewer chrome: a form opened from the viewer (the link warning of Open in
        // Browser), then the toolbar's tooltips. The text pass already emits the form's labels there.
        if (!queue_forms(renderer, theme)) return layout_step_failed(__LINE__);
        if (shown & d3d11_surface_tooltip) {
            renderer->form_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
            if (!ui_tooltip_paint(*renderer->tooltip_scene, theme, &renderer->paint_stream))
                return layout_step_failed(__LINE__);
        }
        if (!queue_zoom_lens_frame(renderer, theme, false) || !queue_toast(renderer, shown, theme))
            return layout_step_failed(__LINE__);
        return queue_inline_flags(renderer, shown);

    }
    bool first_interaction_media = true;
    renderer->form_paint_first_batch = paint_stream_seal(&renderer->paint_stream);

    // The server tag popout's banner picture leads the interaction media: it
    // draws over the card, under its foreground (icon ring) and icon.
    if ((shown & d3d11_surface_guild_card) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        if (!queue_guild_card_banner(renderer, *renderer->guild_card_scene, nullptr))
            return layout_step_failed(__LINE__);
        renderer->guild_card_banner_media_end_batch = renderer->media_batch_count;
    }

    if ((shown & d3d11_surface_quick_switcher) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& switcher = *renderer->quick_switcher_scene;
        for (u32 slot = 0; slot < switcher.count; ++slot) {
            UiQuickSwitcherMedia media{};
            if (!ui_quick_switcher_scene_media(switcher, slot, renderer->chat_state, &media)) continue;
            const MediaAtlasResult allocation = media_atlas_peek(renderer->media_atlas, media.key);
            if (!allocation.ok()) continue;
            const auto r = media.rectangle;
            if (!queue_media_quad(renderer, allocation, r, media.clip, true,
                                  first_interaction_media))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    if ((shown & d3d11_surface_message_forward) && renderer->media_atlas &&
        renderer->media_gpu.texture_view && renderer->chat_state) {
        const auto& forward = *renderer->message_forward_scene;
        for (u32 slot = 0; slot < forward.count; ++slot) {
            UiMessageForwardMedia media{};
            if (!ui_message_forward_scene_media(forward, slot, renderer->chat_state, &media)) continue;
            const MediaAtlasResult allocation = media_atlas_peek(renderer->media_atlas, media.key);
            if (!allocation.ok()) continue;
            const auto r = media.rectangle;
            if (!queue_media_quad(renderer, allocation, r, media.clip, media.circle, first_interaction_media,
                                  MediaQuadStyle{{}, 1.f, media.radius, 0.f, 0.f, 0}))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    // Screen share sources: their live thumbnails, letterboxed, dimmed under the hover call to action.
    if (kUiGoLiveDialog && (shown & d3d11_surface_go_live)) {
        const auto& scene = *renderer->go_live_scene;
        for (u32 index = 0; index < scene.source_count; ++index) {
            UiRect picture{}, clip{};
            bool dim = false;
            u8 domain = 0;
            MediaAtlasResult allocation{};
            if (!ui_go_live_scene_thumbnail(scene, index, &picture, &clip, &dim) ||
                !find_call_preview(*renderer, scene.sources[index].thumbnail, &allocation, &domain))
                continue;
            if (!queue_media_quad(renderer, allocation, picture, clip, false, first_interaction_media,
                                  MediaQuadStyle{clip, dim ? .4f : 1.f, 0.f, 8.f, 0.f, domain}))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    if ((shown & d3d11_surface_inbox) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& inbox = *renderer->inbox_scene;
        for (u32 slot = 0; slot < inbox.count && slot < kUiInboxVisibleRows; ++slot) {
            AvatarMedia media;
            if (!inbox_avatar_media_resolve(inbox, slot, &media)) continue;
            const u32 before = renderer->media_quad_count;
            if (!queue_avatar_media(renderer, media, theme.avatar_placeholder, first_interaction_media))
                return layout_step_failed(__LINE__);
            first_interaction_media = first_interaction_media && renderer->media_quad_count == before;
        }
    }
    if (shown & d3d11_surface_stream_card) {
        UiStreamCardMedia media{};
        if (ui_stream_card_media(*renderer->stream_card_scene, theme, &media)) {
            u8 domain = 0;
            MediaAtlasResult allocation{};
            if (!find_call_preview(*renderer, media.key, &allocation, &domain))
                allocation.error = MediaAtlasError::not_found;
            if (allocation.ok()) {
                const auto r = ui_call_video_fit(media.rectangle, allocation.width, allocation.height, true);
                if (!queue_media_quad(renderer, allocation, r, media.clip, false, first_interaction_media,
                                      MediaQuadStyle{media.clip, media.opacity, 0.f, media.radius, 0.f, domain}))
                    return layout_step_failed(__LINE__);
                first_interaction_media = false;
            }
        }
    }
    if ((shown & d3d11_surface_names_card) && renderer->media_atlas && renderer->media_gpu.texture_view) {
        UiNamesCardMedia media{};
        for (u32 index = 0; index < kUiNamesCardRows * kUiNamesCardIcons; ++index, media = {}) {
            if (!ui_names_card_media(*renderer->names_card_scene, index, &media)) continue;
            const MediaAtlasResult allocation = media_atlas_find(renderer->media_atlas, media.key);
            if (!allocation.ok() || !allocation.width || !allocation.height) continue;
            if (!queue_media_quad(renderer, allocation, media.rectangle, media.clip, true, first_interaction_media,
                                  MediaQuadStyle{{}, media.opacity, 0.f, 0.f, 0.f, 0}))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    if ((shown & d3d11_surface_expression_card) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        UiExpressionCardMedia media{};
        for (u32 index = 0; index < kUiExpressionCardMediaCount; ++index, media = {}) {
            if (!ui_expression_card_media(*renderer->expression_card_scene, index, &media)) continue;
            const MediaAtlasResult allocation = media_atlas_find(renderer->media_atlas, media.key);
            if (!allocation.ok() || !allocation.width || !allocation.height) continue;
            if (!queue_media_quad(renderer, allocation, fit_in(media.rectangle, allocation.width, allocation.height, false),
                                  media.clip, false, first_interaction_media,
                                  MediaQuadStyle{{}, media.opacity, media.radius, 0.f, 0.f, 0}))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    if ((shown & d3d11_surface_guild_card) && renderer->media_atlas && renderer->media_gpu.texture_view &&
        !queue_guild_card_icons(renderer, *renderer->guild_card_scene, nullptr, true, &first_interaction_media))
        return layout_step_failed(__LINE__);
    if ((shown & d3d11_surface_poll_voters) && renderer->media_atlas &&
        renderer->media_gpu.texture_view) {
        const auto& voters = *renderer->poll_voters_scene;
        for (u32 index = voters.first; index < voters.first + voters.visible; ++index) {
            AvatarMedia media;
            if (!poll_voters_avatar_media_resolve(voters, index, &media)) continue;
            const u32 before = renderer->media_quad_count;
            if (!queue_avatar_media(renderer, media, theme.avatar_placeholder, first_interaction_media))
                return layout_step_failed(__LINE__);
            first_interaction_media = first_interaction_media && renderer->media_quad_count == before;
        }
    }
    // The menu's media start a batch of their own, drawn over the surfaces' media and text.
    first_interaction_media = true;
    renderer->popup_menu_media_first_batch = renderer->media_batch_count;
    if (d3d11_renderer_active(renderer->popup_scene) &&
        renderer->media_atlas && renderer->media_gpu.texture_view) {
        const PopupScene& popup = *renderer->popup_scene;
        for (u32 index = 0; index < popup.item_count; ++index) {
            PopupMediaCommand command{};
            const PopupMediaPresentationStatus resolved =
                popup_media_presentation_resolve(popup, index, &command);
            if (resolved == PopupMediaPresentationStatus::skip) continue;
            if (resolved != PopupMediaPresentationStatus::ready) {
                log_u64(LogLevel::warning, "render", "popup_emoji_layout_rejected", index);
                continue;
            }
            const MediaAssetKey key = popup_media_asset_key(command);
            const MediaAtlasResult allocation = media_atlas_peek(renderer->media_atlas, key);
            if (!allocation.ok()) continue;
            const u32 before = renderer->media_quad_count;
            // A morphing picker rail icon carries its own corner radius.
            const bool shaped = command.corner_radius > 0;
            if (!queue_media_quad(renderer, allocation, command.rectangle, command.clip,
                                  (command.avatar || command.guild_icon) && !shaped, first_interaction_media,
                                  shaped ? MediaQuadStyle{{}, 1.f, command.corner_radius, 0.f, 0.f, 0}
                                         : kPlainMediaQuad)) { return layout_step_failed(__LINE__); }
            if (command.avatar && (popup.items[index].flags & (popup_item_command_row | popup_item_command_category |
                                                                popup_item_command_section)))
                reveal_media_underlay(*renderer, before, command.rectangle, theme.interactive);
            first_interaction_media = false;
        }
    }
    MAICORD_TOUCH_LAYOUT(if (!queue_popup_sheet_picture(renderer)) return layout_step_failed(__LINE__);) renderer->popup_scene_media_end_batch = renderer->media_batch_count;
    // Reaction viewer may share the same clip rectangle, but never a fading
    // popup's media batch. The next loaded quad starts a new batch.
    first_interaction_media = true;
    if (d3d11_renderer_active(renderer->reaction_viewer) &&
        renderer->media_atlas && renderer->media_gpu.texture_view) {
        const ReactionViewer& viewer = *renderer->reaction_viewer;
        for (u32 index = viewer.first_aggregate; index < viewer.aggregate_count; ++index) {
            const UiRect row = reaction_viewer_aggregate_rectangle(viewer, index);
            if (!ui_rect_has_area(row)) break;
            const ReactionViewerAggregate& aggregate = viewer.aggregates[index];
            const u16 flag = aggregate.emoji_id == 0
                                 ? regional_flag_sequence(reaction_viewer_aggregate_name(viewer, index))
                                 : 0;
            if (aggregate.emoji_id == 0 && !flag) continue;
            const MediaAtlasResult allocation = media_atlas_peek(
                renderer->media_atlas,
                flag ? media_asset_regional_flag(flag)
                     : media_asset_custom_emoji(aggregate.emoji_id, (aggregate.flags & 1u) != 0));
            if (!allocation.ok()) continue;
            const float extent = 24.0f;
            const float left = row.left + 8.0f;
            const float top = (row.top + row.bottom - extent) * 0.5f;
            if (!queue_media_quad(renderer, allocation, UiRect{left, top, left + extent, top + extent}, MAICORD_TOUCH_LAYOUT(viewer.touch ? viewer.header :) viewer.body,
                                  false, first_interaction_media))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
        for (u32 index = viewer.first_user; index < viewer.user_count; ++index) {
            const UiRect row = reaction_viewer_user_rectangle(viewer, index);
            if (!ui_rect_has_area(row)) break;
            const ReactionViewerUser& user = viewer.users[index];
            MediaAssetKey avatar_key;
            if (!avatar_media_key(user.id, reaction_viewer_user_avatar_hash(user), &avatar_key)) continue;
            const MediaAtlasResult allocation = media_atlas_peek(renderer->media_atlas, avatar_key);
            if (!allocation.ok()) continue;
            constexpr float extent = 32.0f;
            const float top = (row.top + row.bottom - extent) * 0.5f;
            if (!queue_media_quad(renderer, allocation, UiRect{row.left, top, row.left + extent, top + extent},
                                  viewer.body, true, first_interaction_media))
                return layout_step_failed(__LINE__);
            first_interaction_media = false;
        }
    }
    // Popup paint over the popup media: the server tag popout's busy-game markers.
    renderer->popup_overlay_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    if ((shown & d3d11_surface_guild_card) &&
        !ui_guild_card_paint_overlay(*renderer->guild_card_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    renderer->theme_editor_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
    if (shown & d3d11_surface_theme_editor) {
        if (!paint_stream_push_clip(&renderer->paint_stream, 0, 0, width_dip, height_dip))
            return layout_step_failed(__LINE__);
        renderer->theme_editor_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
        if (!ui_theme_editor_paint(*renderer->theme_editor_scene, theme, &renderer->paint_stream) ||
            !paint_stream_pop_clip(&renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    renderer->theme_editor_paint_end_batch = paint_stream_seal(&renderer->paint_stream);
    // Quick switcher status dots sit on the avatars queued above.
    renderer->quick_switcher_status_first_batch = paint_stream_seal(&renderer->paint_stream);
    if ((shown & d3d11_surface_quick_switcher) &&
        !ui_quick_switcher_scene_presence_paint(*renderer->quick_switcher_scene, theme, &renderer->paint_stream))
        return layout_step_failed(__LINE__);
    renderer->quick_switcher_status_end_batch = paint_stream_seal(&renderer->paint_stream);
    if (!queue_forms(renderer, theme)) return layout_step_failed(__LINE__);
    if (shown & d3d11_surface_tooltip) {
        renderer->form_paint_first_batch = paint_stream_seal(&renderer->paint_stream);
        if (!ui_tooltip_paint(*renderer->tooltip_scene, theme, &renderer->paint_stream))
            return layout_step_failed(__LINE__);
    }
    if (!queue_zoom_lens_frame(renderer, theme, !(shown & d3d11_surface_tooltip)))
        return layout_step_failed(__LINE__);
    if (!queue_toast(renderer, shown, theme)) return layout_step_failed(__LINE__);
    return queue_inline_flags(renderer, shown);
}

// Stamped inputs that build_layout itself moves: media atlas entries a lookup
// erases as stale and the edit geometry scene paint publishes. While they
// hold, the stamp captured before the build still describes the frame.
struct BuildMarks {
    u64 values[13];
};
BuildMarks build_marks(const D3D11Renderer& renderer) noexcept {
    BuildMarks marks{};
    const MediaAtlas* atlases[2]{renderer.media_atlas, renderer.preview_media_atlas};
    for (u32 i = 0; i < 2; ++i) {
        if (const MediaAtlas* atlas = atlases[i]) {
            u64* value = marks.values + i * 6;
            value[0] = atlas->entry_count;
            value[1] = atlas->insertions;
            value[2] = atlas->stale_entries;
            value[3] = atlas->allocations.evicted_entries;
            value[4] = atlas->allocations.full_resets;
            value[5] = atlas->next_allocation_key;
        }
    }
    const UiEditGeometry* geometry[]{&renderer.search_edit_geometry, &renderer.media_picker_edit_geometry,
                                     &renderer.friends_search_geometry};
    u64 hash = kHash64Seed;
    for (const auto* edit : geometry) {
        const u32 selections = minimum<u32>(edit->selection_count, 48);
        hash = hash64_words(hash, &edit->text, sizeof(edit->text) + sizeof(edit->caret));
        hash = hash64_words(hash64_mix(hash, edit->selection_count), edit->selections, selections * sizeof(UiRect));
    }
    marks.values[12] = hash;
    return marks;
}

bool retained_root_is_opaque(const D3D11Renderer& renderer, float viewport_width,
                             float viewport_height) noexcept {
    if (renderer.paint_stream.count == 0 || renderer.paint_stream.batch_count == 0) return false;
    const PaintQuad& root = renderer.paint_stream.quads[0];
    const PaintBatch& batch = renderer.paint_stream.batches[0];
    // An empty clip list fails here too.
    if (batch.clip_index >= renderer.paint_stream.clip_count) return false;
    const PaintClip& clip = renderer.paint_stream.clips[batch.clip_index];
    // The viewport size is derived from pixels and DPI; /fp:fast may round that
    // quotient one ulp above the layout's own edge, so compare with a tolerance
    // far below a physical pixel rather than exactly.
    constexpr float kEdgeTolerance = 1.0f / 64.0f;
    return batch.first_quad == 0 && batch.quad_count != 0 && root.left <= 0.0f && root.top <= 0.0f &&
           root.right + kEdgeTolerance >= viewport_width && root.bottom + kEdgeTolerance >= viewport_height &&
           root.fill.alpha >= 1.0f && root.radius == 0.0f && clip.left <= 0.0f && clip.top <= 0.0f &&
           clip.right + kEdgeTolerance >= viewport_width && clip.bottom + kEdgeTolerance >= viewport_height;
}

void record_drawn_media(D3D11Renderer* renderer) noexcept {
    u64 drawn[kPresentationDamageMediaWordCapacity]{};
    const auto mark = [&](MediaAtlasHandle handle, u8 domain) noexcept {
        if (handle.slot >= kPresentationDamageMediaCapacity || domain >= kPresentationDamageMediaDomainCount) return;
        const u32 bit = domain * kPresentationDamageMediaCapacity + handle.slot;
        drawn[bit / 64] |= u64{1} << (bit & 63);
    };
    for (u32 i = 0; i < renderer->media_quad_count; ++i)
        mark(renderer->media_draw.handle_data[i], renderer->media_draw.domain_data[i]);
    const u32 backdrop = renderer->settings_backdrop_valid
                             ? minimum(renderer->settings_backdrop_media_count, kRendererMediaQuadCapacity)
                             : 0;
    for (u32 i = 0; i < backdrop; ++i)
        mark(renderer->settings_backdrop_media[i], renderer->settings_backdrop_media_domain[i]);
    if (bytes_equal(drawn, renderer->drawn_media, sizeof(drawn))) return;
    copy_bytes(renderer->drawn_media, drawn, sizeof(drawn));
    renderer->drawn_media_changed = true;
}

#if defined(MAICORD_TOUCH_SHELL)
// Two poses stay on at rest: a bottom sheet draws its surface (dx, dy) DIPs from where it is laid out
// (renderer_set_sheet_pose and renderer_set_sheet_card), and the expression keyboard's grid draws its cells `scroll` DIPs
// higher until it is laid out again (renderer_set_grid_scroll), while a change in them (an animation frame, a name
// effect) damages where it is laid out. The damage grows to cover that place moved by either pose and by both. Without
// it a still sheet or grid repainted the wrong place, and each window buffer kept what it last drew there: animations
// and name effects flickered and ran in jumps, and a picture split at the edge of other damage. False while predictive
// back scales the sheet: the whole frame repaints.
bool cover_resting_poses(const D3D11Renderer& renderer, PresentationDamageRect* rectangle) noexcept {
    if (renderer.sheet_scale > 0) return false;
    const bool card = ui_rect_has_area(renderer.sheet_container);
    const float dx = card ? renderer.sheet_dx : 0, dy = renderer.sheet_shift + (card ? renderer.sheet_dy : 0);
    const float scroll = -renderer.stretch.scroll;
    rectangle->left += minimum(0.f, dx);
    rectangle->right += maximum(0.f, dx);
    rectangle->top += minimum(minimum(0.f, dy), minimum(scroll, dy + scroll));
    rectangle->bottom += maximum(maximum(0.f, dy), maximum(scroll, dy + scroll));
    return true;
}
#endif

} // namespace

void d3d11_renderer_shell_segment_release(RendererShellSegment* segment) noexcept {
    renderer_frame_copy_release(&segment->frame);
    reset_value<RendererShellSegment>(segment);
}

void d3d11_renderer_layout_release(D3D11Renderer* renderer) noexcept {
    if (renderer->layout_scratch) pages_release(renderer->layout_scratch);
    renderer->layout_scratch = nullptr;
}

bool d3d11_renderer_build_paint(D3D11Renderer* renderer, const Theme& theme) noexcept {
    return build_layout(renderer, theme);
}

bool d3d11_renderer_paint_layout(D3D11Renderer* renderer, const Theme& theme,
                                 const RendererPresentationStamp& current) noexcept {
    // renderer_present refreshed a stale settings backdrop and captured `current` after it.
    renderer->present_required = false;
    bool media_source_changed = false;
    bool retained = (!renderer->login_visible || d3d11_renderer_login_form_text(*renderer)) &&
                    renderer_presentation_stamp_equal(current, renderer->retained_presentation) &&
                    refresh_media_quad_sources(renderer, &media_source_changed);
    // A typing dots step patches the retained stream; one it cannot take rebuilds.
    if (retained && renderer_typing_dots_pending(*renderer) && !renderer_step_typing_dots(renderer))
        retained = false;
    if (!retained) {
        // Consecutive rejected builds; logged once per power of two with the
        // stream's bounds, so a capacity overflow names itself without
        // writing a line per frame.
        static u32 layout_failures = 0;
        const BuildMarks marks = build_marks(*renderer);
        // An invalidated stamp means an input it does not hash moved (a
        // server pill animating, a rebinding): such a build paints the shell
        // afresh and records it again.
        const bool replay_shell = renderer->retained_presentation.valid;
        g_layout_failed_line = 0;
        if (!build_layout(renderer, theme, &current, replay_shell)) {
            renderer->retained_presentation.valid = false;
            saturating_increment(layout_failures);
            if ((layout_failures & (layout_failures - 1u)) == 0) {
                const auto& paint = renderer->paint_stream;
                const u64 values[] = {layout_failures, g_layout_failed_line, paint.count,
                                      paint.clip_count, paint.batch_count, paint.rejected};
                LogEvent("semantic_scene_layout_failed")
                    .fields("failures\0failed_line\0paint_quads\0paint_clips\0paint_batches\0paint_rejected", values)
                    .write(LogLevel::error, "ui");
            }
            return false;
        }
        layout_failures = 0;
        const BuildMarks built = build_marks(*renderer);
        renderer->retained_presentation = bytes_equal(&built, &marks, sizeof(marks))
                                              ? current
                                              : renderer_capture_presentation_stamp(*renderer, theme);
        ++renderer->paint_stream_builds;
        record_drawn_media(renderer);
        if (!renderer_paint_diff_damage(renderer, theme))
            presentation_damage_invalidate_full(&renderer->presentation_damage);
    }
    if (renderer->paint_stream.rejected != 0 && !renderer->paint_overflow_reported) {
        renderer->paint_overflow_reported = true;
        log_write(LogLevel::error, "render", "ui_paint_stream_capacity_exceeded");
    }
    const float viewport_width =
        static_cast<float>(renderer->width) * 96.0f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    const float viewport_height =
        static_cast<float>(renderer->height) * 96.0f / static_cast<float>(maximum<u32>(renderer->dpi, 1));
    PresentationDamage damage =
        presentation_damage_current(renderer->presentation_damage, viewport_width, viewport_height);
    if (damage.valid && !damage.full && (MAICORD_TOUCH_LAYOUT(renderer_pose_moves(renderer->stretch) ||)
                                         MAICORD_TOUCH_LAYOUT(!cover_resting_poses(*renderer, &damage.rectangle) ||)
                                         !retained_root_is_opaque(*renderer, viewport_width, viewport_height))) {
        presentation_damage_invalidate_full(&renderer->presentation_damage);
        damage =
            presentation_damage_current(renderer->presentation_damage, viewport_width, viewport_height);
    }
    const bool caption = d3d11_renderer_caption_pending(renderer, theme);
    if (!damage.valid && (!renderer->begin_frame_permit || renderer->keep_idle_permit) && !caption) {
        // The only outstanding mutations were for non-visible atlas slots.
        // They do not require a swap-chain present and can become baseline;
        // navigation/layout changes already force a complete scene rebuild.
        presentation_damage_commit(&renderer->presentation_damage);
        renderer_paint_diff_commit(renderer);
        renderer->draw_calls_last_frame = 0;
        renderer->media_draws_last_frame = 0;
        return true;
    }

    RECT logical_rectangle{};
    bool logical_valid = damage.valid;
    if (logical_valid && !damage.full) {
        logical_rectangle = physical_damage_rect(*renderer, damage.rectangle);
        if (!physical_rect_has_area(logical_rectangle)) {
            // The only current mutations mapped outside the physical client.
            presentation_damage_commit(&renderer->presentation_damage);
            logical_valid = false;
        }
    }
    renderer->present_logical_damage_valid = logical_valid;
    renderer->present_logical_damage_full = logical_valid && damage.full;
    *renderer->present_logical_damage_rect.native() = logical_rectangle;

    // DXGI flip-sequential does not make every back buffer inherit the last
    // presented image.  Repaint the union of changes since the current buffer
    // was last displayed (one prior Present for this two-buffer chain).
    renderer->present_full = (logical_valid && damage.full) || (renderer->previous_buffer_damage_valid &&
                                                                renderer->previous_buffer_damage_full);
    renderer->present_required = true;
    if (!renderer->present_full) {
        const bool previous_valid = renderer->previous_buffer_damage_valid &&
                                    physical_rect_has_area(*renderer->previous_buffer_damage_rect.native());
        if (logical_valid && previous_valid) {
            *renderer->present_dirty_rect.native() =
                physical_rect_union(logical_rectangle, *renderer->previous_buffer_damage_rect.native());
        } else if (logical_valid) {
            *renderer->present_dirty_rect.native() = logical_rectangle;
        } else if (previous_valid) {
            renderer->present_dirty_rect = renderer->previous_buffer_damage_rect;
        } else {
            // Preserve the present-driven DXGI clock without rotating an
            // untouched/stale buffer.  One repainted pixel is sufficient to
            // acknowledge a BeginFrame when rounding produced no new damage.
            renderer->present_dirty_rect = {0, 0, 1, 1};
        }
    }
    const RECT* scissor = renderer->present_full ? nullptr : renderer->present_dirty_rect.native();
    return d3d11_renderer_draw_stream(renderer, theme, !retained, !retained || media_source_changed,
                                      scissor) &&
           d3d11_renderer_caption_draw(renderer, theme);
}

} // namespace maicord
#if defined(MAICORD_TOUCH_SHELL)
namespace maicord::renderer_layout_detail {
// The touch viewer's message strip: the author's avatar over its placeholder, fading with the strip. False only when
// queuing failed.
bool queue_touch_viewer_avatar(D3D11Renderer* renderer, const UiImageViewer& viewer) noexcept {
    const UiRect avatar = ui_image_viewer_strip_avatar(viewer);
    const UserRecord* user = ui_rect_has_area(avatar) && renderer->user_store
                                 ? user_store_find(*renderer->user_store, viewer.message.author_id)
                                 : nullptr;
    const float opacity = viewer.reveal * viewer.chrome * viewer.bar * viewer.backdrop;
    MediaAtlasResult picture{};
    return !user || opacity <= 0 || !find_user_avatar(*renderer, *user, &picture) ||
           queue_media_quad(renderer, picture, avatar, viewer.viewport, true, false,
                            MediaQuadStyle{{}, opacity, 0.f, 0.f, 0.f, 0});
}
// Touch Home's Active Now: each shown card's activity picture in its art tile and its avatar over the placeholder,
// clipped to the strip. False only when queuing failed.
bool queue_touch_active_now(D3D11Renderer* renderer, const Theme& theme) noexcept {
    const UiLayoutNode* strip = ui_scene_node(*renderer->ui_scene, UiSemantic::active_now);
    const NavigationActiveNow* now = renderer->navigation_view ? renderer->navigation_view->touch_active_now : nullptr;
    if (!strip || !now || !renderer->user_store || !renderer->media_atlas || !renderer->media_gpu.texture_view)
        return true;
    ShellTouchActiveGeometry g{};
    for (u32 i = 0; renderer->media_quad_count < kRendererMediaQuadCapacity &&
                    shell_touch_active_card(strip->rectangle, *now, i, &g);
         ++i) {
        if (!ui_rect_intersects(g.card, strip->rectangle)) continue;
        if (const ProfileMedia* art = now->cards[i].art) {
            ProfileMedia picture = *art;
            // A custom emoji sits in the middle of the tile, as a Unicode emoji's text does (shell_text_presentation).
            const bool emoji = art->key.kind == MediaAssetKind::custom_emoji;
            picture.rectangle = picture.mask =
                emoji ? ui_rect_shrink(g.picture, kShellTouchActiveEmojiInset) : g.picture;
            picture.mask_radius = emoji ? 0.f : art->mask_radius;
            picture.clip = strip->rectangle;
            if (!queue_profile_part(renderer, picture, picture.mask, picture.mask_radius, false))
                return false;
        }
        if (!queue_user_avatar(renderer, now->cards[i].user_id, g.avatar, strip->rectangle, theme.avatar_placeholder))
            return false;
    }
    return true;
}
} // namespace maicord::renderer_layout_detail
#endif
