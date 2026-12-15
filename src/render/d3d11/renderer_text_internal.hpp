#pragma once

#include "maicord/ui/chat/messages/interaction.hpp"
#include "maicord/render/d3d11/renderer.hpp"

#include "renderer_interaction_state.hpp"

#include <stddef.h>

namespace maicord {
struct MessageTextCommand;
namespace renderer_text_detail {

// While a scroll runs, message rows within this distance of the viewport are
// rastered so its steps can move their glyphs; moving further rasters again.
// Other builds raster only the viewport.
inline constexpr float kMessageTextRasterMarginDips = 256.0f;

struct ContentTextRequest {
    Utf8View input;
    float maximum_width, maximum_height, origin_x, origin_y;
    const UiRect* clip;
    const UiRect* batch_clip;
    const Color* color;
    ConstSlice<TextStyleSpan> styles;
    const Theme* style_theme;
    const Color* inline_role_color;
    ConstSlice<MessageMarkdownSemantic> semantics;
    UiWidgetReference layout_owner;
    u64 message_id;
    u32 message_revision, selection_anchor, selection_caret;
    UiTextAlignment horizontal_alignment, vertical_alignment;
    TextWrapping wrapping;
    TextOverflow overflow;
    UiTextFace face;
    bool force_new_batch, selection_active, cluster_effect, plain_flags, publish_semantics;
    // Message text: the theme role gradients take (null: none) and the inline role-coloured name's material.
    const Theme* role_theme = nullptr;
    u32 inline_role_effect = 0;
    // Timeline message text: only the lines within these rows (DIPs) are rastered (D3D11GlyphTextAppendRequest).
    float visible_top = -3.0e38f, visible_bottom = 3.0e38f;
};

// Boundary ordinals within the overlay text stream. The search message
// boundaries come last: the raster pass does not compare them.
struct TextOverlayBoundaries {
    u32 friends_end, media_picker_start, media_picker_end, menu_start, form_start, forum_end;
    u32 popup_start, popup_end, settings_choice_start, settings_choice_end, theme_editor_start,
        theme_editor_end, profile_start, profile_end;
    u32 audio_start{}, audio_end{};
    u32 poll_start{}, poll_end{};
    // Ends of the timeline-owned interaction text that leads the stream and
    // of the unread banner's labels that follow it.
    u32 timeline_end{}, banner_end{};
    // Profile editor overlays on a settings page (~0u: none this frame).
    u32 settings_preview_start{~0u}, settings_preview_end{~0u}, settings_dialog_start{~0u}, settings_dialog_end{~0u};
    // The toast's text closes the stream (~0u: none this frame).
    u32 toast_start{~0u};
    // The popup menu's text, after the popup layer surfaces' text it covers.
    u32 popup_menu_start{};
    u32 search_rich_start{}, search_rich_end{};
#if defined(MAICORD_TOUCH_SHELL)
    // The end of the in-app notification's text, which leads the toast's (~0u: none this frame).
    u32 in_app_notice_end{~0u};
#endif
};
constexpr u32 kComparedOverlayBoundaryBytes = offsetof(TextOverlayBoundaries, search_rich_start);
#if defined(MAICORD_TOUCH_SHELL)
static_assert(kComparedOverlayBoundaryBytes == 26 * sizeof(u32) &&
              sizeof(TextOverlayBoundaries) == kComparedOverlayBoundaryBytes + 3 * sizeof(u32));
#else
static_assert(kComparedOverlayBoundaryBytes == 26 * sizeof(u32) &&
              sizeof(TextOverlayBoundaries) == kComparedOverlayBoundaryBytes + 2 * sizeof(u32));
#endif

// Where a boundary publishes: the renderer's text batch at that ordinal. The
// form start and forum end are gated on a form or settings page and handled
// beside this table; the menu start, last, has no end-of-stream endpoint.
struct OverlayBatchBoundary {
    u32 boundary, batch;
};
inline constexpr OverlayBatchBoundary kOverlayBatchBoundaries[]{
    {offsetof(TextOverlayBoundaries, timeline_end), offsetof(D3D11Renderer, timeline_text_end_batch)},
    {offsetof(TextOverlayBoundaries, banner_end), offsetof(D3D11Renderer, unread_banner_text_end_batch)},
    {offsetof(TextOverlayBoundaries, friends_end), offsetof(D3D11Renderer, friends_requests_text_end_batch)},
    {offsetof(TextOverlayBoundaries, media_picker_start), offsetof(D3D11Renderer, media_picker_text_first_batch)},
    {offsetof(TextOverlayBoundaries, media_picker_end), offsetof(D3D11Renderer, media_picker_text_end_batch)},
    {offsetof(TextOverlayBoundaries, profile_start), offsetof(D3D11Renderer, profile_text_first_batch)},
    {offsetof(TextOverlayBoundaries, profile_end), offsetof(D3D11Renderer, profile_text_end_batch)},
    {offsetof(TextOverlayBoundaries, theme_editor_start), offsetof(D3D11Renderer, theme_editor_text_first_batch)},
    {offsetof(TextOverlayBoundaries, theme_editor_end), offsetof(D3D11Renderer, theme_editor_text_end_batch)},
    {offsetof(TextOverlayBoundaries, popup_start), offsetof(D3D11Renderer, popup_text_first_batch)},
    {offsetof(TextOverlayBoundaries, popup_end), offsetof(D3D11Renderer, popup_text_end_batch)},
    {offsetof(TextOverlayBoundaries, settings_choice_start),
     offsetof(D3D11Renderer, settings_choice_text_first_batch)},
    {offsetof(TextOverlayBoundaries, settings_choice_end), offsetof(D3D11Renderer, settings_choice_text_end_batch)},
    {offsetof(TextOverlayBoundaries, settings_preview_start),
     offsetof(D3D11Renderer, settings_preview_text_first_batch)},
    {offsetof(TextOverlayBoundaries, settings_preview_end), offsetof(D3D11Renderer, settings_preview_text_end_batch)},
    {offsetof(TextOverlayBoundaries, settings_dialog_start),
     offsetof(D3D11Renderer, settings_dialog_text_first_batch)},
    {offsetof(TextOverlayBoundaries, settings_dialog_end), offsetof(D3D11Renderer, settings_dialog_text_end_batch)},
    {offsetof(TextOverlayBoundaries, toast_start), offsetof(D3D11Renderer, toast_text_first_batch)},
#if defined(MAICORD_TOUCH_SHELL)
    {offsetof(TextOverlayBoundaries, in_app_notice_end), offsetof(D3D11Renderer, in_app_notice_text_end_batch)},
#endif
    {offsetof(TextOverlayBoundaries, popup_menu_start), offsetof(D3D11Renderer, popup_menu_text_first_batch)},
    {offsetof(TextOverlayBoundaries, menu_start), offsetof(D3D11Renderer, menu_text_first_batch)},
};
constexpr u32 kOverlayEndBoundaryCount = sizeof(kOverlayBatchBoundaries) / sizeof(kOverlayBatchBoundaries[0]) - 1;

struct OverlayReservation {
    u32 capacity, quads;
    u32 batches{};
    const UiWidgetManager* picker_owner{};
    UiRect picker_clip{};
};

struct TextRasterConsumer {
    D3D11Renderer* renderer;
    const Theme* theme;
    u32 shown;
    bool* atlas_invalidated;
    const TextOverlayBoundaries* boundaries;
    bool overlay;
    bool pending_boundary{};
    u32 search_command_cursor{};
};

// A mention's role colour (message id 0: the composer's projected role spans); false leaves the mention's own colour.
bool resolve_mention_color(const D3D11Renderer* renderer, u64 message_id, MessageMarkdownSemanticKind kind, u64 target,
                           Color* color) noexcept;
// Enhanced role gradients on part of a message command (official: the role mention and the username of a reply or a
// compact row take the role's gradient with Role Colors "In names" in a server that has ENHANCED_ROLE_COLORS).
// The material (slot plus one, 0: none) of role mention `role_id` from `left`, in a block whose top is `top`.
u32 resolve_role_effect(D3D11Renderer* renderer, const Theme& theme, u64 message_id, u64 role_id, float left,
                        float top) noexcept;
// The material (slot plus one, 0: none) for the inline role-coloured name of a reply line or a compact row.
u32 reply_author_role_effect(D3D11Renderer* renderer, const Theme& theme, const MessageTextCommand& command) noexcept;
float aligned_text_origin(UiTextAlignment alignment, float start, float available, float used) noexcept;
bool append_text_batch(RendererTextStorage* storage, const UiRect* clip, u32 first_quad,
                       bool force_new_batch, const UiRect* batch_clip) noexcept;
bool flag_projection_wanted(const D3D11Renderer& renderer, const ContentTextRequest& request,
                            RendererInlineMediaLayer* layer) noexcept;
// selection_first..selection_last (bytes of the text) shows selected.
bool append_content_text_command(D3D11Renderer* renderer, const UiTextCommand& command, const Theme& theme,
                                 bool* atlas_invalidated, bool force_new_batch = false,
                                 const UiRect* batch_clip = nullptr, u32 selection_first = 0,
                                 u32 selection_last = 0) noexcept;
// `selection`: the timeline's text selection resolved against `presentation` (null: none).
bool append_message_text_command(D3D11Renderer* renderer, const MessageTextPresentation* presentation,
                                 const MessageTextCommand& command, u32 command_index, const Theme& theme, u32 shown,
                                 bool* atlas_invalidated, bool search_result = false,
                                 bool force_new_batch = false,
                                 const MessageTextSelectionSpan* selection = nullptr) noexcept;
// The glyph inputs of the shell beyond its projection, as one hash: a shell signature mixed with it keys the shell.
u64 retention_shell_inputs(const D3D11Renderer& renderer, u32 shown) noexcept;
// The composer's glyph inputs beyond its projection (project_shell_composer_text), as one hash.
u64 retention_composer_inputs(const D3D11Renderer& renderer, u32 shown) noexcept;
bool measure_content_search(D3D11Renderer* renderer) noexcept;
bool measure_message_search(D3D11Renderer* renderer, u32 shown) noexcept;
bool measure_media_picker(D3D11Renderer* renderer, u32 shown) noexcept;
void reset_motion_text_ranges(D3D11Renderer* renderer, u32 batch) noexcept;
bool reserve_overlay_text(void* context, const UiTextCommand& command, u32) noexcept;
bool project_shell_static_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                               UiTextEmitter* emitter) noexcept;
bool project_shell_member_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                               UiTextEmitter* emitter) noexcept;
bool project_shell_composer_text(D3D11Renderer* renderer, u32 shown, const Theme& theme,
                                 UiTextEmitter* emitter) noexcept;
bool project_overlay_text(D3D11Renderer* renderer, u32 shown, const Theme& theme, UiTextEmitter* emitter,
                          TextOverlayBoundaries* boundaries) noexcept;
bool raster_text_command(void* context, const UiTextCommand& command, u32 ordinal) noexcept;
u32 overlay_boundary(const TextOverlayBoundaries& boundaries, const OverlayBatchBoundary& entry) noexcept;
// A failure kind's diagnostic is written at most once every five seconds; `*suppressed` is how many of its kind were
// held back since the last one.
enum class TextDiagnostic : u8 { rebuild_rejected, rebuild_discarded, rebuild_atlas, quad_budget, count };
bool text_diagnostic_due(TextDiagnostic kind, u32* suppressed) noexcept;
u32& overlay_batch(D3D11Renderer* renderer, const OverlayBatchBoundary& entry) noexcept;

} // namespace renderer_text_detail
} // namespace maicord
