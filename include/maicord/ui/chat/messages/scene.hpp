#pragma once

#include "maicord/app/chat/messages/timeline.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/ui/chat/messages/rich_layout.hpp"
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/ui/chat/search/message_result_card.hpp"
#include "maicord/ui/chat/messages/media_policy.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/plugins/render.hpp"
#include "maicord/ui/theme/theme.hpp"

namespace maicord {
enum class UiListMove : u8;

struct MessagePollStore;
struct InviteCardCache;
struct ScheduledEventStore;
struct UiTextMeasureCache;
struct UiPollAnswer;
struct UiPollProjection;
struct UiPollState;
struct UiResolvedThemeStyles;
// Borrowed from the host's lazy poll owner. No storage is acquired for ordinary
// messages; Search and timeline retain their own local message authority. Both hosts set the store, the measure
// cache and project_state, which fills the state of a poll the host can act on and else returns false.
struct MessageScenePollBinding {
    const MessagePollStore* store;
    UiTextMeasureCache* measure;
    u64 now_ms;
    u16 backend_revision;
    bool can_vote, can_view_voters;
    bool (*project_state)(void*, u64 message_id, Slice<UiPollAnswer>, UiPollState*) noexcept;
    void* context;
};

// Peak jump-highlight tint over the accent token.
inline constexpr float kMessageSceneHighlightAlpha = 0.18f;
// Ephemeral messages (message flag 1 << 6) sit on a faint accent tint.
inline constexpr u32 kMessageSceneEphemeralFlag = 1u << 6;
inline constexpr float kMessageSceneEphemeralAlpha = 0.05f;
inline constexpr float kMessageScenePreparationMarginDips = 512.0f;
inline constexpr u64 kMessageGroupIntervalMilliseconds = 7ull * 60ull * 1'000ull;
inline constexpr u32 kMessageSceneBaseWidgetsPerRow = 15;
inline constexpr u32 kMessageSceneWidgetsPerContent =
    kMessageSceneBaseWidgetsPerRow + kGatewayMessageReactionMaximum + kMessageRichItemMaximum + 1u;
inline constexpr u32 kMessageSceneWidgetsPerRow = 2u * kMessageSceneWidgetsPerContent;

enum class MessageSceneError : u8 { none, invalid_input, capacity, model, widget, layout };

struct MessageSceneResult {
    MessageSceneError error;
    u32 first;
    u32 count;
    bool changed;
    // Only the scroll position moved: the same rows, data and viewport, laid
    // out scroll_shift DIPs from where the previous update put them.
    bool scroll_only;
    float scroll_shift;

    constexpr bool ok() const noexcept { return error == MessageSceneError::none; }
};

using MessageSceneRichItemKind = MessageRichItemKind;

struct MessageSceneRowWidget {
    MessageHandle message;
    // Scalars, handles and the group layout lead (196 bytes); the reaction widths and item layout follow.
    u64 message_id;
    u64 rich_signature;
    u64 component_structure;
    u32 message_revision;
    u32 source_index;
    float measured_width;
    float measured_reply_height;
    float measured_content_height;
    float snapshot_height;
    float poll_height;
    u32 poll_content_revision, poll_result_revision;
    u16 poll_backend_revision;
    u8 reaction_button_count;
    u8 attachment_item_count;
    u8 embed_item_count;
    u8 sticker_item_count;
    u8 component_item_count;
    u8 notice_item_count;
    u8 invite_item_count;
    bool rich_layout_measured;
    bool text_measured;
    bool grouped;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's date divider above the row: the first message of a local day after an earlier one.
    bool day_start;
    // The touch shell's add pill follows the reaction buttons (message_rich_reaction_add).
    bool reaction_add;
#endif
    bool forwarded_snapshot;
    bool has_snapshot;
    // Host presentation authority; borrowed immutable Search content may stay
    // resident after access is revoked. Ordinary timeline rows default false.
    bool redacted;
    bool poll_unavailable;
    u16 snapshot_slot;
    // Valid only for the current message identity and scene reset generation.
    bool invite_scan_negative;
    UiWidgetHandle widget;
    UiWidgetHandle avatar;
    UiWidgetHandle body;
    UiWidgetHandle reply;
    UiWidgetHandle author;
    UiWidgetHandle content;
    UiWidgetHandle attachments;
    UiWidgetHandle embeds;
    UiWidgetHandle stickers;
    UiWidgetHandle components;
    UiWidgetHandle reactions;
    UiWidgetHandle notice;
    UiWidgetHandle poll;
    UiWidgetHandle thread; // thread starter card; zero height without a thread
    UiWidgetHandle invites; // invite cards for invite links in the content
    UiWidgetHandle edited;  // the "(edited)" line of a message without text; absent otherwise
    // The reaction buttons (then the touch add pill) and the rich items take consecutive widget slots from these
    // (message_rich_widgets_build); message_scene_reaction_widget and message_scene_rich_item_widget name each.
    UiWidgetHandle reaction_first;
    UiWidgetHandle item_first;
    MessageRichLayout rich_layout;
    float reaction_widths[kGatewayMessageReactionMaximum];
    MessageRichItemLayout rich_item_layout;
};

// Reaction button `index` of a row (index reaction_button_count: the touch add pill); invalid when absent.
constexpr UiWidgetHandle message_scene_reaction_widget(const MessageSceneRowWidget& row, u32 index) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    const u32 count = row.reaction_button_count + (row.reaction_add ? 1u : 0u);
#else
    const u32 count = row.reaction_button_count;
#endif
    return index < count
               ? UiWidgetHandle{static_cast<u16>(row.reaction_first.slot + index), row.reaction_first.generation}
               : ui_widget_invalid_handle();
}

// Component interaction feedback, owned by the host: the control awaiting a
// response draws a loading state, and a failed interaction annotates its
// message with the "This interaction failed" notice.
struct MessageSceneInteraction {
    u64 message_id;
    u16 component_index;
    bool pending;
    bool failed;
};

struct MessageSceneHit {
    u64 message_id;
    UiWidgetHandle widget;
    u32 source_index;
};

struct MessageReplyHit {
    u64 channel_id;
    u64 message_id;
};

// A sticker preview under a point: its message (zero: no sticker there), rich item widget, the
// sticker's index in its record (a forwarded message's snapshot record when
// snapshot) and the preview square, clipped. The caption below misses.
struct MessageStickerHit {
    u64 message_id;
    UiRect preview;
    UiWidgetHandle widget;
    u32 index;
    bool snapshot;
};

// Message display (text_and_images.message_display_compact) and the
// local group spacing code: 0 = mode default, 1..5 = 0, 4, 8, 16, 24 px.
// Compact rows drop the avatar and lay out as one flow: a timestamp column
// (message_scene_compact_clock_em wide, kMessageSceneCompactGapEm before the
// name), the bold author name, then the content. Every message of a group
// shows its name; only a group start or a reply shows its timestamp, the
// others on hover or focus. `clock` is the shape of the formatted time and
// picks the column width.
enum class MessageSceneClock : u8 {
    meridiem,   // "1:05 PM": 3.1em
    short_time, // "13:05": 2.25em
    wide,       // longer locale text, e.g. a day-period prefix: 4.25em
};
// Role colours on author names (the default), as a dot after the name, or not at all (Accessibility's Role Colors).
inline constexpr u8 kMessageRoleColorsOnNames = 0, kMessageRoleColorsDot = 1, kMessageRoleColorsHidden = 2;
struct MessageSceneDisplay {
    u8 group_spacing;
    bool compact;
    MessageSceneClock clock;
    // Built-in extras (Settings > Appearance): the quoted message's sent time on reply previews,
    // and role colours on mentions. No nonzero initializers: the scene lives in a global.
    bool reply_timestamps;
    bool role_colors;
    // Accessibility: how role colours show, how far user colours (role colours) are desaturated (percent, 0 full
    // colour) and whether links are always underlined. Compact rows show the author's avatar before the name
    // (Appearance's "Show avatars in Compact mode").
    u8 role_style;
    u8 user_color_desaturation;
    bool underline_links;
    bool compact_avatars;
};
// A user colour (a role colour) at Accessibility's saturation: moved toward its luma by `desaturation` percent.
inline Color message_user_color(Color color, u8 desaturation) noexcept {
    if (!desaturation) return color;
    const float luma = .2126f * color.red + .7152f * color.green + .0722f * color.blue,
                keep = 1.f - static_cast<float>(desaturation) / 100.f;
    return {luma + (color.red - luma) * keep, luma + (color.green - luma) * keep, luma + (color.blue - luma) * keep,
            color.alpha};
}
constexpr float message_scene_compact_clock_em(MessageSceneClock clock) noexcept {
    return clock == MessageSceneClock::short_time ? 2.25f : clock == MessageSceneClock::wide ? 4.25f : 3.1f;
}
// Space between the timestamp column and the name, and between a reply's
// spine and its leading badge, in em.
inline constexpr float kMessageSceneCompactGapEm = 0.25f;
// Compact quoted lines start this far (em) right of the name column.
inline constexpr float kMessageSceneCompactReplyIndentEm = 0.625f;

// Channel-beginning header (the "empty message" block), shown above the first
// message once the loaded window reaches the channel start. The host supplies
// the text; the scene folds the measured block into the first row's extent so
// scrolling, anchoring and bottom placement treat it as timeline content.
enum class MessageSceneIntroKind : u8 {
    none,
    channel,              // # glyph in a 68 px circle, "Welcome to #name!"
    thread,               // thread glyph in a 64 px circle, thread name
    direct_message,       // 80 px recipient avatar, display name, username
    group_direct_message, // 80 px group icon, group name
    no_history,           // description only: history is not readable
};
inline constexpr u32 kMessageSceneIntroTextBytes = 1024;
inline constexpr u32 kMessageSceneIntroSpanMaximum = 4;
struct MessageSceneIntro {
    MessageSceneIntroKind kind;
    bool locked; // private channel / private thread glyph
    u64 user_id; // DM recipient whose avatar fills the circle; zero otherwise
    u64 channel_id;
    // text = header | subtitle | description, without separators.
    u32 header_bytes, subtitle_bytes, description_bytes;
    // Bold runs inside the description, offsets relative to its first byte.
    TextStyleSpan description_spans[kMessageSceneIntroSpanMaximum];
    u32 description_span_count;
    char text[kMessageSceneIntroTextBytes];
};
// Geometry of the intro block in scene coordinates (zero rects when absent).
struct MessageSceneIntroGeometry {
    UiRect area, icon, header, subtitle, description;
};
// The message list's horizontal margin.
inline constexpr float kMessageSceneIntroMargin = 16.0f;
inline constexpr float kMessageSceneIntroHeaderLine = 40.0f;      // 32 px font * 1.25
inline constexpr float kMessageSceneIntroHeaderMargin = 8.0f;     // 8 px above and below the header
inline constexpr float kMessageSceneIntroSubtitleLine = 24.0f;    // 20 px font * 1.2
inline constexpr float kMessageSceneIntroDescriptionLine = 20.0f; // 16 px font * 1.25

// MessageScene::header_hover_target of a hovered quoted line (the interaction
// header's own targets are 1..4, see interaction.hpp).
inline constexpr u8 kMessageHoverQuote = 5;
struct MessageScene {
    const UiResolvedThemeStyles* theme_styles;
    u32 theme_geometry_revision;
    const MessageScenePollBinding* polls;
    UiWidgetManager widgets;
    Slice<MessageSceneRowWidget> rows;
    StableStorage owned_rows;
    StableStorage owned_measurements;
    // Item layouts of measurements that have any (see scene_measurements.hpp).
    StableStorage owned_item_layouts;
    // Measurement slots handed out so far (body and forwarded snapshot): the
    // only ones geometry invalidation has to zero.
    u32 measured_slots, measured_snapshot_slots;
    Slice<MessageSceneRowWidget> snapshot_rows;
    u32 snapshot_storage_offset;
    u32 snapshot_count;
    u64 prepared_signature;
    MessageTimeline* timeline;
    UiWidgetHandle root;
    UiRect viewport;
    u64 focused_message_id;
    u64 observed_scroll_units;
    u32 first;
    u32 count;
    u32 source_count;
    u32 observed_created;
    u32 observed_updated;
    u32 observed_deleted;
    u32 observed_rich_updated;
    u32 observed_height_updates;
    u32 observed_structural_updates;
    u32 rebuilds;
    u32 layout_passes;
    u32 data_updates;
    u32 measurement_updates;
    u64 unread_channel_id, unread_last_read_message_id, unread_first_message_id;
    float pixel_scale; // dpi / 96 for device-pixel hairlines; 0 leaves DIP geometry
    u32 unread_revision;
    bool unread_cursor_known;
    bool active;
    bool dirty;
    // A scroll moved the timeline since the last update; kept apart from dirty
    // so an update can tell a pure scroll from other changes.
    bool scroll_dirty;
    // An update wrote layout specifications after the last layout pass.
    bool layout_specs_stale;
    bool result_cards;
    ConstSlice<MessageHandle> source_order;
    u32 source_order_revision;
    // Jump target tint; the host animates the level (0..1).
    u64 highlight_message_id;
    float highlight_level;
    u32 highlight_revision;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's reply target: its row tinted with the accent while the composer replies to it.
    u64 reply_target_id;
#endif
    // The interaction-header or quoted-line part under the pointer (set by the
    // host on pointer moves): chips and the quote light up on hover. Zero id:
    // none; the target is a MessageInteractionTarget (interaction.hpp)
    // or kMessageHoverQuote.
    u64 header_hover_message_id;
    u8 header_hover_target;
    MessageSceneDisplay display;
    // Session reveals and a borrowed per-author policy; scenes without a policy
    // query show explicit media.
    MessageMediaReveals media_reveals;
    // Videos this computer has no decoder for, marked by the media pump for the session.
    MessageMediaUnplayables media_unplayable;
    MessageMediaPolicy media_policy;
    MessageSceneInteraction interaction;
    // The loading dots' pose for a pending control (ui_typing_dots_phase); the
    // host steps it only while the control is visible and loading.
    u16 interaction_phase;
    // Borrowed invite resolutions; null hosts show no invite cards.
    const InviteCardCache* invite_cards;
    // Borrowed scheduled events for event link cards; may be null.
    const ScheduledEventStore* scheduled_events;
    // Age-restricted channel not yet confirmed: rows paint no content.
    bool content_gated;
    u32 invite_scan_reset_generation;
    // Applies plugin message decorations (the timeline scene only): hidden
    // rows collapse to nothing, collapsed rows drop their rich content.
    bool plugin_decorations;
    // The chat scroller anchors short content to the composer: when the
    // resident rows (and intro) are shorter than the viewport they are laid out
    // against its bottom edge. The leading gap is lead_dips.
    bool bottom_anchored;
    float lead_dips;
    // Where the last layout put the top of the first materialized row.
    float rows_origin_dips;
    MessageSceneIntro intro;
    UiTextMeasureCache* intro_measure;
    u64 intro_signature;
    float intro_measured_width;
    float intro_height; // folded into the first row; zero when hidden
    float intro_header_height, intro_subtitle_height, intro_description_height;
    // Whole-run styles of the header (bold, 32 px) and subtitle (bold, 20 px).
    TextStyleSpan intro_header_style, intro_subtitle_style;
};
// Replaces the channel-beginning header; null or kind none hides it. The
// measure cache (may be null: estimated lines) is borrowed. Returns true when
// the content changed.
bool message_scene_set_intro(MessageScene* scene, const MessageSceneIntro* intro,
                             UiTextMeasureCache* measure) noexcept;
// The channel-beginning strings for one kind (name is the channel or
// conversation display name; username is a DM recipient's username). Text that
// does not fit is truncated at a UTF-8 boundary. False on bad input.
bool message_scene_intro_compose(MessageSceneIntro* intro, MessageSceneIntroKind kind, u64 channel_id,
                                 const Utf8View& name, const Utf8View& username, u64 user_id, bool locked) noexcept;
// Text layout of the intro block, valid after message_scene_update; an empty area when no intro shows.
MessageSceneIntroGeometry message_scene_intro_geometry(const MessageScene& scene) noexcept;
inline Utf8View message_scene_intro_header(const MessageSceneIntro& intro) noexcept {
    return {intro.text, intro.header_bytes};
}
inline Utf8View message_scene_intro_subtitle(const MessageSceneIntro& intro) noexcept {
    return {intro.text + intro.header_bytes, intro.subtitle_bytes};
}
inline Utf8View message_scene_intro_description(const MessageSceneIntro& intro) noexcept {
    return {intro.text + intro.header_bytes + intro.subtitle_bytes, intro.description_bytes};
}
// Returns true when the gate changed (the host repaints).
bool message_scene_set_content_gated(MessageScene* scene, bool gated) noexcept;
// Invite links found in a message's content, in order (at most
// kMessageInviteCardMaximum). Zero without a bound invite cache.
u32 message_scene_invite_codes(const MessageScene& scene, const MessageRecord& record,
                               const Slice<InviteLink>& output) noexcept;
bool message_scene_bind_invite_cards(MessageScene* scene, const InviteCardCache* cache) noexcept;
// Event cards read this store; callers repaint text when it changes.
bool message_scene_bind_scheduled_events(MessageScene* scene, const ScheduledEventStore* events) noexcept;
MessageMediaPolicyResult message_scene_media_policy(const MessageScene&, const MessageMediaOwner&) noexcept;
bool message_scene_set_media_policy(MessageScene*, const MessageMediaPolicy&) noexcept;
MessageMediaObscure message_scene_media_obscure(const MessageScene&, const MessageMediaOwner&,
                                                u64 plugin_message_id, u64 reveal_key, bool spoiler,
                                                bool explicit_media) noexcept;
MessageMediaObscure message_scene_media_obscure(const MessageScene&, MessageMediaPolicyResult,
                                                u64 plugin_message_id, u64 reveal_key, bool spoiler,
                                                bool explicit_media) noexcept;
// Cached plugin decoration of a message revision, null for none (never runs plugin code; see ui_plugin_render).
inline const UiPluginRenderDecoration* message_scene_plugin_decoration(const MessageScene& scene, u64 message_id,
                                                                      u32 revision) noexcept {
    return scene.plugin_decorations ? ui_plugin_render(message_id, revision) : nullptr;
}
// The decoration a row paints: the plugins' verdict, plus the "deleted" mark of a kept deleted message (a tombstone)
// at the end of its author line. Views stay valid until the next call.
const UiPluginRenderDecoration* message_scene_tombstone_decoration(const MessageScene& scene,
                                                                   const MessageRecord& record) noexcept;
inline const UiPluginRenderDecoration* message_scene_row_decoration(const MessageScene& scene,
                                                                   const MessageRecord& record) noexcept {
    return record.delivery == MessageDeliveryState::retained
               ? message_scene_tombstone_decoration(scene, record)
               : message_scene_plugin_decoration(scene, record.id, record.revision);
}
inline u8 message_scene_plugin_visibility(const MessageScene& scene, const MessageRecord& record) noexcept {
    const auto* decoration = message_scene_plugin_decoration(scene, record.id, record.revision);
    return decoration ? decoration->visibility : ui_plugin_render_normal;
}
// Returns true when the item was newly revealed; the host repaints.
bool message_scene_reveal_media(MessageScene* scene, u64 reveal_key) noexcept;
// Returns true when the item was newly marked; the scene paints and labels it again.
bool message_scene_mark_unplayable(MessageScene* scene, u64 reveal_key, MessageMediaUnplayable reason) noexcept;
// Returns true when the feedback changed; failure notices change row height.
bool message_scene_set_interaction(MessageScene* scene, const MessageSceneInteraction& interaction) noexcept;
// Returns true when the display changed; every row is remeasured.
bool message_scene_set_display(MessageScene*, MessageSceneDisplay) noexcept;
// Compact rows: how far a quoted line is indented right of the body column;
// zero in the cozy display.
float message_scene_reply_indent(const MessageScene&) noexcept;
// The box of one quoted line: the glyph box of the chat size's text (1.3125 em), as high as an author line.
float message_scene_reply_line_height(const MessageScene&) noexcept;
// Remeasures every row, e.g. after message_rich_set_display changed geometry.
void message_scene_invalidate_geometry(MessageScene*) noexcept;
constexpr bool message_scene_avatar_visible(const MessageScene& scene, const MessageSceneRowWidget& row) noexcept {
    return !row.grouped && !row.forwarded_snapshot && !scene.display.compact;
}

bool message_scene_bind_poll_source(MessageScene*, const MessageScenePollBinding*) noexcept;
bool message_scene_bind_theme_styles(MessageScene*, const UiResolvedThemeStyles*) noexcept;
// The returned state borrows the caller's answer scratch and model strings only
// until the next model mutation. Paint/text consumers use it synchronously.
bool message_scene_poll_projection(const MessageScene&, const MessageSceneRowWidget&, const Theme&,
                                   const Slice<UiPollAnswer>&, UiPollProjection*) noexcept;

// defer_measurements commits retained measurements on demand (as snapshot
// slots always do) instead of one per store slot up front; see
// message_scene_reserve_measurements.
bool message_scene_initialize_owned(MessageScene* scene, MessageTimeline* timeline, u32 maximum_rows,
                                    u32 initial_rows, const Slice<UiWidget>& widget_storage,
                                    const Slice<UiLayoutNode>& layout_storage, bool defer_measurements = false) noexcept;
// Commits one retained measurement per store slot (the non-deferred layout).
bool message_scene_reserve_measurements(MessageScene* scene) noexcept;
void message_scene_release(MessageScene* scene) noexcept;
// Result cards all use kMessageResultCardStyle. Body and snapshot measurements remain independently owned.
bool message_scene_show_result_cards(MessageScene*) noexcept;
// Immutable result order may differ from canonical MessageStore lookup order.
// The host owns handles under revision; empty restores canonical timeline order.
bool message_scene_set_source_order(MessageScene*, const ConstSlice<MessageHandle>&, u32 revision) noexcept;
MessageHandle message_scene_source_handle(const MessageScene&, u32 source_index) noexcept;
u32 message_scene_source_count(const MessageScene&) noexcept;
MessageSceneResult message_scene_update(MessageScene* scene, const UiRect& viewport) noexcept;
// Whether an update has a change to apply, a scroll included.
constexpr bool message_scene_pending(const MessageScene& scene) noexcept {
    return scene.dirty || scene.scroll_dirty;
}
// Cursor projection owns no read-state model. Unknown clears the decoration;
// known zero marks the first authoritative resident in this channel.
// Returns true when the tint changed; a zero id or level clears it.
bool message_scene_set_highlight(MessageScene* scene, u64 message_id, float level) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Sets the touch shell's reply target (zero: none); true when it changed.
bool message_scene_set_reply_target(MessageScene* scene, u64 message_id) noexcept;
#endif
bool message_scene_set_unread_cursor(MessageScene* scene, u64 channel_id, u64 last_read_message_id,
                                     bool known) noexcept;
UiRect message_scene_unread_divider_rectangle(const MessageScene& scene,
                                              const MessageSceneRowWidget& row) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's date divider (kMessageTouchDisplay, capture 17b): a muted date between two hairlines over the
// first message of a local day, kMessageSceneDateDividerHeight high, above the unread divider; empty for other rows.
inline constexpr float kMessageSceneDateDividerHeight = 32.0f;
UiRect message_scene_date_divider_rectangle(const MessageScene& scene, const MessageSceneRowWidget& row) noexcept;
// The width a date label takes in the divider (an estimate: the line breaks around it before the text is measured).
constexpr float message_scene_date_label_width(u32 bytes) noexcept {
    return 6.5f * static_cast<float>(bytes);
}
#endif
UiRect message_scene_message_rectangle(const MessageScene& scene,
                                       const MessageSceneRowWidget& row) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The band a swipe to reply shifts: the message's rectangle across the viewport, cut to it; empty while the message is
// not laid out. Read it from the current layout each frame: the list scrolls and reflows under a held swipe.
UiRect message_scene_swipe_band(const MessageScene& scene, u64 message_id) noexcept;
#endif
bool message_scene_scroll_by(MessageScene* scene, i64 delta_units, u64 bottom_tolerance_units,
                             bool* changed) noexcept;
bool message_scene_scroll_to_edge(MessageScene* scene, bool bottom, bool* changed) noexcept;
// rich_item_layout may be the row's own layout, which the text build wrote in place: items_changed then tells whether
// that build changed it.
bool message_scene_set_text_metrics(MessageScene* scene, u32 source_index, float reply_height,
                                    float content_height, bool content_present,
                                    const MessageRichLayout* rich_layout,
                                    const MessageRichItemLayout* rich_item_layout,
                                    const ConstSlice<float>& reaction_widths, bool* changed,
                                    bool items_changed = false) noexcept;
const MessageSceneRowWidget* message_scene_snapshot_row(const MessageScene& scene,
                                                        const MessageSceneRowWidget& outer) noexcept;
bool message_scene_set_snapshot_text_metrics(MessageScene* scene, u32 source_index, float content_height,
                                             bool content_present,
                                             const MessageRichLayout* rich_layout,
                                             const MessageRichItemLayout* rich_item_layout,
                                             bool* changed, bool items_changed = false) noexcept;
UiWidgetHandle message_scene_rich_item_widget(const MessageSceneRowWidget& row,
                                              MessageSceneRichItemKind kind, u32 index) noexcept;
const UiLayoutNode* message_scene_rich_item_layout_node(const MessageScene& scene,
                                                        const MessageSceneRowWidget& row,
                                                        MessageSceneRichItemKind kind, u32 index) noexcept;
const MessageSceneRowWidget* message_scene_resolve(const MessageScene& scene,
                                                   UiWidgetHandle widget) noexcept;
MessageSceneRowWidget* message_scene_find_row(MessageScene* scene, u32 source_index) noexcept;
const MessageSceneRowWidget* message_scene_find_row(const MessageScene& scene, u32 source_index) noexcept;
const UiLayoutNode* message_scene_layout_node(const MessageScene& scene, UiWidgetHandle widget) noexcept;
MessageSceneHit message_scene_hit_test(const MessageScene& scene, float x, float y) noexcept;
MessageReplyHit message_scene_reply_hit_test(const MessageScene& scene, float x, float y) noexcept;
// The index of the reaction button that `hit` names; kMessageSceneNoReaction when it names none.
inline constexpr u32 kMessageSceneNoReaction = ~0u;
u32 message_scene_reaction_index(const MessageScene& scene, MessageSceneHit hit) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Whether `hit` names the touch shell's add pill after a message's reactions (message_rich_reaction_add).
bool message_scene_reaction_add(const MessageScene& scene, MessageSceneHit hit) noexcept;
#endif
MessageStickerHit message_scene_sticker_hit(const MessageScene& scene, float x, float y) noexcept;
bool message_scene_focus_message(MessageScene* scene, u64 message_id) noexcept;
bool message_scene_reveal_message(MessageScene* scene, u64 message_id) noexcept;
MessageSceneHit message_scene_navigate(MessageScene* scene, UiListMove move) noexcept;
MessageSceneHit message_scene_page(MessageScene* scene, bool reverse) noexcept;

} // namespace maicord
