#include "upload_lane.hpp"
#include "maicord/core/memory.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../shell/state.hpp"
namespace maicord::app_detail {
namespace {
ApplicationUploadLease upload_lane{};
u64 upload_serial{};
bool upload_started{};
bool same(const ApplicationUploadLease& lease) noexcept {
    return lease.id && lease.id == upload_lane.id && lease.instance == upload_lane.instance &&
        lease.owner == upload_lane.owner && lease.scope == upload_lane.scope &&
        lease.profile == upload_lane.profile && lease.self == upload_lane.self;
}
inline bool actor(const ApplicationUploadLease& lease) noexcept {
    return g_app.account_ui && lease.scope == g_app.plugin_account_scope_serial &&
        lease.profile == g_app.account.status.profile_id && lease.self == g_app.account_ui->chat_state.self_user_id;
}
}
bool application_upload_lane_available() noexcept { return !upload_lane.id; }
bool application_upload_lane_acquire(ApplicationUploadOwner owner, ApplicationUploadLease* output) noexcept {
    if (owner == ApplicationUploadOwner::none || upload_lane.id || !g_app.account.instance ||
        !g_app.account_ui || !g_app.account.status.running || g_app.account.stop_failed)
        return false;
    upload_lane = {++upload_serial, g_app.plugin_account_scope_serial, g_app.account.status.profile_id,
        g_app.account_ui->chat_state.self_user_id, g_app.account.instance, owner};
    *output = upload_lane;
    upload_started = false;
    return true;
}
AccountUploadResult application_upload_lane_operation(const ApplicationUploadLease& lease,
    AccountUploadOperation operation, const AccountUploadRequest* request) noexcept {
    if (!same(lease) || g_app.account.instance != lease.instance ||
        (operation == AccountUploadOperation::start && !actor(lease)))
        return {{}, lease.id, HttpsFileUploadError::invalid_input, false};
    const auto result = account_module_upload(g_app.account.instance, operation, lease.id, request);
    if (operation == AccountUploadOperation::start && same(lease)) upload_started = result.owns_transfer;
    return result;
}
void application_upload_lane_cancel(const ApplicationUploadLease& lease) noexcept {
    if (same(lease)) application_upload_lane_operation(lease, AccountUploadOperation::cancel);
}
bool application_upload_lane_release(ApplicationUploadLease* lease) noexcept {
    if (!lease->id) return true;
    if (!same(*lease)) return false;
    if (!upload_started || g_app.account.instance != lease->instance) {
        reset_value(&upload_lane); reset_value(lease); upload_started = false; return true;
    }
    const auto result = application_upload_lane_operation(*lease, AccountUploadOperation::release);
    if (!result.released) return false;
    reset_value(&upload_lane); reset_value(lease); upload_started = false; return true;
}
void application_upload_start(ApplicationUpload* upload, MessageAttachmentDraftStore* drafts, u64 id,
                              const AttachmentUploadResponse& decoded) noexcept {
    auto* record = message_attachment_drafts_get(drafts, id);
    const AccountUploadRequest request{{upload->url, decoded.url_bytes}, message_attachment_drafts_path(drafts, id),
        record->source, record->content, record->voice ? HttpsUploadContentType::audio_ogg : HttpsUploadContentType::octet_stream};
    const auto started = application_upload_lane_operation(upload->lease, AccountUploadOperation::start, &request);
    SecureZeroMemory(upload->url, sizeof(upload->url));
    if (started.submit_error != HttpsFileUploadError::none) {
        message_attachment_drafts_fail(drafts, id, MessageAttachmentDraftFailure::upload);
        SecureZeroMemory(upload->filename, sizeof(upload->filename));
        if (!application_upload_lane_release(&upload->lease)) { upload->active_id = id; upload->finishing = true; }
    } else {
        upload->active_id = id; upload->finishing = false; upload->filename_bytes = decoded.uploaded_filename_bytes;
        record->phase = MessageAttachmentDraftPhase::uploading;
    }
}
bool application_upload_follow(ApplicationUpload* upload, MessageAttachmentDraftStore* drafts, bool keep) noexcept {
    const u64 id = upload->active_id;
    if (!id) return false;
    bool changed = false;
    const auto status = application_upload_lane_operation(upload->lease, AccountUploadOperation::status);
    auto* record = message_attachment_drafts_get(drafts, id);
    if (record && !upload->finishing && record->uploaded_bytes != status.transfer.committed_bytes) {
        record->uploaded_bytes = status.transfer.committed_bytes; changed = true;
    }
    if (!upload->finishing && (status.transfer.phase == HttpsFileUploadPhase::complete || status.submit_error != HttpsFileUploadError::none)) {
        // Without the draft (it was removed) both calls do nothing.
        if (keep && status.submit_error == HttpsFileUploadError::none && status.transfer.ok()) {
            if (!message_attachment_drafts_uploaded(drafts, id, {upload->filename, upload->filename_bytes}))
                message_attachment_drafts_fail(drafts, id, MessageAttachmentDraftFailure::memory);
        } else {
            const bool source_changed = status.transfer.error == HttpsFileUploadError::source_changed ||
                                        status.transfer.error == HttpsFileUploadError::file_size;
            message_attachment_drafts_fail(drafts, id, source_changed ? MessageAttachmentDraftFailure::source_changed
                                                                      : MessageAttachmentDraftFailure::upload,
                                           status.transfer.status_code);
        }
        upload->finishing = true; changed = true;
    }
    if (upload->finishing && application_upload_lane_release(&upload->lease)) {
        upload->active_id = 0; upload->finishing = false; upload->filename_bytes = 0;
        SecureZeroMemory(upload->filename, sizeof(upload->filename)); changed = true;
    }
    return changed;
}
}
