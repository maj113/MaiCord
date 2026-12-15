#include "maicord/app/chat/messages/edit_runtime.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/chat/message_composer.hpp"

namespace maicord {
bool message_edit_runtime_initialize(MessageEditRuntime* runtime) noexcept {
    reset_value<MessageEditRuntime>(runtime);
    if (!stable_storage_initialize(
            &runtime->content_storage, kMessageComposerMaximumBytes, 0,
            sizeof(char)) ||
        !stable_storage_initialize(
            &runtime->saved_draft_storage, kMessageComposerMaximumBytes, 0,
            sizeof(char))) {
        message_edit_runtime_release(runtime);
        return false;
    }
    runtime->content = stable_storage_data<char>(runtime->content_storage);
    runtime->saved_draft =
        stable_storage_data<char>(runtime->saved_draft_storage);
    return true;
}

bool message_edit_runtime_reserve(MessageEditRuntime* runtime,
                                  u32 content_bytes,
                                  u32 saved_draft_bytes) noexcept {
    if (!runtime->content || !runtime->saved_draft ||
        content_bytes > kMessageComposerMaximumBytes ||
        saved_draft_bytes > kMessageComposerMaximumBytes)
        return false;
    return (content_bytes == 0 ||
            stable_storage_grow(&runtime->content_storage, content_bytes)) &&
           (saved_draft_bytes == 0 ||
            stable_storage_grow(&runtime->saved_draft_storage,
                                saved_draft_bytes));
}

void message_edit_runtime_reset(MessageEditRuntime* runtime) noexcept {
    if (!runtime || !runtime->content || !runtime->saved_draft) return;
    secure_clear_bytes(runtime->content, runtime->content_bytes);
    secure_clear_bytes(runtime->saved_draft, runtime->saved_draft_bytes);
    constexpr u32 kKept = __builtin_offsetof(MessageEditRuntime, channel_id);
    static_assert(kKept == __builtin_offsetof(MessageEditRuntime, saved_draft) + sizeof(char*),
                  "the storages and their pointers lead the struct and survive a reset");
    clear_bytes(reinterpret_cast<u8*>(runtime) + kKept, static_cast<u32>(sizeof(MessageEditRuntime)) - kKept);
}

void message_edit_runtime_release(MessageEditRuntime* runtime) noexcept {
    if (runtime->content && runtime->saved_draft) message_edit_runtime_reset(runtime);
    stable_storage_release(&runtime->saved_draft_storage);
    stable_storage_release(&runtime->content_storage);
    reset_value<MessageEditRuntime>(runtime);
}

}
