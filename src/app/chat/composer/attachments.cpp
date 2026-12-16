#include "maicord/platform/window/window.hpp"
#include "attachments_state.hpp"
#include "../../shell/state.hpp"
#include "../../account/account_presentation.hpp"
#include "composer.hpp"
#include "../messages/history.hpp"
#include "text_form.hpp"
#include "../polls/create.hpp"
#include "preview.hpp"
#include "../../media/attachment_probe.hpp"
#include "maicord/app/chat/composer/message_attachment_drafts.hpp"
#include "maicord/app/voice/voice_message.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "maicord/render/text/forum_post_surface.hpp"
#include "maicord/ui/chat/composer/attachment_strip.hpp"
#include "maicord/ui/chat/composer/attachment_menu.hpp"
#include "maicord/ui/chat/threads/forum_post_scene.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "attachments.hpp"
#if defined(__ANDROID__)
#include "../../media/picker.hpp"
#include "../../android/media_sheet.hpp"
#endif
#if defined(MAICORD_TOUCH_SHELL)
#include "../../shell/touch_layout.hpp"
#include "../messages/send.hpp"
#include "maicord/render/media/atlas.hpp"
#include "maicord/ui/shell/presentation.hpp"
#endif

namespace maicord::app_detail {
namespace {
#if defined(__ANDROID__)
// The next pick opens the Photo Picker ("Photos and videos") instead of the documents picker ("Files").
bool g_media_pick;
#endif
bool current(const ApplicationAttachments* state) noexcept {
    return state && !state->closing && g_app.account_ui && g_app.account.instance &&
        state->profile_id == g_app.account.status.profile_id;
}
bool can_attach() noexcept {
    if (!g_app.account_ui || !g_app.account.instance || !g_app.account.status.running ||
        g_app.login.visible ||
        (g_app.renderer.forum_form && g_app.renderer.forum_form->scene &&
         g_app.renderer.forum_form->scene->active) ||
        (g_app.renderer.settings_scene && g_app.renderer.settings_scene->active) ||
        g_app.message_edit.editor_active || (g_app.attachments && g_app.attachments->closing))
        return false;
    const auto* channel = navigation_view_find_channel(g_app.account_ui->navigation_view,
                                                               g_app.account_ui->active_channel_id);
    constexpr u32 actions = channel_action_send_messages | channel_action_attach_files;
    return channel && (channel->actions & actions) == actions;
}
bool remove_draft(ApplicationAttachments* state, u64 id) noexcept {
    if (id == state->upload.active_id) application_upload_lane_cancel(state->upload.lease);
    application_composer_preview_retire(id);
    return message_attachment_drafts_remove(&state->drafts, id);
}
// The picker or a drop takes over from whatever popup is open.
void close_any_popup() noexcept {
    if (g_app.popup_scene.active) { popup_scene_close(&g_app.popup_scene); set_popup_owner(PopupOwnerKind::none); }
}
// The draft when the active channel owns it and no send holds it, else null.
MessageAttachmentDraft* editable(ApplicationAttachments* state, u64 id) noexcept {
    auto* record = message_attachment_drafts_get(&state->drafts, id);
    return record && record->channel_id == g_app.account_ui->active_channel_id &&
           record->phase != MessageAttachmentDraftPhase::queued ? record : nullptr;
}
bool description_owner_valid(TextFormOwnerKey key) noexcept {
    auto* state = g_app.attachments;
    return current(state) && state->profile_id == key.scope && g_app.account_ui->active_channel_id == key.collection &&
           editable(state, key.item);
}
bool save_description(TextFormOwnerKey key, Utf8View text) noexcept {
    if (!description_owner_valid(key)) return false;
    auto* state = g_app.attachments;
    const auto* record = message_attachment_drafts_get(&state->drafts, key.item);
    return message_attachment_drafts_describe(&state->drafts, key.item, text, record->spoiler);
}
bool save_filename(TextFormOwnerKey key, Utf8View text) noexcept {
    if (!description_owner_valid(key)) return false;
    // Path separators would only be stripped by the service; keep the name exact.
    for (u32 i = 0; i < text.bytes; ++i)
        if (text.data[i] == '/' || text.data[i] == '\\') return false;
    return message_attachment_drafts_rename(&g_app.attachments->drafts, key.item, text);
}
UiComposerAttachmentPhase tile_phase(MessageAttachmentDraftPhase phase) noexcept {
    switch (phase) {
    case MessageAttachmentDraftPhase::uploading: return UiComposerAttachmentPhase::uploading;
    case MessageAttachmentDraftPhase::ready: return UiComposerAttachmentPhase::ready;
    case MessageAttachmentDraftPhase::failed: return UiComposerAttachmentPhase::failed;
    default: return UiComposerAttachmentPhase::waiting;
    }
}
bool retryable(const MessageAttachmentDraft& record) noexcept {
    return record.phase == MessageAttachmentDraftPhase::failed &&
           record.failure != MessageAttachmentDraftFailure::source_changed &&
           record.failure != MessageAttachmentDraftFailure::size_limit;
}
void requeue(MessageAttachmentDraft& record) noexcept {
    record.phase = MessageAttachmentDraftPhase::waiting_url; record.retry_at_ms = 0;
    record.failure = MessageAttachmentDraftFailure::none; record.uploaded_bytes = 0;
}
bool preparing(const ApplicationAttachments* state, u64 channel_id) noexcept {
    return state->picker.runtime && !state->picker_consumed && state->picker_channel == channel_id;
}
// Files on their way to the channel's strip: the picker's, and the media sheet's photos waiting for it.
bool coming(const ApplicationAttachments* state, u64 channel) noexcept {
#if defined(__ANDROID__)
    return preparing(state, channel) ||
           (channel == g_app.account_ui->active_channel_id && application_media_sheet_queued({}));
#else
    return preparing(state, channel);
#endif
}
// Sentinel id for the picker's preparing tile; draft ids never use it.
inline constexpr u64 kPreparingTileId = ~0ull;
#if defined(__ANDROID__)
// The media sheet's photos waiting for the picker (application_media_sheet_queued) after the preparing tile, each a
// tile of its own: their ids count down from kPreparingTileId - 1.
bool queued_tile(u64 id) noexcept {
    return id < kPreparingTileId && id >= kPreparingTileId - kAttachmentUploadMaximumCount;
}
u32 queued_tiles(ApplicationAttachments* state) noexcept {
    MediaAssetKey keys[kUiComposerAttachmentMaximum];
    const u32 waiting = application_media_sheet_queued({keys, kUiComposerAttachmentMaximum});
    for (u32 i = 0; i < waiting && state->tile_count < kUiComposerAttachmentMaximum; ++i) {
        auto& tile = state->tiles[state->tile_count++];
        reset_value(&tile);
        tile.id = kPreparingTileId - 1 - i;
        tile.phase = UiComposerAttachmentPhase::preparing;
        tile.preview = keys[i];
        tile.preview_ready = media_asset_key_valid(keys[i]);
    }
    return waiting;
}
#endif
ApplicationAttachments* ensure() noexcept {
    if (g_app.attachments) return current(g_app.attachments) ? g_app.attachments : nullptr;
    auto* state = commit_pages<ApplicationAttachments>();
    if (!state) return nullptr;
    if (!message_attachment_drafts_initialize(&state->drafts)) { pages_release(state); return nullptr; }
    state->profile_id = g_app.account.status.profile_id;
    g_app.attachments = state;
    return state;
}
void notice(ApplicationAttachments* state, const Utf8View& text) noexcept {
    state->notice_bytes = minimum(text.bytes, static_cast<u32>(sizeof(state->notice)));
    copy_bytes(state->notice, text.data, state->notice_bytes);
}
// "<name> is 27.3 MB, over the 10 MB limit." (the file's own size, the channel's allowance; 0 reads "Discord's").
void size_notice(ApplicationAttachments* state, Utf8View name, u64 bytes, u64 limit) noexcept {
    state->notice_bytes = ui_attachment_over_limit_text(name, bytes, limit, {state->notice, sizeof(state->notice)});
}
// Discord refused the draft as too large: the allowance the client knows is named when the file is over it, else
// Discord's own (an experiment or rule the client cannot see).
void refused_notice(ApplicationAttachments* state, u64 id, const MessageAttachmentDraft& record) noexcept {
    const u64 limit = application_attachment_limit(record.channel_id);
    size_notice(state, message_attachment_drafts_filename(&state->drafts, id), record.source.bytes,
                record.source.bytes > limit ? limit : 0);
}
void append_name(ProtocolWriter* writer, Utf8View name, u32 maximum_bytes) noexcept {
    protocol_writer_append_bytes(writer, reinterpret_cast<const u8*>(name.data), utf8_truncated_length(name, maximum_bytes));
}
void close_menu() noexcept {
    if (g_app.popup_owner_kind == PopupOwnerKind::attachments) {
        popup_scene_close(&g_app.popup_scene); set_popup_owner(PopupOwnerKind::none);
    }
    if (g_app.attachments) g_app.attachments->detail_id = 0;
}
// Opens an attachments popup of `kind` at `anchor`.
bool open_popup(PopupKind kind, const ConstSlice<PopupItem>& items, const UiRect& anchor, float width) noexcept {
    const u64 channel = g_app.account_ui->active_channel_id;
    if (!popup_scene_open(&g_app.popup_scene, kind, channel ? channel : 1, items, anchor, application_viewport_dips(),
                          width, true).ok())
        return false;
    set_popup_owner(PopupOwnerKind::attachments);
    return refresh_account_frame();
}
bool open_menu(const ConstSlice<PopupItem>& items) noexcept {
    const auto* anchor = message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::attachments);
    if (!anchor || !ui_rect_has_area(anchor->rectangle)) anchor = message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::add_attachment);
    return open_popup(PopupKind::popover, items,
                      anchor ? anchor->rectangle : ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::title_bar), 360.0f);
}
bool show_file(ApplicationAttachments* state, u64 id) noexcept {
    const auto* record = editable(state, id);
    if (!record) {
        close_menu(); return refresh_message_composer_ui();
    }
    ProtocolWriter writer{{reinterpret_cast<u8*>(state->menu_labels[0]), sizeof(state->menu_labels[0])}, 0};
    append_name(&writer, message_attachment_drafts_filename(&state->drafts, id), 240);
#if defined(MAICORD_TOUCH_SHELL)
    if (application_touch_layout()) {
        PopupItem items[kAttachmentSheetItems];
        const Utf8View name{state->menu_labels[0], writer.used};
        const u32 count = attachment_file_sheet(ui_attachment_file_kind(name) == UiAttachmentFileKind::image,
                                                record->spoiler, {items, kAttachmentSheetItems});
        state->detail_id = id;
        auto& popup = g_app.popup_scene;
        popup.sheet_title = name;
        popup.sheet_title_start = true;
        const auto preview = application_composer_preview_view(id);
        const auto picture = preview.ready && g_app.renderer.preview_media_atlas
                                 ? media_atlas_peek(g_app.renderer.preview_media_atlas, preview.key)
                                 : MediaAtlasResult{};
        if (picture.ok() && picture.width && picture.height) {
            popup.sheet_picture = preview.key;
            popup.sheet_picture_width = picture.width;
            popup.sheet_picture_height = picture.height;
        }
        // The button's label in its own style (fallback fonts included): the button centres its icon and label by it.
        for (u32 i = 0; i < count; ++i)
            if (popup_item_sheet_button(items[i]))
                popup.sheet_button_width = shell_text_width(
                    &g_app.account_ui->text_measure_cache, id, kShellMeasureTouchSheetButton, items[i].label,
                    kPopupSheetButtonTextStyle, ui_rect_width(application_viewport_dips()));
        return open_menu({items, count});
    }
#endif
    PopupItem items[kAttachmentFileMenuItems];
    const u32 count = attachment_file_menu({state->menu_labels[0], writer.used}, record->spoiler, {items, kAttachmentFileMenuItems});
    state->detail_id = id;
    return count && open_menu({items, count});
}
u64 next_url(const ApplicationAttachments* state, u64 now_ms) noexcept {
    if (!current(state) || state->upload.url_id || state->upload.active_id) return 0;
    for (u32 i = 0; i < state->drafts.count; ++i) {
        const u32 slot = state->drafts.order[i];
        const auto& record = state->drafts.records[slot];
        if (record.phase == MessageAttachmentDraftPhase::waiting_url && record.retry_at_ms <= now_ms)
            return (static_cast<u64>(record.generation) << 32) | (slot + 1);
    }
    return 0;
}
bool reap(ApplicationAttachments* state) noexcept {
    const bool picker_done = native_file_picker_release(&state->picker, 0);
    if (state->upload.active_id) {
        if (application_upload_lane_release(&state->upload.lease)) state->upload.active_id = 0;
    }
    if (!picker_done || state->upload.active_id) return false;
    application_attachment_probe_release();
    message_attachment_drafts_release(&state->drafts);
    SecureZeroMemory(state, sizeof(*state)); pages_release(state); g_app.attachments = nullptr;
    return true;
}
}
MessageComposerAttachmentInput application_attachment_input() noexcept {
    MessageComposerAttachmentInput input{}; input.can_attach = can_attach();
    auto* state = g_app.attachments;
    if (!current(state) || g_app.message_edit.editor_active) return input;
    u64 ids[kAttachmentUploadMaximumCount];
    const u32 count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id,
                                                        {ids, kAttachmentUploadMaximumCount});
    state->tile_count = 0;
    u32 ready = 0, failed = 0, changed_sources = 0; double bytes = 0, total = 0;
    for (u32 i = 0; i < count; ++i) {
        const auto* record = message_attachment_drafts_get(&state->drafts, ids[i]);
        const Utf8View filename = message_attachment_drafts_filename(&state->drafts, ids[i]);
        const auto preview = application_composer_preview_view(ids[i]);
        auto& tile = state->tiles[state->tile_count++];
        tile.id = ids[i];
        tile.filename = filename;
        tile.bytes = record->source.bytes;
        tile.uploaded_bytes = record->uploaded_bytes;
        tile.preview = preview.ready ? preview.key : MediaAssetKey{};
        tile.preview_ready = preview.ready && media_asset_key_valid(preview.key);
#if defined(__ANDROID__)
        // Until its own preview decodes, a photo picked on the media sheet shows the sheet's thumbnail (Discord's
        // strip shows the picked thumbnail).
        if (!tile.preview_ready) {
            tile.preview = application_media_sheet_thumbnail(ids[i]);
            tile.preview_ready = media_asset_key_valid(tile.preview);
        }
#endif
        tile.kind = ui_attachment_file_kind(filename);
        tile.phase = tile_phase(record->phase);
        tile.spoiler = record->spoiler;
        tile.described = record->description_bytes != 0;
        tile.animated = application_composer_preview_format(filename) == MediaAttachmentFormat::gif;
        tile.can_retry = retryable(*record);
        tile.duration_ms = application_attachment_probe_duration(ids[i]);
        ready += record->phase == MessageAttachmentDraftPhase::ready;
        failed += record->phase == MessageAttachmentDraftPhase::failed;
        changed_sources += record->phase == MessageAttachmentDraftPhase::failed && record->failure == MessageAttachmentDraftFailure::source_changed;
        bytes += static_cast<double>(record->uploaded_bytes); total += static_cast<double>(record->source.bytes);
    }
    if (preparing(state, g_app.account_ui->active_channel_id) &&
        state->tile_count < kUiComposerAttachmentMaximum) {
        auto& tile = state->tiles[state->tile_count++];
        reset_value(&tile);
        tile.id = kPreparingTileId;
        tile.phase = UiComposerAttachmentPhase::preparing;
        tile.filename = state->picker_cancel_requested ? utf8_literal("Cancelling…") : utf8_literal("Preparing files…");
        input.label = state->picker_cancel_requested ? utf8_literal("Cancelling…") :
            utf8_literal("Preparing files… Click to cancel.");
#if defined(__ANDROID__)
        // A video's transcode takes a while: its share done, as Discord's upload shows its progress.
        if (!state->picker_cancel_requested && state->preparing_progress) {
            ProtocolWriter progress{{reinterpret_cast<u8*>(state->label), sizeof(state->label)}, 0};
            protocol_writer_append_literal(&progress, "Preparing files… ");
            protocol_writer_append_u64(&progress, state->preparing_progress);
            protocol_writer_append_literal(&progress, "%. Click to cancel.");
            input.label = {state->label, progress.used};
        }
        tile.preview = application_media_sheet_preparing();
        tile.preview_ready = media_asset_key_valid(tile.preview);
        queued_tiles(state);
#endif
#if defined(MAICORD_TOUCH_SHELL)
        input.uploading = application_touch_layout() && !failed;
        input.send_waiting = input.uploading && state->send_channel == g_app.account_ui->active_channel_id;
#endif
        input.tiles = {state->tiles, state->tile_count};
        return input;
    }
#if defined(__ANDROID__)
    const u32 waiting = queued_tiles(state);
    if (!count && waiting) {
        input.uploading = application_touch_layout();
        input.send_waiting = input.uploading && state->send_channel == g_app.account_ui->active_channel_id;
        input.tiles = {state->tiles, state->tile_count};
        return input;
    }
#endif
    if (!count) return input;
    ProtocolWriter writer{{reinterpret_cast<u8*>(state->label), sizeof(state->label)}, 0};
    if (count == 1) {
        if (state->tiles[0].spoiler) protocol_writer_append_literal(&writer, "Spoiler: ");
        append_name(&writer, state->tiles[0].filename, 96);
    }
    else { protocol_writer_append_u64(&writer, count); protocol_writer_append_literal(&writer, " attachments"); }
    if (changed_sources) protocol_writer_append_literal(&writer, " · Changed. Remove and add it again.");
    else if (failed) protocol_writer_append_literal(&writer, " · Upload failed. Click to retry.");
    else if (ready == count) protocol_writer_append_literal(&writer, " · Ready");
    else {
        protocol_writer_append_literal(&writer, " - uploading ");
        // Avoid overflow for large selected files; percentage is diagnostic UI.
        const u64 percent = total ? static_cast<u64>(static_cast<double>(bytes) * 100.0 / static_cast<double>(total)) : 0;
        protocol_writer_append_u64(&writer, minimum<u64>(percent, 100)); protocol_writer_append_literal(&writer, "%");
    }
    input.label = {state->label, writer.used}; input.ready = ready == count;
#if defined(MAICORD_TOUCH_SHELL)
    const u64 channel = g_app.account_ui->active_channel_id;
#if defined(__ANDROID__)
    input.uploading = application_touch_layout() && !failed && (ready < count || waiting);
#else
    input.uploading = application_touch_layout() && !failed && ready < count;
#endif
    input.send_waiting = input.uploading && state->send_channel == channel;
#endif
    input.tiles = {state->tiles, state->tile_count};
    return input;
}
u8 application_attachment_row() noexcept {
    const auto* state = g_app.attachments;
#if defined(MAICORD_TOUCH_SHELL)
    if (ui_composer_touch_strip_closing() && !g_app.message_edit.editor_active && application_touch_layout())
        return message_composer_attachment_row_touch;
#endif
    if (!current(state) || g_app.message_edit.editor_active) return message_composer_attachment_row_none;
    const u64 channel = g_app.account_ui->active_channel_id;
    const bool shown = message_attachment_drafts_channel(&state->drafts, channel, {}) || coming(state, channel);
#if defined(MAICORD_TOUCH_SHELL)
    if (shown && application_touch_layout()) return message_composer_attachment_row_touch;
#endif
    return shown ? message_composer_attachment_row_strip : message_composer_attachment_row_none;
}
void application_sync_attachment_drop_target() noexcept {
    if (!g_app.window) return;
    const auto* state = g_app.attachments;
    const bool enabled = can_attach() && (!state || (!state->picker.runtime &&
        message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id, {}) < kAttachmentUploadMaximumCount));
    window_set_drop_target(g_app.window, enabled || g_install_drop_wanted);
}
bool application_drop_attachments(DroppedFiles* drop) noexcept {
    if (!drop) return true;
    auto discard = [drop]() noexcept { dropped_files_release(drop); };
    if (!can_attach()) { discard(); return true; }
    auto* state = ensure();
    if (!state) { discard(); return false; }
    const u32 count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id, {});
    if (state->picker.runtime || count >= kAttachmentUploadMaximumCount) { discard(); return true; }
    state->picker_channel = g_app.account_ui->active_channel_id; state->picker_consumed = false;
    state->picker_cancel_requested = false;
    const auto started = native_file_picker_take_drop(&state->picker, drop, kAttachmentUploadMaximumCount - count);
    if (started != NativeFilePickerError::none) {
        discard(); notice(state, utf8_literal("Couldn't add these files."));
        return application_manage_attachments();
    }
    close_any_popup();
    application_sync_attachment_drop_target();
    return refresh_message_composer_ui();
}
bool application_paste_attachments() noexcept {
    if (!can_attach()) return true;
    auto* state = ensure(); if (!state) return false;
    const u32 count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id, {});
    if (state->picker.runtime) return true;
    if (count >= kAttachmentUploadMaximumCount) {
        notice(state, utf8_literal("At most 10 files per message."));
        return application_manage_attachments();
    }
    ClipboardCapture* input = clipboard_capture_attachment();
    if (!input) {
        notice(state, utf8_literal("Could not read the clipboard attachment. Try pasting again."));
        return application_manage_attachments();
    }
    state->picker_channel = g_app.account_ui->active_channel_id;
    state->picker_consumed = false; state->picker_cancel_requested = false;
#if defined(__ANDROID__)
    application_attachment_upload_terms(state->picker_channel);
#endif
    const auto started = native_file_picker_take_clipboard(&state->picker, input, kAttachmentUploadMaximumCount - count,
        application_attachment_limit(state->picker_channel));
    clipboard_capture_release(input);
    if (started != NativeFilePickerError::none) {
        notice(state, utf8_literal("Could not prepare the clipboard attachment.")); return application_manage_attachments();
    }
    application_sync_attachment_drop_target(); return refresh_message_composer_ui();
}
bool application_pick_attachments() noexcept {
    if (!can_attach()) return true;
    auto* state = ensure(); if (!state) return false;
    if (state->picker.runtime) return true;
    const u32 count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id, {});
    if (count >= kAttachmentUploadMaximumCount) {
        notice(state, utf8_literal("At most 10 files per message."));
        return application_manage_attachments();
    }
    state->picker_channel = g_app.account_ui->active_channel_id; state->picker_consumed = false;
    state->picker_cancel_requested = false;
#if defined(__ANDROID__)
    application_attachment_upload_terms(state->picker_channel);
    const auto opened = g_media_pick ? native_file_picker_start_media(&state->picker, kAttachmentUploadMaximumCount - count)
                                     : native_file_picker_start(&state->picker, g_app.window, kAttachmentUploadMaximumCount - count, utf8_literal("Attach files"));
#else
    const auto opened = native_file_picker_start(&state->picker, g_app.window, kAttachmentUploadMaximumCount - count, utf8_literal("Attach files"));
#endif
    if (opened != NativeFilePickerError::none) {
        notice(state, utf8_literal("Could not open the file picker.")); return application_manage_attachments();
    }
    close_any_popup();
    application_sync_attachment_drop_target();
    return refresh_message_composer_ui();
}
bool application_manage_attachments() noexcept {
    auto* state = g_app.attachments; if (!current(state)) return true;
    state->detail_id = 0;
    PopupItem items[kAttachmentUploadMaximumCount + 4]; u32 used = 0;
    if (state->notice_bytes) popup_item_set(&items[used++], {state->notice, state->notice_bytes}, popup_action_attachment_title);
    state->menu_count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id,
        {state->menu_ids, kAttachmentUploadMaximumCount});
    for (u32 i = 0; i < state->menu_count; ++i) {
        ProtocolWriter writer{{reinterpret_cast<u8*>(state->menu_labels[i]), sizeof(state->menu_labels[i])}, 0};
        if (message_attachment_drafts_get(&state->drafts, state->menu_ids[i])->spoiler)
            protocol_writer_append_literal(&writer, "Spoiler: ");
        append_name(&writer, message_attachment_drafts_filename(&state->drafts, state->menu_ids[i]), 220);
        popup_item_set(&items[used++], {state->menu_labels[i], writer.used}, popup_action_attachment_file_first + i, popup_item_enabled);
    }
    popup_item_set(&items[used++], utf8_literal("Retry failed uploads"), popup_action_attachment_retry, popup_item_enabled);
    if (preparing(state, g_app.account_ui->active_channel_id))
        popup_item_set(&items[used++], utf8_literal("Cancel"), popup_action_attachment_cancel_selection, popup_item_enabled);
    popup_item_set(&items[used++], utf8_literal("Dismiss"), popup_action_attachment_dismiss, popup_item_enabled);
    return open_menu({items, used});
}
bool application_attachment_add_menu() noexcept {
    if (!g_app.account_ui) return false;
#if defined(__ANDROID__)
    // Discord's mobile media sheet: Camera, Files, recent photos and videos, Poll (src/app/android/media_sheet.cpp).
    return application_media_picker_open_gallery();
#else
    const u64 channel = g_app.account_ui->active_channel_id;
    if (!application_poll_create_available(channel)) return application_pick_attachments();
    PopupItem items[2];
    popup_item_set(&items[0], utf8_literal("Upload a file"), popup_action_attachment_upload,
        static_cast<u16>(can_attach() ? popup_item_enabled : 0));
    items[0].presentation = ui_menu_row_presentation(UiIcon::upload);
    popup_item_set(&items[1], utf8_literal("Create poll"), popup_action_attachment_create_poll, popup_item_enabled);
    items[1].presentation = ui_menu_row_presentation(UiIcon::poll);
    const auto* anchor = message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::add_attachment);
    return open_popup(PopupKind::context_menu, {items, 2},
                      anchor ? anchor->rectangle : ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::title_bar), 220.0f);
#endif
}
#if defined(MAICORD_TOUCH_SHELL)
bool application_attachment_shortcuts(const UiRect& anchor) noexcept {
    if (!g_app.account_ui) return false;
    // Discord's order (ChatInputActions): Camera, Photos, Poll, Files; uploads need the attach permission.
    const u64 channel = g_app.account_ui->active_channel_id;
    const u16 upload = static_cast<u16>(can_attach() ? popup_item_enabled : 0);
    PopupItem items[4];
    u32 count = 0;
    const auto add = [&](Utf8View label, u32 action, UiIcon icon, u16 flags) noexcept {
        popup_item_set(&items[count], label, action, flags);
        items[count++].presentation = ui_menu_row_presentation(icon);
    };
    add(utf8_literal("Camera"), popup_action_attachment_camera, UiIcon::camera, upload);
    add(utf8_literal("Photos"), popup_action_attachment_media, UiIcon::image, upload);
    if (application_poll_create_available(channel))
        add(utf8_literal("Poll"), popup_action_attachment_create_poll, UiIcon::poll, popup_item_enabled);
    add(utf8_literal("Files"), popup_action_attachment_upload, UiIcon::attachment, upload);
    return open_popup(PopupKind::context_menu, {items, count}, anchor, 220.0f);
}
#endif
bool application_attachment_action(u32 action) noexcept {
#if defined(__ANDROID__)
    g_media_pick = action == popup_action_attachment_media;
    if (g_media_pick) action = popup_action_attachment_upload;
#endif
#if defined(MAICORD_TOUCH_SHELL)
    if (action == popup_action_attachment_camera) {
        close_menu();
#if defined(__ANDROID__)
        return application_media_sheet_camera();
#else
        return refresh_message_composer_ui();
#endif
    }
#endif
    if (action == popup_action_attachment_upload || action == popup_action_attachment_create_poll) {
        close_menu();
        if (action == popup_action_attachment_upload) return application_pick_attachments();
        return !g_app.account_ui || application_poll_create_open(g_app.account_ui->active_channel_id) ||
               refresh_message_composer_ui();
    }
    auto* state = g_app.attachments; if (!current(state)) return false;
    if (action >= popup_action_attachment_file_first && action < popup_action_attachment_file_first + state->menu_count)
        return show_file(state, state->menu_ids[action - popup_action_attachment_file_first]);
    if (action == popup_action_attachment_back) return application_manage_attachments();
    if (action == popup_action_attachment_rename) {
        const TextFormOwnerKey key{state->profile_id, g_app.account_ui->active_channel_id, state->detail_id};
        if (!description_owner_valid(key)) { close_menu(); return refresh_message_composer_ui(); }
        const Utf8View current_name = message_attachment_drafts_filename(&state->drafts, key.item);
        ApplicationTextFormRequest request{utf8_literal("Rename file"), current_name, utf8_literal("Filename"),
            utf8_literal("Save"), current_name, key, description_owner_valid, save_filename, 255};
        request.maximum_bytes = kAttachmentUploadMaximumFilenameBytes;
        request.single_line = true;
        close_menu();
        return application_text_form_open(request);
    }
    if (action == popup_action_attachment_description) {
        const TextFormOwnerKey key{state->profile_id, g_app.account_ui->active_channel_id, state->detail_id};
        if (!description_owner_valid(key)) { close_menu(); return refresh_message_composer_ui(); }
#if defined(MAICORD_TOUCH_SHELL)
        ApplicationTextFormRequest request{utf8_literal("Description (alt text)"),
#else
        const ApplicationTextFormRequest request{utf8_literal("Description (alt text)"),
#endif
            message_attachment_drafts_filename(&state->drafts, key.item), utf8_literal("Add a description (up to 1024 characters)"),
            utf8_literal("Save description"), message_attachment_drafts_description(&state->drafts, key.item),
            key, description_owner_valid, save_description, 1024};
#if defined(MAICORD_TOUCH_SHELL)
        // The touch layout's editor is Discord Android's: a sheet titled Image Description over the file's name, the
        // field "Description (Alt Text)" with its hint and the characters left, and Save.
        if (application_touch_layout()) {
            request.sheet = true;
            request.title = utf8_literal("Image Description");
            request.label = utf8_literal("Description (Alt Text)");
            request.placeholder = utf8_literal("Add a description");
            request.accept = utf8_literal("Save");
        }
#endif
        close_menu();
        return application_text_form_open(request);
    }
    if (action == popup_action_attachment_spoiler || action == popup_action_attachment_remove) {
        const u64 id = state->detail_id;
        const auto* record = editable(state, id);
        if (!record) {
            close_menu(); return refresh_message_composer_ui();
        }
        if (action == popup_action_attachment_spoiler) {
            if (!message_attachment_drafts_set_spoiler(&state->drafts, id, !record->spoiler)) return false;
#if defined(MAICORD_TOUCH_SHELL)
            if (popup_scene_sheet(g_app.popup_scene, g_app.popup_scene.kind)) {
                for (u32 i = 0; i < g_app.popup_scene.item_count; ++i)
                    if (g_app.popup_scene.items[i].action == popup_action_attachment_spoiler)
                        popup_scene_set_item_switch(&g_app.popup_scene, i, record->spoiler);
                return refresh_message_composer_ui();
            }
#endif
            return show_file(state, id) && refresh_message_composer_ui();
        }
        if (!remove_draft(state, id)) return false;
    } else if (action == popup_action_attachment_retry) {
        // The tiles' rule: a changed source or a file Discord refused as too large does not upload again.
        for (u32 i = 0; i < state->menu_count; ++i) {
            auto* record = message_attachment_drafts_get(&state->drafts, state->menu_ids[i]);
            if (record && record->channel_id == g_app.account_ui->active_channel_id && retryable(*record))
                requeue(*record);
        }
    } else if (action == popup_action_attachment_cancel_selection) {
        if (preparing(state, g_app.account_ui->active_channel_id)) {
            state->picker_cancel_requested = true; native_file_picker_cancel(&state->picker);
        }
    } else if (action != popup_action_attachment_dismiss) return false;
    close_menu();
    state->notice_bytes = 0;
    return refresh_message_composer_ui() && pump_message_history();
}
bool application_attachment_url_pending(u64 now_ms) noexcept {
    return application_upload_lane_available() && next_url(g_app.attachments, now_ms) != 0;
}
bool application_attachment_submit_url(u64 request_id, u64 now_ms, bool* submitted) noexcept {
    *submitted = false; auto* state = g_app.attachments;
    const u64 id = next_url(state, now_ms); if (!id || !application_upload_lane_available()) return true;
    auto* record = message_attachment_drafts_get(&state->drafts, id);
    // Over the allowance the client knows, the file still goes: Discord's answer decides.
    if (!application_upload_lane_acquire(ApplicationUploadOwner::composer, &state->upload.lease)) return true;
    const auto result = account_module_attachment_upload(g_app.account.instance, record->channel_id, static_cast<u32>(id),
        message_attachment_drafts_filename(&state->drafts, id), record->source.bytes, request_id);
    if (result.error == RestClientSubmitError::busy) { application_upload_lane_release(&state->upload.lease); record->retry_at_ms = now_ms + 100; return true; }
    if (!result.ok()) { application_upload_lane_release(&state->upload.lease); message_attachment_drafts_fail(&state->drafts, id, MessageAttachmentDraftFailure::request); return refresh_message_composer_ui(); }
    state->upload.url_id = id; state->url_request_id = request_id; *submitted = true; return true;
}
void application_attachment_fail_url() noexcept {
    if (auto* state = g_app.attachments) {
        message_attachment_drafts_fail(&state->drafts, state->upload.url_id, MessageAttachmentDraftFailure::request); state->upload.url_id = state->url_request_id = 0;
        application_upload_lane_release(&state->upload.lease);
    }
}
bool application_attachment_accept_url(const RestClientResponse& response, Utf8View body) noexcept {
    auto* state = g_app.attachments;
    if (!current(state) || !state->upload.url_id || response.request_id != state->url_request_id) return true;
    const u64 id = state->upload.url_id; state->upload.url_id = state->url_request_id = 0;
    auto* record = message_attachment_drafts_get(&state->drafts, id);
    if (!record) { application_upload_lane_release(&state->upload.lease); return true; }
    if (response.transport_ok() && response.status_code == 429 && response.retry_at_ms) {
        record->retry_at_ms = response.retry_at_ms; application_upload_lane_release(&state->upload.lease); return true;
    }
    const auto decoded = response.succeeded() ?
        attachment_upload_parse_response(body, static_cast<u32>(id), {state->upload.url, sizeof(state->upload.url)},
            {state->upload.filename, sizeof(state->upload.filename)}) : AttachmentUploadResponse{};
    if (!decoded.ok) {
        SecureZeroMemory(state->upload.url, sizeof(state->upload.url));
        SecureZeroMemory(state->upload.filename, sizeof(state->upload.filename));
        const bool too_large = response.transport_ok() && api_rejection_too_large(response.status_code, response.rejection);
        message_attachment_drafts_fail(&state->drafts, id, too_large ? MessageAttachmentDraftFailure::size_limit : MessageAttachmentDraftFailure::request,
                                       response.status_code);
        if (too_large) refused_notice(state, id, *record);
        application_upload_lane_release(&state->upload.lease);
        return refresh_message_composer_ui();
    }
    application_upload_start(&state->upload, &state->drafts, id, decoded);
    return refresh_message_composer_ui();
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// The drafts of `channel`: how many, how many have uploaded, whether one failed.
struct ChannelUploads {
    u32 count, ready;
    bool failed;
};
ChannelUploads channel_uploads(const ApplicationAttachments& state, u64 channel) noexcept {
    u64 ids[kAttachmentUploadMaximumCount];
    ChannelUploads uploads{message_attachment_drafts_channel(&state.drafts, channel, {ids, kAttachmentUploadMaximumCount}),
                           0, false};
    for (u32 i = 0; i < uploads.count; ++i) {
        const auto* record = message_attachment_drafts_get(&state.drafts, ids[i]);
        uploads.ready += record->phase == MessageAttachmentDraftPhase::ready;
        uploads.failed |= record->phase == MessageAttachmentDraftPhase::failed;
    }
    return uploads;
}
}
bool application_attachment_send_waits(u64 channel_id) noexcept {
    auto* state = g_app.attachments;
    if (!current(state) || !application_touch_layout()) return false;
    const ChannelUploads uploads = channel_uploads(*state, channel_id);
    if (uploads.failed || (uploads.ready == uploads.count && !coming(state, channel_id))) return false;
    state->send_channel = channel_id;
    return true;
}
#endif
#if defined(__ANDROID__)
bool application_attachment_picker_busy() noexcept {
    return g_app.attachments && g_app.attachments->picker.runtime;
}
#endif
bool application_pump_attachments() noexcept {
    auto* state = g_app.attachments; if (!state) return true;
    if (!current(state)) {
        application_cancel_attachments(); const bool close = state->close_window;
        if (reap(state) && close && g_app.window) window_request_close(g_app.window);
        return true;
    }
    bool changed = false, show_notice = false;
    const auto picked = native_file_picker_status(&state->picker);
    if (picked.phase == NativeFilePickerPhase::complete && !state->picker_consumed) {
        state->picker_consumed = true;
        if (picked.ok() && !state->picker_cancel_requested) {
            MessageAttachmentFile files[kAttachmentUploadMaximumCount]{}; u64 ids[kAttachmentUploadMaximumCount]{};
            bool valid = picked.count <= kAttachmentUploadMaximumCount;
            for (u32 i = 0; valid && i < picked.count; ++i) {
                files[i].path = native_file_picker_path(&state->picker, i);
                files[i].filename = native_file_picker_filename(&state->picker, i);
                files[i].content = native_file_picker_source(&state->picker, i);
                valid = native_file_picker_snapshot(&state->picker, i, &files[i].snapshot);
            }
            // A file over the allowance of the account and the channel is refused when it is attached, as Discord's
            // client refuses it; the notice names the largest.
            const u64 limit = application_attachment_limit(state->picker_channel);
            const u32 over = valid ? message_attachment_files_over({files, picked.count}, limit) : picked.count;
            if (over < picked.count) {
                char name[kAttachmentUploadMaximumFilenameBytes];
                size_notice(state, {name, message_attachment_file_name(files[over], {name, sizeof(name)})},
                            files[over].snapshot.bytes, limit); show_notice = true;
            } else {
                const auto added = valid ? message_attachment_drafts_add(&state->drafts, state->picker_channel,
                    {files, picked.count}, {ids, kAttachmentUploadMaximumCount}) : MessageAttachmentDraftError::invalid_input;
                if (added != MessageAttachmentDraftError::none) {
                    notice(state, added == MessageAttachmentDraftError::empty_file ? utf8_literal("Files cannot be empty.") :
                        utf8_literal("Couldn't attach these files.")); show_notice = true;
                }
#if defined(__ANDROID__)
                else application_media_sheet_prepared({ids, picked.count});
#endif
            }
            changed = true;
        } else if (!state->picker_cancel_requested && picked.error != NativeFilePickerError::cancelled) {
            if (picked.native_error == ERROR_FILE_TOO_LARGE) {
                char name[kAttachmentUploadMaximumFilenameBytes];
                const MessageAttachmentFile refused{native_file_picker_oversize_name(&state->picker), {}, {}, {}};
                const u32 name_bytes = message_attachment_file_name(refused, {name, sizeof(name)});
                size_notice(state, {name, name_bytes}, picked.oversize_bytes, application_attachment_limit(state->picker_channel));
            }
            else notice(state, picked.error == NativeFilePickerError::capacity ?
                utf8_literal("At most 10 files per message.") :
                utf8_literal("Could not read the selected files.")); show_notice = true;
        }
    }
    if (state->picker_consumed && state->picker.runtime && native_file_picker_release(&state->picker, 0)) changed = true;
#if defined(__ANDROID__)
    if (!state->picker.runtime) {
        application_media_sheet_prepared({});
        application_media_sheet_feed();
    }
#endif
    if (const u64 id = state->upload.active_id; application_upload_follow(&state->upload, &state->drafts, true)) {
        changed = true;
        const auto* record = message_attachment_drafts_get(&state->drafts, id);
        if (record && record->phase == MessageAttachmentDraftPhase::failed &&
            record->failure == MessageAttachmentDraftFailure::source_changed)
            notice(state, utf8_literal("A selected file changed. Remove it and select it again."));
    }
    if (application_attachment_probe_synchronize()) changed = true;
    if (state->preview_revision != application_composer_preview_revision()) {
        state->preview_revision = application_composer_preview_revision(); changed = true;
    }
#if defined(__ANDROID__)
    // The preparing tile's share of the picker's conversion, in whole percent.
    const u32 converting = native_file_picker_android_progress(&state->picker);
    const u32 percent = converting == ~0u || state->picker_consumed ? 0 : converting / 10;
    if (percent != state->preparing_progress) {
        state->preparing_progress = percent; changed = true;
    }
#endif
    if (changed && !refresh_message_composer_ui()) return false;
#if defined(MAICORD_TOUCH_SHELL)
    // A touch send that waited for the files: made once they are all here and uploaded, dropped when one fails or the
    // conversation is no longer the one on screen.
    if (const u64 channel = state->send_channel) {
        const ChannelUploads uploads = channel_uploads(*state, channel);
        const bool more = coming(state, channel);
        if (uploads.failed || (!uploads.count && !more) || channel != g_app.account_ui->active_channel_id ||
            channel != g_app.message_composer.channel_id) {
            state->send_channel = 0;
            if (!refresh_message_composer_ui()) return false;
        } else if (uploads.ready == uploads.count && !more) {
            state->send_channel = 0;
            if (!queue_message_send()) return false;
        }
    }
#endif
    if (show_notice && !application_manage_attachments()) return false;
    return !application_attachment_url_pending(clock_monotonic_milliseconds()) || pump_message_history();
}
HANDLE application_attachment_notification() noexcept {
    return g_app.attachments && !g_app.attachments->picker_consumed ? g_app.attachments->picker.notification : nullptr;
}
u32 application_attachment_wait_timeout(u64 now_ms) noexcept {
    const auto* state = g_app.attachments; if (!state) return INFINITE;
    u32 timeout = state->upload.active_id ? 100 : INFINITE;
    if (state->closing || (state->picker_consumed && state->picker.runtime)) timeout = 10;
#if defined(__ANDROID__)
    if (!state->picker_consumed && native_file_picker_android_progress(&state->picker) != ~0u)
        timeout = minimum(timeout, 250u);
#endif
    if (current(state) && application_upload_lane_available() && !state->upload.url_id && !state->upload.active_id &&
        g_app.message_history_request_owner == MessageHistoryRequestOwner::none) {
        for (const auto& record : state->drafts.records) {
            if (record.occupied && record.phase == MessageAttachmentDraftPhase::waiting_url)
                timeout = minimum(timeout, record.retry_at_ms > now_ms ? static_cast<u32>(minimum<u64>(record.retry_at_ms - now_ms, INFINITE - 1)) : 0u);
        }
    }
    return timeout;
}
bool application_clear_channel_attachments() noexcept {
    auto* state = g_app.attachments;
    if (!current(state)) return false;
    u64 ids[kAttachmentUploadMaximumCount];
    const u32 count = message_attachment_drafts_channel(&state->drafts, g_app.account_ui->active_channel_id,
        {ids, kAttachmentUploadMaximumCount});
    bool removed = false;
    // The list has no queued draft: a queued draft belongs to a send.
    for (u32 i = 0; i < count; ++i) removed = remove_draft(state, ids[i]) || removed;
    if (removed) state->notice_bytes = 0;
    return removed;
}
void application_cancel_attachments() noexcept {
    application_text_form_cancel_owner(description_owner_valid);
    close_menu();
    if (auto* state = g_app.attachments) {
        state->closing = true; state->upload.url_id = state->url_request_id = 0;
        native_file_picker_cancel(&state->picker);
        if (state->upload.active_id) application_upload_lane_cancel(state->upload.lease);
        else application_upload_lane_release(&state->upload.lease);
    }
    window_set_drop_target(g_app.window, false);
}
bool application_release_attachments() noexcept {
    application_cancel_attachments(); return !g_app.attachments || reap(g_app.attachments);
}
bool application_attachments_defer_close() noexcept {
    if (!g_app.attachments) return false;
    g_app.attachments->close_window = true;
    return !application_release_attachments();
}
bool application_attachment_prepare_send(u64 channel_id, Slice<UploadedAttachment> references, Slice<u64> ids, u32* count, Slice<u64> sizes) noexcept {
    *count = 0;
    auto* state = g_app.attachments; if (!current(state)) return true;
    if (preparing(state, channel_id)) return false;
    const u32 found = message_attachment_drafts_channel(&state->drafts, channel_id, ids);
    for (u32 i = 0; i < found; ++i) {
        if (!message_attachment_drafts_reference(&state->drafts, ids[i], i, &references[i])) return false;
        if (sizes.count) sizes[i] = message_attachment_drafts_get(&state->drafts, ids[i])->source.bytes;
    }
    *count = found; return true;
}
void application_attachment_did_queue(ConstSlice<u64> ids, u64 nonce) noexcept {
    if (g_app.attachments && ids.count && !message_attachment_drafts_mark_queued(&g_app.attachments->drafts, ids, nonce))
        log_write(LogLevel::error, "attachment", "queue_ownership_mismatch");
    for (u32 i = 0; g_app.attachments && i < ids.count; ++i) application_composer_preview_retire(ids[i]);
    if (ids.count) close_menu();
}
bool application_attachment_send_refused(u64 nonce) noexcept {
    auto* state = g_app.attachments;
    if (!current(state)) return true;
    u64 id = 0; const MessageAttachmentDraft* largest = nullptr;
    for (u32 slot = 0; slot < kMessageAttachmentDraftCapacity; ++slot) {
        const auto& record = state->drafts.records[slot];
        if (record.occupied && record.phase == MessageAttachmentDraftPhase::queued && record.nonce == nonce &&
            (!largest || record.source.bytes > largest->source.bytes)) {
            largest = &record; id = (static_cast<u64>(record.generation) << 32) | (slot + 1);
        }
    }
    if (!largest) return true;
    refused_notice(state, id, *largest);
    return largest->channel_id != g_app.account_ui->active_channel_id || application_manage_attachments();
}
bool application_attachment_channel_pending(u64 channel_id) noexcept {
    const auto* state = g_app.attachments;
    return current(state) && channel_id &&
           (preparing(state, channel_id) ||
            message_attachment_drafts_channel(&state->drafts, channel_id, {}) != 0);
}
bool application_attachment_add_voice(u64 channel_id, UploadSource content, Utf8View waveform, u32 duration_ms,
                                      u64* id) noexcept {
    auto* state = ensure();
    if (!state) return false;
    const ConstSlice<wchar_t> filename{kVoiceMessageFilenameWide, sizeof(kVoiceMessageFilenameWide) / sizeof(wchar_t) - 1};
    return message_attachment_drafts_add_voice(&state->drafts, channel_id, filename, content, waveform, duration_ms,
                                               id) == MessageAttachmentDraftError::none;
}
bool application_attachment_voice_progress(u64 id, MessageAttachmentDraftPhase* phase, u64* uploaded_bytes,
                                           u64* total_bytes) noexcept {
    const auto* state = g_app.attachments;
    const auto* record = current(state) ? message_attachment_drafts_get(&state->drafts, id) : nullptr;
    if (!record || !record->voice) return false;
    *phase = record->phase;
    *uploaded_bytes = record->uploaded_bytes;
    *total_bytes = record->source.bytes;
    return true;
}
bool application_attachment_voice_reference(u64 id, UploadedAttachment* reference, u64* bytes) noexcept {
    const auto* state = g_app.attachments;
    const auto* record = current(state) ? message_attachment_drafts_get(&state->drafts, id) : nullptr;
    if (!record || !record->voice || !message_attachment_drafts_reference(&state->drafts, id, 0, reference))
        return false;
    *bytes = record->source.bytes;
    return true;
}
bool application_attachment_voice_retry(u64 id) noexcept {
    auto* state = g_app.attachments;
    auto* record = current(state) ? message_attachment_drafts_get(&state->drafts, id) : nullptr;
    if (!record || !record->voice || !retryable(*record)) return false;
    requeue(*record);
    ++state->drafts.revision;
    return true;
}
void application_attachment_voice_remove(u64 id) noexcept {
    auto* state = g_app.attachments;
    const auto* record = state ? message_attachment_drafts_get(&state->drafts, id) : nullptr;
    if (!record || !record->voice || record->phase == MessageAttachmentDraftPhase::queued) return;
    if (id == state->upload.active_id) application_upload_lane_cancel(state->upload.lease);
    message_attachment_drafts_remove(&state->drafts, id);
}
void application_attachment_complete(u64 nonce) noexcept {
    if (g_app.attachments) message_attachment_drafts_remove_nonce(&g_app.attachments->drafts, nonce);
}
namespace {
ApplicationAttachments* strip_state() noexcept {
    auto* state = g_app.attachments;
    return current(state) && !g_app.message_edit.editor_active ? state : nullptr;
}
u64 tile_id(u32 index) noexcept {
    const auto tiles = message_composer_scene_attachment_tiles(g_app.message_composer_scene);
    return index < tiles.count ? tiles[index].id : 0;
}
UiRect tile_button(u32 index, UiComposerAttachmentPart part) noexcept {
    const auto view = message_composer_scene_attachment_view(g_app.message_composer_scene, false);
    if (index >= view.tiles.count) return {};
    const auto geometry = ui_composer_attachment_tile_geometry(view.strip, view.tiles[index], index, view.scroll);
    for (u32 i = 0; i < geometry.button_count; ++i)
        if (geometry.parts[i] == part) return geometry.buttons[i];
    return geometry.card;
}
bool cancel_preparing(ApplicationAttachments* state) noexcept {
    if (preparing(state, g_app.account_ui->active_channel_id)) {
        state->picker_cancel_requested = true; native_file_picker_cancel(&state->picker);
    }
    return refresh_message_composer_ui();
}
bool focus_strip(u32 index) noexcept {
    if (!focus_message_composer_control(MessageComposerControl::attachments)) return false;
    message_composer_scene_attachment_select(&g_app.message_composer_scene, index);
    return refresh_message_composer_ui();
}
}
bool application_attachment_remove(u64 id) noexcept {
    auto* state = strip_state();
    if (!state || !editable(state, id)) return false;
    if (state->detail_id == id) close_menu();
    if (!remove_draft(state, id)) return false;
    state->notice_bytes = 0;
    application_sync_attachment_drop_target();
    return refresh_message_composer_ui() && pump_message_history();
}
bool application_attachment_toggle_spoiler(u64 id) noexcept {
    auto* state = strip_state();
    const auto* record = state ? editable(state, id) : nullptr;
    if (!record) return false;
    return message_attachment_drafts_set_spoiler(&state->drafts, id, !record->spoiler) && refresh_message_composer_ui();
}
bool application_attachment_retry(u64 id) noexcept {
    auto* state = strip_state();
    auto* record = state ? editable(state, id) : nullptr;
    if (!record || !retryable(*record)) return false;
    requeue(*record); ++state->drafts.revision;
    return refresh_message_composer_ui() && pump_message_history();
}
bool application_attachment_modify(u64 id, UiRect anchor) noexcept {
    auto* state = strip_state();
    const auto* record = state ? editable(state, id) : nullptr;
    if (!record) return false;
    ProtocolWriter writer{{reinterpret_cast<u8*>(state->menu_labels[0]), sizeof(state->menu_labels[0])}, 0};
    append_name(&writer, message_attachment_drafts_filename(&state->drafts, id), 240);
    PopupItem items[kAttachmentModifyMenuItems];
    const u32 count = attachment_modify_menu({state->menu_labels[0], writer.used}, record->description_bytes != 0,
        {items, kAttachmentModifyMenuItems});
    if (!count) return false;
    if (!ui_rect_has_area(anchor)) {
        const auto* node = message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::attachments);
        anchor = node ? node->rectangle : ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::title_bar);
    }
    state->detail_id = id;
    return open_popup(PopupKind::popover, {items, count}, anchor, 280.0f);
}
bool application_attachment_strip_activate(UiComposerAttachmentHit hit) noexcept {
    auto* state = strip_state();
    const u64 id = tile_id(hit.index);
    if (!state || !id) return true;
    if (id == kPreparingTileId) return cancel_preparing(state);
#if defined(__ANDROID__)
    if (queued_tile(id)) return application_media_sheet_unqueue(static_cast<u32>(kPreparingTileId - 1 - id));
#endif
    switch (hit.part) {
    case UiComposerAttachmentPart::retry: return application_attachment_retry(id) || refresh_message_composer_ui();
    case UiComposerAttachmentPart::spoiler: return application_attachment_toggle_spoiler(id) || refresh_message_composer_ui();
    case UiComposerAttachmentPart::edit: return application_attachment_modify(id, tile_button(hit.index, hit.part)) || refresh_message_composer_ui();
    case UiComposerAttachmentPart::remove: return application_attachment_remove(id) || refresh_message_composer_ui();
#if defined(MAICORD_TOUCH_SHELL)
    // A touch tile opens its sheet (Discord Android's).
    case UiComposerAttachmentPart::tile:
        return application_touch_layout() ? show_file(state, id) || refresh_message_composer_ui() : focus_strip(hit.index);
#else
    case UiComposerAttachmentPart::tile: return focus_strip(hit.index);
#endif
    default: return true;
    }
}
bool application_attachment_strip_key(u32 key) noexcept {
    auto* state = strip_state();
    auto& scene = g_app.message_composer_scene;
    const auto tiles = message_composer_scene_attachment_tiles(scene);
    if (!state || !tiles.count) return false;
    const bool control = window_key_down(key::ctrl) && !window_key_down(key::alt);
    u32 index = message_composer_scene_attachment_selected(scene);
    const bool selected = index < tiles.count;
    if (!selected) index = 0;
    const u64 id = tiles[index].id;
    const auto select = [&](u32 next) noexcept {
        message_composer_scene_attachment_select(&scene, next);
        return refresh_message_composer_ui();
    };
    switch (key) {
    case key::left: return select(selected && index ? index - 1 : 0);
    case key::right: return select(selected ? minimum(index + 1, tiles.count - 1) : 0);
    case key::home: return select(0);
    case key::end: return select(tiles.count - 1);
    case key::up:
    case key::escape:
        message_composer_scene_attachment_select(&scene, kUiComposerAttachmentNoTile);
        return focus_message_composer_control(MessageComposerControl::edit) && refresh_message_composer_ui();
    case key::backspace:
        if (control) {
            if (application_clear_channel_attachments()) {
                application_sync_attachment_drop_target();
                return focus_message_composer_control(MessageComposerControl::edit) &&
                       refresh_message_composer_ui() && pump_message_history();
            }
            return true;
        }
        [[fallthrough]];
    case key::del:
    case 'D': {
        if (id == kPreparingTileId) return cancel_preparing(state);
        if (!application_attachment_remove(id)) return true;
        const auto remaining = message_composer_scene_attachment_tiles(scene);
        if (!remaining.count)
            return focus_message_composer_control(MessageComposerControl::edit) && refresh_message_composer_ui();
        return select(minimum(index, remaining.count - 1));
    }
    case key::enter:
    case key::space:
    case key::f2:
    case 'E':
        if (id == kPreparingTileId) return cancel_preparing(state);
        return application_attachment_modify(id, tile_button(index, UiComposerAttachmentPart::edit)) || true;
    case 'S': return id == kPreparingTileId || application_attachment_toggle_spoiler(id) || true;
    case 'R': return id == kPreparingTileId || application_attachment_retry(id) || true;
    default: return false;
    }
}
bool application_attachment_strip_character(u32 value) noexcept {
    if (!strip_state() || !message_composer_scene_attachment_tiles(g_app.message_composer_scene).count) return false;
    switch (value | 0x20u) {
    case ' ': case 'd': case 'e': case 's': case 'r': return true;
    default: return value == '\b' || value == '\r' || value == 0x1b;
    }
}
}
