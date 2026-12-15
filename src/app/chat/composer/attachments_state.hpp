#pragma once
#include "maicord/app/chat/composer/message_attachment_drafts.hpp"
#include "../../media/upload_lane.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
namespace maicord::app_detail {
struct ApplicationAttachments {
    MessageAttachmentDraftStore drafts;
    NativeFilePicker picker;
    u64 profile_id;
    u64 picker_channel;
    u64 url_request_id;
    ApplicationUpload upload;
    u64 detail_id;
    u64 menu_ids[kAttachmentUploadMaximumCount];
    u32 menu_count;
    u32 notice_bytes;
    bool picker_consumed;
    bool picker_cancel_requested;
    bool closing;
    bool close_window;
    char label[kMessageComposerReplyLabelBytes];
    char notice[256];
    char menu_labels[kAttachmentUploadMaximumCount][256];
    // Upload-strip projection: drafts plus an optional preparing tile.
    UiComposerAttachmentTile tiles[kAttachmentUploadMaximumCount + 1];
    u32 tile_count;
    u32 preview_revision;
#if defined(MAICORD_TOUCH_SHELL)
    // The conversation whose touch send waits for its uploads (application_attachment_send_waits); 0 for none.
    u64 send_channel;
#endif
#if defined(__ANDROID__)
    // The picker's conversion progress the preparing tile shows, in thousandths (native_file_picker_android_progress).
    u32 preparing_progress;
#endif
};
}
