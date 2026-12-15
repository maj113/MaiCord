#pragma once
#include "maicord/protocol/media/attachment_upload.hpp"
#include "maicord/app/chat/composer/message_attachment_drafts.hpp"
#include "maicord/core/win32_types.hpp"
#include "maicord/platform/window/dropped_files.hpp"

namespace maicord {
struct UiRect;

struct MessageComposerAttachmentInput;
struct UiComposerAttachmentHit;

struct RestClientResponse;
}
namespace maicord::app_detail {
bool application_pick_attachments() noexcept;
// Upload a file or Create poll; the file picker directly when polls are unavailable.
bool application_attachment_add_menu() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A long press on the composer's '+' on a touch screen, as in Discord's app: a menu over `anchor` of Camera, Photos,
// Poll (where a poll can be made) and Files.
bool application_attachment_shortcuts(const UiRect& anchor) noexcept;
// A touch Send while files are on their way to the channel's strip (being prepared, waiting on the media sheet, or
// uploading; none failed): remembers the send, which the attachments' pump makes once they are all uploaded (and drops
// when one fails or the conversation changes). False when nothing waits (send now).
bool application_attachment_send_waits(u64 channel_id) noexcept;
#endif
// Consumes the dropped files on every path, including rejection.
bool application_drop_attachments(DroppedFiles* drop) noexcept;
bool application_paste_attachments() noexcept;
// The allowance the client knows for a file in the channel (upload_allowance_bytes): attaching a larger file refuses
// it, and a refusal from Discord names it.
u64 application_attachment_limit(u64 channel_id) noexcept;
#if defined(__ANDROID__)
// Hands the pickers the terms of the next choices for the channel: its allowance and the account's video perk
// (native_file_picker_android_upload_terms).
void application_attachment_upload_terms(u64 channel_id) noexcept;
// The picker prepares files (for any conversation): a paste now would start nothing.
bool application_attachment_picker_busy() noexcept;
#endif
void application_sync_attachment_drop_target() noexcept;
// The store's install dialog takes dropped files too (src/app/packages): while set, the window accepts drops even
// where attachments cannot.
inline bool g_install_drop_wanted;
bool application_manage_attachments() noexcept;
bool application_attachment_action(u32 action) noexcept;
MessageComposerAttachmentInput application_attachment_input() noexcept;
// message_composer_attachment_row(application_attachment_input()) without building the tiles and the label.
u8 application_attachment_row() noexcept;
// Upload strip: pointer activation of a tile part, keyboard while the strip
// has focus (Left/Right/Home/End select; D, Delete or Backspace remove;
// Ctrl+Backspace clears all; E, Enter or Space modify; S spoiler; R retry;
// Up or Escape return to the editor) and shortcut characters it swallows.
bool application_attachment_strip_activate(UiComposerAttachmentHit hit) noexcept;
bool application_attachment_strip_key(u32 key) noexcept;
bool application_attachment_strip_character(u32 value) noexcept;
bool application_attachment_remove(u64 id) noexcept;
bool application_attachment_toggle_spoiler(u64 id) noexcept;
bool application_attachment_retry(u64 id) noexcept;
bool application_attachment_modify(u64 id, UiRect anchor) noexcept;
bool application_pump_attachments() noexcept;
HANDLE application_attachment_notification() noexcept;
u32 application_attachment_wait_timeout(u64 now_ms) noexcept;
void application_cancel_attachments() noexcept;
// Removes the active channel's unsent drafts; true when anything was removed.
bool application_clear_channel_attachments() noexcept;
bool application_release_attachments() noexcept;
bool application_attachments_defer_close() noexcept;
bool application_attachment_url_pending(u64 now_ms) noexcept;
bool application_attachment_submit_url(u64 request_id, u64 now_ms, bool* submitted) noexcept;
bool application_attachment_accept_url(const RestClientResponse& response, Utf8View body) noexcept;
void application_attachment_fail_url() noexcept;
// references, ids and a nonempty sizes have room for the channel's drafts (at most
// kAttachmentUploadMaximumCount).
bool application_attachment_prepare_send(u64 channel_id, Slice<UploadedAttachment> references, Slice<u64> ids, u32* count,
    Slice<u64> sizes = {}) noexcept;
void application_attachment_did_queue(ConstSlice<u64> ids, u64 nonce) noexcept;
// Discord refused the queued send `nonce` as too large after its files were uploaded: the size notice names the
// largest of them, and the attachment menu shows it when the send's channel is active. False when the menu fails.
bool application_attachment_send_refused(u64 nonce) noexcept;
// Files attached to, or being prepared for, the channel's draft.
bool application_attachment_channel_pending(u64 channel_id) noexcept;
// Recorded voice messages share the URL/upload pipeline as unlisted drafts.
bool application_attachment_add_voice(u64 channel_id, UploadSource content, Utf8View waveform, u32 duration_ms,
                                      u64* id) noexcept;
// False once the draft is gone (removed, or completed after its send).
bool application_attachment_voice_progress(u64 id, MessageAttachmentDraftPhase* phase, u64* uploaded_bytes,
                                           u64* total_bytes) noexcept;
bool application_attachment_voice_reference(u64 id, UploadedAttachment* reference, u64* bytes) noexcept;
bool application_attachment_voice_retry(u64 id) noexcept;
void application_attachment_voice_remove(u64 id) noexcept;
void application_attachment_complete(u64 nonce) noexcept;
}
