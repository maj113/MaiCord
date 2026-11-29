#pragma once

#include "maicord/ui/chat/messages/text_presentation.hpp"

namespace maicord {

// Pass bound for one convergence. A visible-range change needs measure, list
// update, rematerialize and measurement-seed passes; rich/reply rows add more.
// Exceeding it reports non_convergent.
inline constexpr u32 kMaximumMessageTextConvergencePasses = 8;

enum MessageTextCoordinatorPassFlag : u8 {
    message_text_coordinator_scene_changed = 1u << 0,
    message_text_coordinator_command_changed = 1u << 1,
    message_text_coordinator_layout_changed = 1u << 2,
    message_text_coordinator_scene_dirty = 1u << 3,
    message_text_coordinator_projection_fixed = 1u << 4,
};

struct MessageTextCoordinatorPass {
    u64 scroll_units;
    u64 total_units;
    u32 first;
    u32 count;
    u32 command_count;
    u32 measurement_count;
    u8 flags;
};

struct MessageTextCoordinatorTrace {
    MessageTextCoordinatorPass passes[kMaximumMessageTextConvergencePasses];
    u8 count;
};

enum class MessageTextCoordinatorError : u8 {
    none,
    scene,
    projection,
    measurement,
    application,
    overflow,
    non_convergent,
    finalization, // the caller's own step after a converged build (the app's text rebuild) failed
};

struct MessageTextCoordinatorRequest {
    MessageScene* scene;
    MessageTextPresentation* presentation;
    UiTextMeasureCache* measure_cache;
    const ChatStateStore* state;
    const UserStore* users;
    const NavigationView* navigation;
    const Theme* theme;
    u64 now_unix_seconds;
    u16 backend_revision;
    MessageTextCoordinatorTrace* trace;
    // A scroll refresh over otherwise current sources: when the scene only
    // scrolled, move the existing projection instead of rebuilding and
    // measuring it. scroll_moving: the animation continues, so its glyphs may
    // move by whole pixels instead of being rastered at the new position.
    bool scroll_refresh;
    bool scroll_moving;
};

struct MessageTextCoordinatorResult {
    MessageTextCoordinatorError error;
    MessageSceneError scene_error;
    MessageTextPresentationError presentation_error;
    u8 passes;

    constexpr bool ok() const noexcept {
        return error == MessageTextCoordinatorError::none;
    }
};

// Converges the scene and its text projection; on success the caller publishes the converged text.
MessageTextCoordinatorResult message_text_coordinator_converge(
    const MessageTextCoordinatorRequest& request) noexcept;

static_assert(sizeof(MessageTextCoordinatorResult) == 4);
static_assert(sizeof(MessageTextCoordinatorPass) == 40);
static_assert(sizeof(MessageTextCoordinatorTrace) == 328);

} // namespace maicord
