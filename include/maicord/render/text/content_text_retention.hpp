#pragma once

#include "maicord/core/base.hpp"

namespace maicord {
struct Theme;

struct ContentTextRetentionKey {
    u64 shell_signature;
    u64 message_signature;
    u64 popup_signature;
    u64 theme_signature;
    u64 selection_signature;
    u32 dpi;
    u32 atlas_evicted_entries;
    u32 atlas_full_resets;
    bool include_messages;
};

struct ContentTextRetentionOwner {
    ContentTextRetentionKey key;
    // Advances on every invalidate/reset: a retained shell prefix recorded at
    // one generation is stale once anything else invalidated the stream.
    u32 generation;
    bool valid;
};

// The shell and overlay signatures may differ when keeping the message prefix.
// Glyph atlas mutations invalidate every retained quad, including that prefix.
inline bool content_text_retention_messages_current(const ContentTextRetentionOwner& owner,
                                                    const ContentTextRetentionKey& key) noexcept {
    const auto& left=owner.key;
    return owner.valid && left.message_signature==key.message_signature &&
        left.theme_signature==key.theme_signature && left.selection_signature==key.selection_signature &&
        left.dpi==key.dpi && left.atlas_evicted_entries==key.atlas_evicted_entries &&
        left.atlas_full_resets==key.atlas_full_resets && left.include_messages==key.include_messages;
}
// Only the overlay signature may differ when reusing the shell/message prefix.
inline bool content_text_retention_base_current(const ContentTextRetentionOwner& owner,
                                                const ContentTextRetentionKey& key) noexcept {
    return content_text_retention_messages_current(owner, key) && owner.key.shell_signature==key.shell_signature;
}

u64 content_text_theme_signature(const Theme& theme) noexcept;
void content_text_retention_invalidate(ContentTextRetentionOwner* owner) noexcept;
void content_text_retention_reset(ContentTextRetentionOwner* owner) noexcept;

static_assert(sizeof(ContentTextRetentionKey) == 56);
static_assert(sizeof(ContentTextRetentionOwner) == 64);

} // namespace maicord
