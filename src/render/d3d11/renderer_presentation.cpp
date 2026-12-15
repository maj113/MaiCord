#include "maicord/render/d3d11/renderer_presentation.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/chat/threads/header.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"
#include "maicord/ui/guild/rail_scene.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "renderer_interaction_state.hpp"
#include "renderer_edit.hpp"
#include "renderer_login_form.hpp"
#include "maicord/render/text/content_text_retention.hpp"
#include <stddef.h>

#include "maicord/core/time.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {

// Inputs only the message timeline reads stay out of the shell hash.
struct TimelineInputs {
    RendererPresentationStamp* stamp;
    bool previous;
    explicit TimelineInputs(RendererPresentationStamp* source) noexcept
        : stamp(source), previous(source->timeline) {
        stamp->timeline = true;
    }
    ~TimelineInputs() noexcept { stamp->timeline = previous; }
};

// Hashes the inputs a frame depends on into the stamp, a word per value or a
// block of bytes. A block with a length has its storage.
class StampWriter {
public:
    explicit StampWriter(RendererPresentationStamp* stamp) noexcept : stamp_(stamp) {}
    // A pointer enters as its address, a float as its bits, any other value
    // zero-extended.
    template <typename... Values>
    StampWriter& push(Values... values) noexcept {
        const u64 words[]{word(values)...};
        return bytes(words, sizeof(words));
    }
    // Adjacent fields first through last as one block: every byte from first to
    // the end of last is an input (no padding, no field the frame does not read).
    template <typename First, typename Last>
    __forceinline StampWriter& span(const First& first, const Last& last) noexcept {
        const auto* begin = reinterpret_cast<const u8*>(&first);
        return bytes(begin, static_cast<u32>(reinterpret_cast<const u8*>(&last + 1) - begin));
    }
    StampWriter& bytes(const void* bytes, u32 count) noexcept;
    StampWriter& widgets(const UiWidgetManager& widgets) noexcept;
    StampWriter& atlas(const MediaAtlas& atlas) noexcept {
        return push(atlas.entry_count, atlas.allocations.evicted_entries, atlas.allocations.full_resets)
            .span(atlas.insertions, atlas.next_allocation_key);
    }

private:
    template <typename T>
    static u64 word(T value) noexcept {
        if constexpr (__is_pointer(T))
            return static_cast<u64>(reinterpret_cast<ULONG_PTR>(value));
        else if constexpr (__is_floating_point(T))
            return __builtin_bit_cast(u32, value);
        else return static_cast<u64>(value);
    }

    RendererPresentationStamp* stamp_;
};

// Each block is hashed with its length, so blocks never run together; count is the block's words, a partial last
// word counting as one.
StampWriter& StampWriter::bytes(const void* bytes, u32 count) noexcept {
    RendererPresentationStamp* stamp = stamp_;
    stamp->primary = hash64_words(stamp->primary, bytes, count);
    if (!stamp->timeline) stamp->shell = hash64_words(stamp->shell, bytes, count);
    stamp->count += (count + 7) / 8;
    return *this;
}

u64 presentation_handle(UiWidgetHandle handle) noexcept {
    return static_cast<u64>(handle.slot) | (static_cast<u64>(handle.generation) << 16);
}

StampWriter& StampWriter::widgets(const UiWidgetManager& widgets) noexcept {
    return push(widgets.generation, widgets.layout.revision, presentation_handle(widgets.focused),
                presentation_handle(widgets.hovered), presentation_handle(widgets.captured));
}

// A profile card's banner fill changes after its layout when its avatar's colour arrives.
u64 avatar_color_token(const ProfileScene* scene) noexcept {
    return scene && scene->has_avatar_color ? (u64{1} << 32) | scene->avatar_color : 0;
}

} // namespace

u64 renderer_theme_serial(const Theme& theme) noexcept {
    // 32 bytes a step, no branch per step: the usual call finds the same theme, so it reads all of it. A Theme is
    // 8-aligned: each step copies its block into a local. aligned(8) on the vector type does not lower its
    // alignment, and an aligned 32-byte load of a Theme off a 32-byte boundary faults.
    using Block = u64 __attribute__((vector_size(32)));
    static_assert(sizeof(Theme) % sizeof(Block) == 0);
    static Block last[sizeof(Theme) / sizeof(Block)];
    static u64 serial;
    const auto* bytes = reinterpret_cast<const u8*>(&theme);
    Block changed{};
    for (u32 i = 0; i < sizeof(Theme) / sizeof(Block); ++i) {
        Block block;
        __builtin_memcpy(&block, bytes + i * sizeof(Block), sizeof(Block));
        changed |= block ^ last[i];
    }
    if (!serial || (changed[0] | changed[1] | changed[2] | changed[3])) {
        copy_bytes(last, &theme, sizeof(theme));
        ++serial;
    }
    return serial;
}

u64 renderer_theme_text_signature(const Theme& theme) noexcept {
    static u64 signed_serial, signature;
    if (const u64 serial = renderer_theme_serial(theme); serial != signed_serial) {
        signed_serial = serial;
        signature = content_text_theme_signature(theme);
    }
    return signature;
}

RendererPresentationStamp renderer_capture_presentation_stamp(const D3D11Renderer& renderer,
                                                              const Theme& theme) noexcept {
    RendererPresentationStamp stamp{};
    stamp.primary = stamp.shell = kHash64Seed;
    stamp.valid = true;
    StampWriter s(&stamp);
    s.push(renderer.typography_revision, renderer_theme_serial(theme));
    if (d3d11_renderer_login_form_text(renderer)) {
        const auto& owned = *renderer.login_form_text;
        const auto* form = d3d11_renderer_text_form_active(renderer) ? renderer.text_form->scene : nullptr;
        s.push(renderer.width, renderer.height, renderer.dpi, renderer.login_scene, owned.valid,
               owned.projection.signature, renderer.content_text->rebuilds, renderer.content_text->quad_count,
               renderer.content_text->batch_count, renderer.overlay_text_first_batch, renderer.form_text_first_batch,
               renderer.login_qr_ready, renderer.text_form, form, renderer.interaction_text_form_revision);
        if (renderer.login_scene) s.widgets(renderer.login_scene->widgets);
        if (renderer.login_qr_ready) s.bytes(&renderer.login_qr_code, sizeof(renderer.login_qr_code));
        if (form)
            s.push(form->revision).widgets(form->widgets).bytes(&form->viewport, sizeof(form->viewport));
        else
            s.push(renderer.login_caret_visible, renderer.login_edit.selection_count)
                .bytes(&renderer.login_edit.caret, sizeof(renderer.login_edit.caret))
                .bytes(renderer.login_edit.selections,
                       renderer.login_edit.selection_count * sizeof(TextEditMetric));
        return stamp;
    }
    if (renderer.forum_form && renderer.forum_form->scene) {
        const auto& form = *renderer.forum_form->scene;
        s.push(renderer.forum_form, form.content.owner_serial, form.active, form.revision,
               renderer.interaction_text_forum_form_revision)
            .widgets(form.widgets);
        if (form.active)
            for (u32 field = 0; field < 2; ++field) {
                const auto& geometry = renderer.forum_form->geometry[field];
                s.push(geometry.selections.count, geometry.composition.count)
                    .bytes(&geometry.text_rectangle, sizeof(UiRect))
                    .bytes(&geometry.caret, sizeof(UiRect))
                    .bytes(geometry.selections.data, geometry.selections.count * sizeof(UiRect))
                    .bytes(geometry.composition.data,
                           geometry.composition.count * sizeof(TextCompositionMark));
            }
    }
    const u32 shown = d3d11_renderer_frame_surfaces(renderer);
    if (shown & d3d11_surface_settings_page) {
        const auto& settings = *renderer.settings_scene;
        const auto* popup = d3d11_renderer_settings_popup(renderer);
        s.push(renderer.settings_scene, settings.revision, settings.motion_revision,
               settings.spinner_phase, renderer.settings_store ? renderer.settings_store->spinner_phase : 0,
               renderer.width, renderer.height, renderer.dpi, renderer.login_visible,
               renderer.content_text, renderer.glyph_text.allocator.evicted_entries,
               renderer.glyph_text.allocator.full_resets, renderer.glyph_text.ready,
               renderer.interaction_text_settings_revision, renderer.interaction_text_active_mask,
               renderer.interaction_text_popup_revision, popup, avatar_color_token(renderer.settings_profile_preview))
            .widgets(settings.widgets)
            .bytes(&settings.viewport, sizeof(settings.viewport))
            .span(renderer.scrollbar_hot.track, renderer.scrollbar_hot.state);
        if (popup) s.push(popup->revision).widgets(popup->widgets).bytes(&popup->rectangle, sizeof(UiRect));
        if (renderer.content_text)
            s.push(renderer.content_text->rebuilds, renderer.content_text->quad_count,
                   renderer.content_text->batch_count, renderer.overlay_text_first_batch,
                   renderer.form_text_first_batch);
        return stamp;
    }
    s.push(renderer.theme_editor_scene);
    if (shown & d3d11_surface_theme_editor)
        s.push(renderer.theme_editor_scene->revision, renderer.theme_editor_scene->generation)
            .widgets(renderer.theme_editor_scene->widgets);
    const bool friends_active = d3d11_renderer_active(renderer.friends_scene);
    const bool browser_active = (shown & d3d11_surface_thread_browser) != 0;
    const bool page_active = (shown & d3d11_surface_content_page) != 0;
    const bool content_hidden = friends_active || browser_active || page_active;
    s.push(renderer.content_page, page_active, renderer.content_page_row);
    if (page_active) {
        const auto& page = *renderer.content_page;
        s.push(page.revision, page.motion, page.scroll).bytes(&page.panel, sizeof(page.panel));
    }
    s.push(renderer.thread_browser_scene, browser_active);
    if (browser_active) {
        const auto& browser = *renderer.thread_browser_scene;
        s.push(browser.revision, browser.spinner_phase, browser.view->parent_id,
               browser.content_revision, browser.source_publication, browser.view->revision,
               browser.view->source_publication, renderer.interaction_text_thread_browser_revision,
               renderer.interaction_text_thread_browser_publication, browser.scroll_dips)
            .widgets(browser.widgets)
            .bytes(&browser.panel, sizeof(browser.panel));
    }
    s.push(renderer.media_picker_scene, (shown & d3d11_surface_media_picker) != 0);
    if (renderer.media_picker_scene) {
        const auto& gallery = *renderer.media_picker_scene;
        s.push(gallery.active, gallery.revision, gallery.generation, gallery.account_scope, gallery.query_generation,
               gallery.source_revision, gallery.source, gallery.content);
        if (gallery.source)
            s.push(gallery.source->revision, gallery.source->account_scope, gallery.source->query_generation);
        if (gallery.content) s.span(gallery.content->account_scope, gallery.content->revision);
        if (shown & d3d11_surface_media_picker)
            s.push(gallery.spinner_phase)
                .widgets(gallery.widgets)
                .bytes(&gallery.panel, sizeof(gallery.panel))
                .span(renderer.media_picker_edit_geometry, renderer.interaction_text_media_picker_revision);
    }
    if (shown & d3d11_surface_search) {
        s.push(renderer.search_scene, renderer.search_scene->revision)
            .span(renderer.search_edit_geometry, renderer.interaction_text_search_revision)
            .widgets(renderer.search_scene->widgets);
        if (const auto* scene = ui_search_scene_message_scene(*renderer.search_scene))
            s.push(scene, scene->rebuilds, scene->layout_passes, renderer.search_message_text,
                   renderer.search_message_text ? renderer.search_message_text->projection_signature : 0)
                .widgets(scene->widgets);
    }
    if (shown & d3d11_surface_pinned_messages) {
        const auto& pins = *renderer.pinned_messages_scene;
        s.push(renderer.pinned_messages_scene, pins.revision, pins.spinner_phase,
               pins.source_revision, pins.content_revision, renderer.interaction_text_pinned_messages_revision)
            .widgets(pins.widgets)
            .bytes(&pins.panel, sizeof(pins.panel));
    }
    if (shown & d3d11_surface_inbox) {
        const auto& inbox = *renderer.inbox_scene;
        s.push(renderer.inbox_scene, inbox.revision, inbox.spinner_phase,
               inbox.source_revision, inbox.content_revision, renderer.interaction_text_inbox_revision)
            .widgets(inbox.widgets)
            .bytes(&inbox.panel, sizeof(inbox.panel));
    }
    if (shown & d3d11_surface_quick_switcher) {
        const auto& quick = *renderer.quick_switcher_scene;
        s.push(renderer.quick_switcher_scene, quick.revision, quick.source_revision, quick.content_revision,
               renderer.interaction_text_quick_switcher_revision)
            .widgets(quick.widgets)
            .bytes(&quick.panel, sizeof(quick.panel))
            .bytes(&renderer.media_picker_edit_geometry, sizeof(renderer.media_picker_edit_geometry));
    }
    if (shown & d3d11_surface_message_forward) {
        const auto& forward = *renderer.message_forward_scene;
        const auto caption = d3d11_renderer_popup_edit_geometry(renderer);
        s.push(renderer.message_forward_scene, forward.revision, forward.source_revision, forward.content_revision,
               renderer.interaction_text_message_forward_revision)
            .widgets(forward.widgets)
            .bytes(&forward.panel, sizeof(forward.panel))
            .bytes(&renderer.media_picker_edit_geometry, sizeof(renderer.media_picker_edit_geometry))
            .bytes(&caption, sizeof(caption));
    }
    if (shown & d3d11_surface_call)
        s.push(renderer.call_scene, renderer.call_scene->revision,
               renderer.call_scene->spinner_phase, renderer.interaction_text_call_revision)
            .bytes(&renderer.call_scene->viewport, sizeof(renderer.call_scene->viewport));
    if (shown & d3d11_surface_media_page)
        s.push(renderer.media_page, renderer.media_page->revision,
               renderer.media_page->spinner_phase, renderer.interaction_text_media_page_revision);
    if (shown & d3d11_surface_stream_card)
        s.push(renderer.stream_card_scene, renderer.stream_card_scene->revision,
               renderer.stream_card_scene->spinner_phase, renderer.interaction_text_stream_card_revision)
            .bytes(&renderer.stream_card_scene->panel, sizeof(renderer.stream_card_scene->panel));
    if (shown & d3d11_surface_names_card)
        s.push(renderer.names_card_scene, renderer.names_card_scene->revision,
               renderer.interaction_text_names_card_revision)
            .bytes(&renderer.names_card_scene->panel, sizeof(renderer.names_card_scene->panel));
    if (shown & d3d11_surface_guild_card)
        s.push(renderer.guild_card_scene, renderer.guild_card_scene->revision,
               renderer.guild_card_scene->spinner_phase, renderer.interaction_text_guild_card_revision)
            .bytes(&renderer.guild_card_scene->panel, sizeof(renderer.guild_card_scene->panel));
    if (shown & d3d11_surface_expression_card)
        s.push(renderer.expression_card_scene, renderer.expression_card_scene->revision,
               renderer.interaction_text_expression_card_revision)
            .bytes(&renderer.expression_card_scene->panel, sizeof(renderer.expression_card_scene->panel));
    if (shown & d3d11_surface_shortcuts) {
        const auto& shortcuts = *renderer.shortcuts_scene;
        s.push(renderer.shortcuts_scene, shortcuts.revision, shortcuts.content_revision,
               renderer.interaction_text_shortcuts_revision, shortcuts.scroll)
            .widgets(shortcuts.widgets)
            .bytes(&shortcuts.panel, sizeof(shortcuts.panel));
    }
    if (shown & d3d11_surface_download) {
        const auto& downloads = *renderer.download_scene;
        s.push(renderer.download_scene, downloads.revision, downloads.source_revision, downloads.content_revision,
               renderer.interaction_text_download_revision)
            .widgets(downloads.widgets)
            .span(downloads.viewport, downloads.panel);
    }
    if (shown & d3d11_surface_go_live) {
        const auto& go_live = *renderer.go_live_scene;
        s.push(renderer.go_live_scene, go_live.revision, go_live.content_revision,
               renderer.interaction_text_go_live_revision, go_live.scroll)
            .widgets(go_live.widgets)
            .bytes(&go_live.panel, sizeof(go_live.panel));
    }
    if (shown & d3d11_surface_unread_banner)
        s.push(renderer.unread_banner_scene, renderer.unread_banner_scene->revision);
#if defined(MAICORD_TOUCH_SHELL)
    // Its older messages spinner's step (UiUnreadBannerScene::older_loading).
    if (shown & d3d11_surface_unread_banner) s.push(renderer.unread_banner_scene->spinner_phase);
    // The composer's touch strip spinner's step (ui_composer_touch_strip_spinning).
    s.push(g_ui_composer_touch_strip.spinner_phase);
    s.push(renderer.qr_scanner);
    if (renderer.qr_scanner) s.push(renderer.qr_scanner->active, renderer.qr_scanner->revision);
#endif
    if (shown & d3d11_surface_tooltip) s.push(renderer.tooltip_scene, renderer.tooltip_scene->revision);
    if (shown & d3d11_surface_toast) s.push(renderer.toast_scene, renderer.toast_scene->revision);
#if defined(MAICORD_TOUCH_SHELL)
    if (shown & d3d11_surface_in_app_notice)
        s.push(renderer.in_app_notice_scene, renderer.in_app_notice_scene->revision);
#endif
    s.push(renderer.friends_requests_scene, renderer.friends_scene, renderer.reduced_motion, renderer.settings_scene);
    if (const auto* requests = renderer.friends_requests_scene) {
        s.push(requests->active, requests->revision, requests->source_revision, requests->source_count,
               renderer.interaction_text_friends_requests_revision)
            .widgets(requests->widgets)
            .bytes(&requests->viewport, sizeof(requests->viewport));
        if (requests->source) s.span(requests->source->count, requests->source->revision);
    }
    if (friends_active) {
        s.bytes(&renderer.friends_search_geometry, sizeof(renderer.friends_search_geometry));
        if (const auto* content = renderer.friends_scene->content)
            s.push(content->revision, content->search.focused, content->search.caret_visible);
    }
    if (const auto* friends = renderer.friends_scene) {
        s.push(friends->active, friends->revision, friends->source_revision, friends->source_count,
               renderer.interaction_text_friends_revision)
            .widgets(friends->widgets)
            .bytes(&friends->viewport, sizeof(friends->viewport));
        if (friends->source) s.span(friends->source->count, friends->source->revision);
        // The rows' hover fade is paint-only state, outside the scene revision.
        if (friends->row_hover) s.bytes(friends->row_hover, sizeof(*friends->row_hover));
    }
    if (renderer.settings_scene)
        s.push(renderer.settings_scene->revision, renderer.settings_scene->active,
               renderer.settings_scene->spinner_phase);
    // Name effects are shader-time driven and repaint through bounded damage
    // (renderer_note_text_effect_damage). Profile effect layers select media
    // on the CPU each tick, so they rebuild the scene.
    const u64 now_ms = renderer.profile_scene ? clock_monotonic_milliseconds() : 0;
    if (profile_scene_animating(renderer.profile_scene, now_ms)) s.push(now_ms / 42);
    s.push(renderer.profile_scene);
    if (renderer.profile_scene)
        s.push(renderer.profile_scene->revision, renderer.profile_scene->edit.caret_visible,
               renderer.profile_scene->active, avatar_color_token(renderer.profile_scene))
            .widgets(renderer.profile_scene->widgets);
    s.span(renderer.scrollbar_viewport, renderer.scrollbar_hot.state);
    s.push(renderer.image_viewer);
    if (renderer.image_viewer)
        s.push(renderer.image_viewer->revision, renderer.image_viewer->spinner_phase);
    // The magnifier follows the pointer and only adds media and paint after
    // the shell: every change of the lens bumps its revision. A lens that moves
    // or changes its zoom or size keeps the frame's structure, so the paint
    // diff damages only its old and new quads.
    {
        const TimelineInputs timeline(&stamp);
        s.push(renderer.zoom_lens);
        if (renderer.zoom_lens) s.push(renderer.zoom_lens->active, renderer.zoom_lens->revision);
    }
    const auto* video = (shown & (d3d11_surface_video | d3d11_surface_viewer_video | d3d11_surface_page_video))
                            ? renderer.video_scene
                            : nullptr;
    const auto* audio = (shown & d3d11_surface_audio) ? renderer.audio_scene : nullptr;
    const auto* poll = (shown & d3d11_surface_poll) ? renderer.poll_scene : nullptr;
    const auto* voters = (shown & d3d11_surface_poll_voters) ? renderer.poll_voters_scene : nullptr;
    s.span(renderer.gif_favorite_owner, renderer.gif_favorite_pending)
        .span(renderer.interaction_text_video_revision, renderer.interaction_text_poll_voters_revision)
        .push(video, video ? ui_video_scene_paint_revision(*video) : 0, audio,
              audio ? ui_audio_scene_paint_revision(*audio) : 0, poll, poll ? ui_poll_scene_paint_revision(*poll) : 0,
              voters, voters ? ui_poll_voters_scene_paint_revision(*voters) : 0);
    if (renderer.message_scene && renderer.message_scene->polls && renderer.message_scene->polls->store) {
        const TimelineInputs timeline(&stamp);
        s.push(renderer.message_scene->polls->store->revision);
    }
    const auto* poll_search =
        (shown & d3d11_surface_search) ? ui_search_scene_message_scene(*renderer.search_scene) : nullptr;
    if (poll_search && poll_search->polls && poll_search->polls->store)
        s.push(poll_search->polls->store->revision);
    const auto* focus_owner = d3d11_renderer_visible_focus_owner(renderer, shown);
    s.push(focus_owner, renderer.width, renderer.height, renderer.dpi, renderer.login_visible,
           renderer.content_text, renderer.media_atlas, renderer.preview_media_atlas, renderer.ui_scene,
           renderer.guild_rail_scene, renderer.shell_navigation_scene, renderer.message_scene,
           renderer.message_action_bar, renderer.reaction_viewer, renderer.message_composer_scene,
           renderer.dm_profile_panel, renderer.member_list_scene, renderer.popup_scene);
    if (focus_owner) s.widgets(*focus_owner);
    if (renderer.preview_media_atlas) s.atlas(*renderer.preview_media_atlas);
    if (renderer.content_text) {
        const TimelineInputs timeline(&stamp);
        s.span(renderer.content_text->quad_count, renderer.content_text->rebuilds);
    }
    if (renderer.media_atlas) s.atlas(*renderer.media_atlas);
    if (!content_hidden) {
        s.push(renderer.thread_header);
        if (renderer.thread_header)
            s.push(renderer.thread_header->revision, renderer.thread_header->active);
    }
    if (renderer.ui_scene) {
        const auto& scene = *renderer.ui_scene;
        s.span(scene.count, scene.layout_metrics_revision)
            .span(scene.view, scene.guild_menu_expanded)
            .widgets(scene.widgets);
    }
    if (renderer.guild_rail_scene) {
        const GuildRailScene& scene = *renderer.guild_rail_scene;
        s.push(scene.active, scene.focused_guild_id).span(scene.scroll_dips, scene.data_updates).widgets(scene.widgets);
    }
    if (renderer.shell_navigation_scene) {
        const ShellNavigationScene& scene = *renderer.shell_navigation_scene;
        s.push(scene.active, scene.focused_channel_id, scene.banner_revision, scene.chevron_category,
               scene.chevron_turn)
            .span(scene.scroll_dips, scene.layout_passes)
            .widgets(scene.widgets);
    }
    if (!content_hidden && renderer.message_scene) {
        const TimelineInputs timeline(&stamp);
        const MessageScene& scene = *renderer.message_scene;
        s.push(scene.active, message_scene_pending(scene), scene.unread_revision, scene.unread_first_message_id,
               scene.highlight_revision, scene.interaction_phase)
            .span(scene.focused_message_id, scene.observed_deleted)
            .span(scene.observed_height_updates, scene.measurement_updates)
            .widgets(scene.widgets);
    }
    if (!content_hidden && renderer.message_action_bar) {
        const MessageActionBar& bar = *renderer.message_action_bar;
        s.push(bar.active, bar.message_id, bar.revision, bar.preference_revision, bar.hovered_index, bar.item_count);
    }
    if (renderer.reaction_viewer) {
        const ReactionViewer& viewer = *renderer.reaction_viewer;
        s.push(viewer.active, viewer.revision, viewer.message_id);
    }
    if (!content_hidden && renderer.message_composer_scene) {
        const MessageComposerScene& scene = *renderer.message_composer_scene;
        s.push(scene.active, scene.model, scene.observed_revision, scene.composition_revision, scene.reply_message_id,
               scene.reply_label_bytes, scene.typing_label_bytes, scene.typing_name_count, scene.typing_collapsible,
               scene.layout_passes, scene.channel_allows_send, scene.caret_visible)
            .span(scene.command.avatar, scene.command.name_bytes)
            .span(scene.mention_reply_author, scene.typing_dots)
            .widgets(scene.widgets);
#if defined(MAICORD_TOUCH_SHELL)
        // The strip's tiles: an upload's progress changes no text (the touch strip shows no label), so its bar steps
        // with each frame the attachments' pump asks for.
        if (scene.attachment_strip) s.push(scene.attachment_strip->signature);
#endif
        // The dots' phase is not an input: a step patches their quads in the
        // retained stream (renderer_step_typing_dots).
    }
#if defined(MAICORD_TOUCH_SHELL)
    if ((!content_hidden || d3d11_renderer_you_page(renderer)) && renderer.dm_profile_panel)
#else
    if (!content_hidden && renderer.dm_profile_panel)
#endif
        s.push(renderer.dm_profile_panel->active, renderer.dm_profile_panel->revision,
               avatar_color_token(renderer.dm_profile_panel))
            .widgets(renderer.dm_profile_panel->widgets);
    if (!content_hidden && renderer.member_list_scene) {
        const MemberListScene& scene = *renderer.member_list_scene;
        s.push(scene.active, scene.source, scene.focused_user_id)
            .span(scene.scroll_dips, scene.source_count)
            .span(scene.first, scene.layout_passes)
            .widgets(scene.widgets);
    }
    if (renderer.popup_scene) {
        const PopupScene& scene = *renderer.popup_scene;
        s.push(scene.active, scene.kind).span(scene.owner_id, scene.revision).widgets(scene.widgets);
    }
    s.push(renderer.text_form);
    if (renderer.text_form && renderer.text_form->scene) {
        const auto& form = *renderer.text_form->scene;
        s.push(form.active, form.revision).widgets(form.widgets);
    }
    s.push(renderer.navigation_view, renderer.chat_state, renderer.user_store);
    if (renderer.navigation_view)
        s.push(renderer.navigation_view->revision, renderer.navigation_view->self_presence);
    // Conversation rows paint presence dots and typing subtitles from these
    // sources; only the Home view shows them (typing elsewhere repaints nothing).
    if (const auto* rows = renderer.navigation_view && renderer.chat_state && renderer.chat_state->home_selected
                               ? renderer.navigation_view->private_rows
                               : nullptr) {
        if (rows->relationships) s.push(rows->relationships->revision);
        if (rows->typing) s.push(rows->typing->revision);
        // A conversation with its context menu open shows its nameplate.
        s.push(ui_private_row_menu_channel(*rows));
    }
    if (renderer.chat_state)
        s.span(renderer.chat_state->guild_mutations, renderer.chat_state->emoji_mutations)
            .push(renderer.chat_state->selection_revision);
    if (renderer.user_store) s.span(renderer.user_store->revision, renderer.user_store->mutations);
    if (!content_hidden) {
        s.push(renderer.composer_layout.active, renderer.composer_layout.selection_count);
        const TimelineInputs timeline(&stamp);
        s.push(renderer.message_text_selection.signature);
    }
    return stamp;
}

bool renderer_note_text_effect_damage(D3D11Renderer* renderer, u64 now_ms) noexcept {
    if (!renderer->text_effect_animated || now_ms < renderer->text_effect_next_ms || !renderer->dpi)
        return false;
    const float scale = 96.f / static_cast<float>(renderer->dpi);
    const PresentationDamageRect viewport{0, 0, static_cast<float>(renderer->width) * scale,
                                          static_cast<float>(renderer->height) * scale};
    bool noted = false;
    for (u32 i = 0; i < minimum(renderer->text_effect_count, kTextEffectCapacity); ++i) {
        const auto& material = renderer->text_effects.materials[i];
        if (material.animate == 0 || material.kind == 1) continue;
        const UiRect& bounds = renderer->text_effect_bounds[i];
        if (!presentation_damage_add(&renderer->presentation_damage,
                                     {bounds.left, bounds.top, bounds.right, bounds.bottom}, viewport))
            presentation_damage_invalidate_full(&renderer->presentation_damage);
        noted = true;
    }
    // A tick whose damage lies off screen draws nothing; the deadline must
    // still advance or the scheduler would treat the frame as perpetually due.
    renderer->text_effect_next_ms = now_ms + 42;
    return noted;
}

bool renderer_presentation_stamp_equal(const RendererPresentationStamp& left,
                                       const RendererPresentationStamp& right) noexcept {
    return left.valid && right.valid && left.count == right.count && left.primary == right.primary;
}

namespace {

// Covers icon pixel snapping at upload and edge antialiasing.
constexpr float kPaintDiffFringe = 2.f;

// The text, and what the draw reads besides the streams: the theme (fallback colours, canvas effects), typography.
u64 text_signature(const D3D11Renderer& renderer, const Theme& theme) noexcept {
    if (!renderer.content_text) return 0;
    const RendererTextStorage& text = *renderer.content_text;
    const u64 identity = static_cast<u64>(reinterpret_cast<ULONG_PTR>(renderer.content_text));
    const u32 values[] = {text.rebuilds, text.quad_count, text.batch_count, renderer.text_effect_count,
                          renderer.typography_revision};
    return hash64_words(hash64_mix(hash64_mix(kHash64Seed, identity), renderer_theme_serial(theme)), values,
                        sizeof(values));
}

// Batch markers decide how paint, media and text ranges interleave; they are
// contiguous u32 fields from media_overlay_paint_first_batch onward. The
// settings backdrop block between them (textures, its stamp and its media
// record) is not layout: a backdrop redraw invalidates the whole frame.
u64 layout_signature(const D3D11Renderer& renderer) noexcept {
    const u8* first = reinterpret_cast<const u8*>(&renderer.media_overlay_paint_first_batch);
    const u8* backdrop = reinterpret_cast<const u8*>(&renderer.settings_backdrop);
    const u8* resume = reinterpret_cast<const u8*>(&renderer.draw_layer_scale);
    const u8* end = reinterpret_cast<const u8*>(&renderer.interaction_text_action_bar_revision);
    static_assert(offsetof(D3D11Renderer, settings_backdrop) > offsetof(D3D11Renderer, media_overlay_paint_first_batch) &&
                  offsetof(D3D11Renderer, draw_layer_scale) > offsetof(D3D11Renderer, settings_backdrop_frozen) &&
                  offsetof(D3D11Renderer, interaction_text_action_bar_revision) > offsetof(D3D11Renderer, draw_layer_scale));
    u64 hash = hash64_words(kHash64Seed, first, static_cast<u32>(backdrop - first));
    hash = hash64_words(hash, resume, static_cast<u32>(end - resume));
    // The inline media batch range and the layer bounds are adjacent u32 fields: one block.
    constexpr u32 inline_bytes = 2 * sizeof(u32) + 2 * sizeof(D3D11Renderer::inline_media_layer_first);
    static_assert(offsetof(D3D11Renderer, inline_media_layer_end) + sizeof(D3D11Renderer::inline_media_layer_end) -
                      offsetof(D3D11Renderer, inline_media_first_batch) ==
                  inline_bytes);
    return hash64_words(hash64_mix(hash, renderer.inline_media.count), &renderer.inline_media_first_batch,
                        inline_bytes);
}

template <typename Quad>
bool add_quad_damage(PresentationDamageTracker* tracker, const Quad& quad, PresentationDamageRect clip) noexcept {
    return presentation_damage_add(tracker,
                                   {quad.left - kPaintDiffFringe, quad.top - kPaintDiffFringe,
                                    quad.right + kPaintDiffFringe, quad.bottom + kPaintDiffFringe},
                                   clip);
}

// One quad against its copy, eight bytes at a time without a branch: the
// diff compares every retained quad of a rebuild, nearly all of them equal.
template <typename Quad>
__forceinline bool same_quad(const Quad& left, const Quad& right) noexcept {
    static_assert(sizeof(Quad) % sizeof(u64) == 0);
    const auto* a = reinterpret_cast<const u8*>(&left);
    const auto* b = reinterpret_cast<const u8*>(&right);
    u64 changed = 0;
    for (u32 i = 0; i < sizeof(Quad); i += sizeof(u64)) {
        u64 x, y;
        CopyMemory(&x, a + i, sizeof(x));
        CopyMemory(&y, b + i, sizeof(y));
        changed |= x ^ y;
    }
    return !changed;
}

// Adds old/new bounds of the quads between the common prefix and suffix of
// each batch. False means the structures differ and nothing was added.
bool add_paint_damage(D3D11Renderer* renderer, const RendererFrameCopy& diff) noexcept {
    const PaintStream& paint = renderer->paint_stream;
    const auto* previous = stable_storage_data<PaintQuad>(diff.paint_quads);
    for (u32 batch = 0; batch < paint.batch_count; ++batch) {
        const PaintBatch& before = diff.batches[batch];
        const PaintBatch& after = paint.batches[batch];
        if (before.clip_index != after.clip_index || after.clip_index >= paint.clip_count ||
            before.first_quad > diff.paint_count || before.quad_count > diff.paint_count - before.first_quad ||
            after.first_quad > paint.count || after.quad_count > paint.count - after.first_quad)
            return false;
    }
    for (u32 batch = 0; batch < paint.batch_count; ++batch) {
        const PaintBatch& before = diff.batches[batch];
        const PaintBatch& after = paint.batches[batch];
        const PaintQuad* old_quads = previous + before.first_quad;
        const PaintQuad* new_quads = paint.quads + after.first_quad;
        const u32 old_count = before.quad_count, new_count = after.quad_count;
        u32 prefix = 0;
        while (prefix < old_count && prefix < new_count && same_quad(old_quads[prefix], new_quads[prefix]))
            ++prefix;
        u32 suffix = 0;
        while (suffix < old_count - prefix && suffix < new_count - prefix &&
               same_quad(old_quads[old_count - 1 - suffix], new_quads[new_count - 1 - suffix]))
            ++suffix;
        const PaintClip& clip = paint.clips[after.clip_index];
        const PresentationDamageRect bounds{clip.left, clip.top, clip.right, clip.bottom};
        for (u32 index = prefix; index < old_count - suffix; ++index)
            if (!add_quad_damage(&renderer->presentation_damage, old_quads[index], bounds)) return false;
        for (u32 index = prefix; index < new_count - suffix; ++index)
            if (!add_quad_damage(&renderer->presentation_damage, new_quads[index], bounds)) return false;
    }
    return true;
}

// Media batches must hold the same quads, handles and domains; changed sources and
// pending atlas writes for visible handles become damage, as on a retained frame. A
// batch whose clip moved (the magnifier's lens) repaints its quads where they were and
// where they are now.
bool add_media_damage(D3D11Renderer* renderer, const RendererFrameCopy& diff) noexcept {
    const u32 count = renderer->media_quad_count;
    const RendererMediaDrawStorage& media = renderer->media_draw;
    if (count != diff.media_count || renderer->media_batch_count != diff.media_batch_count ||
        (count && (!bytes_equal(media.handle_data, stable_storage_data<MediaAtlasHandle>(diff.media_handles),
                                static_cast<usize>(count) * sizeof(MediaAtlasHandle)) ||
                   !bytes_equal(media.domain_data, stable_storage_data<u8>(diff.media_domains), count))))
        return false;
    const auto* previous = stable_storage_data<MediaQuad>(diff.media_quads);
    const auto* previous_batches = stable_storage_data<MediaDrawBatch>(diff.media_batches);
    for (u32 batch_index = 0; batch_index < renderer->media_batch_count; ++batch_index) {
        const MediaDrawBatch& batch = media.batch_data[batch_index];
        const MediaDrawBatch& before = previous_batches[batch_index];
        if (batch.first_quad != before.first_quad || batch.quad_count != before.quad_count ||
            batch.first_quad > count || batch.quad_count > count - batch.first_quad)
            return false;
        const bool same_clip = bytes_equal(&batch.clip, &before.clip, sizeof(UiRect));
        const PresentationDamageRect clip{batch.clip.left, batch.clip.top, batch.clip.right, batch.clip.bottom};
        const PresentationDamageRect old_clip{before.clip.left, before.clip.top, before.clip.right, before.clip.bottom};
        for (u32 index = batch.first_quad; index < batch.first_quad + batch.quad_count; ++index) {
            const MediaQuad& quad = media.quad_data[index];
            const PresentationDamageRect rectangle{quad.left, quad.top, quad.right, quad.bottom};
            if (!presentation_damage_add_media(&renderer->presentation_damage, media.handle_data[index], rectangle,
                                               clip, media.domain_data[index]))
                return false;
            if (same_clip && same_quad(quad, previous[index])) continue;
            const MediaQuad& old = previous[index];
            if (!add_quad_damage(&renderer->presentation_damage, old, old_clip) ||
                !add_quad_damage(&renderer->presentation_damage, quad, clip))
                return false;
        }
    }
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
// What the draw reads of the text besides its quads and batches: the storage, the theme, the effects, typography.
u64 text_base_signature(const D3D11Renderer& renderer, const Theme& theme) noexcept {
    const u64 identity = static_cast<u64>(reinterpret_cast<ULONG_PTR>(renderer.content_text));
    const u32 values[] = {renderer.text_effect_count, renderer.typography_revision};
    return hash64_words(hash64_mix(hash64_mix(kHash64Seed, identity), renderer_theme_serial(theme)), values,
                        sizeof(values));
}

// layout_signature as the keyboard's grid changes it: without the grid's media and text ranges (picker_diff_damage
// compares those), without the touch poses (their setters damage what they move), with an empty content page range
// as none (only a shell build that is not replayed places it), and with a marker at the end of the media or text
// stream as that end (the grid's ranges end their streams here, so a grid with more pictures or runs moves them).
u64 picker_layout_signature(const D3D11Renderer& renderer) noexcept {
    constexpr usize kFirst = offsetof(D3D11Renderer, media_overlay_paint_first_batch);
    constexpr usize kBackdrop = offsetof(D3D11Renderer, settings_backdrop);
    constexpr usize kResume = offsetof(D3D11Renderer, draw_layer_scale);
    constexpr usize kEnd = offsetof(D3D11Renderer, interaction_text_action_bar_revision);
    constexpr u32 kHead = static_cast<u32>(kBackdrop - kFirst) / 4, kWords = kHead + static_cast<u32>(kEnd - kResume) / 4;
    static_assert((kBackdrop - kFirst) % 4 == 0 && (kEnd - kResume) % 4 == 0);
    const auto word = [](usize offset, usize base, u32 at) noexcept { return at + static_cast<u32>(offset - base) / 4; };
    u32 words[kWords];
    const u8* base = reinterpret_cast<const u8*>(&renderer);
    CopyMemory(words, base + kFirst, kHead * 4);
    CopyMemory(words + kHead, base + kResume, (kWords - kHead) * 4);
    const u32 page = word(offsetof(D3D11Renderer, content_page_foreground_media_first_batch), kFirst, 0),
              page_end = word(offsetof(D3D11Renderer, content_page_foreground_media_end_batch), kFirst, 0);
    if (words[page] == words[page_end]) words[page] = words[page_end] = 0;
    for (u32 i = word(offsetof(D3D11Renderer, media_picker_media_first_batch), kFirst, 0);
         i <= word(offsetof(D3D11Renderer, media_picker_text_end_batch), kFirst, 0); ++i)
        words[i] = 0;
    for (u32 i = word(offsetof(D3D11Renderer, stretch), kResume, kHead);
         i <= word(offsetof(D3D11Renderer, stretch_drawn), kResume, kHead); ++i)
        words[i] = 0;
    const u32 media_end = renderer.media_batch_count, text_end = renderer.content_text->batch_count;
    for (u32& value : words)
        value = value == media_end ? 0xffffff01u : value == text_end ? 0xffffff02u : value;
    constexpr u32 inline_bytes = 2 * sizeof(u32) + 2 * sizeof(D3D11Renderer::inline_media_layer_first);
    const u64 hash = hash64_mix(hash64_words(kHash64Seed, words, sizeof(words)), renderer.inline_media.count);
    return hash64_words(hash, &renderer.inline_media_first_batch, inline_bytes);
}

// Damages the clips of batches [first, end) (old or new).
template <typename Batch>
bool add_clip_damage(PresentationDamageTracker* tracker, const Batch* batches, u32 first, u32 end) noexcept {
    for (u32 i = first; i < end; ++i) {
        const UiRect& clip = batches[i].clip;
        const PresentationDamageRect rectangle{clip.left, clip.top, clip.right, clip.bottom};
        if (!presentation_damage_add(tracker, rectangle, rectangle)) return false;
    }
    return true;
}

// A rebuild that changed only the keyboard grid's text and pictures: the batches before the grid's ranges (the grid's
// are the last of their streams) hold the same quads; the grid's batches, old and new, damage their clips. The grid
// draws them posed inside its window, which renderer_set_grid_scroll damages as the pose moves.
bool picker_diff_damage(D3D11Renderer* renderer, const RendererPaintDiff& diff) noexcept {
    const RendererTextStorage& text = *renderer->content_text;
    const RendererMediaDrawStorage& media = renderer->media_draw;
    const u32 text_first = renderer->media_picker_text_first_batch,
              media_first = renderer->media_picker_media_first_batch;
    if (!diff.text_valid || renderer->media_picker_text_end_batch != text.batch_count ||
        renderer->media_picker_media_end_batch != renderer->media_batch_count || text_first != diff.picker_text_first ||
        media_first != diff.picker_media_first || diff.picker_text_end != diff.text_batch_count ||
        diff.picker_media_end != diff.frame.media_batch_count || text_first > diff.text_batch_count ||
        media_first > diff.frame.media_batch_count)
        return false;
    // The text before the grid's.
    const auto* text_batches = stable_storage_data<GlyphDrawBatch>(diff.text_batches);
    const u32 text_quads = text_first < text.batch_count ? text.batches[text_first].first_quad : text.quad_count;
    const u32 old_text_quads = text_first < diff.text_batch_count ? text_batches[text_first].first_quad
                                                                   : diff.text_quad_count;
    if (text_quads != old_text_quads || text_quads > diff.text_quad_count ||
        !bytes_equal(text.batches, text_batches, static_cast<usize>(text_first) * sizeof(GlyphDrawBatch)) ||
        !bytes_equal(text.quads, stable_storage_data<GlyphQuad>(diff.text_quads),
                     static_cast<usize>(text_quads) * sizeof(GlyphQuad)))
        return false;
    // The pictures before the grid's, with the atlas writes of every shown picture, as on a retained frame.
    const auto* media_batches = stable_storage_data<MediaDrawBatch>(diff.frame.media_batches);
    const u32 media_quads = media_first < renderer->media_batch_count ? media.batch_data[media_first].first_quad
                                                                      : renderer->media_quad_count;
    const u32 old_media_quads = media_first < diff.frame.media_batch_count ? media_batches[media_first].first_quad
                                                                           : diff.frame.media_count;
    if (media_quads != old_media_quads || media_quads > diff.frame.media_count ||
        !bytes_equal(media.batch_data, media_batches, static_cast<usize>(media_first) * sizeof(MediaDrawBatch)) ||
        !bytes_equal(media.quad_data, stable_storage_data<MediaQuad>(diff.frame.media_quads),
                     static_cast<usize>(media_quads) * sizeof(MediaQuad)) ||
        !bytes_equal(media.handle_data, stable_storage_data<MediaAtlasHandle>(diff.frame.media_handles),
                     static_cast<usize>(media_quads) * sizeof(MediaAtlasHandle)) ||
        !bytes_equal(media.domain_data, stable_storage_data<u8>(diff.frame.media_domains), media_quads))
        return false;
    for (u32 batch_index = 0; batch_index < renderer->media_batch_count; ++batch_index) {
        const MediaDrawBatch& batch = media.batch_data[batch_index];
        const PresentationDamageRect clip{batch.clip.left, batch.clip.top, batch.clip.right, batch.clip.bottom};
        for (u32 index = batch.first_quad; index < batch.first_quad + batch.quad_count; ++index) {
            const MediaQuad& quad = media.quad_data[index];
            if (!presentation_damage_add_media(&renderer->presentation_damage, media.handle_data[index],
                                               {quad.left, quad.top, quad.right, quad.bottom}, clip,
                                               media.domain_data[index]))
                return false;
        }
    }
    return add_clip_damage(&renderer->presentation_damage, text_batches, text_first, diff.text_batch_count) &&
           add_clip_damage(&renderer->presentation_damage, text.batches, text_first, text.batch_count) &&
           add_clip_damage(&renderer->presentation_damage, media_batches, media_first, diff.frame.media_batch_count) &&
           add_clip_damage(&renderer->presentation_damage, media.batch_data, media_first, renderer->media_batch_count);
}
#endif

bool record_bytes(StableStorage* storage, const void* source, u32 count, usize size) noexcept {
    if (count == 0) return true;
    if (!source || !stable_storage_reserve(storage, count)) return false;
    CopyMemory(stable_storage_data<u8>(*storage), source, static_cast<usize>(count) * size);
    return true;
}

template <typename T>
bool record_array(StableStorage* storage, const T* source, u32 count) noexcept {
    return record_bytes(storage, source, count, sizeof(T));
}

} // namespace

void renderer_frame_copy_release(RendererFrameCopy* copy) noexcept {
    stable_storage_release(&copy->paint_quads);
    stable_storage_release(&copy->media_quads);
    stable_storage_release(&copy->media_handles);
    stable_storage_release(&copy->media_domains);
    stable_storage_release(&copy->media_batches);
}

bool renderer_frame_copy_record(RendererFrameCopy* copy, const D3D11Renderer& renderer) noexcept {
    const PaintStream& paint = renderer.paint_stream;
    const RendererMediaDrawStorage& media = renderer.media_draw;
    const u32 count = renderer.media_quad_count, batches = renderer.media_batch_count;
    if (!copy->paint_quads.arena.base &&
        !(stable_storage_initialize(&copy->paint_quads, kMaxPaintQuads, 0, sizeof(PaintQuad)) &&
          stable_storage_initialize(&copy->media_quads, kRendererMediaQuadCapacity, 0, sizeof(MediaQuad)) &&
          stable_storage_initialize(&copy->media_handles, kRendererMediaQuadCapacity, 0, sizeof(MediaAtlasHandle)) &&
          stable_storage_initialize(&copy->media_domains, kRendererMediaQuadCapacity, 0, 1) &&
          stable_storage_initialize(&copy->media_batches, kRendererMediaBatchCapacity, 0, sizeof(MediaDrawBatch)))) {
        renderer_frame_copy_release(copy);
        return false;
    }
    if (!record_array(&copy->paint_quads, paint.quads, paint.count) ||
        !record_array(&copy->media_quads, media.quad_data, count) ||
        !record_array(&copy->media_handles, media.handle_data, count) ||
        !record_array(&copy->media_domains, media.domain_data, count) ||
        !record_array(&copy->media_batches, media.batch_data, batches))
        return false;
    CopyMemory(copy->clips, paint.clips, static_cast<usize>(paint.clip_count) * sizeof(PaintClip));
    CopyMemory(copy->batches, paint.batches, static_cast<usize>(paint.batch_count) * sizeof(PaintBatch));
    copy->paint_count = paint.count;
    copy->clip_count = paint.clip_count;
    copy->batch_count = paint.batch_count;
    copy->media_count = count;
    copy->media_batch_count = batches;
    return true;
}

bool renderer_paint_diff_damage(D3D11Renderer* renderer, const Theme& theme) noexcept {
    RendererPaintDiff& diff = renderer->paint_diff;
    const PaintStream& paint = renderer->paint_stream;
    const u64 text = text_signature(*renderer, theme);
    const u64 layout = layout_signature(*renderer);
    // The comparison adds damage only to the pending rectangle. A rejected comparison restores it
    // (the caller then invalidates the whole frame).
    const PresentationDamageRect pending = renderer->presentation_damage.pending;
    const bool pending_valid = renderer->presentation_damage.pending_valid;
#if defined(MAICORD_TOUCH_SHELL)
    bool partial =
#else
    const bool partial =
#endif
        diff.valid && !renderer->login_visible && renderer->content_text && paint.rejected == 0 &&
        text == diff.text_signature && layout == diff.layout_signature && paint.clip_count == diff.frame.clip_count &&
        paint.batch_count == diff.frame.batch_count &&
        bytes_equal(paint.clips, diff.frame.clips, static_cast<usize>(paint.clip_count) * sizeof(PaintClip)) &&
        add_paint_damage(renderer, diff.frame) && add_media_damage(renderer, diff.frame);
#if defined(MAICORD_TOUCH_SHELL)
    // A rebuild of the keyboard grid alone (its band moved on, or its emoji arrived): only the grid's part differs.
    // The copy holds the storage's text when the text is the same build (as the comparison above takes it).
    const bool text_kept = diff.valid && diff.text_valid && text == diff.text_signature;
    const u64 text_base = renderer->content_text ? text_base_signature(*renderer, theme) : 0;
    const u64 picker_layout = renderer->content_text ? picker_layout_signature(*renderer) : 0;
    if (!partial && diff.valid && !renderer->login_visible && renderer->content_text && paint.rejected == 0 &&
        text_base == diff.text_base_signature && picker_layout == diff.picker_layout_signature &&
        paint.clip_count == diff.frame.clip_count && paint.batch_count == diff.frame.batch_count &&
        bytes_equal(paint.clips, diff.frame.clips, static_cast<usize>(paint.clip_count) * sizeof(PaintClip))) {
        renderer->presentation_damage.pending = pending;
        renderer->presentation_damage.pending_valid = pending_valid;
        partial = add_paint_damage(renderer, diff.frame) && picker_diff_damage(renderer, diff);
    }
#endif
    if (!partial) {
        renderer->presentation_damage.pending = pending;
        renderer->presentation_damage.pending_valid = pending_valid;
    }
    diff.valid = false;
    diff.pending = renderer_frame_copy_record(&diff.frame, *renderer);
    if (diff.pending) {
        diff.text_signature = text;
        diff.layout_signature = layout;
    }
#if defined(MAICORD_TOUCH_SHELL)
    diff.text_valid = false;
    if (diff.pending && renderer->content_text) {
        const RendererTextStorage& storage = *renderer->content_text;
        if (!diff.text_quads.arena.base &&
            !(stable_storage_initialize(&diff.text_quads, kRendererContentGlyphCapacity, 0, sizeof(GlyphQuad)) &&
              stable_storage_initialize(&diff.text_batches, kRendererContentBatchCapacity, 0, sizeof(GlyphDrawBatch)))) {
            stable_storage_release(&diff.text_quads);
            stable_storage_release(&diff.text_batches);
        } else if (storage.quad_count <= kRendererContentGlyphCapacity &&
                   storage.batch_count <= kRendererContentBatchCapacity &&
                   (text_kept || (record_array(&diff.text_quads, storage.quads, storage.quad_count) &&
                                  record_array(&diff.text_batches, storage.batches, storage.batch_count)))) {
            diff.text_quad_count = storage.quad_count;
            diff.text_batch_count = storage.batch_count;
            diff.picker_text_first = renderer->media_picker_text_first_batch;
            diff.picker_text_end = renderer->media_picker_text_end_batch;
            diff.picker_media_first = renderer->media_picker_media_first_batch;
            diff.picker_media_end = renderer->media_picker_media_end_batch;
            diff.text_base_signature = text_base;
            diff.picker_layout_signature = picker_layout;
            diff.text_valid = true;
        }
    }
#endif
    return partial;
}

void renderer_record_typing_dots(D3D11Renderer* renderer, const UiTypingDotsPaint& paint) noexcept {
    auto& dots = renderer->typing_dots;
    dots.paint = paint;
    dots.moved = false;
    dots.upload_pending = false;
}

bool renderer_typing_dots_pending(const D3D11Renderer& renderer) noexcept {
    return renderer.typing_dots.paint.quads && renderer.message_composer_scene &&
           renderer.message_composer_scene->typing_phase != renderer.typing_dots.paint.phase;
}

bool renderer_step_typing_dots(D3D11Renderer* renderer) noexcept {
    auto& dots = renderer->typing_dots;
    const UiTypingDotsPaint& p = dots.paint;
    PaintStream& stream = renderer->paint_stream;
    if (!renderer->message_composer_scene || p.quads != kUiTypingDotCount || p.first_quad > stream.count ||
        stream.count - p.first_quad < kUiTypingDotCount)
        return false;
    // Full-size dots inside the clip: no phase culls one, so the count holds.
    PaintQuad before[kUiTypingDotCount], after[kUiTypingDotCount];
    ui_typing_dots_quads(p.row, p.color, kUiTypingDotsRest, after);
    for (const auto& quad : after)
        if (quad.left < p.clip.left || quad.top < p.clip.top || quad.right > p.clip.right ||
            quad.bottom > p.clip.bottom)
            return false;
    PaintQuad* quads = stream.quads + p.first_quad;
    ui_typing_dots_quads(p.row, p.color, p.phase, before);
    if (!bytes_equal(quads, before, sizeof(before))) return false;
    const u16 phase = renderer->message_composer_scene->typing_phase;
    ui_typing_dots_quads(p.row, p.color, phase, after);
    const PresentationDamageRect clip{p.clip.left, p.clip.top, p.clip.right, p.clip.bottom};
    for (u32 i = 0; i < kUiTypingDotCount; ++i)
        if (!add_quad_damage(&renderer->presentation_damage, before[i], clip) ||
            !add_quad_damage(&renderer->presentation_damage, after[i], clip))
            presentation_damage_invalidate_full(&renderer->presentation_damage);
    CopyMemory(quads, after, sizeof(after));
    // The diff record mirrors the built stream: keep it equal to the screen.
    RendererPaintDiff& diff = renderer->paint_diff;
    if ((diff.valid || diff.pending) && diff.frame.paint_count == stream.count)
        CopyMemory(stable_storage_data<PaintQuad>(diff.frame.paint_quads) + p.first_quad, after, sizeof(after));
    dots.paint.phase = phase;
    dots.upload_pending = true;
    ++dots.steps;
    return true;
}

void renderer_paint_diff_commit(D3D11Renderer* renderer) noexcept {
    if (renderer->paint_diff.pending) {
        renderer->paint_diff.valid = true;
        renderer->paint_diff.pending = false;
    }
}

void renderer_paint_diff_release(D3D11Renderer* renderer) noexcept {
    renderer_frame_copy_release(&renderer->paint_diff.frame);
#if defined(MAICORD_TOUCH_SHELL)
    stable_storage_release(&renderer->paint_diff.text_quads);
    stable_storage_release(&renderer->paint_diff.text_batches);
#endif
    reset_value<RendererPaintDiff>(&renderer->paint_diff);
}

} // namespace maicord
