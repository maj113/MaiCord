#include "maicord/ui/store/store_scene.hpp"
#include "renderer_text_internal.hpp"
#include "maicord/ui/account/profile_appearance.hpp"
#include "maicord/ui/theme/role_color.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/ui/chat/messages/action_bar_presentation.hpp"
#include "maicord/ui/shell/popup_presentation.hpp"
#include "maicord/ui/media/picker_presentation.hpp"
#include "maicord/ui/chat/messages/reaction_viewer_presentation.hpp"
#include "maicord/ui/shell/text_presentation.hpp"
#include "maicord/ui/chat/threads/header.hpp"
#include "renderer_edit.hpp"
#include "renderer_login_form.hpp"

namespace maicord {
namespace renderer_text_detail {

// Glyph inputs beyond the projection (appearance and thread header revisions,
// a hovered name effect) key the shell exactly; the composer's go into its own projection.
// Out of line: its lookups would otherwise widen the frame of the whole build.
__declspec(noinline) u64 retention_shell_inputs(const D3D11Renderer& renderer, u32 shown) noexcept {
    u64 inputs = kHash64Seed;
    const bool settings_active = (shown & d3d11_surface_settings_page) != 0;
    const bool friends_active =
        !settings_active && d3d11_renderer_active(renderer.friends_scene);
    // A hovered header chip or quote restyles its message's retained text.
    if (renderer.message_scene && renderer.message_scene->header_hover_message_id)
        inputs = hash64_mix(hash64_mix(inputs, renderer.message_scene->header_hover_message_id),
                            renderer.message_scene->header_hover_target);
    const bool browser_active = (shown & d3d11_surfaces_content_panel) != 0;
    // Display Name Styles changes the face and effect of every styled name; a role's colours or a server's
    // ENHANCED_ROLE_COLORS change the gradient names, which no projection carries.
    if (!settings_active && renderer.user_store)
        inputs = hash64_mix(inputs, u64{renderer.user_store->appearance.revision} << 1 | g_ui_display_name_styles_off);
    if (!settings_active && renderer.chat_state)
        inputs = hash64_mix(inputs, renderer.chat_state->role_style_mutations);
    if (!settings_active && !friends_active && !browser_active && renderer.thread_header)
        inputs = hash64_mix(inputs, renderer.thread_header->revision);
    if (!settings_active && !friends_active && !browser_active && renderer.message_scene &&
        renderer.user_store && renderer.chat_state) {
        // Ordinary row hover changes paint and the action-bar suffix. Only a
        // visible author name effect changes the retained base glyphs; grouped
        // rows have no author header to animate.
        const auto& scene = *renderer.message_scene;
        const auto* hovered = message_scene_resolve(scene, scene.widgets.hovered);
        const auto* record = hovered && !hovered->grouped && scene.timeline && scene.timeline->store
                                 ? message_store_resolve(*scene.timeline->store, hovered->message)
                                 : nullptr;
        if (record) {
            const auto* channel = chat_state_store_find_channel(*renderer.chat_state, record->channel_id);
            // Match message_author_layout: only a DM or group DM author shows a display-name effect, and a server
            // author's enhanced role gradient moves while hovered.
            const auto& users = *renderer.user_store;
            const auto* styled =
                !channel || !channel->guild_id ? user_appearance_find(users.appearance, record->author_id) : nullptr;
            bool moves = styled && profile_name_effect(styled->name, true).kind;
            const auto* members = renderer.message_text ? renderer.message_text->guild_members : nullptr;
            if (!moves && channel && channel->guild_id && members) {
                const auto* member = guild_member_store_find(*members, channel->guild_id, record->author_id);
                const auto* role =
                    member && member->color_role_id
                        ? chat_state_store_find_role(*renderer.chat_state, channel->guild_id, member->color_role_id)
                        : nullptr;
                moves = role && ui_role_gradient(*renderer.chat_state, *role);
            }
            if (moves) {
                inputs = hash64_mix(inputs, record->id);
                inputs = hash64_mix(inputs, scene.widgets.hover_started_ms << 1 | renderer.window_inactive);
            }
        }
    }
    return inputs;
}

// The composer the shell shows (none on the login form, in Settings, Friends, the thread browser and content pages).
static const MessageComposerScene* shell_composer(const D3D11Renderer& renderer, u32 shown) noexcept {
    return d3d11_renderer_login_form_text(renderer) ||
                   (shown & (d3d11_surface_settings_page | d3d11_surfaces_content_panel)) ||
                   d3d11_renderer_active(renderer.friends_scene)
               ? nullptr
               : renderer.message_composer_scene;
}

// The composer's glyph inputs beyond its projection: the draft's styles and its selection.
u64 retention_composer_inputs(const D3D11Renderer& renderer, u32 shown) noexcept {
    const auto* composer = shell_composer(renderer, shown);
    u64 inputs = kHash64Seed;
    if (composer && composer->active)
        inputs = hash64_words(inputs, composer->display_styles, composer->display_style_count * sizeof(TextStyleSpan));
    if (composer && composer->model && composer->model->focused &&
        composer->display_anchor != composer->display_caret) {
        inputs = hash64_mix(inputs, composer->display_anchor);
        inputs = hash64_mix(inputs, composer->display_caret);
    }
    return inputs;
}

// Friends search borrows composer_layout while the main chat content is
// covered. The thread browser has no field: the header search bar serves it.
bool measure_content_search(D3D11Renderer* renderer) noexcept {
    reset_value(&renderer->friends_search_geometry);
    const auto* scene = renderer->friends_scene;
    if (!scene || !scene->active || !scene->content || !scene->content->search.active ||
        d3d11_renderer_active(renderer->friends_requests_scene)) {
        text_edit_layout_invalidate(&renderer->composer_layout);
        return true;
    }
    auto& layout = renderer->composer_layout;
    if (renderer->edit_selection_owner != &layout) {
        text_edit_layout_invalidate(&renderer->login_edit);
        renderer->edit_selection_owner = &layout;
    }
    // The field the keyboard edits: Add Friend's note or the search/username field.
    const auto field = ui_friends_scene_edit_field(*scene);
    return field.view && d3d11_renderer_measure_search_edit(&layout, renderer->edit_selections, *field.view, field.text,
                                                            renderer->glyph_text.system, true,
                                                            &renderer->friends_search_geometry);
}

bool measure_message_search(D3D11Renderer* renderer, u32 shown) noexcept {
    reset_value(&renderer->search_edit_geometry);
    if (!(shown & d3d11_surface_search)) {
        text_edit_layout_invalidate(&renderer->search_layout);
        return true;
    }
    const auto& scene = *renderer->search_scene;
    return d3d11_renderer_measure_search_edit(&renderer->search_layout, renderer->search_edit_selections,
                                              scene.content->edit, scene.text, renderer->glyph_text.system, false,
                                              &renderer->search_edit_geometry);
}
bool measure_media_picker(D3D11Renderer* renderer, u32 shown) noexcept {
    reset_value(&renderer->media_picker_edit_geometry);
    auto& layout = renderer->media_picker_layout;
    const bool quick = (shown & d3d11_surface_quick_switcher) != 0;
    const bool forward = (shown & d3d11_surface_message_forward) != 0;
    // Inline results (the composer's /gif and /sticker rows) and the media sheet have no search field.
    if (!quick && !forward &&
        (!(shown & d3d11_surface_media_picker) ||
         renderer->media_picker_scene->variant == UiMediaPickerVariant::inline_results
#if defined(MAICORD_TOUCH_SHELL)
         || renderer->media_picker_scene->variant == UiMediaPickerVariant::gallery
#endif
         )) {
        text_edit_layout_invalidate(&layout);
        return true;
    }
    const auto& edit = forward ? renderer->message_forward_scene->content->edit
                       : quick ? renderer->quick_switcher_scene->content->edit
                               : renderer->media_picker_scene->content->edit;
    const auto bounds = forward ? renderer->message_forward_scene->text
                        : quick ? renderer->quick_switcher_scene->text
                                : renderer->media_picker_scene->text;
    return d3d11_renderer_measure_search_edit(&layout, renderer->media_picker_edit_selections, edit, bounds,
                                              renderer->glyph_text.system, true,
                                              &renderer->media_picker_edit_geometry);
}
u32 overlay_boundary(const TextOverlayBoundaries& boundaries, const OverlayBatchBoundary& entry) noexcept {
    return *reinterpret_cast<const u32*>(reinterpret_cast<const u8*>(&boundaries) + entry.boundary);
}
u32& overlay_batch(D3D11Renderer* renderer, const OverlayBatchBoundary& entry) noexcept {
    return *reinterpret_cast<u32*>(reinterpret_cast<u8*>(renderer) + entry.batch);
}
bool project_toast_text(const D3D11Renderer* renderer, u32 shown, const Theme& theme, UiTextOutput* output,
                        TextOverlayBoundaries* boundaries) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The in-app notification's text leads the toast's.
    const bool notice = (shown & d3d11_surface_in_app_notice) != 0;
    if (!notice && !(shown & d3d11_surface_toast)) return true;
    boundaries->toast_start = output->emitter->count;
    if (notice && !ui_in_app_notice_text_output(*renderer->in_app_notice_scene, theme, output))
        return false;
    boundaries->in_app_notice_end = output->emitter->count;
    return !(shown & d3d11_surface_toast) || ui_toast_text_output(*renderer->toast_scene, theme, output);
#else
    if (!(shown & d3d11_surface_toast)) return true;
    boundaries->toast_start = output->emitter->count;
    return ui_toast_text_output(*renderer->toast_scene, theme, output);
#endif
}

// The clip of search result command `command`, narrowed to the results; empty when it draws nothing. Both callers
// walk the commands of an active presentation while Search shows.
UiRect search_message_clip(const D3D11Renderer& renderer, const MessageTextCommand& command) noexcept {
    const UiRect clip = ui_search_scene_content_clip(*renderer.search_scene, command.clip);
    return command.text_bytes && ui_rect_has_area(command.rectangle) && ui_rect_has_area(clip) ? clip : UiRect{};
}
// Out of line: its command copy would otherwise widen the frame of the whole overlay projection.
__declspec(noinline) bool project_search_message_text(D3D11Renderer* renderer, u32 shown,
                                                      UiTextEmitter* emitter) noexcept {
    const auto* presentation = renderer->search_message_text;
    if (!(shown & d3d11_surface_search) || !presentation || !presentation->active) return true;
    UiTextOutput output{nullptr, emitter};
    for (u32 i = 0; i < presentation->command_count; ++i) {
        const MessageTextCommand& command = presentation->commands[i];
        const UiRect clip = search_message_clip(*renderer, command);
        if (ui_rect_has_area(clip) &&
            !ui_text_output_push(&output, {.text = message_text_command_text(command),
                                           .owner = message_text_command_owner(command),
                                           .rectangle = command.rectangle,
                                           .clip = clip,
                                           .color = command.color,
                                           .horizontal_alignment = command.horizontal_alignment,
                                           .vertical_alignment = command.vertical_alignment,
                                           .wrapping = command.wrapping,
                                           .overflow = command.overflow,
                                           .styles = message_text_command_styles(command)}))
            return false;
    }
    // Semantic/reveal changes can preserve identical displayed bytes.
    emitter->signature = hash64_mix(emitter->signature, presentation->projection_signature);
    return true;
}
void reset_motion_text_ranges(D3D11Renderer* renderer, u32 batch) noexcept {
    renderer->forum_text_end_batch = batch;
    renderer->profile_text_first_batch = renderer->profile_text_end_batch = batch;
    renderer->theme_editor_text_first_batch = renderer->theme_editor_text_end_batch = batch;
    renderer->popup_text_first_batch = renderer->popup_text_end_batch = batch;
    renderer->popup_menu_text_first_batch = batch;
    renderer->settings_choice_text_first_batch = renderer->settings_choice_text_end_batch = batch;
    renderer->settings_preview_text_first_batch = renderer->settings_preview_text_end_batch = batch;
    renderer->settings_dialog_text_first_batch = renderer->settings_dialog_text_end_batch = batch;
}
bool reserve_overlay_text(void* context, const UiTextCommand& command, u32) noexcept {
    auto& reserve = *static_cast<OverlayReservation*>(context);
    const u64 requested = static_cast<u64>(command.text.bytes) + 2u;
    reserve.quads += static_cast<u32>(minimum<u64>(requested, reserve.capacity - reserve.quads));
    // Picker emoji are CPU-clipped to their cells and share a scissor within
    // one scene. Reserve their merged batch, not one batch per emoji.
    const auto* picker = (command.style_flags & text_style_picker_emoji) ? command.owner.manager : nullptr;
    if (!picker || picker != reserve.picker_owner || !ui_rect_equal(command.clip, reserve.picker_clip))
        ++reserve.batches;
    reserve.picker_owner = picker;
    reserve.picker_clip = command.clip;
    return true;
}
struct BrowserShellTextFilter {
    UiTextEmitter* target;
    UiRect panel;
};
bool emit_browser_shell_text(void* context, const UiTextCommand& command, u32) noexcept {
    const auto& filter = *static_cast<BrowserShellTextFilter*>(context);
    const auto visible = ui_rect_intersection(command.rectangle, command.clip);
    if (ui_rect_covers(filter.panel, visible)) return true;
    UiTextOutput output{nullptr, filter.target};
    return ui_text_output_push(&output, command);
}
// The shell before the member list rows, which end the shell's commands.
bool project_shell_static_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                               UiTextEmitter* emitter) noexcept {
    if (d3d11_renderer_login_form_text(*renderer)) {
        const auto& cached = *renderer->login_form_text;
        if (!cached.valid) return false;
        UiTextOutput output{nullptr, emitter};
        for (u32 i = 0; i < cached.projection.count; ++i)
            if (!ui_text_output_push(&output, cached.projection.storage[i])) return false;
        return true;
    }
    const bool settings = (shown & d3d11_surface_settings_page) != 0;
    const bool friends = !settings && d3d11_renderer_active(renderer->friends_scene);
    const bool browser = (shown & d3d11_surface_thread_browser) != 0;
    const bool page = (shown & d3d11_surface_content_page) != 0;
    const bool hidden = friends || browser || page;
    BrowserShellTextFilter filter{emitter, browser ? renderer->thread_browser_scene->panel
                                           : page  ? renderer->content_page->panel
                                                   : UiRect{}};
    UiTextEmitter filtered{};
    if (browser || page) ui_text_emitter_initialize(&filtered, emit_browser_shell_text, &filter);
    UiTextOutput output{nullptr, browser || page ? &filtered : emitter};
    if (!settings &&
        !shell_text_presentation_build_output(
            *renderer->ui_scene, *renderer->chat_state, *renderer->navigation_view, theme,
            *renderer->shell_navigation_scene, hidden ? nullptr : renderer->message_composer_scene,
            renderer->message_text ? renderer->message_text->guild_members : nullptr, &output,
            renderer->user_store, renderer->guild_rail_scene,
            browser ? renderer->thread_browser_scene->view->parent_id : page ? renderer->content_page_row : 0,
            renderer->message_measure_cache))
        return false;
    output.emitter = emitter;
    const bool projected =
        (settings || hidden || !renderer->thread_header ||
         ui_thread_header_text(*renderer->thread_header, theme, &output)) &&
        (!friends || ui_friends_scene_text_output(*renderer->friends_scene, theme, &output,
                                                  &renderer->friends_search_geometry)) &&
        (!browser || ui_thread_browser_scene_text_output(*renderer->thread_browser_scene, theme, &output)) &&
        (!page || ui_store_scene_text_output(*renderer->content_page, theme, &output, false));
    const auto mix_owner = [emitter](const auto& owner) noexcept {
        emitter->signature = hash64_mix(emitter->signature, reinterpret_cast<usize>(owner.manager));
        emitter->signature = hash64_mix(emitter->signature, owner.handle.slot);
        emitter->signature = hash64_mix(emitter->signature, owner.handle.generation);
    };
    // Selected audio replaces this attachment's static labels. Guard that
    // omission in the retained base; elapsed time remains suffix-only.
    if (projected && (shown & d3d11_surface_audio)) mix_owner(renderer->audio_scene->owner);
    if (projected && (shown & d3d11_surface_poll)) mix_owner(renderer->poll_scene->owner);
    return projected;
}
// The member list rows, appended after the static shell in the same emitter.
bool project_shell_member_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                               UiTextEmitter* emitter) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The You page fills the screen over whatever stands in the chat's place (Messages' Friends page): its text alone.
    if (d3d11_renderer_you_page(*renderer) && !d3d11_renderer_login_form_text(*renderer) &&
        !(shown & d3d11_surface_settings_page)) {
        UiTextOutput output{nullptr, emitter};
        return profile_scene_text_output(*renderer->dm_profile_panel, theme, &output, nullptr);
    }
#endif
    if (d3d11_renderer_login_form_text(*renderer) || d3d11_renderer_active(renderer->friends_scene) ||
        (shown & (d3d11_surface_settings_page | d3d11_surfaces_content_panel)))
        return true;
    UiTextOutput output{nullptr, emitter};
    // The DM profile panel's text goes with the member slot's.
    return (!renderer->member_list_scene ||
            shell_text_presentation_member_output(*renderer->member_list_scene, theme, &output)) &&
           (!d3d11_renderer_active(renderer->dm_profile_panel) ||
            profile_scene_text_output(*renderer->dm_profile_panel, theme, &output, nullptr));
}
// The composer's draft, after the member list rows: the last shell text, so a keystroke rasters it alone.
bool project_shell_composer_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                                 UiTextEmitter* emitter) noexcept {
    const auto* composer = shell_composer(*renderer, shown);
    if (!composer) return true;
    UiRect rectangle{};
    const auto& layout = renderer->composer_layout;
    if (layout.active && layout.layout_height > 0)
        rectangle = {layout.origin_x, layout.origin_y, layout.origin_x + layout.width,
                     layout.origin_y + layout.layout_height};
    UiTextOutput output{nullptr, emitter};
    return shell_text_presentation_composer_output(*composer, theme, &rectangle, &output);
}
bool project_overlay_text(D3D11Renderer* renderer, u32 shown, const Theme& theme, UiTextEmitter* emitter,
                          TextOverlayBoundaries* boundaries) noexcept {
    if (d3d11_renderer_login_form_text(*renderer)) {
        reset_value(boundaries);
        UiTextOutput output{nullptr, emitter};
        return !d3d11_renderer_text_form_active(*renderer) ||
               (renderer->text_form->scene->content.confirmation_only &&
                text_form_text_output(*renderer->text_form->scene, renderer->text_form->geometry, theme,
                                      &output));
    }
    const bool settings = (shown & d3d11_surface_settings_page) != 0;
    const bool friends = !settings && d3d11_renderer_active(renderer->friends_scene);
    const bool requests =
        !settings && d3d11_renderer_active(renderer->friends_requests_scene);
    const bool form = d3d11_renderer_text_form_active(*renderer);
    const bool forum = d3d11_renderer_forum_form_active(*renderer);
    UiTextOutput output{nullptr, emitter};
    if (settings) {
        boundaries->friends_end = boundaries->menu_start = 0;
        if (!ui_settings_scene_text_output(*renderer->settings_scene, theme, &output)) return false;
        // The profile editor's preview card draws its text over its media.
        const auto* preview = renderer->settings_profile_preview;
        boundaries->settings_preview_start = emitter->count;
        if (preview && preview->active && !profile_scene_text_output(*preview, theme, &output, nullptr))
            return false;
        const auto* store = renderer->settings_store;
        if (store && store->active && !ui_store_scene_text_output(*store, theme, &output, false))
            return false;
        const auto* guild = renderer->settings_guild_preview;
        if (guild && guild->active && !ui_guild_card_text_output(*guild, theme, &output)) return false;
        boundaries->settings_preview_end = emitter->count;
        boundaries->popup_start = boundaries->popup_end = boundaries->popup_menu_start = emitter->count;
        boundaries->settings_choice_start = emitter->count;
        const auto* popup = d3d11_renderer_settings_popup(*renderer);
        if (popup && !popup_text_presentation_build_output(*popup, theme, &output,
                                                          renderer->message_measure_cache))
            return false;
        boundaries->settings_choice_end = emitter->count;
        const auto* dialog = renderer->settings_profile_dialog;
        boundaries->settings_dialog_start = emitter->count;
        if (dialog && dialog->active && !ui_profile_dialog_text_output(*dialog, theme, &output))
            return false;
        if (store && store->active && !ui_store_scene_text_output(*store, theme, &output, true))
            return false;
        boundaries->settings_dialog_end = emitter->count;
        boundaries->theme_editor_start = boundaries->theme_editor_end = emitter->count;
        boundaries->form_start = emitter->count;
        if (forum && !forum_post_text_output(*renderer->forum_form->scene, renderer->forum_form->geometry,
                                             theme, &output))
            return false;
        boundaries->forum_end = emitter->count;
        if (form && !text_form_text_output(*renderer->text_form->scene, renderer->text_form->geometry,
                                           theme, &output))
            return false;
        return project_toast_text(renderer, shown, theme, &output, boundaries);
    }
    // Timeline inline controls lead the stream and end at timeline_end: they
    // draw with the message text, under every overlay that follows.
    const bool timeline_audio = d3d11_renderer_timeline_audio_visible(*renderer, shown);
    const bool timeline_poll = d3d11_renderer_timeline_poll_visible(*renderer, shown);
    if (d3d11_renderer_timeline_video_visible(*renderer, shown) &&
        (!renderer->message_scene ||
         !ui_video_scene_text_output(*renderer->video_scene, theme, &output,
                                     {&renderer->message_scene->widgets, renderer->message_scene->root})))
        return false;
    if (timeline_audio) {
        boundaries->audio_start = emitter->count;
        if (!ui_audio_scene_text_output(*renderer->audio_scene, &output)) return false;
        boundaries->audio_end = emitter->count;
    }
    if (timeline_poll) {
        boundaries->poll_start = emitter->count;
        if (!ui_poll_scene_text_output(*renderer->poll_scene, &output)) return false;
        boundaries->poll_end = emitter->count;
    }
    boundaries->timeline_end = emitter->count;
    // The unread banner (never beside a call) ends at banner_end, before any
    // panel that may draw over the timeline.
    if ((shown & d3d11_surface_unread_banner) &&
        !ui_unread_banner_text_output(*renderer->unread_banner_scene, theme, &output))
        return false;
    boundaries->banner_end = emitter->count;
    // The call view leads the side-panel text range, above the base content.
    if ((shown & d3d11_surface_call) &&
        !ui_call_scene_text_output(*renderer->call_scene, theme, &output))
        return false;
    // So does a media page: its header and state, then its player's glyphs. The page's text shares the card
    // owner's range, so the card's owner never hides the page's own labels.
    const bool page_audio = d3d11_renderer_page_audio_visible(*renderer, shown);
    if (shown & d3d11_surface_media_page) {
        if (page_audio) boundaries->audio_start = emitter->count;
        if (!ui_image_viewer_text_output(*renderer->media_page, theme, &output) ||
            ((shown & d3d11_surface_page_video) &&
             !ui_video_scene_text_output(*renderer->video_scene, theme, &output, renderer->media_page->owner)) ||
            (page_audio && !ui_audio_scene_text_output(*renderer->audio_scene, &output)))
            return false;
        if (page_audio) boundaries->audio_end = emitter->count;
    }
    if ((shown & d3d11_surface_video) && renderer->video_scene_search_result) {
        const auto* video_owner = renderer->search_scene ? ui_search_scene_message_scene(*renderer->search_scene)
                                                         : nullptr;
        if (!video_owner || !ui_video_scene_text_output(*renderer->video_scene, theme, &output,
                                                        {&video_owner->widgets, video_owner->root}))
            return false;
    }
    if ((shown & d3d11_surface_search) &&
        !ui_search_scene_text_output(*renderer->search_scene, theme, &output,
                                     &renderer->search_edit_geometry))
        return false;
    boundaries->search_rich_start = emitter->count;
    if (!project_search_message_text(renderer, shown, emitter)) return false;
    boundaries->search_rich_end = emitter->count;
    if ((shown & d3d11_surface_pinned_messages) &&
        !ui_pinned_messages_scene_text_output(*renderer->pinned_messages_scene, theme, &output))
        return false;
    if (requests &&
        !ui_friends_scene_text_output(*renderer->friends_requests_scene, theme, &output, nullptr))
        return false;
    boundaries->friends_end = emitter->count;
    boundaries->media_picker_start = emitter->count;
    if ((shown & d3d11_surface_media_picker) &&
        !ui_media_picker_scene_text_output(*renderer->media_picker_scene, theme, &output,
                                           &renderer->media_picker_edit_geometry))
        return false;
    boundaries->media_picker_end = emitter->count;
    // The action bar's opaque panel is painted after the gallery range. Its
    // quick-reaction glyphs must belong to the following text range as well.
    // Beside a call its text chat keeps the toolbar (as painted in layout).
    if (!friends && !(shown & (d3d11_surfaces_content_panel | d3d11_surface_media_page)) &&
        (!(shown & d3d11_surface_call) || renderer->call_scene->chat_open) &&
        !d3d11_renderer_active(renderer->profile_scene) &&
        !(shown & d3d11_surface_media_picker) && renderer->message_action_bar &&
        !(shown & d3d11_surface_message_modal) && !kUiTouchShell && renderer->message_action_bar->active &&
        !message_action_bar_text_presentation_build_output(*renderer->message_action_bar, theme, &output))
        return false;
    boundaries->profile_start = emitter->count;
    if (renderer->profile_scene) {
        const auto profile_edit = d3d11_renderer_profile_edit_geometry(*renderer);
        if (!profile_scene_text_output(*renderer->profile_scene, theme, &output, &profile_edit))
            return false;
    }
    boundaries->profile_end = emitter->count;
    boundaries->menu_start = emitter->count;
    boundaries->popup_start = emitter->count;
    if ((shown & d3d11_surface_download) &&
        !ui_download_scene_text_output(*renderer->download_scene, theme, &output))
        return false;
    if (kUiGoLiveDialog && (shown & d3d11_surface_go_live) &&
        !ui_go_live_scene_text_output(*renderer->go_live_scene, theme, &output))
        return false;
    if (shown & d3d11_surface_message_forward) {
        const auto popup_edit = d3d11_renderer_popup_edit_geometry(*renderer);
        if (!ui_message_forward_scene_text_output(*renderer->message_forward_scene, theme, &output,
                                                  &renderer->media_picker_edit_geometry, &popup_edit))
            return false;
    }
    if (!timeline_audio && !page_audio) {
        boundaries->audio_start = emitter->count;
        if ((shown & d3d11_surface_audio) &&
            !ui_audio_scene_text_output(*renderer->audio_scene, &output))
            return false;
        boundaries->audio_end = emitter->count;
    }
    if (!timeline_poll) {
        boundaries->poll_start = emitter->count;
        if ((shown & d3d11_surface_poll) &&
            !ui_poll_scene_text_output(*renderer->poll_scene, &output))
            return false;
    }
    if ((shown & d3d11_surface_poll_voters) &&
        !ui_poll_voters_scene_text_output(*renderer->poll_voters_scene, &output))
        return false;
    if (!timeline_poll) boundaries->poll_end = emitter->count;
    if ((shown & d3d11_surface_inbox) &&
        !ui_inbox_scene_text_output(*renderer->inbox_scene, theme, &output))
        return false;
    if ((shown & d3d11_surface_stream_card) &&
        !ui_stream_card_text_output(*renderer->stream_card_scene, theme, &output))
        return false;
    if ((shown & d3d11_surface_names_card) &&
        !ui_names_card_text_output(*renderer->names_card_scene, theme, &output))
        return false;
    if ((shown & d3d11_surface_guild_card) &&
        !ui_guild_card_text_output(*renderer->guild_card_scene, theme, &output))
        return false;
    if ((shown & d3d11_surface_expression_card) &&
        !ui_expression_card_text_output(*renderer->expression_card_scene, theme, &output))
        return false;
    if ((shown & d3d11_surface_quick_switcher) &&
        !ui_quick_switcher_scene_text_output(*renderer->quick_switcher_scene, theme, &output,
                                             &renderer->media_picker_edit_geometry))
        return false;
    if ((shown & d3d11_surface_shortcuts) &&
        !ui_shortcuts_scene_text_output(*renderer->shortcuts_scene, theme, &output))
        return false;
    boundaries->popup_menu_start = emitter->count;
    if (d3d11_renderer_active(renderer->popup_scene) &&
        !popup_text_presentation_build_output(*renderer->popup_scene, theme, &output,
                                               renderer->message_measure_cache))
        return false;
    boundaries->popup_end = emitter->count;
    boundaries->settings_choice_start = boundaries->settings_choice_end = emitter->count;
    if (d3d11_renderer_active(renderer->reaction_viewer) &&
        !reaction_viewer_text_presentation_build_output(*renderer->reaction_viewer, theme, &output))
        return false;
    if (renderer->image_viewer &&
        !ui_image_viewer_text_output(*renderer->image_viewer, theme, &output))
        return false;
    boundaries->theme_editor_start = emitter->count;
    // Hosted video time glyphs follow their bar in the viewer's upper layer.
    if ((shown & d3d11_surface_viewer_video) &&
        !ui_video_scene_text_output(*renderer->video_scene, theme, &output, renderer->image_viewer->owner))
        return false;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch viewer's menu labels sit on its panel, in the same upper layer.
    if (renderer->image_viewer && !ui_image_viewer_menu_text_output(*renderer->image_viewer, theme, &output))
        return false;
#endif

    if ((shown & d3d11_surface_theme_editor) &&
        !ui_theme_editor_text_output(*renderer->theme_editor_scene, theme, &output))
        return false;
    boundaries->theme_editor_end = emitter->count;
    boundaries->form_start = emitter->count;
    if (forum && !forum_post_text_output(*renderer->forum_form->scene, renderer->forum_form->geometry,
                                         theme, &output))
        return false;
    boundaries->forum_end = emitter->count;
    return (!form || text_form_text_output(*renderer->text_form->scene, renderer->text_form->geometry,
                                           theme, &output)) &&
           (!(shown & d3d11_surface_tooltip) ||
            ui_tooltip_text_output(*renderer->tooltip_scene, theme, &output)) &&
           project_toast_text(renderer, shown, theme, &output, boundaries);
}
bool raster_text_command(void* context, const UiTextCommand& command, u32 ordinal) noexcept {
    auto& raster = *static_cast<TextRasterConsumer*>(context);
    auto* renderer = raster.renderer;
    bool boundary = false;
    if (raster.overlay) {
        const auto& bounds = *raster.boundaries;
        const bool settings = (raster.shown & d3d11_surface_settings_page) != 0;
        const bool form = (raster.shown & (d3d11_surface_form | d3d11_surface_tooltip)) != 0;
        const u32 batch = renderer->content_text->batch_count;
        boundary = ordinal == 0;
        for (const auto& entry : kOverlayBatchBoundaries) {
            if (ordinal == overlay_boundary(bounds, entry)) {
                overlay_batch(renderer, entry) = batch;
                boundary = true;
            }
        }
        if (ordinal == bounds.forum_end) renderer->forum_text_end_batch = batch;
        if (form || settings) {
            if (ordinal == bounds.form_start) {
                renderer->form_text_first_batch = batch;
                boundary = true;
            }
            boundary = boundary || ordinal == bounds.forum_end;
        }
    }
    raster.pending_boundary = raster.pending_boundary || boundary;
    const u32 previous_batches = renderer->content_text->batch_count;
    bool appended{};
    if (raster.overlay && ordinal >= raster.boundaries->search_rich_start &&
        ordinal < raster.boundaries->search_rich_end) {
        const auto* presentation = renderer->search_message_text;
        bool found = false;
        while (presentation && raster.search_command_cursor < presentation->command_count) {
            const u32 index = raster.search_command_cursor++;
            const MessageTextCommand& source = presentation->commands[index];
            const UiRect clip = search_message_clip(*renderer, source);
            // The emitter validates every command but omits fully clipped labels.
            // Advance this source cursor over the same omitted commands.
            if (!ui_rect_has_area(clip) || !ui_rect_intersects(source.rectangle, clip)) continue;
            // The hashing and raster visitors walk the same immutable projection.
            if (source.text_data != command.text.data || source.text_bytes != command.text.bytes ||
                source.owner_manager != command.owner.manager ||
                source.owner_handle.slot != command.owner.handle.slot || !ui_rect_equal(clip, command.clip))
                return false;
            MessageTextCommand native = source;
            native.clip = clip;
            appended = append_message_text_command(renderer, presentation, native, index, *raster.theme, raster.shown,
                                                   raster.atlas_invalidated, true, raster.pending_boundary);
            found = true;
            break;
        }
        if (!found) return false;
    } else {
        const bool selected_audio_text = raster.overlay && ordinal >= raster.boundaries->audio_start &&
                                         ordinal < raster.boundaries->audio_end;
        const bool selected_poll_text = raster.overlay && ordinal >= raster.boundaries->poll_start &&
                                        ordinal < raster.boundaries->poll_end;
        appended = ((!selected_audio_text && d3d11_renderer_audio_owner(*renderer, raster.shown, command.owner)) ||
                    (!selected_poll_text && d3d11_renderer_poll_owner(*renderer, raster.shown, command.owner)))
                       ? true
                       : append_content_text_command(renderer, command, *raster.theme,
                                                     raster.atlas_invalidated, raster.pending_boundary);
    }
    // Culled or zero-glyph commands must not consume a layer boundary: the
    // next emitted batch still belongs wholly to the new layer.
    if (renderer->content_text->batch_count != previous_batches) raster.pending_boundary = false;
    return appended && !*raster.atlas_invalidated;
}
} // namespace renderer_text_detail
} // namespace maicord
