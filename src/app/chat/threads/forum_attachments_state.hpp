#pragma once
#include "forum_attachments.hpp"
#include "../../media/upload_lane.hpp"
#include "maicord/protocol/gateway/message_data.hpp"
namespace maicord::app_detail {
struct AccountUiRuntime;
struct ApplicationForumAttachments {
    ApplicationForumPostTicket ticket;
    MessageAttachmentDraftStore drafts;
    NativeFilePicker picker;
    ApplicationUpload upload;
    const void* instance;
    const AccountUiRuntime* ui;
    u64 scope, profile, self, guild;
    u16 parent_generation;
    u8 parent_type;
    bool closing, picker_consumed, picker_cancelled, locked, error, close_window;
    u32 revision, status_bytes;
    char status[256];
    ApplicationForumAttachmentRow rows[kAttachmentUploadMaximumCount];
    ForumPostMediaSnapshot* receipt;
    GatewayMessageAttachment receipt_views[kAttachmentUploadMaximumCount];
};
}
