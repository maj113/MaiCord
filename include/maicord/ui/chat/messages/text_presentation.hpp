#pragma once

#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/theme/theme.hpp"

namespace maicord {
enum class UiTextFlowError : u8;
struct ChatStateStore;

struct GameStore;
struct GuildMemberStore;
struct NavigationView;
struct UiTextMeasureCache;
struct UserStore;

inline constexpr u32 kMaximumMessageTextCommands = 1'024;
inline constexpr u32 kMaximumMessageTextUtf8Bytes = 32 * 1'024;
inline constexpr u32 kMaximumMessageTextStyleSpans = 1'024;
inline constexpr u32 kMaximumMessageTextSemantics = 256;
inline constexpr u32 kMaximumMessageTextMeasurements = 192;
inline constexpr u32 kMaximumMessageTextMeasureCacheRecords = 256;
inline constexpr u32 kMaximumMessageTextSpoilerReveals = 64;
inline constexpr u32 kMessageTextByteStyleScratchCapacity = 16 * 1'024;
inline constexpr u16 kInvalidMessageTextMeasurement = 0xFFFFu;

enum class MessageTextMeasurementKind : u8 {
    none,
    reply,
    content,
    attachment,
    embed,
    component,
    reaction,
    notice,
};

// The text, its styles and semantics and the owning widget are held as pointers here and counts (and the widget
// handle) beside the other 4-byte fields, so no view pads the record; the accessors below give the views.
struct MessageTextCommand {
    const char* text_data;
    const TextStyleSpan* styles_data;
    const MessageMarkdownSemantic* semantics_data;
    const UiWidgetManager* owner_manager;
    UiRect rectangle;
    UiRect clip;
    Color color;
    Color inline_role_color;
    u64 message_id;
    // Identity of the shaping inputs and source. Refresh it when those change.
    // Zero lets measurement hash the content of caller-supplied commands.
    u64 measurement_identity;
    u32 text_bytes;
    u32 styles_count;
    u32 semantics_count;
    UiWidgetHandle owner_handle;
    u32 message_revision;
    float minimum_height;
    float gap_after;
    float measured_height;
    float measured_width;
    u16 measurement_index;
    MessageTextMeasurementKind measurement_kind;
    u8 measurement_slot;
    bool themed_styles;
    UiTextAlignment horizontal_alignment;
    UiTextAlignment vertical_alignment;
    TextWrapping wrapping;
    TextOverflow overflow;
    // The text sits in a fixed box of the interface (the unread divider's label): it keeps the interface's size.
    bool interface_text;
    // Logical selector of the owning field; stable across rich-store compaction
    // (never a storage offset).
    u16 source_id;
};

constexpr Utf8View message_text_command_text(const MessageTextCommand& command) noexcept {
    return {command.text_data, command.text_bytes};
}
constexpr ConstSlice<TextStyleSpan> message_text_command_styles(const MessageTextCommand& command) noexcept {
    return {command.styles_data, command.styles_count};
}
constexpr ConstSlice<MessageMarkdownSemantic> message_text_command_semantics(
    const MessageTextCommand& command) noexcept {
    return {command.semantics_data, command.semantics_count};
}
constexpr UiWidgetReference message_text_command_owner(const MessageTextCommand& command) noexcept {
    return {command.owner_manager, command.owner_handle};
}
inline void message_text_command_set_text(MessageTextCommand* command, Utf8View text) noexcept {
    command->text_data = text.data;
    command->text_bytes = text.bytes;
}
inline void message_text_command_set_styles(MessageTextCommand* command,
                                            ConstSlice<TextStyleSpan> styles) noexcept {
    command->styles_data = styles.data;
    command->styles_count = styles.count;
}
inline void message_text_command_set_semantics(MessageTextCommand* command,
                                               ConstSlice<MessageMarkdownSemantic> semantics) noexcept {
    command->semantics_data = semantics.data;
    command->semantics_count = semantics.count;
}
inline void message_text_command_set_owner(MessageTextCommand* command, UiWidgetReference owner) noexcept {
    command->owner_manager = owner.manager;
    command->owner_handle = owner.handle;
}

// The face a message command is measured, drawn and hit-tested in. Message text is chat text, sized by Text size in
// chat. Reactions, attachment labels, components, notices and the unread divider sit in fixed boxes (a 24-DIP
// reaction pill with its 14-DIP count, buttons, file cards): they keep the interface's size.
constexpr UiTextFace message_text_command_face(const MessageTextCommand& command) noexcept {
    if (command.interface_text) return UiTextFace::normal;
    switch (command.measurement_kind) {
    case MessageTextMeasurementKind::attachment:
    case MessageTextMeasurementKind::component:
    case MessageTextMeasurementKind::reaction:
    case MessageTextMeasurementKind::notice: return UiTextFace::normal;
    default: return ui_text_face_chat(UiTextFace::normal);
    }
}

// A fenced code block is its own command, framed by a box drawn in the paint
// pass: kMessageCodeBlockInset (1-DIP border plus padding) outside the text on
// every side, kMessageCodeBlockMargin below preceding text. Its spans carry
// kTextSpanFramedBlock, so the text layer draws no code background of its own.
inline constexpr float kMessageCodeBlockInset = 8.0f;
inline constexpr float kMessageCodeBlockBorder = 1.0f;
inline constexpr float kMessageCodeBlockMargin = 6.0f;
constexpr bool message_text_command_code_block(const MessageTextCommand& command) noexcept {
    return command.styles_count != 0 && text_span_framed_block(command.styles_data[0]);
}
// The framed box of a measured code-block command; empty otherwise.
constexpr UiRect message_text_code_block_box(const MessageTextCommand& command) noexcept {
    const float height = command.measured_height > command.minimum_height ? command.measured_height
                                                                          : command.minimum_height;
    if (!message_text_command_code_block(command) || !(command.measured_height > 0)) return {};
    return {command.rectangle.left - kMessageCodeBlockInset, command.rectangle.top - kMessageCodeBlockInset,
            command.rectangle.right + kMessageCodeBlockInset, command.rectangle.top + height + kMessageCodeBlockInset};
}

struct MessageTextMeasurement {
    u64 message_id;
    // The scene row's (or snapshot row's) item layout: the build writes it in place. items_changed tells whether the
    // build changed it, against the copy taken when the row's build began.
    MessageRichItemLayout* items;
    u32 message_revision;
    u32 source_index;
    float reply_height;
    float content_height;
    MessageRichLayout rich_layout;
    float reaction_widths[kGatewayMessageReactionMaximum];
    bool content_present;
    bool forwarded;
    bool items_changed;
};

struct MessageTextSemantic {
    u64 message_id;
    u64 target;
    u32 message_revision;
    u32 source_offset;
    u16 source_bytes;
    MessageMarkdownSemanticKind kind;
    u8 reserved;
};

struct MessageTextHit {
    u64 message_id;
    u64 target;
    u32 message_revision;
    u32 source_offset;
    u16 source_bytes;
    MessageMarkdownSemanticKind kind;
    bool valid;
    // The semantic's reserved bits (kMessageMarkdownAttachmentChip, ...).
    u8 reserved;
};

struct MessageTextCopyProjectionResult {
    u32 bytes;
    bool ok;
};

struct MessageTextSpoilerReveal {
    u64 message_id;
    u32 message_revision;
    u32 source_offset;
};

struct MessageTextRichMetrics {
    u32 replies;
    u32 reactions;
    u32 attachments;
    u32 embeds;
    u32 stickers;
    u32 components;
    u32 flow_overflow_regions;
    u32 skipped_components;
};

enum class MessageTextPresentationError : u8 { none, invalid_input, model, layout, capacity, measurement };

enum class MessageTextPresentationStage : u8 {
    none,
    row,
    reply,
    author,
    content,
    attachment,
    embed,
    component,
    reaction,
    notice,
};

enum class MessageTextPresentationOperation : u8 {
    none,
    resolve_layout,
    initialize_flow,
    begin_flow_item,
    append_command,
    commit_flow_item,
    ensure_extent,
    finish_flow,
    build_reactions,
};

struct MessageTextPresentationResult {
    u32 command_count;
    u32 measurement_count;
    MessageTextPresentationError error;

    constexpr bool ok() const noexcept { return error == MessageTextPresentationError::none; }
};

// A message whose text failed to lay out with an error of layout or model. The build drew it without the failing
// part (or with no text when that failed too) and kept the text of the other messages.
struct MessageTextDegradation {
    u64 message_id;
    u32 message_revision;
    u32 source_index;
    u16 item_index;
    MessageTextPresentationError error;
    MessageTextPresentationStage stage;
    MessageTextPresentationOperation operation;
    UiTextFlowError flow_error;
    bool text_dropped;
};
// Degraded messages wait in a queue of four for their report. A revision reported once is not queued again while
// it stays among the last 16 reported revisions.
inline constexpr u32 kMaximumMessageTextDegradations = 4;
inline constexpr u32 kMessageTextReportedDegradations = 16;

struct MessageTextRevision {
    u64 message_id;
    u32 message_revision;
};

// Retained Markdown results so scroll and relayout skip reparsing. Keys cover
// the source bytes and every parse option; entries that depended on entities,
// spoiler reveals or timestamp formatting also record that state and expire with
// it. Payloads live in a ring: the oldest are overwritten first, and one still
// in use is copied forward before the ring reaches it.
inline constexpr u32 kMessageMarkdownCacheSlots = 512;
inline constexpr u32 kMessageMarkdownCacheArenaBytes = 64 * 1'024;

struct MessageMarkdownCacheEntry {
    u64 key;
    u64 position; // ring position + 1 of the payload; zero is empty
    u64 expires_unix_seconds;
    u64 entity_epoch;
    u64 spoiler_signature;
    u32 required_capacity;
    u32 text_bytes;
    u16 span_count;
    u8 semantic_count;
    u8 flags;
};

struct MessageMarkdownCache {
    MessageMarkdownCacheEntry* entries;
    u8* arena;
    u32 slot_count;
    u32 arena_bytes;
    u64 head;
};

// entries start zeroed; their count is a power of two and arena.count a
// multiple of eight.
void message_markdown_cache_initialize(MessageMarkdownCache* cache, Slice<MessageMarkdownCacheEntry> entries,
                                       Slice<u8> arena) noexcept;
void message_markdown_cache_clear(MessageMarkdownCache* cache) noexcept;

struct MessageTextPresentation {
    const GuildMemberStore* guild_members;
    // Game mention names (<@$id>); null shows every game as unknown.
    const GameStore* games;
    MessageMarkdownCache* markdown_cache;
    u64 markdown_entity_epoch;
    Slice<MessageTextCommand> commands;
    Slice<char> utf8;
    Slice<TextStyleSpan> styles;
    Slice<MessageMarkdownSemantic> semantics;
    Slice<MessageTextMeasurement> measurements;
    Slice<MessageTextSpoilerReveal> spoiler_reveals;
    Slice<u32> byte_style_scratch;
    u32 command_count;
    u32 utf8_count;
    u32 style_count;
    u32 semantic_count;
    u32 measurement_count;
    u32 measurement_history_count;
    u32 measurement_history_offset;
    u32 spoiler_reveal_count;
    u32 spoiler_reveal_cursor;
    u32 builds;
    u32 markdown_parses; // parser runs; cache hits count in markdown_cache_hits
    u32 markdown_cache_hits;
    MessageTextRichMetrics rich;
    u64 next_timestamp_update_unix_seconds;
    u64 projection_signature;
    // The scene layout pass the commands describe (zero: none or changed since)
    // and how far scrolls have moved them since this build.
    u32 shift_layout_passes;
    float scroll_shift_dips;
    u64 hovered_message_id;
    u32 hovered_source_offset;
    // Where the next measurement-history lookup starts (see append_command).
    u32 measurement_history_cursor;
    MessageMarkdownSemanticKind hovered_kind;
    bool has_hover;
    bool active;
    bool reveal_spoilers; // Chat setting: spoiler text renders revealed
    bool underline_links; // Accessibility: every link renders underlined (from the scene's display)
    bool scroll_moving;   // The last move was a step of a continuing scroll
    // A presented row shows the animated status dots of a pending interaction
    // (a local command message or a deferred response); the dots clock runs.
    bool status_dots;
    MessageTextPresentationError last_error;
    // Degraded messages not yet reported. The reader reports them and empties the queue (degradation_count = 0).
    // degraded_rows counts every degraded message of the last build.
    MessageTextDegradation degradations[kMaximumMessageTextDegradations];
    u32 degradation_count;
    u32 degraded_rows;
    MessageTextRevision reported_degradations[kMessageTextReportedDegradations];
    u32 reported_degradation_cursor;
    // Commands of the last measurement that the text system could not measure. Each keeps the size of the last build
    // and draws no text. The coordinator then sets next_timestamp_update_unix_seconds to the next second, so the text
    // clock measures them again.
    u32 measure_failures;
    u64 failure_message_id;
    u32 failure_source_index;
    u16 failure_item_index;
    MessageTextPresentationStage failure_stage;
    MessageTextPresentationOperation failure_operation;
    UiTextFlowError failure_flow_error;
    // The item layout of the row being built, as it was before the build wrote it (see MessageTextMeasurement::items).
    MessageRichItemLayout row_items_before;
};

void message_text_presentation_initialize(MessageTextPresentation* presentation,
                                          const Slice<MessageTextCommand>& commands, const Slice<char>& utf8,
                                          const Slice<TextStyleSpan>& styles,
                                          const Slice<MessageMarkdownSemantic>& semantics,
                                          const Slice<MessageTextMeasurement>& measurements,
                                          const Slice<MessageTextSpoilerReveal>& spoiler_reveals,
                                          const Slice<u32>& byte_style_scratch) noexcept;
bool message_text_presentation_bind_guild_members(
    MessageTextPresentation* presentation,
    const GuildMemberStore* members) noexcept;
// Optional; without a cache every build parses every source.
bool message_text_presentation_bind_markdown_cache(MessageTextPresentation* presentation,
                                                   MessageMarkdownCache* cache) noexcept;
u64 message_text_presentation_projection_signature(
    const MessageTextPresentation& presentation) noexcept;

MessageTextPresentationResult message_text_presentation_build(
    MessageTextPresentation* presentation, const MessageScene& scene, const ChatStateStore& state,
    const UserStore* users, const NavigationView& navigation, const Theme& theme,
    u64 now_unix_seconds) noexcept;

// Moves every command by a scroll of the scene it was built from. Rows are
// clipped to their own rectangles, so a moved projection equals a rebuilt one.
void message_text_presentation_shift(MessageTextPresentation* presentation, float shift) noexcept;

bool message_text_presentation_apply_measurements(MessageScene* scene,
                                                  const MessageTextPresentation& presentation,
                                                  bool* changed) noexcept;
bool message_text_presentation_measure(MessageTextPresentation* presentation, UiTextMeasureCache* cache,
                                       u16 backend_revision, bool* changed) noexcept;
// Returns true when the hovered semantic changed (the caller rebuilds the text).
bool message_text_presentation_set_hover(MessageTextPresentation* presentation, const MessageTextHit& hit) noexcept;
Utf8View message_text_presentation_hit_source(const MessageStore& store,
                                              const MessageRichStore* rich_store,
                                              const MessageTextHit& hit) noexcept;
Utf8View message_text_presentation_command_source(const MessageStore& store,
                                                  const MessageRichStore* rich_store,
                                                  const MessageTextCommand& command) noexcept;
// Reveals or hides the spoiler under `hit`. False: the hit is not a current spoiler and nothing changed.
bool message_text_presentation_toggle_spoiler(MessageTextPresentation* presentation, const MessageStore& store,
                                              const MessageRichStore* rich_store, const MessageTextHit& hit) noexcept;
MessageTextCopyProjectionResult message_text_project_selection_for_copy(
    const MessageTextCommand& command, Utf8View source, u32 first, u32 last,
    Slice<char> output) noexcept;
// Where a copy of the command's text stops: before its "(edited)" label, which is no part of the message.
u32 message_text_command_copy_end(const MessageTextCommand& command) noexcept;

static_assert(sizeof(MessageTextSemantic) == 32);
static_assert(sizeof(MessageTextHit) == 32);
static_assert(sizeof(MessageTextSpoilerReveal) == 16);
static_assert(sizeof(MessageTextCommand) == 160);
static_assert(sizeof(MessageTextMeasurement) == 152);
static_assert(sizeof(MessageTextRichMetrics) == 32);
static_assert(sizeof(MessageTextDegradation) == 24);
static_assert(sizeof(MessageMarkdownCacheEntry) == 56);

} // namespace maicord
