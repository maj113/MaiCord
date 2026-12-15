#pragma once
#include "maicord/app/media/account_upload.hpp"
#include "maicord/app/chat/composer/message_attachment_drafts.hpp"
namespace maicord::app_detail {
enum class ApplicationUploadOwner : u8 { none, composer, forum };
struct ApplicationUploadLease {
    u64 id, scope, profile, self;
    const void* instance;
    ApplicationUploadOwner owner;
};
bool application_upload_lane_available() noexcept;
bool application_upload_lane_acquire(ApplicationUploadOwner, ApplicationUploadLease*) noexcept;
AccountUploadResult application_upload_lane_operation(const ApplicationUploadLease&, AccountUploadOperation,
    const AccountUploadRequest* = nullptr) noexcept;
bool application_upload_lane_release(ApplicationUploadLease*) noexcept;
void application_upload_lane_cancel(const ApplicationUploadLease&) noexcept;
// A draft store's upload on the lane: the request for one draft's URL (url_id), then its transfer (active_id).
struct ApplicationUpload {
    ApplicationUploadLease lease;
    u64 url_id, active_id;
    u32 filename_bytes;
    bool finishing;
    char url[kHttpsUploadMaximumUrlBytes];
    char filename[kAttachmentUploadMaximumUploadedFilenameBytes];
};
// Starts the transfer of draft `id` to the URL that `decoded` put in upload->url, and clears the URL. When the
// transfer cannot start, the draft fails.
void application_upload_start(ApplicationUpload*, MessageAttachmentDraftStore*, u64 id,
                              const AttachmentUploadResponse& decoded) noexcept;
// Follows the transfer: its progress, its end and the release of the lane. A transfer that ends while `keep` is false
// fails its draft. True when the draft or the upload changed.
bool application_upload_follow(ApplicationUpload*, MessageAttachmentDraftStore*, bool keep) noexcept;
}
