#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/theme/theme.hpp"

namespace maicord {
struct MessageRichComponent;
struct MessageRichStore;
struct MessageRichItemLayout;
struct MessageRichRecord;
struct UiLayoutStyle;
enum class UiIcon : u8;

// Component metrics (V1 buttons/selects, V2 layout): a
// container pads 16 and stacks children 8 apart; an action row wraps its
// controls 8 apart; V2 content is at most 600 wide.
inline constexpr float kMessageComponentPadding = 16.0f;
inline constexpr float kMessageComponentGap = 8.0f;
inline constexpr float kMessageComponentMaximumWidth = 600.0f;
// Top-level components of a legacy (non-V2) message: action rows 6 apart.
inline constexpr float kMessageComponentLegacyRootGap = 6.0f;
inline constexpr float kMessageComponentButtonHeight = 32.0f;
inline constexpr float kMessageComponentButtonPadding = 12.0f;
inline constexpr float kMessageComponentButtonMinimumWidth = 60.0f;
inline constexpr float kMessageComponentEmojiExtent = 19.25f;
inline constexpr float kMessageComponentEmojiGap = 4.0f;
// A link button's trailing launch icon and its gap from the label.
inline constexpr float kMessageComponentLinkIconExtent = 16.0f;
inline constexpr float kMessageComponentLinkIconGap = 8.0f;
inline constexpr float kMessageComponentSelectHeight = 40.0f;
inline constexpr float kMessageComponentSelectMaximumWidth = 400.0f;
inline constexpr float kMessageComponentSelectPadding = 12.0f;
inline constexpr float kMessageComponentSelectEndPadding = 8.0f;
inline constexpr float kMessageComponentSelectIconLane = 34.0f;
inline constexpr float kMessageComponentThumbnailExtent = 85.0f;
inline constexpr float kMessageComponentFileHeight = 56.0f;
inline constexpr float kMessageComponentGalleryMaximumWidth = 600.0f;
inline constexpr float kMessageComponentGalleryGap = 4.0f;
inline constexpr float kMessageComponentTextEstimate = 20.0f;
// Sections: 12 between the text column and the accessory, 4 between texts. In a narrow lane the text column keeps
// at least 96, or half the section when it is narrower than twice that; the accessory shrinks to the rest.
inline constexpr float kMessageComponentSectionGap = 12.0f;
inline constexpr float kMessageComponentSectionTextGap = 4.0f;
inline constexpr float kMessageComponentSectionTextMinimum = 96.0f;
// Separators: spacing 2 (large) adds 8 above and below; a divider is a 1-DIP rule.
inline constexpr float kMessageComponentSeparatorLargeMargin = 8.0f;

// Presentation role of a stored component. Select options and Checkpoint
// stats are data for their select's popup or their card and never occupy
// layout; gallery items are grid cells.
enum class MessageComponentKind : u8 {
    hidden,
    row,
    button,
    select,
    text,
    section,
    thumbnail,
    gallery,
    gallery_item,
    file,
    separator,
    container,
    checkpoint,
};

// API button style (the component's style field).
enum class MessageComponentButtonStyle : u8 {
    primary = 1,
    secondary = 2,
    success = 3,
    danger = 4,
    link = 5,
    premium = 6,
};

MessageComponentKind message_component_kind(const MessageRichComponent& component) noexcept;
// Buttons that dispatch an interaction or open a link, and enabled selects.
// Premium (SKU) buttons are shown but inert.
bool message_component_interactive(const MessageRichComponent& component) noexcept;
bool message_component_is_link(const MessageRichComponent& component) noexcept;
// Pre-measurement extent of a leaf (zero for parents and hidden nodes).
float message_component_leaf_height(const MessageRichComponent& component) noexcept;
// Leaf width before text measurement; available is the component region width.
float message_component_leaf_width(const MessageRichComponent& component, float available) noexcept;
// Gallery mosaic: 1 item keeps its aspect (`aspect` = height / width, zero
// for 16:9) up to 350 tall, 2 side by side, 3 is one large plus two stacked,
// 4 is a 2x2 grid, larger galleries lead with count % 3 items over rows of three.
UiRect message_component_gallery_cell(u32 count, u32 index, float width, float aspect = 0) noexcept;
float message_component_gallery_height(u32 count, float width, float aspect = 0) noexcept;
// Height / width of a thumbnail or gallery item from its media metadata, or
// zero when the size is unknown. Media items keep width << 16 | height in
// accent_color.
float message_component_media_aspect(const MessageRichComponent& component) noexcept;

inline constexpr u32 kMessageComponentNone = 0xFFFFu;
inline constexpr float kMessageComponentErrorHeight = 28.0f;
inline constexpr float kMessageComponentErrorIconExtent = 16.0f;
inline constexpr float kMessageComponentErrorIconGap = 8.0f;
// The row or section that shows the error of the component at `index`, or
// kMessageComponentNone (the message annotation shows it instead).
u32 message_component_error_host(const MessageRichRecord& rich, u32 index) noexcept;
// The spoiler container at or above `index` (containers do not nest), or
// kMessageComponentNone. Until revealed it hides everything inside it.
u32 message_component_spoiler_container(const MessageRichRecord& rich, u32 index) noexcept;
// Widgets that take pointer input: interactive controls, and spoiler
// containers (a click anywhere inside reveals them).
bool message_component_hit_target(const MessageRichComponent& component) noexcept;

// The transport keeps parents before children. A reverse fold measures the
// tree once, without recursion, heap allocations, or double-counting children.
// With an available width, action rows wrap their buttons onto more lines
// (inside containers, within the container's padded lane) and section accessories shrink to leave their text its
// column (message_component_limit_accessories). `error_host` (a row or section) grows by the error line.
float message_component_measure_tree(const MessageRichRecord& rich, MessageRichItemLayout* items,
                                     float available_width = 0, u32 error_host = kMessageComponentNone) noexcept;
// Shrinks each section accessory that would leave its text column less than its minimum in a components region
// `available` wide (padded by each container around the section, which caps at 600): to that width, and a
// thumbnail to that square.
void message_component_limit_accessories(const MessageRichRecord& rich, MessageRichItemLayout* items,
                                         float available) noexcept;
// Structure hash: the tree shape and the root gap.
u64 message_component_structure(const MessageRichRecord* rich) noexcept;
// The gap between top-level components (V2 messages 8, legacy rows 6).
float message_component_root_gap(const MessageRichRecord* rich) noexcept;
UiLayoutStyle message_component_style(const MessageRichRecord& rich, u32 index,
                                     const MessageRichItemLayout& items) noexcept;

struct MessageComponentButtonColors {
    Color fill;
    Color hover;
    Color text;
    Color border;
};
MessageComponentButtonColors message_component_button_colors(const Theme& theme, u16 style,
                                                             bool disabled) noexcept;

// A Checkpoint card: its title over its stats in two columns, at most kMessageCheckpointCardWidth wide. Each cell is
// an icon (the top server's, game's or emoji's picture) beside the value over its caption. The spacing is the
// theme's; the height follows the number of stats and the note alone.
inline constexpr float kMessageCheckpointCardWidth = 432.0f;
inline constexpr float kMessageCheckpointIconExtent = 24.0f;
struct MessageCheckpointCell {
    UiRect icon;
    UiRect value;
    UiRect caption;
};
float message_checkpoint_card_height(u32 stats, bool note, const UiThemeScale& scale) noexcept;
// The title line of a card drawn in `card`: its icon and its text, and the note's line under the text as caption.
MessageCheckpointCell message_checkpoint_title(const UiRect& card, const UiThemeScale& scale) noexcept;
// The line under the title of a 2026 card shared as "Character", which has no stats (MaiCord draws no character);
// empty for every other card.
Utf8View message_checkpoint_note(u16 version, u32 stats) noexcept;
// The cell of the stat at `ordinal` (counted among the card's stats).
MessageCheckpointCell message_checkpoint_cell(const UiRect& card, u32 ordinal, const UiThemeScale& scale) noexcept;
u32 message_checkpoint_stat_count(const MessageRichRecord& rich, u32 card) noexcept;
// What the stat shows: "129h" or "45m" in voice, "131,390", "337d", a name, or ":name:" for a custom emoji.
// Returns its bytes, 0 when `output` is too small.
u32 message_checkpoint_stat_value(const MessageRichStore& store, const MessageRichComponent& stat,
                                  const Slice<char>& output) noexcept;
inline constexpr u32 kMessageCheckpointValueBytes = 416;
Utf8View message_checkpoint_stat_caption(u16 stat) noexcept;
// The icon a stat without a picture shows.
UiIcon message_checkpoint_stat_icon(u16 stat) noexcept;
// card_color_palette (the card's min_values) as theme colours: it tints the card's edge and its title icon, which
// carry no text. Without a palette the brand accent.
Color message_checkpoint_tint(const Theme& theme, u8 palette) noexcept;
} // namespace maicord
