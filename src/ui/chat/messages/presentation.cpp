#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/ui/chat/messages/presentation.hpp"
#include "maicord/ui/chat/messages/reaction_presentation.hpp"
#include "maicord/ui/layout/scrollbar.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/chat/composer/attachment_actions.hpp"
#include "maicord/ui/voice/audio_presentation.hpp"
#include "maicord/ui/chat/polls/presentation.hpp"
#include "maicord/ui/chat/messages/component_layout.hpp"
#include "maicord/ui/chat/messages/component_media.hpp"
#include "maicord/ui/chat/messages/system_text.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "maicord/ui/plugins/slots.hpp"
#include "maicord/ui/chat/messages/unread_divider.hpp"
#include "maicord/ui/chat/messages/typing_indicator.hpp"
#include "maicord/model/guild/invite_card_cache.hpp"
#include "maicord/model/chat/message_poll_store.hpp"
#include "maicord/model/guild/scheduled_event_store.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/theme/styles.hpp"
#include "maicord/ui/voice/call_scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/text/timestamp_format.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

// The paint pass appends the commands of each visible row in each frame. The machine outliner of the size tier
// put calls in place of its short sequences, and the pass was 19 to 25 % slower with them.
#pragma clang attribute push([[clang::no_outline]], apply_to = function)

namespace maicord {
UiRect message_media_picture_rectangle(const MessageMediaCommand& command, u32 width, u32 height,
                                      bool playing_embed) noexcept {
    if (playing_embed || command.cover || command.kind == MessageMediaCommandKind::embed) {
        const auto fitted = ui_call_video_fit(command.rectangle, width, height, command.cover && !playing_embed);
        if (ui_rect_has_area(fitted)) return fitted;
    }
    return command.rectangle;
}
namespace {

// Fills the next command slot with the common fields and returns it (callers
// set what else applies), or null when the id or rectangle is unusable or the
// stream is full.
MessageMediaCommand* append_media(MessageMediaCommandStream* stream, u64 id, MessageMediaCommandKind kind, u8 format,
                                  bool animated, const UiRect& rectangle, const UiRect& clip,
                                  const UiWidgetReference& owner) noexcept {
    if (id == 0 || !ui_rect_has_area(rectangle) || stream->count >= stream->storage.count) return nullptr;
    MessageMediaCommand* command = &stream->storage[stream->count++];
    *command = MessageMediaCommand{id, rectangle, clip, owner, 0, kind, format, 0, 0, animated, false, false, false, 0, 0};
    return command;
}

MessageMediaCommand* append_embed_media(MessageMediaCommandStream* stream, const MessageRecord& record, u32 index,
                                        const MessageRichEmbedMediaSelection& selection, const UiRect& rectangle,
                                        const UiRect& clip, const UiWidgetReference& owner) noexcept {
    MessageMediaCommand* const command = append_media(stream, record.id, MessageMediaCommandKind::embed,
                                                      static_cast<u8>(selection.format), selection.animated,
                                                      rectangle, clip, owner);
    if (command) {
        command->message_revision = record.revision;
        command->embed_index = static_cast<u8>(index);
        command->embed_resource = static_cast<u8>(selection.resource);
    }
    return command;
}

const Color& tone_color(const Theme& theme, MessageSystemTone tone) noexcept {
    switch (tone) {
    case MessageSystemTone::positive: return theme.tokens.accent.success;
    case MessageSystemTone::negative: return theme.tokens.accent.danger;
    case MessageSystemTone::boost: return theme.syntax_keyword;
    case MessageSystemTone::accent: return theme.tokens.accent.brand;
    default: return theme.text_secondary;
    }
}

// Blocked explicit media keeps its box as a muted notice; the text pass adds
// the label. Obscured previews still draw (blurred by the media shader).
bool push_blocked(PaintStream* paint, const UiRect& rectangle, const Theme& theme) noexcept {
    return paint_stream_push_rounded_border(paint, rectangle, theme.surface_high, theme.tokens.border.subtle, theme.scale.radius_sm, 1.0f);
}

bool push_material(PaintStream* stream, const UiRect& rectangle, const Theme& theme, const Color& fill,
                   const Color& border, float radius, float border_width, UiBackgroundTier tier,
                   UiBackgroundBorderTone tone = UiBackgroundBorderTone::palette) noexcept {
    return ui_background_paint_surface(stream, rectangle, theme, fill, border, radius, border_width, .9f,
                                       UiBackgroundSurfaceMode::gradient, tier, tone);
}
// The card material: surface fill, interactive border, one DIP wide.
bool push_card(PaintStream* stream, const UiRect& rectangle, const Theme& theme, float radius,
               UiBackgroundTier tier) noexcept {
    return push_material(stream, rectangle, theme, theme.surface, theme.interactive, radius, 1.0f, tier);
}
bool push_outline_tint(PaintStream* paint, const UiRect& rectangle, const Theme& theme, float alpha) noexcept {
    const Color& outline = theme.tokens.emphasis.outline;
    return paint_stream_push(paint, rectangle,
                             ui_theme_color_alpha({outline.red, outline.green, outline.blue, 1}, alpha));
}

// An embed's chrome: the card material and the accent strip down its whole leading edge, following its corners.
bool push_embed_card(PaintStream* paint, const UiRect& card, const Theme& theme, const Color& accent) noexcept {
    // Discord's mobile cards round their corners by 16 dp.
    const float radius = kMessageTouchDisplay ? theme.scale.radius_xl : theme.scale.radius_sm;
    return push_card(paint, card, theme, radius, UiBackgroundTier::low) &&
           paint_stream_push_edge_strip(paint, card, kMessageEmbedAccentWidth, accent, radius);
}

// A plugin card is painted as an embed, where the text pass put it (the notice container's top plus the offset it
// recorded) and as tall and wide as it measured; the card's tone is the accent, else an embed's default accent.
bool append_plugin_card(const MessageScene& scene, const MessageSceneRowWidget& row, const MessageRecord& record,
                        const Theme& theme, const UiRect& row_clip, PaintStream* paint) noexcept {
    const float height = row.rich_item_layout.plugin_card_height;
    if (!(height > 0.0f)) return true;
    const auto* decoration = message_scene_plugin_decoration(scene, record.id, record.revision);
    if (!decoration || !decoration->has_card || decoration->visibility != ui_plugin_render_normal)
        return true;
    const UiLayoutNode* notice = message_scene_layout_node(scene, row.notice);
    if (!notice) return false;
    const UiRect region = notice->content_rectangle;
    const float top = region.top + row.rich_item_layout.plugin_card_top;
    const float width = row.rich_item_layout.plugin_card_width;
    const UiRect card{region.left, top,
                      minimum(region.right, region.left + (width > 0.0f ? width : kMessageEmbedMaximumWidth)),
                      top + height};
    if (!ui_rect_intersects(card, row_clip)) return true;
    const u8 tone = decoration->card.tone;
    return push_embed_card(paint, card, theme,
                           tone ? ui_icon_role_color(theme, ui_plugin_slot_role(tone)) : theme.interactive);
}

// Invite card chrome and the server icon (fetched by URL like profile art).
bool append_invite_cards(const MessageScene& scene, const MessageSceneRowWidget& row, const MessageRecord& record,
                         const Theme& theme, const UiRect& row_clip, PaintStream* paint,
                         MessageMediaCommandStream* media) noexcept {
    InviteLink links[kMessageInviteCardMaximum];
    const u32 count = minimum<u32>(row.invite_item_count,
                                   message_scene_invite_codes(scene, record, {links, kMessageInviteCardMaximum}));
    for (u32 i = 0; i < count; ++i) {
        const UiWidgetHandle item_widget = message_scene_rich_item_widget(row, MessageSceneRichItemKind::invite, i);
        const UiLayoutNode* node = message_scene_layout_node(scene, item_widget);
        if (!node) return false;
        const auto geometry = message_invite_card_geometry(node->rectangle);
        if (!ui_rect_intersects(geometry.card, row_clip)) continue;
        const UiWidgetReference owner{&scene.widgets, item_widget};
        const UiRect glyph{geometry.icon.left + 13.0f, geometry.icon.top + 13.0f,
                           geometry.icon.right - 13.0f, geometry.icon.bottom - 13.0f};
        // The card's cover or guild icon is media keyed by its URL; the View or Join button follows it.
        char url[192];
        u32 url_bytes = 0;
        const Color* button = nullptr;
        if (invite_link_event(links[i])) {
            const ScheduledEvent* event = scene.scheduled_events
                                              ? scheduled_event_store_find(*scene.scheduled_events, links[i].event_id)
                                              : nullptr;
            if (!push_card(paint, geometry.card, theme, 8.0f, UiBackgroundTier::high) ||
                !paint_stream_push_rounded(paint, geometry.icon, theme.surface_high, 12.0f))
                return false;
            url_bytes = event ? message_event_cover_url(*event, {url, sizeof(url)}) : 0;
            if (!url_bytes && !ui_icon_paint(paint, UiIcon::calendar, glyph,
                                             event && event->status == ScheduledEventStatus::active
                                                 ? theme.tokens.accent.success
                                                 : theme.text_secondary))
                return false;
            if (event) button = event->interested ? &theme.interactive : &theme.tokens.accent.brand;
        } else {
            const InviteCardEntry* entry =
                scene.invite_cards
                    ? invite_card_cache_find(*scene.invite_cards, {links[i].code, links[i].code_bytes})
                    : nullptr;
            const bool known = entry && entry->invite.guild_id;
            if (!push_card(paint, geometry.card, theme, 8.0f, UiBackgroundTier::high) ||
                !paint_stream_push_rounded(paint, geometry.icon, theme.surface_high, 16.0f))
                return false;
            if (!known) {
                if (!ui_icon_paint(paint,
                                   entry && entry->state == InviteCardState::invalid ? UiIcon::circle_x
                                                                                      : UiIcon::guild,
                                   glyph, theme.text_secondary))
                    return false;
                continue;
            }
            url_bytes = message_invite_icon_url(entry->invite, {url, sizeof(url)});
            button = entry->joined ? &theme.interactive : &theme.tokens.accent.success;
        }
        if (url_bytes) {
            const MediaAssetKey key = message_component_media_key(hash64_words(kHash64Seed, url, url_bytes),
                                                                  MediaAttachmentFormat::png);
            if (!append_media(media, key.id, MessageMediaCommandKind::component,
                              static_cast<u8>(MediaAttachmentFormat::png), false, geometry.icon, row_clip, owner))
                return false;
        }
        if (button && !paint_stream_push_rounded(paint, geometry.button, *button, 4.0f)) return false;
    }
    return true;
}

// The rare, stack-heavy parts of a row stay out of append_row's frame, which
// every painted row enters.
__declspec(noinline) bool append_system_glyph(const MessageScene& scene, const MessageRecord& record,
                                              const UiLayoutNode& avatar, const UiLayoutNode& body,
                                              const Theme& theme, PaintStream* paint) noexcept {
    // System rows: a tinted glyph centred in the avatar gutter, on the first
    // text line.
    const MessageRichRecord* system_rich =
        scene.timeline->rich_store ? message_rich_store_find(*scene.timeline->rich_store, record.id) : nullptr;
    MessageSystemTextInput input{};
    input.type = record.type;
    input.message_id = record.id;
    if (system_rich && system_rich->message_revision == record.revision) {
        input.call_present = system_rich->system.call_present;
        input.call_ended = system_rich->system.call_ended;
        input.call_participated = system_rich->system.call_participated;
        input.same_user = system_rich->system.target_user_id == record.author_id;
    }
    char storage[kMessageSystemTextMaximumBytes];
    MessageSystemText system{};
    if (!message_system_text_build(input, {storage, sizeof(storage)}, &system)) return true;
    const float extent = 18.0f;
    const float center = (avatar.rectangle.left + avatar.rectangle.right) * 0.5f;
    const float top = body.content_rectangle.top + 2.0f;
    const UiRect glyph{center - extent * 0.5f, top, center + extent * 0.5f, top + extent};
    return ui_icon_paint(paint, system.icon, glyph, tone_color(theme, system.tone));
}

__declspec(noinline) bool append_poll(const MessageScene& scene, const MessageSceneRowWidget& row,
                                      const Theme& theme, const UiRect& row_clip, PaintStream* paint,
                                      MessageMediaCommandStream* media) noexcept {
    UiPollAnswer answers[kUiPollMaximumAnswers];
    UiPollProjection poll{};
    const UiWidgetReference owner{&scene.widgets, row.poll};
    const UiPollStyle poll_style = ui_theme_poll_style(scene.theme_styles);
    if (row.poll_unavailable) {
        const auto* node = message_scene_layout_node(scene, row.poll);
        if (!node || !push_card(paint,
                                {node->rectangle.left, node->rectangle.top,
                                 minimum(node->rectangle.right, node->rectangle.left + poll_style.maximum_width),
                                 node->rectangle.top + row.poll_height -
                                     ui_theme_metrics(scene.theme_styles).message_rich_gap},
                                theme, ui_theme_metrics(scene.theme_styles).control_radius,
                                UiBackgroundTier::high))
            return false;
    } else if (!message_scene_poll_projection(scene, row, theme, {answers, kUiPollMaximumAnswers}, &poll) ||
               !ui_poll_controls_paint(poll, poll_style, row_clip, theme, owner, paint))
        return false;
    for (u32 i = 0; i < poll.state.answers.count; ++i) {
        const auto& answer = poll.state.answers[i];
        if (answer.emoji_id &&
            !append_media(media, answer.emoji_id, MessageMediaCommandKind::custom_emoji, 0, answer.emoji_animated,
                          poll.geometry.answers[i].emoji, row_clip, owner))
            return false;
    }
    return true;
}

// A Checkpoint card: the card, its palette's edge, the title icon, and each stat's picture (the top server's or game's
// icon, a custom emoji) or icon, in the cells of the text pass.
__declspec(noinline) bool paint_checkpoint_card(const MessageRichStore& store, const MessageRichRecord& rich,
                                                u32 index, const UiRect& card, const Theme& theme,
                                                const UiRect& row_clip, const UiWidgetReference& owner,
                                                PaintStream* paint, MessageMediaCommandStream* media) noexcept {
    const u8 palette = rich.components[index].min_values;
    const Color tint = message_checkpoint_tint(theme, palette);
    const float radius = kMessageTouchDisplay ? theme.scale.radius_xl : theme.scale.radius_md;
    if (!push_card(paint, card, theme, radius, UiBackgroundTier::low) ||
        (palette && !paint_stream_push_edge_strip(paint, card, kMessageEmbedAccentWidth, tint, radius)) ||
        !ui_icon_paint(paint, UiIcon::trophy, message_checkpoint_title(card, theme.scale).icon, tint))
        return false;
    u32 ordinal = 0;
    for (u32 i = index + 1; i < rich.component_count; ++i) {
        const MessageRichComponent& stat = rich.components[i];
        if (stat.parent != index || stat.type != gateway_component_checkpoint_stat) continue;
        const UiRect icon = message_checkpoint_cell(card, ordinal++, theme.scale).icon;
        if (!ui_rect_intersects(icon, row_clip)) continue;
        char url[192];
        const u32 url_bytes = message_checkpoint_icon_url(store, stat, {url, sizeof(url)});
        bool drawn;
        if (url_bytes) {
            const MediaAssetKey key = message_component_media_key(hash64_words(kHash64Seed, url, url_bytes),
                                                                  MediaAttachmentFormat::png);
            drawn = paint_stream_push_rounded(paint, icon, theme.surface_high, theme.scale.radius_sm) &&
                    append_media(media, key.id, MessageMediaCommandKind::component,
                                 static_cast<u8>(MediaAttachmentFormat::png), false, icon, row_clip, owner);
        } else if (stat.style == gateway_checkpoint_top_emoji && stat.emoji_id) {
            drawn = append_media(media, stat.emoji_id, MessageMediaCommandKind::custom_emoji, 0, false, icon,
                                 row_clip, owner);
        } else {
            drawn = ui_icon_paint(paint, message_checkpoint_stat_icon(stat.style), icon, theme.text_secondary);
        }
        if (!drawn) return false;
    }
    return true;
}

__declspec(noinline) bool paint_audio_attachment(const MessageRichStore& store, const MessageRichAttachment& attachment,
                                                 const MessageRichRecord& rich, const UiRect& card,
                                                 const UiRect& row_clip, const Theme& theme,
                                                 const UiAudioControlsStyle& style, const UiWidgetReference& owner,
                                                 PaintStream* paint) noexcept {
    u8 waveform[kUiAudioWaveformMaximum]; // only the decoded prefix is read
    UiAudioControlsProjection projection; // ui_audio_attachment_project resets it before it returns true
    return ui_audio_attachment_project(store, attachment, rich.message_id, rich.message_revision,
                                       message_rich_record_voice(rich), card, theme, {waveform, sizeof(waveform)},
                                       &projection) &&
           ui_audio_controls_paint(projection, style, row_clip, theme, owner, paint);
}

// `hovered` is the row under the pointer (message_scene_resolve of the hovered widget), resolved once a build.
bool append_row(const MessageScene& scene, const MessageSceneRowWidget& row, const Theme& theme,
                PaintStream* paint, MessageMediaCommandStream* media,
                const MessageSceneRowWidget* hovered) noexcept {
    if (row.redacted || scene.content_gated) return true;
    const UiLayoutNode* avatar = message_scene_layout_node(scene, row.avatar);
    const UiLayoutNode* body = message_scene_layout_node(scene, row.body);
    const UiLayoutNode* reply = message_scene_layout_node(scene, row.reply);
    const UiLayoutNode* row_layout = message_scene_layout_node(scene, row.widget);
    if ((!row.forwarded_snapshot && !avatar) || !body || !reply || !row_layout) return false;
    const UiRect row_clip = ui_rect_intersection(scene.viewport, row_layout->rectangle);
    if (!ui_rect_has_area(row_clip)) return true;
    const UiRect message_rectangle = message_scene_message_rectangle(scene, row);
    const UiRect divider = message_scene_unread_divider_rectangle(scene, row);
    if (ui_rect_has_area(divider) &&
        !ui_unread_divider_paint(paint, divider, theme, scene.pixel_scale))
        return false;
    if (!row.forwarded_snapshot && hovered == &row) {
        Color hover_fill = theme.surface;
        hover_fill.alpha = 0.55f;
        if (ui_background_active(theme)) hover_fill = ui_background_hover_color(theme, theme.surface, .10f);
        if (!paint_stream_push(paint, message_rectangle, hover_fill)) return false;
    }
    const MessageRecord* record = message_store_resolve(*scene.timeline->store, row.message);
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's date divider: two hairlines 16 inside the row's ends, 8 clear of the centred date.
    if (const UiRect date = message_scene_date_divider_rectangle(scene, row); record && ui_rect_has_area(date)) {
        char text[48];
        const TimestampFormatResult label = format_long_date(record->timestamp_ms / 1'000u, {text, sizeof(text)});
        const float middle = (date.left + date.right) * .5f, y = (date.top + date.bottom) * .5f,
                    half = message_scene_date_label_width(label.bytes) * .5f + 8.0f, left = date.left + 16.0f,
                    right = date.right - 16.0f;
        const Color line = ui_touch_table_colors(theme).divider;
        if (!paint_stream_push(paint, {left, y - .5f, maximum(left, middle - half), y + .5f}, line) ||
            !paint_stream_push(paint, {minimum(right, middle + half), y - .5f, right, y + .5f}, line))
            return false;
    }
#endif
    if (!row.forwarded_snapshot && record) {
        if (scene.highlight_message_id == record->id && scene.highlight_level > 0.0f &&
            !push_outline_tint(paint, message_rectangle, theme, kMessageSceneHighlightAlpha * scene.highlight_level))
            return false;
        if ((record->flags & kMessageSceneEphemeralFlag) != 0 &&
            !push_outline_tint(paint, message_rectangle, theme, kMessageSceneEphemeralAlpha))
            return false;
        if ((record->presentation_flags & message_presentation_mentions_current_user) != 0) {
            const UiRect edge{message_rectangle.left, message_rectangle.top, message_rectangle.left + 2.0f,
                              message_rectangle.bottom};
            if (!paint_stream_push(paint, message_rectangle, theme.tokens.mention.background) ||
                !paint_stream_push(paint, edge, theme.tokens.mention.bar))
                return false;
        }
#if defined(MAICORD_TOUCH_SHELL)
        // The message the composer replies to, on a phone (capture 31): its whole row, reply line included, in 15% of
        // the accent.
        if (scene.reply_target_id == record->id) {
            Color tint = theme.accent;
            tint.alpha *= .15f;
            if (!paint_stream_push(paint, message_rectangle, tint)) return false;
        }
#endif
    }
    if (message_scene_avatar_visible(scene, row) &&
        !paint_stream_push_rounded(paint, avatar->rectangle, theme.avatar_placeholder,
                                   ui_rect_width(avatar->rectangle) * 0.5f))
        return false;
    if (!row.forwarded_snapshot && record && message_type_is_system(record->type) &&
        !append_system_glyph(scene, *record, *avatar, *body, theme, paint))
        return false;

    const MessageRichStore* rich_store = scene.timeline->rich_store;
    if (!row.forwarded_snapshot && row.poll_content_revision &&
        !append_poll(scene, row, theme, row_clip, paint, media))
        return false;
    const MessageRichRecord* rich =
        record && rich_store
            ? (row.forwarded_snapshot ? message_rich_store_snapshot(*rich_store, record->id)
                                      : message_rich_store_find(*rich_store, record->id))
            : nullptr;
    if (rich && rich->message_revision != record->revision) rich = nullptr;
    // A plugin-collapsed row has no rich widgets (see the scene's row_rich).
    if (rich && !row.forwarded_snapshot &&
        message_scene_plugin_visibility(scene, *record) != ui_plugin_render_normal)
        rich = nullptr;
    if (!row.forwarded_snapshot && record && row.invite_item_count &&
        !append_invite_cards(scene, row, *record, theme, row_clip, paint, media))
        return false;
    if (!row.forwarded_snapshot && record && !append_plugin_card(scene, row, *record, theme, row_clip, paint))
        return false;
    // A rich record comes from the message record, so the rest of the row has both. The caller marks the commands
    // of a forwarded snapshot as snapshot commands.
    if (!rich) return true;

    // A non-forwarded row's rich record is the outer one already found above.
    const MessageMediaPolicyResult media_policy = message_scene_media_policy(
        scene, message_media_owner(*record, row.forwarded_snapshot ? message_rich_store_find(*rich_store, record->id) : rich));
    // A compact quoted line starts a reply indent right of the name column.
    const float text_left = body->content_rectangle.left + message_scene_reply_indent(scene);
    if (row.forwarded_snapshot) {
        const UiRect edge{row_layout->rectangle.left, row_layout->rectangle.top,
                          row_layout->rectangle.left + 3, row_layout->rectangle.bottom};
        const UiRect glyph{reply->rectangle.left, reply->rectangle.top + 1, reply->rectangle.left + 18,
                           reply->rectangle.top + 19};
        if (!push_card(paint, row_layout->rectangle, theme, 8, UiBackgroundTier::low) ||
            !paint_stream_push_rounded(paint, edge, ui_background_line_color(theme), 1) ||
            !ui_icon_paint(paint, UiIcon::forwarded, glyph, theme.text_secondary))
            return false;
    }
    if (!row.forwarded_snapshot && message_rich_has_header(*rich)) {
        const float reference_extent = 16.0f;
        const float reference_top = reply->rectangle.top + 1.0f;
        const UiRect reference_avatar{text_left, reference_top, text_left + reference_extent,
                                      reference_top + reference_extent};
        const float connector_y = reference_top + reference_extent * 0.5f;
        const float connector_x = (avatar->rectangle.left + avatar->rectangle.right) * 0.5f;
        // The clickable spine of a hovered quote takes the interactive tone.
        const Color line = scene.header_hover_message_id == record->id && scene.header_hover_target == kMessageHoverQuote
                               ? theme.text_secondary
                               : ui_background_line_color(theme);
        const auto& reference = rich->reference;
        const MessageReplyLeading leading = message_rich_reply_leading(reference);
        // The spine bends round a 6-DIP corner: a bordered rounded rectangle
        // larger than the spine, of which only the top-left corner shows.
        const UiRect spine_clip{connector_x - 1.0f, connector_y - 1.0f, reference_avatar.left - 3.0f,
                                avatar->rectangle.top + 3.0f};
        bool painted = paint_stream_push_clip(paint, spine_clip) &&
                       paint_stream_push_rounded_border(
                           paint, {spine_clip.left, spine_clip.top, spine_clip.right + 24.0f, spine_clip.bottom + 24.0f},
                           Color{}, line, 6.0f, 2.0f);
        painted = paint_stream_pop_clip(paint) && painted;
        if (!painted) return false;
        if (leading == MessageReplyLeading::avatar) {
            // The compact display, and a quote that is gone or not loaded, show
            // the reply arrow on a dark badge in the avatar's place; the
            // avatar media pass skips them.
            const bool badge = scene.display.compact || (reference.state != GatewayMessageReferenceState::available &&
                                                         reference.state != GatewayMessageReferenceState::none);
            if (!paint_stream_push_rounded(paint, reference_avatar,
                                           badge ? theme.base_lowest : theme.avatar_placeholder,
                                           reference_extent * 0.5f))
                return false;
            if (badge) {
                const float arrow = 10.0f;
                const float inset = (reference_extent - arrow) * 0.5f;
                if (!ui_icon_paint(paint, UiIcon::reply,
                                   {reference_avatar.left + inset, reference_avatar.top + inset,
                                    reference_avatar.left + inset + arrow, reference_avatar.top + inset + arrow},
                                   theme.text_primary))
                    return false;
            }
        } else {
            // The poll chart fills the avatar slot; the join arrow and ticket are 12 DIPs.
            const float size = message_reply_leading_small(leading) ? kMessageReplyLeadingIcon : reference_extent;
            const float inset = (reference_extent - size) * 0.5f;
            const UiRect mark{reference_avatar.left, reference_avatar.top + inset, reference_avatar.left + size,
                              reference_avatar.top + inset + size};
            const UiIcon icon = leading == MessageReplyLeading::join_arrow ? UiIcon::arrow_right
                                : leading == MessageReplyLeading::ticket   ? UiIcon::tag
                                                                           : UiIcon::poll;
            if (!ui_icon_paint(paint, icon, mark,
                               leading == MessageReplyLeading::join_arrow ? theme.tokens.text.positive
                                                                          : theme.text_primary))
                return false;
        }
        // Trailing reply icon (attachment/embed image, sticker, command, voice
        // message), 4 DIPs after the measured preview text.
        const float reply_width = row.rich_item_layout.reply_width;
        if (reference.state == GatewayMessageReferenceState::available && reply_width > 0.0f) {
            const bool text_empty = !reference.content.bytes;
            const bool poll = (reference.content_flags & gateway_reference_summary) ||
                              (text_empty && scene.polls &&
                               message_poll_store_find(*scene.polls->store, reference.message_id));
            const MessageReplyIcon kind =
                message_rich_reply_icon(reference.content_flags, reference.message_type, text_empty, poll);
            const UiIcon icon = kind == MessageReplyIcon::sticker   ? UiIcon::sticker
                                : kind == MessageReplyIcon::command ? UiIcon::command
                                : kind == MessageReplyIcon::voice   ? UiIcon::mic
                                                                    : UiIcon::image;
            const float icon_left = text_left + kMessageReplyTextInset + reply_width + kMessageReplyIconGap;
            const float icon_top = reference_top + reference_extent * 0.5f - kMessageReplyIcon * 0.5f;
            const UiRect glyph{icon_left, icon_top, icon_left + kMessageReplyIcon, icon_top + kMessageReplyIcon};
            if (kind != MessageReplyIcon::none &&
                ui_rect_intersects(glyph, row_clip) &&
                !ui_icon_paint(paint, icon, glyph, theme.text_primary))
                return false;
        }
    }

    for (u32 index = 0; index < rich->attachment_count; ++index) {
        const UiWidgetHandle item_widget =
            message_scene_rich_item_widget(row, MessageSceneRichItemKind::attachment, index);
        const UiLayoutNode* item_layout = message_scene_layout_node(scene, item_widget);
        if (!item_layout) return false;
        const UiWidgetReference owner{&scene.widgets, item_widget};
        const float left = item_layout->rectangle.left;
        const float top = item_layout->rectangle.top;
        const MessageRichAttachment& attachment = rich->attachments[index];
        const MediaAttachmentFormat format = message_rich_attachment_format(*rich_store, attachment);
        const UiAudioControlsStyle audio_style = ui_theme_audio_style(scene.theme_styles);
        const float audio_height =
            message_rich_attachment_audio_supported(*rich_store, attachment)
                ? ui_audio_card_height(audio_style, ui_rect_width(item_layout->content_rectangle),
                                       message_rich_record_voice(*rich))
                : 0.f;
        if (audio_height > 0) {
            const auto card = UiRect{item_layout->content_rectangle.left, top,
                                     item_layout->content_rectangle.right, top + audio_height};
            if (!ui_rect_intersects(card, row_clip)) continue;
            if (!paint_audio_attachment(*rich_store, attachment, *rich, card, row_clip, theme, audio_style, owner,
                                        paint))
                return false;
        } else if (const UiSize extent = message_rich_attachment_preview_extent(
                       *rich_store, attachment, ui_rect_width(item_layout->content_rectangle));
                   extent.width > 0.0f) {
            const UiRect preview{left, top, left + extent.width, top + extent.height};
            const u64 reveal_key = message_media_reveal_key(rich->message_id, MessageMediaSource::attachment, index,
                                                            row.forwarded_snapshot);
            const MessageMediaObscure obscure = message_scene_media_obscure(
                scene, media_policy, rich->message_id, reveal_key,
                message_rich_attachment_spoiler(*rich_store, attachment),
                message_rich_attachment_explicit(attachment));
            if (message_media_obscure_notice(obscure)) {
                if (!push_blocked(paint, preview, theme)) return false;
                continue;
            }
            // On touch an attachment rounds 16, as its picture (renderer_layout_media.cpp) and Discord mobile's media.
            if (!paint_stream_push_rounded(paint, preview, theme.surface_high,
                                           kMessageTouchDisplay ? theme.scale.radius_xl : theme.scale.radius_md))
                return false;
            MessageMediaCommand* const command =
                append_media(media, attachment.id, MessageMediaCommandKind::attachment, static_cast<u8>(format),
                             message_rich_attachment_animated(attachment), preview, row_clip, owner);
            if (!command) return false;
            const bool visible = obscure == MessageMediaObscure::none;
            // A video without a decoder keeps its box but loses its play control: the text pass labels it.
            command->ordinary_video = format == MediaAttachmentFormat::mp4 && visible &&
                                      message_media_unplayable(scene.media_unplayable, reveal_key) ==
                                          MessageMediaUnplayable::none;
            command->obscure = static_cast<u8>(obscure);
            command->gif = message_rich_attachment_gif_favorite(*rich_store, attachment) && visible;
        } else {
            const UiRect card{left, top, minimum(item_layout->rectangle.right, left + 420.0f), top + 36.0f};
            const UiRect icon{left + 8.0f, top + 8.0f, left + 28.0f, top + 28.0f};
            if (!push_card(paint, card, theme, ui_theme_metrics(scene.theme_styles).control_radius,
                           UiBackgroundTier::high) ||
                !paint_stream_push_rounded(paint, icon, theme.tokens.emphasis.fill, 4.0f) ||
                (!scene.result_cards &&
                 !ui_attachment_save_paint(paint, owner, ui_attachment_save_rectangle(card, true), row_clip,
                                           theme, true))) {
                return false;
            }
        }
    }

    for (u32 index = 0; message_rich_display().embeds && index < rich->embed_count; ++index) {
        const UiWidgetHandle item_widget =
            message_scene_rich_item_widget(row, MessageSceneRichItemKind::embed, index);
        const UiLayoutNode* item_layout = message_scene_layout_node(scene, item_widget);
        if (!item_layout) return false;
        const UiWidgetReference owner{&scene.widgets, item_widget};
        // A merged embed draws nothing; its image is a tile of the first's gallery.
        if (message_rich_embed_merge_host(*rich_store, *rich, index) != index) continue;
        const float left = item_layout->rectangle.left;
        const float top = item_layout->rectangle.top;
        const float bottom = maximum(top, item_layout->rectangle.bottom - kMessageEmbedItemGap);
        const float measured_width = row.rich_item_layout.embed_widths[index];
        const UiRect card{left, top,
                          minimum(item_layout->rectangle.right,
                                  left + (measured_width > 0 ? measured_width : kMessageEmbedMaximumWidth)),
                          bottom};
        const MessageRichEmbed& embed = rich->embeds[index];
        // Embed colors are RGB payload data, not a request for the theme accent.
        // Explicit black (color = 0) is distinct from an absent color.
        const Color accent_color = embed.has_color ? color_from_rgb24(embed.color) : theme.interactive;
        const MessageRichEmbedPlan plan = message_rich_embed_plan(*rich_store, embed);
        const bool media_only = plan.media_only;
        if (!media_only && !push_embed_card(paint, card, theme, accent_color)) return false;
        MessageRichEmbedMediaSelection selected{};
        const UiSize thumb_extent = message_rich_embed_thumbnail_extent(
            *rich_store, embed, plan, maximum(1.f, ui_rect_width(card) - kMessageEmbedContentInset - kMessageEmbedEndInset),
            &selected);
        if (thumb_extent.width > 0.0f) {
            const UiRect thumb = message_rich_embed_thumbnail_rect(
                card, thumb_extent.width, thumb_extent.height, embed.type == GatewayMessageEmbedType::components);
            if (!append_embed_media(media, *record, index, selected, thumb, row_clip, owner)) return false;
        }
        // Author and footer icons: round, fetched by proxied URL like other
        // URL-keyed message images.
        const Utf8View icon_urls[2]{message_rich_embed_author_icon(*rich_store, embed),
                                    message_rich_embed_footer_icon(*rich_store, embed)};
        for (u32 icon = 0; icon < 2; ++icon) {
            const UiRect rectangle =
                message_rich_embed_icon_rect(row.rich_item_layout, index, item_layout->content_rectangle, icon != 0);
            if (!ui_rect_has_area(rectangle) || !icon_urls[icon].bytes) continue;
            const MediaAttachmentFormat format = message_rich_embed_icon_format(icon_urls[icon]);
            const MediaAssetKey key = message_component_media_key(
                hash64_words(kHash64Seed, icon_urls[icon].data, icon_urls[icon].bytes), format);
            MessageMediaCommand* const command = append_media(media, key.id, MessageMediaCommandKind::component,
                                                              static_cast<u8>(format), false, rectangle, row_clip,
                                                              owner);
            if (!command) return false;
            command->tile_radius = static_cast<u8>(ui_rect_width(rectangle) * 0.5f);
        }
        const float media_width = row.rich_item_layout.embed_media_widths[index];
        const float media_height = row.rich_item_layout.embed_media_heights[index];
        MessageRichEmbedGallery gallery{};
        if (media_width > 0.0f && media_height > 0.0f &&
            message_rich_embed_gallery(*rich_store, *rich, index, &gallery)) {
            const UiRect block = message_rich_embed_media_rect(row.rich_item_layout, index,
                                                               item_layout->content_rectangle, media_only);
            for (u32 tile = 0; tile < gallery.count && tile < kMessageEmbedGalleryDrawn; ++tile) {
                const u32 member = gallery.members[tile];
                const UiRect cell = message_rich_embed_gallery_tile(block, gallery.count, tile);
                const auto obscure = message_scene_media_obscure(
                    scene, media_policy, record->id,
                    message_media_reveal_key(record->id, MessageMediaSource::embed, member,
                                             row.forwarded_snapshot),
                    false, message_rich_embed_explicit(rich->embeds[member]));
                if (message_media_obscure_notice(obscure)) {
                    if (!push_blocked(paint, cell, theme)) return false;
                    continue;
                }
                if (!paint_stream_push(paint, cell, theme.surface_high)) return false;
                MessageRichEmbedMediaSelection image{};
                if (!message_rich_embed_gallery_select(*rich_store, rich->embeds[member], &image)) continue;
                MessageMediaCommand* const command =
                    append_embed_media(media, *record, member, image, cell, row_clip, owner);
                if (!command) return false;
                command->obscure = static_cast<u8>(obscure);
                command->cover = 1;
            }
        } else if (media_width > 0.0f && media_height > 0.0f &&
            message_rich_embed_media_select(*rich_store, rich->embeds[index], &selected)) {
            const float media_top =
                item_layout->content_rectangle.top + row.rich_item_layout.embed_media_tops[index];
            const float media_left = item_layout->content_rectangle.left + message_rich_embed_media_left(media_only);
            const UiRect preview{media_left, media_top, media_left + media_width, media_top + media_height};
            const u64 reveal_key =
                message_media_reveal_key(record->id, MessageMediaSource::embed, index, row.forwarded_snapshot);
            const MessageMediaObscure obscure = message_scene_media_obscure(
                scene, media_policy, record->id, reveal_key, false, message_rich_embed_explicit(embed));
            if (message_media_obscure_notice(obscure)) {
                if (!push_blocked(paint, preview, theme)) return false;
                continue;
            }
            MessageRichEmbedMediaSelection playback{};
            const bool playable = message_rich_embed_playback_select(*rich_store, embed, &playback);
            // Behind a touch poster the slot rounds as its picture does (a video's control radius), behind other touch
            // media 16, as the picture (renderer_layout_media.cpp).
            const bool poster =
                kMessageTouchDisplay && playable && playback.provider && embed.type != GatewayMessageEmbedType::gifv;
            if (!paint_stream_push_rounded(paint, preview, theme.surface_high,
                                           poster                 ? ui_theme_metrics(theme.styles).control_radius
                                           : kMessageTouchDisplay ? theme.scale.radius_xl
                                                                  : 4.0f))
                return false;
            MessageMediaCommand* const command =
                append_embed_media(media, *record, index, selected, preview, row_clip, owner);
            if (!command) return false;
            const bool visible = obscure == MessageMediaObscure::none;
            command->ordinary_video = playable && embed.type != GatewayMessageEmbedType::gifv && visible &&
                                      message_media_unplayable(scene.media_unplayable, reveal_key) ==
                                          MessageMediaUnplayable::none;
            // The open pill's test (message_rich_embed_open_pill) on the playback selection made above.
            command->open_link = command->ordinary_video && embed.url.bytes != 0 && playback.provider &&
                                 playback.format == MediaAttachmentFormat::mp4;
            command->obscure = static_cast<u8>(obscure);
            // Discord's mobile client shows a provider's video (YouTube) as its thumbnail filling the slot under a
            // round play button; a tap plays it in the media viewer, whose More menu opens its page.
            if (poster && command->ordinary_video) {
                command->open_link = false;
                command->cover = 1;
            }
            command->gif = message_rich_embed_gif_favorite(*rich_store, embed, selected) && visible;
        }
    }

    for (u32 index = 0; index < rich->sticker_count; ++index) {
        const UiWidgetHandle item_widget =
            message_scene_rich_item_widget(row, MessageSceneRichItemKind::sticker, index);
        const UiLayoutNode* item_layout = message_scene_layout_node(scene, item_widget);
        if (!item_layout) return false;
        const UiWidgetReference owner{&scene.widgets, item_widget};
        const UiRect rectangle{item_layout->rectangle.left, item_layout->rectangle.top,
                               item_layout->rectangle.left + kDefaultMessageStickerLayoutMetrics.extent,
                               item_layout->rectangle.top + kDefaultMessageStickerLayoutMetrics.extent};
        if (!paint_stream_push_rounded(paint, rectangle, theme.surface_high, 8.0f) ||
            !append_media(media, rich->stickers[index].id, MessageMediaCommandKind::sticker,
                          rich->stickers[index].format_type, false, rectangle, row_clip, owner))
            return false;
    }

    const UiWidgetHandle hovered_widget = scene.widgets.hovered;
    for (u32 index = 0; index < rich->component_count; ++index) {
        const MessageRichComponent& component = rich->components[index];
        const MessageComponentKind kind = message_component_kind(component);
        if (kind == MessageComponentKind::hidden || kind == MessageComponentKind::row ||
            kind == MessageComponentKind::section || kind == MessageComponentKind::gallery ||
            kind == MessageComponentKind::text)
            continue;
        const UiWidgetHandle item_widget =
            message_scene_rich_item_widget(row, MessageSceneRichItemKind::component, index);
        const UiLayoutNode* item_layout = message_scene_layout_node(scene, item_widget);
        if (!item_layout) return false;
        const UiWidgetReference owner{&scene.widgets, item_widget};
        const UiRect control = item_layout->rectangle;
        if (!ui_rect_intersects(control, row_clip)) continue;
        // An unrevealed spoiler container shows only its own card.
        const u32 spoiler = message_component_spoiler_container(*rich, index);
        if (spoiler != kMessageComponentNone && spoiler != index &&
            message_scene_media_obscure(scene, media_policy, 0,
                                        message_media_reveal_key(record->id, MessageMediaSource::component, spoiler,
                                                                 row.forwarded_snapshot),
                                        true, false) != MessageMediaObscure::none)
            continue;
        const bool item_hovered = ui_widget_handle_equal(hovered_widget, item_widget) && item_widget.generation;
        const bool pending = scene.interaction.pending && scene.interaction.message_id == record->id &&
                             scene.interaction.component_index == index && !row.forwarded_snapshot;
        switch (kind) {
        case MessageComponentKind::container: {
            const float radius = theme.scale.radius_md;
            if (!push_card(paint, control, theme, radius, UiBackgroundTier::low)) return false;
            if (component.has_accent_color &&
                !paint_stream_push_edge_strip(paint, control, kMessageEmbedAccentWidth,
                                              color_from_rgb24(component.accent_color), radius))
                return false;
            break;
        }
        case MessageComponentKind::checkpoint:
            if (!paint_checkpoint_card(*rich_store, *rich, index, control, theme, row_clip, owner, paint, media))
                return false;
            break;
        case MessageComponentKind::button: {
            // Disabled and loading controls draw at half opacity; a loading
            // control keeps its width and shows dots in place of its content.
            const auto colors =
                message_component_button_colors(theme, component.style, component.disabled || pending);
            const Color fill = item_hovered && message_component_interactive(component) && !pending ? colors.hover
                                                                                               : colors.fill;
            if (!paint_stream_push_rounded_border(paint, control, fill, colors.border, theme.scale.radius_md, 1.0f))
                return false;
            if (pending) {
                const float cx = (control.left + control.right) * 0.5f;
                const UiRect dots{cx - kUiTypingDotsWidth * 0.5f, control.top, cx + kUiTypingDotsWidth * 0.5f,
                                  control.bottom};
                if (!ui_typing_dots_paint(paint, dots, colors.text, scene.interaction_phase)) return false;
                break;
            }
            if (component.emoji_id) {
                // After the padding, or centred in a button holding only the emoji.
                const float top = control.top + (ui_rect_height(control) - kMessageComponentEmojiExtent) * 0.5f;
                const float left = component.label.bytes
                                       ? control.left + kMessageComponentButtonPadding
                                       : (control.left + control.right - kMessageComponentEmojiExtent) * 0.5f;
                if (!append_media(media, component.emoji_id, MessageMediaCommandKind::custom_emoji, 0,
                                  (component.flags & gateway_message_component_emoji_animated) != 0,
                                  {left, top, left + kMessageComponentEmojiExtent, top + kMessageComponentEmojiExtent},
                                  row_clip, owner))
                    return false;
            }
            if (message_component_is_link(component)) {
                const float extent = kMessageComponentLinkIconExtent;
                const float left = control.right - kMessageComponentButtonPadding - extent;
                const UiRect glyph{left, control.top + (ui_rect_height(control) - extent) * 0.5f, left + extent,
                                   control.top + (ui_rect_height(control) + extent) * 0.5f};
                if (!ui_icon_paint(paint, UiIcon::external_link, glyph, colors.text)) return false;
            }
            break;
        }
        case MessageComponentKind::select: {
            Color fill = theme.tokens.background.input;
            Color border = item_hovered && message_component_interactive(component) ? theme.tokens.border.strong
                                                                               : theme.tokens.border.subtle;
            if (component.disabled || pending) {
                fill.alpha *= 0.5f;
                border.alpha *= 0.5f;
            }
            if (!paint_stream_push_rounded_border(paint, control, fill, border, theme.scale.radius_md, 1.0f))
                return false;
            const UiRect icons{control.right - kMessageComponentSelectIconLane, control.top,
                               control.right - kMessageComponentSelectEndPadding, control.bottom};
            if (pending) {
                const float cx = (icons.left + icons.right) * 0.5f;
                if (!ui_typing_dots_paint(paint,
                                          {cx - kUiTypingDotsWidth * 0.5f, control.top, cx + kUiTypingDotsWidth * 0.5f,
                                           control.bottom},
                                          ui_background_muted_text_color(theme), scene.interaction_phase))
                    return false;
                break;
            }
            const float extent = 18.0f;
            const UiRect chevron{icons.right - extent, control.top + (ui_rect_height(control) - extent) * 0.5f,
                                 icons.right, control.top + (ui_rect_height(control) + extent) * 0.5f};
            if (!ui_icon_paint(paint, UiIcon::chevron_down, chevron, ui_background_muted_text_color(theme)))
                return false;
            break;
        }
        case MessageComponentKind::file: {
            if (!push_card(paint, control, theme, ui_theme_metrics(scene.theme_styles).control_radius,
                           UiBackgroundTier::high))
                return false;
            const UiRect glyph{control.left + 12.0f, control.top + (ui_rect_height(control) - 28.0f) * 0.5f,
                               control.left + 40.0f, control.top + (ui_rect_height(control) + 28.0f) * 0.5f};
            if (!ui_icon_paint(paint, UiIcon::file, glyph, theme.text_secondary)) return false;
            break;
        }
        case MessageComponentKind::separator: {
            if (component.flags & gateway_message_component_divider) {
                const float y = (control.top + control.bottom) * 0.5f;
                const UiRect line{control.left, y - 0.5f, control.right, y + 0.5f};
                if (!paint_stream_push(paint, line, ui_separator_color(theme))) return false;
            }
            break;
        }
        case MessageComponentKind::thumbnail:
        case MessageComponentKind::gallery_item: {
            if (!paint_stream_push_rounded(paint, control, theme.surface_high, theme.scale.radius_md))
                return false;
            MessageComponentMedia resolved{};
            if (message_component_media_resolve(*rich_store, component, &resolved)) {
                const MessageMediaObscure obscure = message_scene_media_obscure(
                    scene, media_policy, 0,
                    message_media_reveal_key(record->id, MessageMediaSource::component, index,
                                             row.forwarded_snapshot),
                    message_rich_component_spoiler(component), false);
                MessageMediaCommand* const command =
                    append_media(media, resolved.key.id, MessageMediaCommandKind::component, resolved.format, false,
                                 control, row_clip, owner);
                if (!command) return false;
                command->obscure = static_cast<u8>(obscure);
            } else if (!ui_icon_paint(paint, UiIcon::image,
                                      {(control.left + control.right) * 0.5f - 12.0f,
                                       (control.top + control.bottom) * 0.5f - 12.0f,
                                       (control.left + control.right) * 0.5f + 12.0f,
                                       (control.top + control.bottom) * 0.5f + 12.0f},
                                      theme.text_secondary)) {
                return false;
            }
            break;
        }
        default: break;
        }
    }

    // A failed control's error line leads with the critical icon.
    if (!row.forwarded_snapshot && scene.interaction.failed && scene.interaction.message_id == record->id) {
        const u32 host = message_component_error_host(*rich, scene.interaction.component_index);
        const UiLayoutNode* node =
            host != kMessageComponentNone
                ? message_scene_rich_item_layout_node(scene, row, MessageSceneRichItemKind::component, host)
                : nullptr;
        if (node && ui_rect_height(node->rectangle) >= kMessageComponentErrorHeight) {
            const float middle = node->rectangle.bottom - kMessageComponentErrorHeight * 0.5f;
            const float half = kMessageComponentErrorIconExtent * 0.5f;
            if (!ui_icon_paint(paint, UiIcon::circle_x,
                               {node->rectangle.left, middle - half, node->rectangle.left + 2 * half, middle + half},
                               theme.tokens.text.danger))
                return false;
        }
    }
    if (row.rich_layout.thread > 0.0f && rich->thread.id) {
        const auto* node = message_scene_layout_node(scene, row.thread);
        if (!node) return false;
        const UiRect card = message_thread_card_rectangle(node->rectangle);
        const float icon_top = card.top + (kMessageThreadCardHeightDips - 20.0f) * 0.5f;
        const UiRect glyph{card.left + kMessageThreadCardPaddingDips, icon_top,
                           card.left + kMessageThreadCardPaddingDips + 20.0f, icon_top + 20.0f};
        if (!push_card(paint, card, theme, ui_theme_metrics(scene.theme_styles).control_radius,
                       UiBackgroundTier::high) ||
            // Discord mobile's card shows no glyph (text_presentation_row.cpp).
            (!kMessageTouchDisplay && !ui_icon_paint(paint, UiIcon::thread, glyph, theme.text_secondary)))
            return false;
    }
    if (rich->reaction_count != 0 && message_rich_display().reactions) {
        for (u32 index = 0; index < rich->reaction_count; ++index) {
            MessageReactionVisualItem reaction{};
            if (!message_reaction_presentation_resolve(scene, row, *rich, index, &reaction)) return false;
            const UiWidgetReference owner{&scene.widgets, reaction.widget};
            if (kMessageTouchDisplay) {
                // Discord's mobile pill (PhoenixRE.md §5.1): radius 6, a 1-DIP border; #97979F at 12% inside 20%, or
                // reacted, the brand at 24% inside the brand.
                const Color brand = theme.tokens.accent.brand, neutral = color_from_rgb24(0x97979F);
                if (!push_material(paint, reaction.control_rectangle, theme,
                                   reaction.selected ? ui_theme_color_alpha(brand, .24f)
                                                     : ui_theme_color_alpha(neutral, .12f),
                                   reaction.selected ? brand : ui_theme_color_alpha(neutral, .2f),
                                   kTouchMessageReactionRadius, 1.0f, UiBackgroundTier::high,
                                   reaction.selected ? UiBackgroundBorderTone::semantic : UiBackgroundBorderTone::palette))
                    return false;
            } else if (!push_material(paint, reaction.control_rectangle, theme,
                                      reaction.selected ? theme.surface_high : theme.surface,
                                      reaction.selected ? theme.tokens.emphasis.outline : theme.interactive, 8.0f, 1.0f,
                                      UiBackgroundTier::high,
                                      reaction.selected ? UiBackgroundBorderTone::semantic
                                                        : UiBackgroundBorderTone::palette)) {
                return false;
            }
            if ((reaction.emoji_id != 0 || reaction.regional_flag) &&
                !append_media(media, reaction.regional_flag ? reaction.regional_flag : reaction.emoji_id,
                              reaction.regional_flag ? MessageMediaCommandKind::regional_flag
                                                     : MessageMediaCommandKind::custom_emoji,
                              0, reaction.animated, reaction.emoji_rectangle, row_clip, owner))
                return false;
        }
        // The touch client's add pill (message_rich_reaction_add): a pill as the reactions', a smiley in it.
        if (message_rich_reaction_add(*rich)) {
            const UiLayoutNode* node =
                message_scene_layout_node(scene, message_scene_reaction_widget(row, rich->reaction_count));
            if (!node) return false;
            const UiRect r = node->rectangle;
            const float x = (r.left + r.right) * .5f, y = (r.top + r.bottom) * .5f,
                        glyph = kTouchMessageReactionAddGlyph * .5f;
            const Color neutral = color_from_rgb24(0x97979F);
            if (!push_material(paint, r, theme, ui_theme_color_alpha(neutral, .12f),
                               ui_theme_color_alpha(neutral, .2f),
                               kTouchMessageReactionRadius, 1.0f, UiBackgroundTier::high,
                               UiBackgroundBorderTone::palette) ||
                !ui_icon_paint(paint, UiIcon::emoji, {x - glyph, y - glyph, x + glyph, y + glyph},
                               theme.text_secondary))
                return false;
        }
    }

    return true;
}

// The channel-beginning circle and glyph; its text is a text-presentation
// command and a DM avatar image is drawn over the circle by the renderer.
bool append_intro(const MessageScene& scene, const Theme& theme, PaintStream* paint) noexcept {
    const MessageSceneIntroGeometry geometry = message_scene_intro_geometry(scene);
    if (!ui_rect_has_area(geometry.icon) || scene.content_gated) return true;
    const UiRect clip = ui_rect_intersection(scene.viewport, geometry.area);
    if (!ui_rect_has_area(clip) || !ui_rect_intersects(clip, geometry.icon)) return true;
    const float extent = ui_rect_width(geometry.icon);
    const MessageSceneIntroKind kind = scene.intro.kind;
    const bool conversation = kind == MessageSceneIntroKind::direct_message ||
                              kind == MessageSceneIntroKind::group_direct_message;
    // A channel's circle takes the theme's surface material; a conversation's
    // is covered by its avatar.
    if (conversation ? !paint_stream_push_rounded(paint, geometry.icon, theme.avatar_placeholder, extent * 0.5f)
                     : !push_material(paint, geometry.icon, theme, theme.surface_high, theme.surface_high,
                                      extent * 0.5f, 0.0f, UiBackgroundTier::highest))
        return false;
    // 42 px channel glyph in the strong icon colour; 32 px thread glyph in the subtle one.
    const bool thread = kind == MessageSceneIntroKind::thread;
    if (kind != MessageSceneIntroKind::channel && !thread) return true;
    const float glyph = thread ? 32.0f : 42.0f;
    const float cx = (geometry.icon.left + geometry.icon.right) * 0.5f;
    const float cy = (geometry.icon.top + geometry.icon.bottom) * 0.5f;
    const UiRect bounds{cx - glyph * 0.5f, cy - glyph * 0.5f, cx + glyph * 0.5f, cy + glyph * 0.5f};
    return ui_icon_paint(paint,
                         scene.intro.locked ? UiIcon::lock : thread ? UiIcon::thread : UiIcon::channel, bounds,
                         thread ? theme.text_secondary : theme.text_primary);
}

// The box of every visible framed code block (its text draws in the text pass).
bool append_code_blocks(const MessageScene& scene, const MessageTextPresentation& text, const Theme& theme,
                        PaintStream* paint) noexcept {
    for (u32 i = 0; i < text.command_count; ++i) {
        const MessageTextCommand& command = text.commands[i];
        const UiRect box = message_text_code_block_box(command);
        if (command.owner_manager != &scene.widgets || !ui_rect_has_area(box) ||
            !ui_rect_intersects(box, ui_rect_intersection(command.clip, scene.viewport)))
            continue;
        if (!paint_stream_push_rounded_border(paint, box, theme.tokens.background.secondary,
                                              theme.tokens.border.strong, theme.scale.radius_sm,
                                              kMessageCodeBlockBorder))
            return false;
    }
    return true;
}
} // namespace

bool message_presentation_build(const MessageScene& scene, const Theme& theme, PaintStream* paint,
                                MessageMediaCommandStream* media, const MessageTextPresentation* text) noexcept {
    if (!scene.active || !scene.timeline || !ui_rect_has_area(scene.viewport)) return false;
    const u32 paint_count = paint->count;
    const u32 paint_clip_count = paint->clip_count;
    const u32 paint_batch_count = paint->batch_count;
    const u32 paint_clip_depth = paint->clip_depth;
    const u32 paint_rejected = paint->rejected;
    const auto rollback = [&]() noexcept {
        paint->count = paint_count;
        paint->clip_count = paint_clip_count;
        paint->batch_count = paint_batch_count;
        paint->clip_depth = paint_clip_depth;
        saturating_increment_if(paint->rejected == paint_rejected, paint->rejected);
        media->count = 0;
        return false;
    };
    media->count = 0;
    if (!paint_stream_push_clip(paint, scene.viewport) || !append_intro(scene, theme, paint))
        return rollback();
    const MessageSceneRowWidget* hovered = message_scene_resolve(scene, scene.widgets.hovered);
    for (u32 index = 0; index < scene.count; ++index) {
        const u32 outer_media_begin = media->count;
        if (!append_row(scene, scene.rows[index], theme, paint, media, hovered)) return rollback();
        const auto* child = message_scene_snapshot_row(scene, scene.rows[index]);
        const u32 child_media_begin = media->count;
        if (child && !append_row(scene, *child, theme, paint, media, hovered)) return rollback();
        for (u32 i = outer_media_begin; i < media->count; ++i) {
            media->storage[i].search_result = scene.result_cards;
            if (scene.result_cards) media->storage[i].message_revision = scene.rows[index].message_revision;
            if (i >= child_media_begin) media->storage[i].snapshot = true;
        }
    }
    const UiScrollbarGeometry scrollbar =
        ui_scrollbar_geometry(scene.viewport, ui_extent_dips(scene.timeline->scroll_units),
                              ui_extent_dips(scene.timeline->list->total_units));
    if ((text && !append_code_blocks(scene, *text, theme, paint)) ||
        (!scene.result_cards && !ui_scrollbar_paint(paint, scrollbar, theme)) || !paint_stream_pop_clip(paint))
        return rollback();
    return true;
}

} // namespace maicord
#pragma clang attribute pop
