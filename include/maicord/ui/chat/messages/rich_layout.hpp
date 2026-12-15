#pragma once

#include "maicord/media/core/asset_key.hpp"
#include "maicord/model/chat/message_rich_store.hpp"
#include "maicord/ui/core/geometry.hpp"

namespace maicord {
struct UiResolvedThemeStyles;

inline constexpr u32 kMessageRichAttachmentItemOffset = 0;
inline constexpr u32 kMessageRichEmbedItemOffset =
    kMessageRichAttachmentItemOffset + kGatewayMessageAttachmentMaximum;
inline constexpr u32 kMessageRichStickerItemOffset =
    kMessageRichEmbedItemOffset + kGatewayMessageEmbedMaximum;
inline constexpr u32 kMessageRichComponentItemOffset =
    kMessageRichStickerItemOffset + kGatewayMessageStickerMaximum;
inline constexpr u32 kMessageRichNoticeItemOffset =
    kMessageRichComponentItemOffset + kGatewayMessageComponentMaximum;
// Invite cards for discord.gg links in the content (coded links).
inline constexpr u32 kMessageInviteCardMaximum = 3;
inline constexpr u32 kMessageRichInviteItemOffset = kMessageRichNoticeItemOffset + 1u;
inline constexpr u32 kMessageRichItemMaximum = kMessageRichInviteItemOffset + kMessageInviteCardMaximum;
inline constexpr float kMessageInviteCardHeight = 106.0f;
inline constexpr float kMessageInviteCardMaximumWidth = 432.0f;
inline constexpr float kMessageInviteCardGap = 8.0f;
// Thread starter card below the reactions: name line and a metadata line.
inline constexpr float kMessageThreadCardGapDips = 6.0f;
inline constexpr float kMessageThreadCardHeightDips = 50.0f;
inline constexpr float kMessageThreadCardMaximumWidthDips = 432.0f;
inline constexpr float kMessageThreadCardPaddingDips = 12.0f;

struct MessageReactionLayoutMetrics {
    float button_height;
    float gap;
    float content_left_padding;
    float content_top_padding;
    float content_right_padding;
    float unicode_text_inset;
    float emoji_extent;
    float emoji_gap;
};

inline constexpr MessageReactionLayoutMetrics kDefaultMessageReactionLayoutMetrics{
    24.0f, 4.0f, 6.0f, 2.0f, 6.0f, 0.0f, 16.0f, 4.0f};
// The touch client (Android) shows Discord mobile's message look: its reaction pills and add pill, rounder cards and
// media, the date dividers and the thread card.
#if defined(__ANDROID__)
inline constexpr bool kMessageTouchDisplay = true;
#else
inline constexpr bool kMessageTouchDisplay = false;
#endif
// Discord's mobile reaction pills (PhoenixRE.md §5.1): a 20 emoji, 6 before the count (14 sp), inside 6 DIPs at the
// ends and 5 above and below, so 30 high (at least 40 wide, which one digit already passes), 4 apart both ways, radius
// kTouchMessageReactionRadius; on touch an add pill (an 18 smiley with 6 all round, kTouchMessageReactionAddWidth
// wide) ends a message's reactions.
inline constexpr MessageReactionLayoutMetrics kTouchMessageReactionLayoutMetrics{
    30.0f, 4.0f, 6.0f, 5.0f, 6.0f, 0.0f, 20.0f, 6.0f};
inline constexpr float kTouchMessageReactionAddWidth = 30.0f, kTouchMessageReactionAddGlyph = 18.0f,
                       kTouchMessageReactionRadius = 6.0f;

// A message's stickers: each a 160 DIP square at the
// content's start without a caption, 4 DIPs apart (the accessories' row gap),
// the group ending in the accessories' 2 DIP bottom padding.
struct MessageStickerLayoutMetrics {
    float extent;
    float gap;
    float trailing;

    constexpr float group_height(u32 count) const noexcept {
        return count ? static_cast<float>(count) * extent + static_cast<float>(count - 1) * gap + trailing : 0.0f;
    }
};

inline constexpr MessageStickerLayoutMetrics kDefaultMessageStickerLayoutMetrics{160.0f, 4.0f, 2.0f};

struct MessageRichLayout {
    float attachments;
    float embeds;
    float stickers;
    float components;
    float reactions;
    float notice;
    float thread;
    float invites;
    // The "(edited)" line of a message without text: after its accessories,
    // before its reactions. Zero for any message that shows the label inline.
    float edited;

    constexpr float total() const noexcept {
        return attachments + embeds + stickers + components + reactions + notice + thread + invites + edited;
    }
};

enum class MessageRichItemKind : u8 { attachment, embed, sticker, component, notice, poll, invite };

struct MessageInviteCardGeometry {
    UiRect card, header, icon, name, detail, button;
};
MessageInviteCardGeometry message_invite_card_geometry(const UiRect& item) noexcept;

struct MessageRichItemLayout {
    float heights[kMessageRichItemMaximum];
    float component_widths[kGatewayMessageComponentMaximum];
    float embed_media_tops[kGatewayMessageEmbedMaximum];
    float embed_media_widths[kGatewayMessageEmbedMaximum];
    float embed_media_heights[kGatewayMessageEmbedMaximum];
    float embed_widths[kGatewayMessageEmbedMaximum];
    // Author and footer rows, relative to the item's content top (the text
    // pass measures them; paint and media requests place the icons there).
    float embed_author_tops[kGatewayMessageEmbedMaximum];
    float embed_footer_tops[kGatewayMessageEmbedMaximum];
    // Measured width of the reply preview line (avatar gap excluded); paint
    // puts the trailing attachment/sticker/command/voice icon after it.
    float reply_width;
    // A plugin card at the start of the notice container, laid out and painted as an embed: where it starts (below
    // a truncation notice), how tall and how wide it is, 0 for none. The text pass measures it and paint draws it.
    float plugin_card_top, plugin_card_height, plugin_card_width;
    // Height of the group that holds the "(edited)" line; the text pass sets it.
    float edited_height;
};

// Reply preview: the text starts after the 16-DIP avatar and
// its 4-DIP margin; a trailing 20-DIP icon follows it 4 DIPs later.
inline constexpr float kMessageReplyTextInset = 20.0f;
inline constexpr float kMessageReplyIcon = 20.0f;
inline constexpr float kMessageReplyIconGap = 4.0f;
// A quoted join or app-subscription notice leads with a 12-DIP icon instead
// of the avatar, and its text follows after 4 DIPs.
inline constexpr float kMessageReplyLeadingIcon = 12.0f;
inline constexpr float kMessageReplyLeadingIconInset = 16.0f;
// The quoted author's name (and an interaction header's name and server tag)
// draw at this opacity of their colour, the rest of the preview at full.
inline constexpr float kMessageReplyAuthorOpacity = 0.64f;

inline constexpr float kMessageEmbedMaximumWidth = 520.0f;
inline constexpr float kMessageEmbedAccentWidth = 4.0f;
inline constexpr float kMessageEmbedContentInset = 16.0f; // card left to text (accent + 12)
inline constexpr float kMessageEmbedEndInset = 16.0f;
inline constexpr float kMessageEmbedTopInset = 2.0f;
inline constexpr float kMessageEmbedBlockGap = 8.0f;
inline constexpr float kMessageEmbedMediaGap = 16.0f;
inline constexpr float kMessageEmbedBottomInset = 16.0f;
inline constexpr float kMessageEmbedContainerInset = 16.0f;
inline constexpr float kMessageEmbedThumbnailExtent = 80.0f;
inline constexpr float kMessageEmbedThumbnailGap = 16.0f;
inline constexpr float kMessageEmbedAuthorIcon = 24.0f;
inline constexpr float kMessageEmbedFooterIcon = 20.0f;
inline constexpr float kMessageEmbedIconGap = 8.0f;
// The item rectangle includes this gap below the card.
inline constexpr float kMessageEmbedItemGap = 6.0f;
// A plain text line is at least this tall (one line until it is measured); a measured card is at least this wide.
inline constexpr float kMessageEmbedLineMinimum = 16.0f;
inline constexpr float kMessageEmbedMinimumWidth = 64.0f;
// Space above the first block's 8-DIP margin.
constexpr float message_rich_embed_top_inset(bool components) noexcept {
    return components ? kMessageEmbedContainerInset - kMessageEmbedBlockGap : kMessageEmbedTopInset;
}
constexpr float message_rich_embed_media_left(bool media_only) noexcept {
    return media_only ? 0.0f : kMessageEmbedContentInset;
}

struct MessageRichEmbedPlan {
    bool media_only;       // bare image/video/gifv without a card
    bool markdown;         // only rich embeds parse markdown; others show raw text
    bool description;      // image, video and gifv embeds hide their description
    bool fields;           // rich and poll_result embeds keep fields
    bool corner_thumbnail; // rich: no video; other types: no large media at all
    bool components;       // components embed: description at message size
};

struct MessageRichEmbedMediaSelection {
    const MessageRichEmbedMedia* media;
    Utf8View source;
    Utf8View fallback_source;
    MediaEmbedResource resource;
    MediaAttachmentFormat format;
    bool animated;
    bool provider;
    u32 start_seconds;
    const MessageRichEmbedMedia* playback_extent;
};

// "Chat" display settings (the text_and_images settings proto). Process
// wide like the hour cycle: layout, paint and media requests read one policy.
enum class MessageMediaAnimation : u8 { always, interaction, never };
enum class MessageSpoilerReveal : u8 { on_click, moderator, always };
struct MessageRichDisplay {
    bool attachment_media = true; // inline_attachment_media: previews, else file cards
    bool embed_media = true;      // inline_embed_media: link images and video
    bool embeds = true;
    bool reactions = true;
    MessageMediaAnimation gifs = MessageMediaAnimation::always;
    MessageMediaAnimation emoji = MessageMediaAnimation::always;
    MessageMediaAnimation stickers = MessageMediaAnimation::always;
    MessageSpoilerReveal spoilers = MessageSpoilerReveal::on_click;
    bool convert_emoticons = true;
    bool image_descriptions = false; // view_image_descriptions: an ALT badge on media with a description
};
constexpr bool message_rich_display_equal(const MessageRichDisplay& a, const MessageRichDisplay& b) noexcept {
    return a.attachment_media == b.attachment_media && a.embed_media == b.embed_media && a.embeds == b.embeds &&
           a.reactions == b.reactions && a.gifs == b.gifs && a.emoji == b.emoji && a.stickers == b.stickers &&
           a.spoilers == b.spoilers && a.convert_emoticons == b.convert_emoticons &&
           a.image_descriptions == b.image_descriptions;
}
// True when an animation should play: always, or while its message is
// hovered or focused in interaction mode. Paused media shows its first frame.
constexpr bool message_media_animates(MessageMediaAnimation mode, bool interacting) noexcept {
    return mode == MessageMediaAnimation::always || (mode == MessageMediaAnimation::interaction && interacting);
}
const MessageRichDisplay& message_rich_display() noexcept;
// The reaction pills' metrics: the touch client's or the desktop's.
constexpr const MessageReactionLayoutMetrics& message_reaction_metrics() noexcept {
    return kMessageTouchDisplay ? kTouchMessageReactionLayoutMetrics : kDefaultMessageReactionLayoutMetrics;
}
// Whether `rich`'s reactions end in the touch client's add pill.
inline bool message_rich_reaction_add(const MessageRichRecord& rich) noexcept {
    return kMessageTouchDisplay && message_rich_display().reactions && rich.reaction_count &&
           rich.reaction_count < kGatewayMessageReactionMaximum;
}
// Returns true when anything that changes row geometry changed.
bool message_rich_set_display(const MessageRichDisplay&) noexcept;

bool message_rich_embed_resource_select(const MessageRichStore&, const MessageRichEmbed&,
                                        MediaEmbedResource, MessageRichEmbedMediaSelection*) noexcept;
// The size of the corner thumbnail; zero when the embed shows none. `plan`: the embed's message_rich_embed_plan;
// `selected`, when given, receives the thumbnail's media for a nonzero size.
UiSize message_rich_embed_thumbnail_extent(const MessageRichStore&, const MessageRichEmbed&,
                                           float available_width) noexcept;
UiSize message_rich_embed_thumbnail_extent(const MessageRichStore&, const MessageRichEmbed&,
                                           const MessageRichEmbedPlan& plan, float available_width,
                                           MessageRichEmbedMediaSelection* selected = nullptr) noexcept;

// Card bounds inside the ThreadCard widget rectangle.
constexpr UiRect message_thread_card_rectangle(UiRect widget) noexcept {
    const float right = widget.left + kMessageThreadCardMaximumWidthDips;
    return {widget.left, widget.top + kMessageThreadCardGapDips, widget.right < right ? widget.right : right,
            widget.top + kMessageThreadCardGapDips + kMessageThreadCardHeightDips};
}
// Whether the record shows a thread starter card (a forwarded snapshot never does).
constexpr bool message_rich_has_thread_card(const MessageRichRecord& rich) noexcept {
    return rich.thread.id && !rich.forwarded_snapshot_child;
}
// "12 messages · 3 members · Archived"; returns bytes written (0 if nothing known).
u32 message_thread_card_detail(const MessageRichThread& thread, Slice<char> output) noexcept;

bool message_rich_layout_valid(const MessageRichLayout& layout) noexcept;
bool message_rich_layout_equal(const MessageRichLayout& left, const MessageRichLayout& right) noexcept;
bool message_rich_item_layout_valid(const MessageRichItemLayout& layout) noexcept;
bool message_rich_item_layout_equal(const MessageRichItemLayout& left,
                                    const MessageRichItemLayout& right) noexcept;

MediaAttachmentFormat message_rich_attachment_format(const MessageRichStore& store,
                                                     const MessageRichAttachment& attachment) noexcept;
// Discord flags an animated image IS_ANIMATED: a WebP with the flag plays as an animation, as an embed's does.
constexpr bool message_rich_attachment_animated(const MessageRichAttachment& attachment) noexcept {
    return (attachment.flags & kGatewayMediaAnimatedFlag) != 0;
}
// Media the official client offers to save as a favourite GIF (its star), by
// URL extension: an attachment with a size whose URL is a .gif, or a .webp/.avif
// Discord flags IS_ANIMATED (1 << 5). Embeds: a gifv, or the embed image (not a
// thumbnail or video) whose url (else proxy) is a .gif, or an IS_ANIMATED
// .webp/.avif.
bool message_rich_attachment_gif_favorite(const MessageRichStore& store,
                                          const MessageRichAttachment& attachment) noexcept;
bool message_rich_embed_gif_favorite(const MessageRichStore& store, const MessageRichEmbed& embed,
                                     const MessageRichEmbedMediaSelection& selected) noexcept;
// The preview size of an image or video attachment; zero when it shows no preview (a file or audio card).
UiSize message_rich_attachment_preview_extent(const MessageRichStore& store, const MessageRichAttachment& attachment,
                                              float available_width) noexcept;
bool message_rich_embed_media_select(const MessageRichStore& store, const MessageRichEmbed& embed,
                                     MessageRichEmbedMediaSelection* selection) noexcept;
Utf8View message_rich_embed_provider_label(const MessageRichStore&, const MessageRichEmbed&) noexcept;
// Explicit play intent; ordinary layout and prefetch continue using the poster.
bool message_rich_embed_playback_select(const MessageRichStore&, const MessageRichEmbed&,
                                       MessageRichEmbedMediaSelection*) noexcept;
// A provider video embed (not a GIFV) with a page: its poster carries the
// play-and-open pill, and the open control leads to that page.
bool message_rich_embed_open_pill(const MessageRichStore&, const MessageRichEmbed&) noexcept;
bool message_rich_embed_media_only(const MessageRichEmbed& embed) noexcept;

// Embeds that share a url (multi-photo posts: one card plus image-only embeds)
// merge into the first: later ones render nothing and their images join the
// first's gallery. Presentation only; stored data is unchanged. The gallery is the
// media block, two equal columns with images covering their tiles: image 1 left,
// 2 right, then 3 below 2 (three images) or 3 below 1 and 4 below 2 (four). Only
// the first kMessageEmbedGalleryDrawn images are drawn.
inline constexpr u32 kMessageEmbedGalleryDrawn = 4;
inline constexpr float kMessageEmbedGalleryHeight = 300.0f;
inline constexpr float kMessageEmbedGalleryGap = 4.0f;
struct MessageRichEmbedGallery {
    u8 members[kGatewayMessageEmbedMaximum]; // embed indices, host first when it has an image
    u8 count;
};
// First embed sharing `index`'s url (index itself when it is first or has none).
u32 message_rich_embed_merge_host(const MessageRichStore&, const MessageRichRecord&, u32 index) noexcept;
// The images of a host's gallery; false (count 0) when the host shows none: no
// merged image, media hidden, or a video (the video plays instead).
bool message_rich_embed_gallery(const MessageRichStore&, const MessageRichRecord&, u32 host,
                                MessageRichEmbedGallery*) noexcept;
// A gallery image: the embed's image, else an article/image thumbnail.
bool message_rich_embed_gallery_select(const MessageRichStore&, const MessageRichEmbed&,
                                       MessageRichEmbedMediaSelection*) noexcept;
// Tile `ordinal` (< kMessageEmbedGalleryDrawn) of a gallery of `count` images.
UiRect message_rich_embed_gallery_tile(const UiRect& gallery, u32 count, u32 ordinal) noexcept;
// Where embed `index` draws as a gallery tile: its host and ordinal; false when
// it is not a drawn gallery image.
struct MessageRichEmbedGalleryPlace {
    u32 host;
    u32 ordinal;
    u32 count;
};
bool message_rich_embed_gallery_place(const MessageRichStore&, const MessageRichRecord&, u32 index,
                                      MessageRichEmbedGalleryPlace*) noexcept;
// The media block of a laid-out embed (its own media, or the whole gallery).
UiRect message_rich_embed_media_rect(const MessageRichItemLayout&, u32 index, const UiRect& content,
                                     bool media_only) noexcept;
MessageRichEmbedPlan message_rich_embed_plan(const MessageRichStore& store, const MessageRichEmbed& embed) noexcept;
// Proxied author/footer icon URLs (empty when the embed shows none).
Utf8View message_rich_embed_author_icon(const MessageRichStore& store, const MessageRichEmbed& embed) noexcept;
Utf8View message_rich_embed_footer_icon(const MessageRichStore& store, const MessageRichEmbed& embed) noexcept;
// The icon beside a laid-out embed item's author line (footer false) or footer line, inside the item's content
// rectangle; empty when the line has no icon row. Callers check the icon URL.
UiRect message_rich_embed_icon_rect(const MessageRichItemLayout& layout, u32 index, const UiRect& content,
                                    bool footer) noexcept;
// Decoder for an author/footer icon URL (proxy URLs without an extension
// still serve PNG); part of the icon's URL-keyed media identity.
MediaAttachmentFormat message_rich_embed_icon_format(const Utf8View& url) noexcept;
UiRect message_rich_embed_thumbnail_rect(UiRect card, float width, float height, bool components) noexcept;
bool message_rich_embed_suppresses_content(const MessageRichStore& store, const MessageRichRecord& rich,
                                           Utf8View content) noexcept;
// The size of embed `index`'s media block: its gallery (`gallery` set) at most `gallery_width` wide, else its own
// media at most `media_width` wide; zero when it has none. The touch shell shows a provider video's poster (YouTube)
// as Discord's mobile client does: across the whole `media_width` at the poster's aspect, at most 300 high;
// presentation.cpp crops the picture to cover it. The layout estimate and the text pass both use this size.
UiSize message_rich_embed_media_size(const MessageRichStore& store, const MessageRichRecord& rich, u32 index,
                                     float gallery_width, float media_width, MessageRichEmbedGallery* gallery) noexcept;
float message_rich_reaction_button_width(const MessageRichReaction& reaction) noexcept;
float message_rich_reaction_layout_height(const MessageRichRecord& rich, float available_width,
                                          const ConstSlice<float>& intrinsic_widths = {}) noexcept;
MessageRichItemLayout message_rich_estimate_item_layout(const MessageRichStore* store,
                                                        const MessageRichRecord* rich,
                                                        float available_width,
                                                        const UiResolvedThemeStyles* = nullptr) noexcept;
// Writes the estimate straight into result (no by-value copy of the large struct).
void message_rich_fill_item_layout(const MessageRichStore* store, const MessageRichRecord* rich,
                                   float available_width, const UiResolvedThemeStyles* styles,
                                   MessageRichItemLayout& result) noexcept;
MessageRichLayout message_rich_aggregate_layout(const MessageRichRecord& rich,
                                                const MessageRichItemLayout& items, float available_width,
                                                const ConstSlice<float>& reaction_widths = {}) noexcept;
MessageRichLayout message_rich_measure_layout(const MessageRichStore* store, const MessageRichRecord* rich,
                                              float available_width,
                                              const UiResolvedThemeStyles* = nullptr) noexcept;

} // namespace maicord
