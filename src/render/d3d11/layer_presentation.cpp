#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "renderer_interaction_state.hpp"

namespace maicord {

namespace {

// Damages `rectangle` grown by `fringe` DIPs, clipped to the viewport.
void damage_with_fringe(D3D11Renderer* renderer, const UiRect& rectangle, float fringe) noexcept {
    if (renderer->dpi && rectangle.left < rectangle.right && rectangle.top < rectangle.bottom) {
        const float scale = 96.f / static_cast<float>(renderer->dpi);
        presentation_damage_add(&renderer->presentation_damage,
                                {rectangle.left - fringe, rectangle.top - fringe, rectangle.right + fringe,
                                 rectangle.bottom + fringe},
                                {0, 0, static_cast<float>(renderer->width) * scale,
                                 static_cast<float>(renderer->height) * scale});
    }
}

// The settled rectangle a surface draws in (empty without its scene).
UiRect surface_rectangle(const D3D11Renderer& renderer, RendererLayerSurface surface) noexcept {
    switch (surface) {
    case RendererLayerSurface::profile:
        return renderer.profile_scene ? renderer.profile_scene->rectangle : UiRect{};
    case RendererLayerSurface::gallery:
        return renderer.media_picker_scene ? renderer.media_picker_scene->panel : UiRect{};
    case RendererLayerSurface::popup: {
        const u32 shown = d3d11_renderer_shown<d3d11_surfaces_popup>(renderer);
        if (shown & d3d11_surface_shortcuts) return renderer.shortcuts_scene->viewport;
        if (shown & d3d11_surface_download) return renderer.download_scene->viewport;
        if (shown & d3d11_surface_go_live) return renderer.go_live_scene->viewport;
        if (shown & d3d11_surface_message_forward) return renderer.message_forward_scene->viewport;
        if (shown & d3d11_surface_quick_switcher) return renderer.quick_switcher_scene->viewport;
        if (shown & d3d11_surface_inbox) return renderer.inbox_scene->panel;
        return renderer.popup_scene ? renderer.popup_scene->rectangle : UiRect{};
    }
    case RendererLayerSurface::settings_choice:
        return renderer.popup_scene ? renderer.popup_scene->rectangle : UiRect{};
    case RendererLayerSurface::theme_editor:
        return renderer.theme_editor_scene ? renderer.theme_editor_scene->panel : UiRect{};
    case RendererLayerSurface::forum_form:
        return renderer.forum_form && renderer.forum_form->scene ? renderer.forum_form->scene->viewport : UiRect{};
    default: return {};
    }
}

} // namespace

bool renderer_set_layer_opacity(D3D11Renderer* renderer, RendererLayerSurface surface,
                                float opacity) noexcept {
    float* value = nullptr;
    switch (surface) {
    case RendererLayerSurface::profile:
        value = &renderer->layer_opacity.profile;
        break;
    case RendererLayerSurface::gallery:
        value = &renderer->layer_opacity.gallery;
        break;
    case RendererLayerSurface::popup:
        value = &renderer->layer_opacity.popup;
        break;
    case RendererLayerSurface::settings_choice:
        value = &renderer->layer_opacity.settings_choice;
        break;
    case RendererLayerSurface::theme_editor:
        value = &renderer->layer_opacity.theme_editor;
        break;
    case RendererLayerSurface::forum_form:
        value = &renderer->layer_opacity.forum_form;
        break;
    default: return false;
    }
    opacity = opacity >= 0 && opacity <= 1 ? opacity : 1;
    if (*value == opacity) return false;
    *value = opacity;
    // Cover rounded antialiasing and the exterior shadow: 12 DIP out and, on a dark theme, 18 below.
    damage_with_fringe(renderer, surface_rectangle(*renderer, surface), 18);
    return true;
}

bool renderer_set_layer_transform(D3D11Renderer* renderer, RendererLayerSurface surface, float scale,
                                  float origin_x, float origin_y, float shift_x, float shift_y) noexcept {
    if (!(scale > 0 && scale <= 1) || !ui_extent_valid(origin_x) || !ui_extent_valid(origin_y) ||
        !(shift_x >= -kRendererMaximumLayerShift && shift_x <= kRendererMaximumLayerShift) ||
        !(shift_y >= -kRendererMaximumLayerShift && shift_y <= kRendererMaximumLayerShift))
        scale = 1, origin_x = origin_y = shift_x = shift_y = 0;
    if (scale == 1) origin_x = origin_y = 0;
    auto& transform = renderer->layer_transform[static_cast<u32>(surface)];
    if (transform.scale == scale && transform.origin_x == origin_x && transform.origin_y == origin_y &&
        transform.shift_x == shift_x && transform.shift_y == shift_y)
        return false;
    // A shrinking surface stays inside its settled rectangle (and its shadow); a shifted one moves at most this far.
    const float moved = maximum(maximum(transform.shift_x < 0 ? -transform.shift_x : transform.shift_x,
                                        transform.shift_y < 0 ? -transform.shift_y : transform.shift_y),
                                maximum(shift_x < 0 ? -shift_x : shift_x, shift_y < 0 ? -shift_y : shift_y));
    transform = {scale, origin_x, origin_y, shift_x, shift_y};
    damage_with_fringe(renderer, surface_rectangle(*renderer, surface), 18 + moved);
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
bool renderer_set_stack_pose(D3D11Renderer* renderer, float under_shift, float over_shift, float split, float scrim,
                             bool backdrop, float fixed) noexcept {
    if (!paint_coordinate_valid(under_shift) || !paint_coordinate_valid(over_shift) || !(split >= 0) ||
        !paint_coordinate_valid(split) || !(scrim >= 0 && scrim <= 1) || !(fixed >= 0) || !(fixed <= split))
        under_shift = over_shift = split = scrim = fixed = 0;
    if (renderer->stack_under_shift == under_shift && renderer->stack_over_shift == over_shift &&
        renderer->stack_split == split && renderer->stack_scrim == scrim && renderer->stack_backdrop == backdrop &&
        renderer->stack_fixed == fixed)
        return false;
    renderer->stack_under_shift = under_shift;
    renderer->stack_over_shift = over_shift;
    renderer->stack_split = split;
    renderer->stack_scrim = scrim;
    renderer->stack_backdrop = backdrop;
    renderer->stack_fixed = fixed;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_stack_layers(D3D11Renderer* renderer, bool overlap, float rise, float under_alpha, float over_alpha,
                               u8 ghost, u32 serial) noexcept {
    const auto unit = [](float value) noexcept { return value >= 0 && value <= 1; };
    if (!overlap || !unit(rise) || !unit(under_alpha) || !unit(over_alpha) || ghost > 2)
        overlap = false, rise = 0, under_alpha = over_alpha = 1, ghost = 0, serial = 0;
    if (renderer->stack_overlap == overlap && renderer->stack_rise == rise &&
        renderer->stack_under_alpha == under_alpha && renderer->stack_over_alpha == over_alpha &&
        renderer->stack_ghost == ghost && renderer->stack_ghost_serial == serial)
        return false;
    renderer->stack_overlap = overlap;
    renderer->stack_rise = rise;
    renderer->stack_under_alpha = under_alpha;
    renderer->stack_over_alpha = over_alpha;
    renderer->stack_ghost = ghost;
    renderer->stack_ghost_serial = serial;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_stretch(D3D11Renderer* renderer, const UiRect& viewport, float edge, float scale) noexcept {
    RendererStretchPose& pose = renderer->stretch;
    const float overscroll = scale > 1 && scale < 2 && paint_coordinate_valid(edge) ? scale - 1 : 0;
    if (pose.overscroll == overscroll && pose.edge == edge && ui_rect_equal(pose.list, viewport))
        return false;
    pose.list = viewport;
    pose.edge = edge;
    pose.overscroll = overscroll;
    pose.timeline = renderer->message_scene && ui_rect_equal(viewport, renderer->message_scene->viewport);
    pose.sheet = overscroll != 0 && d3d11_renderer_active(renderer->guild_card_scene) &&
                 ui_rect_equal(viewport, ui_guild_card_sheet_view(*renderer->guild_card_scene));
    ++renderer->stretch_serial;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_row_shift(D3D11Renderer* renderer, const UiRect& band, float shift) noexcept {
    RendererStretchPose& pose = renderer->stretch;
    shift = paint_coordinate_valid(shift) ? shift : 0;
    if (pose.shift == shift && ui_rect_equal(pose.row, band)) return false;
    pose.row = band;
    pose.messages = renderer->message_scene ? renderer->message_scene->viewport : UiRect{};
    pose.shift = shift;
    ++renderer->stretch_serial;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_press_scale(D3D11Renderer* renderer, const UiRect& pressed, float scale) noexcept {
    RendererStretchPose& pose = renderer->stretch;
    const float press = scale > .5f && scale < 1 ? 1 - scale : 0;
    if (pose.press == press && (press == 0 || ui_rect_equal(pose.pressed, pressed))) return false;
    pose.pressed = pressed;
    pose.press = press;
    ++renderer->stretch_serial;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_grid_scroll(D3D11Renderer* renderer, const UiRect& band, const UiRect& window, float scroll) noexcept {
    RendererStretchPose& pose = renderer->stretch;
    scroll = paint_coordinate_valid(scroll) ? scroll : 0;
    if (pose.scroll == scroll && ui_rect_equal(pose.band, band) && ui_rect_equal(pose.window, window))
        return false;
    // The grid moves inside its window (under the gallery's sheet shift): only that changes on screen.
    const float shift = renderer->sheet_surface == RendererLayerSurface::gallery ? renderer->sheet_shift : 0;
    const auto moved = [&](const UiRect& r) noexcept {
        return UiRect{r.left, r.top + shift, r.right, r.bottom + shift};
    };
    damage_with_fringe(renderer, moved(pose.window), 0);
    damage_with_fringe(renderer, moved(window), 0);
    ++renderer->stretch_serial;
    pose.band = band;
    pose.window = window;
    pose.scroll = scroll;
    return true;
}

bool renderer_set_sheet_pose(D3D11Renderer* renderer, RendererLayerSurface surface, float shift, float scrim) noexcept {
    if (!paint_coordinate_valid(shift) || !(scrim >= 0 && scrim <= 1)) shift = scrim = 0;
    if (renderer->sheet_shift == shift && renderer->sheet_scrim == scrim && renderer->sheet_surface == surface)
        return false;
    // The expression keyboard moving under no scrim changes only its panel, where it was and where it is now (with
    // its rounded top and shadow); anything else (a scrim over the page, another surface) the whole viewport.
    const UiRect panel = surface_rectangle(*renderer, RendererLayerSurface::gallery);
    if (surface == RendererLayerSurface::gallery && renderer->sheet_surface == surface && scrim == 0 &&
        renderer->sheet_scrim == 0 && ui_rect_has_area(panel)) {
        damage_with_fringe(renderer, {panel.left, panel.top + renderer->sheet_shift, panel.right,
                                      panel.bottom + renderer->sheet_shift}, 18);
        damage_with_fringe(renderer, {panel.left, panel.top + shift, panel.right, panel.bottom + shift}, 18);
    } else {
        presentation_damage_invalidate_full(&renderer->presentation_damage);
    }
    renderer->sheet_shift = shift;
    renderer->sheet_scrim = scrim;
    renderer->sheet_surface = surface;
    return true;
}

void renderer_set_lift_pose(D3D11Renderer* renderer, const UiRect& column, float rider_top, float lift,
                            bool list) noexcept {
    const bool valid = ui_rect_has_area(column) && paint_coordinate_valid(rider_top) && paint_coordinate_valid(lift) &&
                       lift != 0;
    // The column as it was posed and as it is: the rest of the screen does not change. A posed column takes its damage
    // each frame, as the damage of a change in it (a caret, the composer's buttons) stands where it is laid out.
    damage_with_fringe(renderer, renderer->lift_column, 0);
    renderer->lift_column = valid ? column : UiRect{};
    damage_with_fringe(renderer, renderer->lift_column, 0);
    renderer->lift_rider_top = valid ? rider_top : 0;
    renderer->lift = valid ? lift : 0;
    renderer->lift_list = valid && list;
}

bool renderer_set_sheet_card(D3D11Renderer* renderer, const UiRect& container, float dx, float dy) noexcept {
    const bool valid = ui_rect_has_area(container) && paint_coordinate_valid(dx) && paint_coordinate_valid(dy);
    const UiRect shown = valid ? container : UiRect{};
    dx = valid ? dx : 0, dy = valid ? dy : 0;
    if (ui_rect_equal(renderer->sheet_container, shown) && renderer->sheet_dx == dx && renderer->sheet_dy == dy)
        return false;
    renderer->sheet_container = shown;
    renderer->sheet_dx = dx;
    renderer->sheet_dy = dy;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_sheet_scale(D3D11Renderer* renderer, float scale) noexcept {
    if (!(scale > 0 && scale < 1)) scale = 0;
    if (renderer->sheet_scale == scale) return false;
    renderer->sheet_scale = scale;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_capture_sheet_ghost(D3D11Renderer* renderer, const UiRect& rect) noexcept {
    renderer_release_sheet_ghost(renderer);
    if (!ui_rect_has_area(rect) || !paint_coordinate_valid(rect.left) || !paint_coordinate_valid(rect.bottom))
        return false;
    renderer->sheet_ghost_rect = rect;
    renderer->sheet_ghost_capture = true;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_sheet_ghost_ready(const D3D11Renderer& renderer) noexcept {
    return renderer.sheet_ghost_valid;
}

bool renderer_set_sheet_ghost(D3D11Renderer* renderer, float shift, float scrim) noexcept {
    if (!paint_coordinate_valid(shift) || !(scrim >= 0 && scrim <= 1)) shift = scrim = 0;
    if (renderer->sheet_ghost_shift == shift && renderer->sheet_ghost_scrim == scrim) return false;
    renderer->sheet_ghost_shift = shift;
    renderer->sheet_ghost_scrim = scrim;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

void renderer_release_sheet_ghost(D3D11Renderer* renderer) noexcept {
    if (renderer->sheet_ghost_valid || renderer->sheet_ghost_capture)
        presentation_damage_invalidate_full(&renderer->presentation_damage);
    gpu_release(renderer->sheet_ghost_view);
    gpu_release(renderer->sheet_ghost);
    renderer->sheet_ghost_valid = renderer->sheet_ghost_capture = false;
    renderer->sheet_ghost_shift = renderer->sheet_ghost_scrim = 0;
}

bool renderer_sheet_popout(const D3D11Renderer& renderer, RendererLayerSurface* surface, UiRect* card) noexcept {
    const u32 shown = d3d11_renderer_shown<d3d11_surface_guild_card | d3d11_surface_expression_card |
                                           d3d11_surface_names_card | d3d11_surface_stream_card>(renderer);
    const UiHoverCard* hover = (shown & d3d11_surface_expression_card)
                                   ? static_cast<const UiHoverCard*>(renderer.expression_card_scene)
                               : (shown & d3d11_surface_guild_card) ? renderer.guild_card_scene
                               : (shown & d3d11_surface_names_card) ? static_cast<const UiHoverCard*>(renderer.names_card_scene)
                               : (shown & d3d11_surface_stream_card) ? renderer.stream_card_scene
                                                                     : nullptr;
    const ProfileScene* profile = renderer.profile_scene;
    const UiLayoutNode* panel =
        !hover && d3d11_renderer_active(profile) && profile->presentation == ProfilePresentation::popout &&
                !renderer.login_visible && !(renderer.settings_scene && renderer.settings_scene->active)
            ? ui_widget_manager_layout_node(profile->widgets, profile->panel)
            : nullptr;
    if (!hover && !panel) return false;
    *surface = hover ? RendererLayerSurface::popup : RendererLayerSurface::profile;
    *card = hover ? hover->settled : panel->rectangle;
    // The profile sheet is the whole sheet (ProfileScene::sheet): its card starts under the handle band and ends above
    // the bottom padding, so the sheet's panel lies exactly under the profile.
    if (!hover && profile->sheet > 0)
        *card = ui_rect_inset(*card, {0, kUiTouchSheetContentTop, 0, kUiTouchSheetPadding});
    return true;
}

bool renderer_set_touch_selection(D3D11Renderer* renderer, const PaintQuad* quads, u32 count) noexcept {
    count = minimum(count, kUiTouchSelectionQuads);
    const usize bytes = count * sizeof(PaintQuad);
    if (renderer->touch_selection_count == count && bytes_equal(renderer->touch_selection, quads, bytes))
        return false;
    copy_bytes(renderer->touch_selection, quads, bytes);
    renderer->touch_selection_count = count;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

bool renderer_set_access_focus(D3D11Renderer* renderer, const PaintQuad* ring) noexcept {
    if (!ring ? !renderer->access_focus_shown
              : renderer->access_focus_shown && bytes_equal(&renderer->access_focus, ring, sizeof(PaintQuad)))
        return false;
    renderer->access_focus_shown = ring != nullptr;
    if (ring) renderer->access_focus = *ring;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}
#endif

bool renderer_set_settings_modal_progress(D3D11Renderer* renderer, float progress) noexcept {
    progress = progress >= 0 && progress <= 1 ? progress : 1;
    if (renderer->settings_modal_progress == progress) return false;
    renderer->settings_modal_progress = progress;
    presentation_damage_invalidate_full(&renderer->presentation_damage);
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
void renderer_damage_in_app_notice(D3D11Renderer* renderer, const UiRect& card) noexcept {
    // The popover shadow below it reaches 12 DIP out and 6 DIP down.
    damage_with_fringe(renderer, card, 20);
}

void renderer_set_in_app_notice_bar(D3D11Renderer* renderer, const UiRect& bar) noexcept {
    PaintStream& stream = renderer->paint_stream;
    const u32 index = renderer->in_app_notice_bar_clip;
    if (index >= stream.clip_count || stream.clips[index].top != bar.top || stream.clips[index].bottom != bar.bottom)
        return;
    PaintClip& clip = stream.clips[index];
    const float right = maximum(clip.left, minimum(bar.right, renderer->in_app_notice_scene
                                                                   ? renderer->in_app_notice_scene->viewport.right
                                                                   : bar.right));
    if (clip.right == right) return;
    damage_with_fringe(renderer, {minimum(clip.right, right), clip.top, maximum(clip.right, right), clip.bottom}, 1);
    clip.right = right;
}
#endif

bool renderer_set_toast_opacity(D3D11Renderer* renderer, float opacity) noexcept {
    opacity = opacity >= 0 && opacity <= 1 ? opacity : 1;
    if (renderer->toast_opacity == opacity) return false;
    renderer->toast_opacity = opacity;
    // The popover shadow below it reaches 12 DIP out and 6 DIP down.
    damage_with_fringe(renderer, renderer->toast_scene ? renderer->toast_scene->rectangle : UiRect{}, 20);
    return true;
}

bool renderer_set_tooltip_entrance(D3D11Renderer* renderer, float remaining) noexcept {
    remaining = remaining >= 0 && remaining <= 1 ? remaining : 0;
    if (renderer->tooltip_entrance_remaining == remaining) return false;
    renderer->tooltip_entrance_remaining = remaining;
    damage_with_fringe(renderer, renderer->tooltip_scene ? renderer->tooltip_scene->rectangle : UiRect{}, 12);
    return true;
}

} // namespace maicord
