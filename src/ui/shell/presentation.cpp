#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/ui/widgets/badge.hpp"
#include "maicord/ui/shell/brand_mark.hpp"
#include "maicord/ui/chat/messages/mention_badge.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "maicord/ui/shell/channel_topic.hpp"
#include "maicord/ui/shell/touch_stack.hpp"
#include "maicord/ui/shell/notice_band.hpp"
#include "maicord/ui/layout/surface_geometry.hpp"
#include "maicord/ui/layout/scrollbar.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/widgets/button.hpp"
#include "maicord/ui/theme/background_presentation.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif
#include "maicord/ui/shell/navigation_foreground.hpp"
#include "maicord/ui/voice/channel_rows.hpp"
#include "maicord/ui/voice/panel.hpp"
#include "maicord/model/voice/channel_info_store.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/plugins/slots.hpp"
#include "maicord/ui/plugins/slot_surfaces.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/guild/banner.hpp"
#include "maicord/ui/guild/card_scene.hpp"
#include "maicord/model/guild/member_list.hpp"
#include "maicord/ui/chat/composer/voice_bar.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/ui/chat/messages/typing_indicator.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/chat/channel_details_scene.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "maicord/ui/theme/styles.hpp"
#include "maicord/ui/widgets/activity_status.hpp"

// The chrome build paints each rail tile and channel row of a frame. The machine outliner of the size tier put
// calls in place of its short sequences, and the build was 11 % slower with them.
#pragma clang attribute push([[clang::no_outline]], apply_to = function)

namespace maicord {
namespace {
UiIcon channel_row_icon(const ChannelViewRow& row) noexcept {
    if (row.locked) return UiIcon::lock;
    switch (row.type) {
    case kNavigationEventsRowType: return UiIcon::calendar;
    case kNavigationHubRowType: return UiIcon::home;
    case kNavigationChannelsRolesRowType: return UiIcon::list_search;
    case kNavigationGuideRowType: return UiIcon::compass;
    case kNavigationRequestsRowType: return UiIcon::inbox;
    default: return ui_channel_icon(row.type);
    }
}

// Keep fractional DIPs here; the renderer maps them to physical pixels. The pill rides the rail's outer edge: its left
// edge beside the tile, or along the top (`top`) the band's top edge above it.
bool paint_guild_indicator(PaintStream* stream, const UiRect& rail, bool top, UiRect row,
                           const GuildRailIndicator* motion, bool selected, bool hovered, bool unread,
                           Color color) noexcept {
    const bool sampled = motion && motion->height.scope.owner;
    const float height = sampled ? 8 + 32 * motion->height.value : selected ? 40 : hovered ? 20 : 8;
    const float visible = sampled ? motion->visibility.value : selected || hovered || unread ? 1.f : 0.f;
    if (visible <= 0) return true;
    color.alpha *= visible;
    if (top) {
        const float middle = (row.left + row.right) * .5f;
        const float bottom = rail.top + 4 * visible;
        return paint_stream_push_rounded(stream, middle - height * .5f, bottom - 8, middle + height * .5f, bottom,
                                         color, 4);
    }
    const float center = (row.top + row.bottom) * .5f;
    const float right = rail.left + 4 * visible;
    return paint_stream_push_rounded(stream, right - 8, center - height * .5f, right, center + height * .5f, color, 4);
}

bool paint_thread_spine(PaintStream* stream, const ShellThreadSpine& spine, Color color) noexcept {
    constexpr float w = kShellThreadSpineWidth, r = kShellThreadSpineRadius;
    // Quarter arc from the rail into the arm as four round-capped segments.
    static constexpr float cosines[]{1.0f, 0.9238795f, 0.7071068f, 0.3826834f, 0.0f};
    const UiPoint centre{spine.arc_end.x, spine.arc_start.y};
    UiPoint previous = spine.arc_start;
    for (u32 i = 1; i < 5; ++i) {
        const UiPoint next{centre.x - r * cosines[i], centre.y + r * cosines[4 - i]};
        if (!paint_stream_push_line(stream, previous, next, w, color)) return false;
        previous = next;
    }
    return paint_stream_push_line(stream, spine.rail_top, spine.arc_start, w, color) &&
           paint_stream_push_line(stream, spine.arc_end, spine.arm_end, w, color) &&
           (spine.continue_bottom <= spine.arc_start.y ||
            paint_stream_push_line(stream, spine.arc_start, {spine.arc_start.x, spine.continue_bottom}, w, color));
}

// Drag-and-drop reorder: a 2-DIP accent drop line between rows, or an accent
// ring around the row a drop combines with.
bool paint_drag_visual(PaintStream* stream, const NavigationDragVisual& drag, const Theme& theme,
                       float ring_radius) noexcept {
    if (!drag.active || !ui_rect_has_area(drag.indicator)) return true;
    const UiRect& r = drag.indicator;
    if (!drag.ring) return paint_stream_push_rounded(stream, r, theme.accent, kNavigationDragLine * .5f);
    constexpr float inset = 3.0f;
    Color clear = theme.accent;
    clear.alpha = 0;
    return paint_stream_push_rounded_border(stream, r.left - inset, r.top - inset,
                                            r.right + inset, r.bottom + inset, clear,
                                            theme.accent, ring_radius + inset, 2.0f);
}

float rail_tile_radius(const UiRect& tile, const Theme& theme) noexcept {
    return guild_rail_tile_radius(tile, theme.scale.radius_lg);
}

// A rail tile without artwork (Home, Add a Server, a server's initials): the
// raised surface at rest, the accent while hovered or selected. Its surface
// follows the theme like the other raised controls.
bool paint_rail_tile(PaintStream* stream, const UiRect& tile, bool accent, const Theme& theme) noexcept {
    const bool background = ui_background_active(theme);
    Color fill = accent ? theme.tokens.emphasis.fill : theme.surface_high;
    if (background && !accent) fill.alpha = 1;
    return ui_background_paint_surface(stream, tile, theme, fill, fill, rail_tile_radius(tile, theme),
                                       background && !accent ? .75f : 0, accent ? 1.f : .80f,
                                       accent ? UiBackgroundSurfaceMode::tinted : UiBackgroundSurfaceMode::gradient,
                                       UiBackgroundTier::highest, UiBackgroundBorderTone::palette);
}
Color rail_tile_ink(bool accent, const Theme& theme) noexcept {
    return accent ? theme.tokens.emphasis.text : theme.text_primary;
}

// "Add a server": a rail tile with a 20-DIP plus.
bool paint_add_server(PaintStream* stream, const GuildRailScene& scene, const Theme& theme) noexcept {
    const UiRect row = guild_rail_scene_add_rectangle(scene);
    if (!ui_rect_has_area(row)) return true;
    const UiRect tile = guild_rail_icon_rectangle(row);
    const bool hovered = ui_widget_handle_matches(scene.add_button, scene.widgets.hovered);
    return paint_rail_tile(stream, tile, hovered, theme) &&
           ui_icon_paint(stream, UiIcon::plus, ui_rect_centered(tile, kUiGuildRailGlyphExtent),
                         rail_tile_ink(hovered, theme));
}

// The Home tile: in the built-in flat themes its hovered or selected state is the brand gradient (the app icon's tile)
// under a white mark; in every other theme it is the rail's accent tile.
bool home_brand_tile(bool accent, const Theme& theme) noexcept { return accent && theme.brand_marks; }
bool paint_home_tile(PaintStream* stream, const UiRect& tile, bool accent, const Theme& theme) noexcept {
    if (!home_brand_tile(accent, theme)) return paint_rail_tile(stream, tile, accent, theme);
    return paint_stream_push_gradient(stream, tile, color_from_rgb24(kBrandMarkTop),
                                      color_from_rgb24(kBrandMarkBottom), rail_tile_radius(tile, theme));
}

bool paint_brand_mark(PaintStream* stream, const UiRect& tile, Color color) noexcept {
    const float extent = ui_rect_width(tile);
    const auto point = [&](u32 i) noexcept {
        return UiPoint{tile.left + kBrandMarkPoints[i][0] * extent, tile.top + kBrandMarkPoints[i][1] * extent};
    };
    for (u32 i = 0; i < 4; ++i)
        if (!paint_stream_push_line(stream, point(i), point(i + 1), extent * kBrandMarkStroke, color))
            return false;
    return true;
}

// A count badge cut out of the rail like a server badge.
bool paint_rail_badge(PaintStream* stream, const UiRect& badge, const Theme& theme) noexcept {
    const float cutout = ui_background_active(theme) ? 0.0f : theme.scale.space_1;
    return paint_stream_push_rounded_border(stream, badge.left - cutout, badge.top - cutout, badge.right + cutout,
                                            badge.bottom + cutout, theme.notification, theme.base_lowest,
                                            ui_rect_height(badge) * 0.5f + cutout, cutout);
}

// Plugin tiles at both ends of the server list: rail tiles holding the plugin's icon; a toggle that is on (or
// a hover) takes the accent, a disabled one is dimmed, a count becomes a badge cut out of the rail.
bool paint_plugin_tiles(PaintStream* stream, const GuildRailScene& scene, const Theme& theme) noexcept {
    if (!scene.materialized_top && !scene.materialized_bottom) return true;
    for (u32 end = 1; end <= 2; ++end)
        for (u32 index = 0; index < kGuildRailPluginTiles; ++index) {
            GuildRailPluginTile tile;
            if (!guild_rail_plugin_tile(scene, end, index, &tile)) continue;
            const bool hovered = ui_widget_handle_matches(tile.widget, scene.widgets.hovered);
            const bool disabled = (tile.node.state & kUiPluginSlotDisabled) != 0;
            const bool accent = !disabled && (hovered || (tile.node.state & kUiPluginSlotActive));
            if (!paint_rail_tile(stream, tile.tile, accent, theme) ||
                !ui_icon_paint(stream, ui_plugin_slot_icon(tile.node),
                               ui_rect_centered(tile.tile, kUiGuildRailGlyphExtent),
                               disabled ? ui_background_muted_text_color(theme)
                               : accent ? rail_tile_ink(true, theme)
                                        : ui_plugin_slot_ink(theme, tile.node.tone, theme.text_primary)) ||
                (tile.node.badge && !paint_rail_badge(stream, ui_mention_badge_guild_rectangle(tile.tile, tile.node.badge), theme)))
                return false;
        }
    return true;
}

bool paint_voice_participants(PaintStream* stream, const ShellNavigationRowWidget& row_widget,
                              UiRect row_rectangle, const VoiceStateStore& voice_states, UiRect viewport,
                              const Theme& theme) noexcept {
    UiVoiceParticipantRow user{};
    const UiVoiceParticipants users = ui_voice_participants(row_widget.view, voice_states);
    for (u32 i = 0; ui_voice_participant_row(row_widget.view, row_rectangle, users, i, &user); ++i) {
        if (user.row.bottom <= viewport.top || user.row.top >= viewport.bottom) continue;
        // Speaking ring: a success-coloured disc 2 DIP larger than the avatar, drawn beneath it.
        if (user.speaking && !paint_stream_push_rounded(stream, ui_rect_shrink(user.avatar, -2),
                                                        ui_icon_role_color(theme, UiIconRole::success),
                                                        ui_rect_width(user.avatar) * 0.5f + 2))
            return false;
        if (!paint_stream_push_rounded(stream, user.avatar, theme.avatar_placeholder, ui_rect_width(user.avatar) * 0.5f))
            return false;
        const UiRect indicators[]{user.muted, user.deafened};
        const UiIcon icons[]{UiIcon::mic_off, UiIcon::headphones_off};
        for (u32 k = 0; k < 2; ++k)
            if (const auto& indicator = indicators[k];
                ui_rect_has_area(indicator) && !ui_icon_paint(stream, icons[k], indicator, theme.notification))
                return false;
        // Camera on; clicking the row opens the call view focused on this user.
        if (ui_rect_has_area(user.video) &&
            !ui_icon_paint(stream, UiIcon::video, user.video, ui_icon_role_color(theme, UiIconRole::muted)))
            return false;
        // Go Live badge; its label is emitted with the row text. Hovering the
        // row previews the stream, clicking the badge watches it.
        if (const auto& live = user.live; ui_rect_has_area(live) &&
            !paint_stream_push_rounded(stream, live, theme.tokens.accent.danger, theme.scale.radius_sm))
            return false;
    }
    return true;
}

// The pencil leading "Set a channel status", and the "Invite to Voice" row.
bool paint_voice_extras(PaintStream* stream, const ShellNavigationRowWidget& row_widget, UiRect row_rectangle,
                        const UiVoiceChannelExtras& extras, const Theme& theme) noexcept {
    const auto& row = row_widget.view;
    const auto* info = extras.info ? voice_channel_info_store_find(*extras.info, row.id) : nullptr;
    if (row.voice_subtitle && !(info && info->status_bytes)) {
        const UiRect line = ui_voice_status_rectangle(row, row_rectangle);
        const float middle = (line.top + line.bottom) * 0.5f;
        const UiRect pencil{line.left, middle - 7.0f, line.left + 14.0f, middle + 7.0f};
        const bool hovered = extras.status_hovered && extras.status_channel_id == row.id;
        if (!ui_icon_paint(stream, UiIcon::edit, pencil,
                           hovered ? theme.text_primary : ui_icon_role_color(theme, UiIconRole::muted)))
            return false;
    }
    UiVoiceInviteRow invite{};
    if (!ui_voice_invite_row(row, row_rectangle, &invite)) return true;
    const auto& r = invite.row;
    if (extras.invite_hovered &&
        !paint_stream_push_rounded(stream, r, ui_background_hover_color(theme, theme.surface_high, .20f), theme.scale.radius_sm))
        return false;
    const UiRect& disc = invite.icon;
    if (!paint_stream_push_rounded(stream, disc, theme.surface_high, ui_rect_width(disc) * 0.5f) ||
        !ui_icon_paint(stream, UiIcon::user_plus, ui_rect_centered(disc, 14.0f),
                       extras.invite_hovered ? theme.text_primary : theme.text_secondary))
        return false;
    return !extras.invite_hovered ||
           ui_icon_paint(stream, UiIcon::close, ui_rect_centered(invite.close, 16.0f),
                         extras.invite_close_hovered ? theme.text_primary : ui_icon_role_color(theme, UiIconRole::muted));
}

// The user limit pill. Officially the box is background-base-low with a border-normal edge, and the limit part takes
// background-mod-strong. Both official colours are hsla(240, 4%, 61%) at about 20%, the value of row_selected. The
// whole pill takes that colour, and a background.primary strip 1 DIP inside it is the users part. The split is
// straight: the official slant needs a clip for each pill.
bool paint_limit_pill(PaintStream* stream, const ShellLimitPill& pill, const Theme& theme) noexcept {
    const float radius = theme.scale.radius_md;
    return paint_stream_push_rounded(stream, pill.box, theme.tokens.state.row_selected, radius) &&
           paint_stream_push_edge_strip(stream, ui_rect_shrink(pill.box, 1.0f), pill.split - pill.box.left - 1.0f,
                                        theme.tokens.background.primary, maximum(radius - 1.0f, 0.0f));
}

Color folder_color(const Theme& theme, const GuildViewRow& row, float alpha) noexcept {
    Color color = row.folder_color == kGuildFolderNoColor
                      ? theme.tokens.emphasis.outline
                      : color_from_rgb24(row.folder_color);
    color.alpha *= alpha;
    return color;
}

// Expanded (or animating) folders sit on one tinted, outlined plate spanning
// the header and its visible members, 4 DIPs outside their tiles (a row of them along the top).
bool paint_folder_groups(PaintStream* stream, const GuildRailScene& scene, const Theme& theme) noexcept {
    for (u32 i = 0; i < scene.count;) {
        const auto& first = scene.rows[i];
        const u64 folder = first.view.folder_id;
        u32 end = i + 1;
        bool members = first.view.folder_role == GuildFolderRole::member;
        while (folder && end < scene.count && scene.rows[end].view.folder_id == folder) {
            members = members || scene.rows[end].view.folder_role == GuildFolderRole::member;
            ++end;
        }
        if (folder && members) {
            const auto* top = guild_rail_scene_layout_node(scene, first);
            const auto* bottom = guild_rail_scene_layout_node(scene, scene.rows[end - 1]);
            if (!top || !bottom) return false;
            const UiRect plate{top->rectangle.left - 4, top->rectangle.top - 4, bottom->rectangle.right + 4,
                               bottom->rectangle.bottom + 4};
            if (!paint_stream_push_rounded_border(stream, plate.left, plate.top, plate.right, plate.bottom,
                                                  folder_color(theme, first.view, .15f), theme.tokens.border.subtle,
                                                  theme.scale.radius_xl, 1))
                return false;
        }
        i = end;
    }
    return true;
}

bool paint_folder_header(PaintStream* stream, const NavigationView* navigation,
                         const GuildRailRowWidget& row_widget, UiRect rectangle, bool hovered,
                         const Theme& theme) noexcept {
    const auto& row = row_widget.view;
    if (row.folder_expanded)
        return (!hovered || paint_stream_push_rounded(stream, rectangle, theme.tokens.state.hover,
                                                      rail_tile_radius(rectangle, theme))) &&
               ui_icon_paint(stream, UiIcon::folder, ui_rect_centered(rectangle, kUiNavigationIconExtent),
                             folder_color(theme, row, 1));
    if (!paint_stream_push_rounded(stream, rectangle, folder_color(theme, row, .4f), rail_tile_radius(rectangle, theme)))
        return false;
    // Members without artwork get a neutral tile; icons are queued as media.
    for (u32 k = 0; navigation && k < 4 && k < row.folder_size; ++k) {
        const u32 source = row_widget.source_index + 1 + k;
        if (source >= navigation->guild_count || navigation->guild_rows[source].has_icon) continue;
        const UiRect mini = guild_rail_folder_preview_rectangle(rectangle, k);
        if (!paint_stream_push_rounded(stream, mini, theme.surface_high, theme.scale.radius_sm))
            return false;
    }
    return true;
}

// The server header: the dropdown's fill while hovered or open, the server's badge, the chevron after the measured
// bold name (an X while open), then Invite People.
bool paint_guild_header(PaintStream* stream, const UiScene& scene, const NavigationView* navigation,
                        ShellTextMeasure measure, const Theme& theme, const Color& hover, const Color& pressed,
                        const Color& ink, const Color& quiet) noexcept {
    const auto* menu = ui_scene_node(scene, UiSemantic::guild_menu);
    if (!menu || !navigation || !navigation->selected_guild_id) return true;
    const u64 guild_id = navigation->selected_guild_id;
    const auto* guild = measure.state ? chat_state_store_find_guild(*measure.state, guild_id) : nullptr;
    const Utf8View name = guild ? chat_state_store_guild_name(*measure.state, *guild) : Utf8View{};
    const UiRect r = menu->rectangle;
#if defined(MAICORD_TOUCH_SHELL)
    if (scene.layout_flags & ui_shell_layout_touch) {
        // Discord's: the server's badge (the desktop header's, ui_guild_badge_paint) and the chevron after the name,
        // the invite glyph in its square (its fill: the search field's).
        const bool badge = navigation->guild_badge != 0;
        const auto g = shell_touch_guild_geometry(r, badge,
                                                  shell_text_width(measure.cache, guild_id, kShellMeasureTouchGuild,
                                                                   name, kShellTouchGuildStyle, ui_rect_width(r)));
        const auto* invite = ui_scene_node(scene, UiSemantic::guild_invite);
        return (!badge || ui_guild_badge_paint(stream, g.badge, static_cast<UiGuildCardBadge>(navigation->guild_badge),
                                               navigation->guild_boost_tier, navigation->guild_boosted, theme, 1.f)) &&
               ui_icon_paint(stream, UiIcon::chevron_right, g.chevron, quiet) &&
               (!invite || ui_icon_paint(stream, UiIcon::user_plus, ui_rect_centered(invite->rectangle, 18), ink));
    }
#endif
    const bool badge = navigation->guild_badge != 0;
    const auto geometry = shell_guild_header_geometry(
        r, shell_text_width(measure.cache, guild_id, kShellMeasureGuildName, name, text_style_bold,
                            shell_guild_header_name_space(r, badge)),
        badge);
    const bool hovered = ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::guild_menu));
    if (((hovered || scene.guild_menu_expanded) &&
         !paint_stream_push_rounded(stream, geometry.hover, scene.guild_menu_expanded ? pressed : hover,
                                    kUiShellGuildMenuRadius)) ||
        (badge && !ui_guild_badge_paint(stream, geometry.badge, static_cast<UiGuildCardBadge>(navigation->guild_badge),
                                        navigation->guild_boost_tier, navigation->guild_boosted, theme, 1.f)) ||
        !ui_icon_paint(stream, scene.guild_menu_expanded ? UiIcon::close : UiIcon::chevron_down, geometry.chevron,
                       ink))
        return false;
    const auto* invite = ui_scene_node(scene, UiSemantic::guild_invite);
    if (!invite) return true;
    const bool invite_hovered =
        ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::guild_invite));
    const UiRect b = invite->rectangle;
    return (!invite_hovered || paint_stream_push_rounded(stream, b, hover, kUiShellGuildMenuRadius)) &&
           ui_icon_paint(stream, UiIcon::user_plus, ui_rect_centered(b, kUiShellGuildInviteGlyph),
                         invite_hovered ? ink : quiet);
}

} // namespace

float shell_text_width(UiTextMeasureCache* cache, u64 source_id, u16 item, const Utf8View& text, u32 style_flags,
                       float maximum_width) noexcept {
    const float limit = maximum(0.f, maximum_width);
    if (!text.bytes) return 0.f;
    if (!cache || limit <= 0) return limit;
    const TextStyleSpan style{0, text.bytes, style_flags};
    UiTextMeasureValue measured{};
    const UiTextMeasureRequest request{{source_id, hash64_words(kHash64Seed, text.data, text.bytes), 0, item, 0},
                                       text,
                                       style_flags ? ConstSlice<TextStyleSpan>{&style, 1} : ConstSlice<TextStyleSpan>{},
                                       {limit, 40.f},
                                       true};
    return ui_text_measure_cache_measure(cache, request, &measured).ok() ? minimum(limit, measured.size.width)
                                                                          : limit;
}

// The badge leads the name by its width and gap.
constexpr float kShellGuildHeaderBadge = 16.f, kShellGuildHeaderBadgeGap = 6.f;

float shell_guild_header_name_space(UiRect menu, bool badge) noexcept {
    return maximum(0.f, ui_rect_width(menu) - 16.f - kUiShellGuildMenuChevron - 4.f -
                            (badge ? kShellGuildHeaderBadge + kShellGuildHeaderBadgeGap : 0.f));
}

#if defined(MAICORD_TOUCH_SHELL)
ShellTouchTitleGeometry shell_touch_title_geometry(const UiRect& label, const UiRect& bar, bool glyph, bool online,
                                                   float name_width, bool dot) noexcept {
    // The name's 22-DIP line and the count's 16-DIP one share the bar's middle; alone the name centres on it.
    const float middle = (bar.top + bar.bottom) * .5f, line = online ? middle - 8 : middle;
    const float left = label.left + (glyph ? 24.f : 0.f);
    const float width = minimum(maximum(0.f, name_width), maximum(0.f, label.right - 20.f - left));
    ShellTouchTitleGeometry g{};
    if (glyph) g.glyph = {label.left, line - 10, label.left + 20, line + 10};
    g.name = {left, line - 11, left + width, line + 11};
    g.chevron = {g.name.right + 4, line - 8, g.name.right + 20, line + 8};
    if (online) {
        if (dot) g.dot = {label.left, middle + 7, label.left + 8, middle + 15};
        g.online = {label.left + (dot ? 12.f : 0.f), middle + 3, label.right, middle + 19};
    }
    return g;
}

ShellTouchGuildGeometry shell_touch_guild_geometry(const UiRect& menu, bool badge, float name_width) noexcept {
    const float trail = (badge ? 24.f : 0.f) + 24.f;
    const float width = minimum(maximum(0.f, name_width), maximum(0.f, ui_rect_width(menu) - trail));
    ShellTouchGuildGeometry g{};
    g.name = {menu.left, menu.top, menu.left + width, menu.top + 24};
    if (badge) g.badge = {g.name.right + 4, menu.top + 3, g.name.right + 22, menu.top + 21};
    const float chevron = (badge ? g.badge.right : g.name.right) + 6;
    g.chevron = {chevron, menu.top + 4, chevron + 16, menu.top + 20};
    g.members = {menu.left, menu.top + 24, menu.right, menu.bottom};
    return g;
}

UiRect shell_touch_you_name(const UiRect& bar) noexcept {
    const float middle = (bar.top + bar.bottom) * .5f;
    return {ui_account_avatar_rectangle(bar).right + 16, middle - 19, bar.right - kUiTouchTarget - 4, middle + 1};
}

namespace {
// A card's width: the art, then its text (the name, the line and the avatar, whichever is widest) to the end padding.
float active_card_width(const NavigationActiveCard& card, UiTextMeasureCache* measure) noexcept {
    constexpr float lead = kShellTouchActivePadding + kShellTouchActiveArt + 12.f;
    constexpr float room = kShellTouchActiveMaximum - lead - kShellTouchActiveEnd;
    const float text = maximum(kShellTouchActiveAvatar,
                               maximum(shell_text_width(measure, card.user_id, kShellMeasureTouchActiveName, card.name,
                                                        text_style_bold, room),
                                       shell_text_width(measure, card.user_id, kShellMeasureTouchActiveLine, card.line,
                                                        kShellTouchActiveLineStyle, room)));
    return clamp_value(lead + text + kShellTouchActiveEnd, kShellTouchActiveMinimum, kShellTouchActiveMaximum);
}
} // namespace

bool shell_touch_active_card(const UiRect& strip, const NavigationActiveNow& now, u32 index,
                             ShellTouchActiveGeometry* output) noexcept {
    if (index >= now.count) return false;
    float left = strip.left + kShellTouchActiveInset - now.scroll;
    for (u32 i = 0; i < index; ++i)
        left += active_card_width(now.cards[i], now.measure) + kShellTouchActiveGap;
    const NavigationActiveCard& card = now.cards[index];
    ShellTouchActiveGeometry& g = *output;
    g.card = {left, strip.top, left + active_card_width(card, now.measure), strip.top + kUiTouchActiveNowCard};
    const float inner = g.card.top + kShellTouchActivePadding;
    const float art = g.card.left + kShellTouchActivePadding;
    g.art = {art, inner, art + kShellTouchActiveArt, inner + kShellTouchActiveArt};
    g.picture = {g.art.left + 1, g.art.top + 1, g.art.right - 1, g.art.bottom - 1};
    // The avatar, the name 8 under it and the line under the name, centred on the card.
    const float stack = kShellTouchActiveAvatar + 8.f + 20.f + (card.line.bytes ? 18.f : 0.f);
    const float top = (g.card.top + g.card.bottom - stack) * .5f, x = g.art.right + 12.f;
    const float right = g.card.right - kShellTouchActiveEnd;
    g.avatar = {x, top, x + kShellTouchActiveAvatar, top + kShellTouchActiveAvatar};
    g.name = {x, g.avatar.bottom + 8.f, right, g.avatar.bottom + 28.f};
    g.line = card.line.bytes ? UiRect{x, g.name.bottom, right, g.name.bottom + 18.f} : UiRect{};
    return true;
}

float shell_touch_active_scroll_limit(const UiRect& strip, const NavigationActiveNow& now) noexcept {
    NavigationActiveNow rest = now;
    rest.scroll = 0;
    ShellTouchActiveGeometry last{};
    if (!now.count || !shell_touch_active_card(strip, rest, now.count - 1, &last)) return 0.f;
    return maximum(0.f, last.card.right + kShellTouchActiveInset - strip.right);
}
#endif

ShellChannelTopicGeometry shell_channel_topic_geometry(const UiRect& line, float name_width, float gap) noexcept {
    const float middle = (line.top + line.bottom) * .5f, divider = line.left + maximum(0.f, name_width) + gap;
    const float left = divider + 1.f + gap;
    if (line.right - left < kShellChannelTopicMinimum) return {};
    return {{divider, middle - kShellChannelTopicDivider * .5f, divider + 1.f, middle + kShellChannelTopicDivider * .5f},
            {left, line.top, line.right, line.bottom}};
}

bool shell_header_topic(const UiScene& scene, const NavigationView& navigation, u64 visual_selected_channel_id,
                        const ChatStateStore& state, UiTextMeasureCache* measure, float gap,
                        ShellHeaderTopic* out) noexcept {
    reset_value(out);
    const UiChannelTopicText* topic = navigation.channel_topic;
    const u64 shown = visual_selected_channel_id ? visual_selected_channel_id : navigation.selected_channel_id;
    if (!topic || topic->channel_id != shown || (scene.layout_flags & ui_shell_layout_touch) ||
        scene.view == UiShellView::friends || (state.restore_channel_id && !visual_selected_channel_id))
        return false;
    const UiLayoutNode* label = ui_scene_node(scene, UiSemantic::title_label);
    const UiLayoutNode* title = ui_scene_node(scene, UiSemantic::title_bar);
    const ChannelRecord* channel = chat_state_store_find_channel(state, shown);
    if (!label || !title || !channel || channel_is_private(channel->type)) return false;
    // The title's own line (text_presentation.cpp): the label across the bar, short of a plugin's header badge.
    UiRect line{label->rectangle.left, title->rectangle.top, label->rectangle.right, title->rectangle.bottom};
    UiPluginSlotBadge slot{};
    if (ui_plugin_slot_line_badge(kUiPluginSlotHeaderToolbar, 0, ui_scene_widget(scene, UiSemantic::title_label), line,
                                  nullptr, &slot))
        line.right = slot.badge.rectangle.left - 8;
    out->line = line;
    out->name_width = shell_text_width(measure, channel->id, kShellMeasureTitleName,
                                       chat_state_store_channel_name(state, *channel), text_style_none,
                                       ui_rect_width(line));
    out->geometry = shell_channel_topic_geometry(line, out->name_width, gap);
    if (!ui_rect_has_area(out->geometry.topic)) return false;
    out->topic = topic;
    return true;
}

ShellGuildHeaderGeometry shell_guild_header_geometry(const UiRect& menu, float name_width, bool badge) noexcept {
    const float lead = menu.left + 8.f, middle = (menu.top + menu.bottom) * .5f;
    const float left = lead + (badge ? kShellGuildHeaderBadge + kShellGuildHeaderBadgeGap : 0.f);
    const float width = minimum(maximum(0.f, name_width), shell_guild_header_name_space(menu, badge));
    const float chevron = left + width + 4.f;
    const float top = (menu.top + menu.bottom - kUiShellGuildMenuChevron) * .5f;
    return {{left, menu.top, left + width, menu.bottom},
            {chevron, top, chevron + kUiShellGuildMenuChevron, top + kUiShellGuildMenuChevron},
            {menu.left, menu.top, minimum(menu.right, chevron + kUiShellGuildMenuChevron + 8.f), menu.bottom},
            badge ? UiRect{lead, middle - kShellGuildHeaderBadge * .5f, lead + kShellGuildHeaderBadge,
                           middle + kShellGuildHeaderBadge * .5f}
                  : UiRect{}};
}

float shell_category_name_space(const UiRect& row, const ChannelViewRow& view) noexcept {
    const float left = row.left + kShellCategoryNameLeft + shell_navigation_indent(view);
    const float right = shell_navigation_controls_left(row, view, view.controls & channel_row_create,
                                                       row.right - kShellChannelHighlightLeft);
    return maximum(0.f, right - left - kShellCategoryGap - kShellCategoryChevron);
}

ShellCategoryGeometry shell_category_geometry(const UiRect& row, const ChannelViewRow& view, float name_width) noexcept {
    const float left = row.left + kShellCategoryNameLeft + shell_navigation_indent(view);
    const float width = minimum(maximum(0.f, name_width), shell_category_name_space(row, view));
    const float top = row.top + kShellCategoryLineTop, bottom = row.top + kShellCategoryHeight;
    const float chevron = left + width + kShellCategoryGap, middle = (top + bottom) * .5f;
    return {{left, top, left + width, bottom},
            {chevron, middle - kShellCategoryChevron * .5f, chevron + kShellCategoryChevron,
             middle + kShellCategoryChevron * .5f}};
}

bool shell_presentation_paint_reply_mention(const MessageComposerScene& scene, const Theme& theme,
                                            PaintStream* stream) noexcept {
    // The reply mention switch: no box or hover fill, only the @ icon and the
    // label tinted (link colour on, muted off), then a subtle divider.
    const auto* mention = message_composer_scene_layout_node(scene, MessageComposerControl::reply_mention);
    const auto icon = message_composer_scene_reply_mention_icon(scene);
    if (!mention || !ui_rect_has_area(icon)) return false;
    const float divider = mention->rectangle.right + ui_theme_metrics(scene.theme_styles).composer_padding;
    const float middle = (icon.top + icon.bottom) * .5f;
    return ui_icon_paint(stream, UiIcon::mention, icon,
                         scene.mention_reply_author ? theme.tokens.text.link : theme.tokens.text.muted) &&
           paint_stream_push(stream, divider, middle - 10, divider + 1, middle + 10, ui_separator_color(theme));
}

#if defined(MAICORD_TOUCH_SHELL)
// The touch box's reply strip, as in Discord's mobile app: a darker band across the box's top whose corners follow
// the box (the box's accessory material, ui_touch_accessory_paint, which shows a gradient theme as the box does), a
// hairline under it, and Cancel as a filled circle with the cross cut out of it.
static bool paint_touch_reply_strip(const MessageComposerScene& scene, const UiLayoutNode& strip, const Theme& theme,
                                    PaintStream* stream) noexcept {
    const auto* cancel = message_composer_scene_layout_node(scene, MessageComposerControl::cancel_reply);
    if (!cancel) return false;
    // Inside the box's 1 DIP border.
    const UiRect band{strip.rectangle.left + 1, strip.rectangle.top + 1, strip.rectangle.right - 1,
                      strip.rectangle.bottom};
    constexpr float radius = kMessageComposerTouchRadius - 1, knob = 9;
    const Color knob_color = ui_widget_handle_equal(scene.widgets.hovered, scene.reply_cancel)
                                 ? ui_icon_role_color(theme, UiIconRole::normal)
                                 : ui_icon_role_color(theme, UiIconRole::muted);
    const Color& fill = theme.tokens.background.floating;
    return ui_touch_accessory_paint(stream, band, theme, fill, radius, 0) &&
           ui_touch_accessory_paint(stream, {band.left, band.top + radius, band.right, band.bottom}, theme, fill, 0,
                                    0) &&
           paint_stream_push(stream, band.left, band.bottom - 1, band.right, band.bottom, ui_separator_color(theme)) &&
           paint_stream_push_rounded(stream, ui_rect_centered(cancel->rectangle, 2 * knob), knob_color, knob) &&
           ui_icon_paint(stream, UiIcon::close, ui_rect_centered(cancel->rectangle, 12), fill);
}
#endif

// An announcement channel's Follow button (the composer's Send): the accent fill with the hover or press tint over it.
static bool paint_follow_button(const MessageComposerScene& scene, const UiRect& button, const Theme& theme,
                                PaintStream* stream) noexcept {
    const float radius = ui_theme_metrics(theme.styles).control_radius;
    const Color tint = ui_widget_handle_equal(scene.widgets.captured, scene.send) ? theme.tokens.state.pressed
                                                                                  : theme.tokens.state.hover;
    return paint_stream_push_rounded(stream, button, theme.accent, radius) &&
           (!ui_widget_handle_equal(scene.widgets.hovered, scene.send) ||
            paint_stream_push_rounded(stream, button, tint, radius));
}

// The typing label's dots sit on the label's line (kUiTypingLabelDrop below the row's middle).
static UiRect typing_dots_box(const UiLayoutNode& typing) noexcept {
    return ui_typing_dots_row({typing.rectangle.left, typing.rectangle.top + kUiTypingLabelDrop,
                               typing.rectangle.right, typing.rectangle.bottom + kUiTypingLabelDrop});
}

bool shell_presentation_build_chrome(const UiScene& scene, const NavigationView* navigation,
                                     const GuildRailScene* guild_scene,
                                     const ShellNavigationScene* channel_scene,
                                     const MessageComposerScene* composer_scene,
                                     const MemberListScene* member_scene, const Theme& theme,
                                     float viewport_width, float viewport_height, PaintStream* stream,
                                     ShellPresentationRegions* regions,
                                     const MessageComposerPresentationInput* composer_presentation,
                                     u64 visual_selected_channel_id, ShellTextMeasure measure) noexcept {
    if (!ui_extent_valid(viewport_width) || !ui_extent_valid(viewport_height) ||
        viewport_width <= 0.0f || viewport_height <= 0.0f)
        return false;
    const UiLayoutNode* root = ui_scene_node(scene, UiSemantic::root);
    const UiLayoutNode* guild = ui_scene_node(scene, UiSemantic::guild_rail);
    const UiLayoutNode* guild_navigation = ui_scene_node(scene, UiSemantic::guild_navigation);
    const UiLayoutNode* home = ui_scene_node(scene, UiSemantic::home_button);
    const UiLayoutNode* channels = ui_scene_node(scene, UiSemantic::channel_sidebar);
    const UiLayoutNode* channel_header = ui_scene_node(scene, UiSemantic::channel_header);
    const UiLayoutNode* channel_navigation = ui_scene_node(scene, UiSemantic::channel_navigation);
    const UiLayoutNode* channel_footer = ui_scene_node(scene, UiSemantic::channel_footer);
    const UiLayoutNode* title = ui_scene_node(scene, UiSemantic::title_bar);
    const UiLayoutNode* member_toggle = ui_scene_node(scene, UiSemantic::member_toggle);
    const UiLayoutNode* content = ui_scene_node(scene, UiSemantic::content);
    const UiLayoutNode* messages = ui_scene_node(scene, UiSemantic::message_view);
    const UiLayoutNode* composer = ui_scene_node(scene, UiSemantic::composer);
    const UiLayoutNode* members = ui_scene_node(scene, UiSemantic::member_sidebar);
    if (!root || !guild || !guild_navigation || !home || !title || !messages) return false;

#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's root also holds the pages beside the screen.
    if (!paint_stream_reset(stream, maximum(viewport_width, root->rectangle.right), viewport_height)) {
#else
    if (!paint_stream_reset(stream, viewport_width, viewport_height)) {
#endif
        return false;
    }
    *regions = ShellPresentationRegions{messages->rectangle};
    const bool background = ui_background_active(theme);
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's chrome is Discord's: the rail's Messages bubble, the channel panel's corner, the floating You
    // Bar. Its pages are edge to edge: under the system bars a page's own background continues, the app's frame (Home's
    // rail) where it has none, and the backdrop never shows at full strength.
    const bool touch_chrome = (scene.layout_flags & ui_shell_layout_touch) != 0;
#else
    constexpr bool touch_chrome = false;
#endif
    if (!(touch_chrome ? ui_background_paint_canvas(stream, root->rectangle, theme, theme.base_lowest,
                                                    UiBackgroundTier::app_frame)
                       : ui_background_paint_canvas(stream, root->rectangle, theme, theme.base_low)))
        return false;
    if (background && stream->count) {
        if (!touch_chrome) stream->quads[0].border_width = -3;
        // One contrast plate covers the whole message column, including typing,
        // composer margins and the bottom inset (on touch the navigation bar's too).
        UiRect canvas = messages->rectangle;
        canvas.bottom = content && !touch_chrome ? content->rectangle.bottom : root->rectangle.bottom;
        if (!ui_background_paint_canvas(stream, canvas, theme, theme.base_low)) return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The chat's header, and a pushed page's, continue under the status bar of a phone. Beside Home the band is the
    // app's frame over every pane (Discord's tablets), so the headers' fill starts at the top inset.
    if (touch_chrome && ui_touch_home(scene.width) <= 0) {
        const UiRect band{title->rectangle.left, root->rectangle.top, title->rectangle.right, title->rectangle.top};
        const UiLayoutNode* header = ui_scene_node(scene, UiSemantic::page_header);
        const UiRect page{header ? header->rectangle.left : 0, root->rectangle.top,
                          header ? header->rectangle.right : 0, header ? header->rectangle.top : 0};
        if ((ui_rect_has_area(band) &&
             !ui_background_paint_canvas(stream, band, theme, theme.base_lower,
                                         theme.appearance == ThemeAppearance::light ? UiBackgroundTier::lowest
                                                                                    : UiBackgroundTier::lower)) ||
            (ui_rect_has_area(page) && !ui_background_paint_canvas(stream, page, theme, theme.base_lower)))
            return false;
    }
#endif
    if (!ui_background_paint_canvas(stream, guild->rectangle, theme, theme.base_lowest,
                                    UiBackgroundTier::app_frame))
        return false;
    if (scene.notice &&
        !ui_notice_band_paint(stream, *scene.notice,
                              ui_notice_band_geometry(*scene.notice, root->rectangle, measure.cache), theme))
        return false;

    // Home: the MaiCord mark (on touch the Messages bubble) on a rail tile that takes the accent (the brand gradient
    // in the built-in flat themes) while hovered or selected, then the separator one gap below it (along the top, one
    // gap right of it, upright). The band clips Home's pill as the list's viewport clips the servers'.
    const bool home_hovered = ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::home_button));
    const bool home_selected = navigation && !navigation->selected_guild_id;
    const bool home_accent = home_selected || home_hovered;
    const bool rail_top = (scene.layout_flags & ui_shell_layout_rail_top) != 0;
    if ((rail_top && !paint_stream_push_clip(stream, guild->rectangle)) ||
        !paint_guild_indicator(stream, guild->rectangle, rail_top, home->rectangle,
                               guild_scene ? &guild_scene->home_indicator : nullptr, home_selected,
                               home_hovered, false, theme.text_primary) ||
        (rail_top && !paint_stream_pop_clip(stream)) ||
        !paint_home_tile(stream, home->rectangle, home_accent, theme) ||
        (touch_chrome ? !ui_icon_paint(stream, UiIcon::direct_message, ui_rect_centered(home->rectangle, 24),
                                       rail_tile_ink(home_accent, theme))
                      : !paint_brand_mark(stream, home->rectangle,
                                          home_brand_tile(home_accent, theme) ? color_from_rgb24(0xFFFFFF)
                                                                              : rail_tile_ink(home_accent, theme))))
        return false;
    if (rail_top) {
        const float middle = (home->rectangle.top + home->rectangle.bottom) * .5f;
        const float left = home->rectangle.right + kUiGuildRailGap;
        if (!paint_stream_push_rounded(stream, left, middle - kUiGuildRailSeparatorWidth * .5f,
                                       left + kUiGuildRailSeparatorHeight, middle + kUiGuildRailSeparatorWidth * .5f,
                                       ui_separator_color(theme), theme.scale.radius_xs * .5f))
            return false;
    } else {
        const float separator_center = (home->rectangle.left + home->rectangle.right) * .5f;
        const float separator_top = home->rectangle.bottom + (touch_chrome ? kUiTouchGuildRailGap : kUiGuildRailGap);
        if (!paint_stream_push_rounded(stream, separator_center - kUiGuildRailSeparatorWidth * .5f, separator_top,
                                       separator_center + kUiGuildRailSeparatorWidth * .5f,
                                       separator_top + kUiGuildRailSeparatorHeight, ui_separator_color(theme),
                                       theme.scale.radius_xs * .5f))
            return false;
    }
    // Friend and message requests badge Home, cut out of the rail like a server badge.
    if (navigation && navigation->home_badge &&
        !paint_rail_badge(stream, ui_mention_badge_guild_rectangle(home->rectangle, navigation->home_badge), theme))
        return false;

    if (guild_scene && guild_scene->active) {
        if (!paint_stream_push_clip(stream, guild_navigation->rectangle)) return false;
        if (!paint_folder_groups(stream, *guild_scene, theme)) return false;
        const GuildRailRowWidget* hovered_row = guild_rail_scene_resolve(*guild_scene, guild_scene->widgets.hovered);
        for (u32 index = 0; index < guild_scene->count; ++index) {
            const GuildRailRowWidget& row_widget = guild_scene->rows[index];
            const GuildViewRow& row = row_widget.view;
            const UiLayoutNode* layout = guild_rail_scene_layout_node(*guild_scene, row_widget);
            if (!layout) return false;
            const bool header = row.folder_role == GuildFolderRole::header;
            const UiRect rectangle = guild_rail_icon_rectangle(layout->rectangle);
            const bool row_hovered = hovered_row == &row_widget;
            if (rail_top ? rectangle.right <= guild->rectangle.left || rectangle.left >= guild->rectangle.right
                         : rectangle.bottom <= guild->rectangle.top || rectangle.top >= guild->rectangle.bottom)
                continue;
            // An expanded header hands selection and unread state to its members.
            const bool collapsed_header = header && !row.folder_expanded;
            if (!paint_guild_indicator(stream, guild->rectangle, rail_top, rectangle, &row_widget.indicator,
                                       !row.unavailable && row.selected && (!header || collapsed_header),
                                       !row.unavailable && row_hovered,
                                       !row.unavailable && row.unread && (!header || collapsed_header),
                                       theme.text_primary))
                return false;
            if (header) {
                if (!paint_folder_header(stream, navigation, row_widget, rectangle, row_hovered, theme))
                    return false;
            }
            // A pinned conversation sits on avatar placeholders like its
            // conversation row; the avatars are media above.
            if (row.folder_role == GuildFolderRole::conversation) {
                if (!ui_private_avatar_placeholder_paint(stream, row.avatar_shape, rectangle, theme))
                    return false;
                continue;
            }
            // The fallback tile belongs to guilds without artwork; it takes
            // the accent while hovered or selected. Painting it below an icon
            // would replace the rail backdrop in transparent pixels.
            const bool accent = !row.unavailable && (row_hovered || row.selected);
            if (!header && !row.has_icon &&
                !paint_stream_push_rounded(stream, rectangle, accent ? theme.tokens.emphasis.fill
                : row.unavailable ? theme.interactive
                // A light rail needs the raised white tile to separate the acronym.
                : theme.appearance == ThemeAppearance::light ? theme.surface
                                                             : theme.surface_high, rail_tile_radius(rectangle, theme))) {
                return false;
            }
            // Mention and plugin badges sit above the icon's media:
            // shell_presentation_build_guild_rail_overlay.
        }
        if (!paint_add_server(stream, *guild_scene, theme) || !paint_plugin_tiles(stream, *guild_scene, theme) ||
            !paint_drag_visual(stream, guild_scene->drag, theme, theme.scale.radius_lg))
            return false;
        if (!paint_stream_pop_clip(stream)) return false;
    }

    // The server banner (its picture is media above): its container in the column and the header over it.
    const UiGuildBannerGeometry banner =
        channel_scene && channel_scene->banner_inset > 0 && channels && channel_header
            ? ui_guild_banner_geometry(channels->rectangle, channel_header->rectangle, channel_scene->scroll_dips,
                                       channel_scene->banner_header_hovered)
            : UiGuildBannerGeometry{};
    if (channels && channel_header && channel_navigation && channel_footer) {
        // The channel column ends with its list; the account panel floats over
        // the app frame below both columns, whose rail part the rail canvas paints.
        UiRect sidebar = channels->rectangle;
        sidebar.bottom = maximum(sidebar.top, minimum(sidebar.bottom, channel_navigation->rectangle.bottom));
        const UiRect frame{sidebar.left, sidebar.bottom, sidebar.right, channels->rectangle.bottom};
        if (!ui_background_paint_canvas(stream, sidebar, theme, theme.base_lower, UiBackgroundTier::high) ||
            (ui_rect_has_area(frame) &&
             !ui_background_paint_canvas(stream, frame, theme, theme.base_lowest, UiBackgroundTier::app_frame)) ||
            (!touch_chrome && !ui_background_paint_canvas(stream, channel_header->rectangle, theme, theme.base_low,
                                                          UiBackgroundTier::app_frame)) ||
            (!touch_chrome &&
             !ui_background_paint_surface(stream, channel_footer->rectangle, theme, theme.surface_high,
                                          theme.interactive, ui_theme_metrics(theme.styles).edit_radius, 1, 1,
                                          UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                          UiBackgroundBorderTone::palette))) {
            return false;
        }
        // The banner's container: the active interactive fill shows until the picture is resident.
        if (banner.opacity > 0) {
            const UiRect clip = ui_rect_intersection(banner.clip, channels->rectangle);
            Color placeholder = theme.tokens.state.pressed;
            placeholder.alpha *= banner.opacity;
            if (ui_rect_has_area(clip) && !paint_stream_push(stream, clip, placeholder)) return false;
        }
        if (navigation && channel_scene && channel_scene->active) {
            if (!paint_stream_push_clip(stream, channel_navigation->rectangle)) return false;
            const ShellNavigationRowWidget* hovered_row =
                shell_navigation_scene_resolve(*channel_scene, channel_scene->widgets.hovered);
            for (u32 index = 0; index < channel_scene->count; ++index) {
                const ShellNavigationRowWidget& row_widget = channel_scene->rows[index];
                const ChannelViewRow& row = row_widget.view;
                const bool row_selected =
                    visual_selected_channel_id ? row.id == visual_selected_channel_id : row.selected;
                const UiLayoutNode* layout = shell_navigation_scene_layout_node(*channel_scene, row_widget);
                if (!layout) return false;
                const UiLayoutNode* icon_layout =
                    ui_widget_manager_layout_node(channel_scene->widgets, row_widget.icon);
                const UiLayoutNode* label_layout =
                    ui_widget_manager_layout_node(channel_scene->widgets, row_widget.label);
                const UiLayoutNode* badge_layout =
                    row_widget.mention_badge.generation != 0
                        ? ui_widget_manager_layout_node(channel_scene->widgets, row_widget.mention_badge)
                        : nullptr;
                if (!icon_layout || !label_layout || (row.mention_count != 0 && !badge_layout))
                    return false;
                const UiRect& row_rectangle = layout->rectangle;
                const bool row_hovered = hovered_row == &row_widget;
                const float row_top = row_rectangle.top;
                const bool private_row = channel_is_private(row.type);
                const bool category = row.type == 4;
                // Voice rows extend below their head (and status line) for
                // users and the invite row; the leading events row ends with
                // its divider band.
                const float row_height = row.voice_count || row.stage_live || row.voice_subtitle || row.voice_invite
                                             ? shell_navigation_voice_top(row)
                                         : navigation_lead_row(row.type) ? shell_navigation_head_height()
                                                                                : ui_rect_height(row_rectangle);
                const float selected_right = row_rectangle.right - kShellChannelHighlightRight;
                const bool thread = shell_navigation_thread_row(row) && !private_row;
                const auto sibling = [&](u32 at) noexcept {
                    return at < channel_scene->count && shell_navigation_thread_row(channel_scene->rows[at].view) &&
                           channel_scene->rows[at].view.parent_id == row.parent_id;
                };
                const ShellThreadSpine spine =
                    thread ? shell_navigation_thread_spine(row_rectangle, row_height, icon_layout->rectangle,
                                                           index && !sibling(index - 1), sibling(index + 1))
                           : ShellThreadSpine{};
                // A channel's 28-DIP highlight starts 6 DIPs in (indented with
                // its depth); thread highlights start where the spine's arm ends.
                const float selected_left = minimum(
                    selected_right - 1.0f,
                    thread        ? spine.arm_end.x + 2.0f
                    : private_row ? maximum(row_rectangle.left + 8.0f, icon_layout->rectangle.left - 8.0f)
                                  : row_rectangle.left + kShellChannelHighlightLeft +
                                        shell_navigation_indent(row));
                const UiRect selected_rectangle{selected_left, row_top + 1.0f, selected_right,
                                                row_top + row_height - 1.0f};
                if (row_rectangle.bottom > channel_navigation->rectangle.top &&
                    row_rectangle.top < channel_navigation->rectangle.bottom) {
                    // Categories change only their ink on hover. A guild channel's
                    // highlight takes the row tokens; a gradient keeps its glass.
                    const Color highlight =
                        private_row || ui_background_active(theme)
                            ? ui_background_hover_color(theme, row_selected ? theme.interactive : theme.surface_high,
                                                        row_selected ? .28f : .20f)
                        : row_selected ? theme.tokens.state.row_selected
                                       : theme.tokens.state.row_hover;
                    // The Boost Goal row draws its own pill instead of a highlight.
                    const bool boost = row.type == kNavigationBoostRowType;
#if defined(MAICORD_TOUCH_SHELL)
                    // Touch: Discord's selected conversation, a faint fill under a hairline in the rounded highlight;
                    // a touch row has no hover.
                    if (private_row && g_ui_touch_lists) {
                        if (row_selected &&
                            !paint_stream_push_rounded_border(stream, ui_private_row_touch_highlight(row_rectangle),
                                                              ui_private_row_touch_selected(theme),
                                                              theme.tokens.border.outline, kUiTouchPrivateRowRadius,
                                                              1))
                            return false;
                    } else
#endif
                    if ((row_selected || (row_hovered && !category)) && !boost &&
                        !paint_stream_push_rounded(stream, selected_rectangle, highlight,
                                                   private_row ? theme.scale.radius_sm : theme.scale.radius_md))
                        return false;
                    // The Boost Goal row, as the official one: a fully rounded track with a 1-DIP edge
                    // (shell_boost_goal_track), filled from its start (2 DIPs inside) to the share of the goal in the
                    // boost colour, brighter while hovered; a chevron ends it.
                    if (boost && navigation->boost_goal) {
                        const UiRect track = shell_boost_goal_track(row_rectangle, touch_chrome);
                        UiRect fill = ui_rect_shrink(track, 2.0f);
                        fill.right = fill.left + ui_rect_width(fill) *
                                                     minimum(1.0f, static_cast<float>(navigation->boost_count) /
                                                                       navigation->boost_goal);
                        Color tint = theme.tokens.accent.boost;
                        tint.alpha *= row_hovered ? .45f : .3f;
                        const float centre = (track.top + track.bottom) * .5f;
                        const UiRect chevron{track.right - 18.0f, centre - 6.0f, track.right - 6.0f, centre + 6.0f};
                        if (!paint_stream_push_rounded_border(stream, track, theme.tokens.state.row_hover,
                                                              theme.tokens.border.subtle, theme.scale.radius_full,
                                                              1.0f) ||
                            (fill.right > fill.left &&
                             !paint_stream_push_rounded(stream, fill, tint, theme.scale.radius_full)) ||
                            !ui_icon_paint(stream, UiIcon::chevron_right, chevron, theme.text_secondary))
                            return false;
                    }
                    const UiRect& icon_rectangle = icon_layout->rectangle;
                    const Color row_color = ui_navigation_foreground(theme, row, row_selected);
                    // Unread: a 4 x 8 pill against the list's edge, rounded on its right.
                    const float middle = row_top + row_height * .5f;
                    UiRect unread_rectangle =
                        private_row ? UiRect{row_rectangle.left - 3.0f, row_top + 10.0f, row_rectangle.left + 3.0f,
                                             row_top + row_height - 10.0f}
                                    : UiRect{row_rectangle.left - 4.0f, middle - 4.0f, row_rectangle.left + 4.0f,
                                             middle + 4.0f};
#if defined(MAICORD_TOUCH_SHELL)
                    // A touch conversation: Discord's 8 dot (ChannelUnreadBadge) centred on the list's edge at the
                    // highlight's middle, half of it past the edge.
                    if (private_row && g_ui_touch_lists) {
                        const UiRect highlight_rectangle = ui_private_row_touch_highlight(row_rectangle);
                        const float dot = (highlight_rectangle.top + highlight_rectangle.bottom) * .5f;
                        const float edge = row_rectangle.left;
                        unread_rectangle = {edge - 4.0f, dot - 4.0f, edge + 4.0f, dot + 4.0f};
                    }
#endif
                    if (row.unread && !row_selected && !row.muted &&
                        !paint_stream_push_rounded(stream, unread_rectangle, theme.text_primary,
                                                   private_row ? theme.scale.radius_full : theme.scale.radius_sm))
                        return false;
#if defined(MAICORD_TOUCH_SHELL)
                    // A live stage, and on touch a voice channel with a session (Discord's isChannelLive), take the
                    // success colour on their glyph.
                    const auto* voice_info = touch_chrome && row.type == 2 && navigation->voice_extras &&
                                                     navigation->voice_extras->info
                                                 ? voice_channel_info_store_find(*navigation->voice_extras->info, row.id)
                                                 : nullptr;
                    const bool live = row.stage_live || (voice_info && voice_info->start_s);
#endif
                    if (private_row) {
                        const u8 shape = ui_private_avatar_shape(
                            navigation && navigation->private_rows ? navigation->private_rows->state : nullptr,
                            row.id, row.type);
                        if (!ui_private_avatar_placeholder_paint(stream, shape, icon_rectangle, theme))
                            return false;
                    } else if (category) {
                        const auto* record = measure.state ? chat_state_store_find_channel(*measure.state, row.id)
                                                           : nullptr;
                        const Utf8View name =
                            record ? chat_state_store_channel_name(*measure.state, *record) : Utf8View{};
                        const auto geometry = shell_category_geometry(
                            row_rectangle, row,
                            shell_text_width(measure.cache, row.id, kShellMeasureCategoryName, name,
                                             kTextStyleSizeCodeSm, shell_category_name_space(row_rectangle, row)));
                        const Color ink = row_hovered ? theme.text_primary : row_color;
                        const UiRect create = shell_navigation_control_rectangle(row_rectangle, row, channel_row_create);
                        // A toggled category's chevron turns (100 ms linear, the host's chevron_turn): it draws
                        // pointing down, turned toward right; other rows keep their pixel-snapped resting icons.
                        const bool turning = channel_scene->chevron_category == row.id;
                        if (!(turning ? ui_icon_paint_turned(stream, UiIcon::chevron_down, geometry.chevron, ink,
                                                             -kUiQuarterTurn * channel_scene->chevron_turn)
                                      : ui_icon_paint(stream, row.collapsed ? UiIcon::chevron_right
                                                                            : UiIcon::chevron_down,
                                                      geometry.chevron, ink)) ||
                            (ui_rect_has_area(create) && !ui_icon_paint(stream, UiIcon::plus, create, ink)))
                            return false;
                    } else if (thread ? !paint_thread_spine(stream, spine, ui_background_line_color(theme))
                                      : !boost && !ui_icon_paint(stream, channel_row_icon(row), icon_rectangle,
#if defined(MAICORD_TOUCH_SHELL)
                                                                 live
#else
                                                                 row.stage_live
#endif
                                                                     ? ui_icon_role_color(theme, UiIconRole::success)
                                                                     : row_color)) {
                        return false;
                    }
                    // Create Invite and Edit Channel on a hovered or selected
                    // channel: strong on the selected row, dimmer on a hovered one.
                    const u8 controls = category ? 0 : shell_navigation_row_controls(row, row_hovered, row_selected);
                    Color control_ink = row_selected ? theme.text_primary : theme.text_secondary;
                    if (!row_selected) control_ink.alpha *= .8f;
                    if (((controls & channel_row_invite) &&
                         !ui_icon_paint(stream, UiIcon::user_plus,
                                        shell_navigation_control_rectangle(row_rectangle, row, channel_row_invite),
                                        control_ink)) ||
                        ((controls & channel_row_settings) &&
                         !ui_icon_paint(stream, UiIcon::settings,
                                        shell_navigation_control_rectangle(row_rectangle, row, channel_row_settings),
                                        control_ink)))
                        return false;
                    // The divider closes the Boost Goal row, the band of the last leading row, and the pinned
                    // conversations under the last of them (in the rows' 2-DIP gap). On touch it runs 16 DIPs inside
                    // the column's sides, as Discord's hairlines.
                    if ((navigation_lead_row(row.type) || private_row) && row.collapsed &&
                        index + 1 < channel_scene->count) {
                        const float line = row_rectangle.bottom - 1.0f;
                        if (!paint_stream_push(stream, row_rectangle.left + (touch_chrome ? 16.0f : kShellCategoryNameLeft),
                                               line, row_rectangle.right - (touch_chrome ? 16.0f : 3.0f), line + 1.0f,
                                               ui_separator_color(theme)))
                            return false;
                    }
                    if (row.mention_count != 0 &&
                        !paint_stream_push_rounded(stream, badge_layout->rectangle, theme.notification,
                                                   theme.scale.radius_md))
                        return false;
                    if (ShellLimitPill pill{};
                        shell_navigation_limit_pill(row_rectangle, row, row_hovered, row_selected, &pill) &&
                        !paint_limit_pill(stream, pill, theme))
                        return false;
                    UiPluginSlotBadge plugin{};
                    if (shell_navigation_plugin_badge(*channel_scene, index, &plugin) &&
                        !ui_plugin_slot_badge_paint(plugin, channel_scene->widgets, theme, stream))
                        return false;
                    if (row.voice_count && navigation->voice_states &&
                        !paint_voice_participants(stream, row_widget, row_rectangle, *navigation->voice_states,
                                                  channel_navigation->rectangle, theme))
                        return false;
                    if (navigation->voice_extras &&
                        !paint_voice_extras(stream, row_widget, row_rectangle, *navigation->voice_extras, theme))
                        return false;
                    if (channel_scene->drag.active && channel_scene->drag.source_id == row.id) {
                        Color veil = theme.base_lower;
                        veil.alpha = .6f;
                        if (!paint_stream_push_rounded(stream, row_rectangle.left, row_top, row_rectangle.right,
                                          row_top + row_height, veil, theme.scale.radius_sm))
                            return false;
                    }
                }
            }
            if (!paint_drag_visual(stream, channel_scene->drag, theme, 4.0f)) return false;
            if (!paint_stream_pop_clip(stream)) return false;
            if (!ui_scrollbar_paint(stream,
                                    ui_scrollbar_geometry(channel_scene->viewport,
                                                          channel_scene->scroll_dips,
                                                          channel_scene->content_height),
                                    theme))
                return false;
        }
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch You Bar floats over the lists' ends (Discord's): a 16-DIP shade fades them out into the page's floor
    // under the bar (down past the navigation bar), then the bar with radius 16 and a hairline border over its shadow.
    if (touch_chrome && channel_footer) {
        const UiRect bar = channel_footer->rectangle;
        const float left = bar.left - kUiTouchYouBarMargin, right = bar.right + kUiTouchYouBarMargin;
        Color clear = theme.base_lowest;
        clear.alpha = 0;
        if (!paint_stream_push_gradient(stream, {left, bar.top - 16, right, bar.top}, clear, theme.base_lowest) ||
            !paint_stream_push(stream, {left, bar.top, right, bar.bottom + kUiTouchYouBarHeight}, theme.base_lowest) ||
            !paint_stream_push_shadow(stream, bar, {0, 0, 0, .1f}, 16, 2, 4, 2) ||
            !paint_stream_push_rounded_border(stream, bar, theme.surface, theme.tokens.border.subtle, 16, 1))
            return false;
        // The chevron to the account sheet follows the name (text_presentation.cpp writes it in shell_touch_you_name).
        const UiRect name = shell_touch_you_name(bar);
        const float width = navigation ? shell_text_width(measure.cache, measure.state ? measure.state->self_user_id : 0,
                                                          kShellMeasureTouchYou, navigation->touch_you_name,
                                                          text_style_bold, ui_rect_width(name) - 20)
                                       : 0;
        const float x = name.left + width + 4, y = (name.top + name.bottom) * .5f;
        if (navigation && navigation->touch_you_name.bytes &&
            !ui_icon_paint(stream, UiIcon::chevron_down, {x, y - 8, x + 16, y + 8}, theme.text_secondary))
            return false;
        // In a call: the speaker before "In voice" (text_presentation.cpp).
        if (const auto* voice = navigation ? navigation->voice_panel : nullptr;
            voice && voice->state != UiVoicePanelState::hidden &&
            !ui_icon_paint(stream, UiIcon::speaker, shell_touch_you_voice_glyph(name),
                           ui_icon_role_color(theme, UiIconRole::success)))
            return false;
    }
#endif

    if (!ui_background_paint_canvas(stream, title->rectangle, theme, theme.base_lower,
                                    theme.appearance == ThemeAppearance::light ? UiBackgroundTier::lowest
                                                                               : UiBackgroundTier::lower) ||
        (members && !ui_background_paint_canvas(stream, members->rectangle, theme, theme.base_lower)))
        return false;
#if defined(MAICORD_TOUCH_SHELL)
    // The member pane's page (details, Notifications) goes on under the navigation bar, edge to edge.
    if (const UiRect r = members ? members->rectangle : UiRect{};
        touch_chrome && members && r.bottom < root->rectangle.bottom &&
        !ui_background_paint_canvas(stream, {r.left, r.bottom, r.right, root->rectangle.bottom}, theme,
                                    theme.base_lower))
        return false;
#endif
    if (const UiLayoutNode* title_label = ui_scene_node(scene, UiSemantic::title_label)) {
        UiRect line = title_label->rectangle;
        line.top = title->rectangle.top;
        line.bottom = title->rectangle.bottom;
        UiPluginSlotBadge header{};
        if (ui_plugin_slot_line_badge(kUiPluginSlotHeaderToolbar, 0, ui_scene_widget(scene, UiSemantic::title_label), line, nullptr, &header) &&
            !ui_plugin_slot_badge_paint(header, scene.widgets, theme, stream))
            return false;
        // The divider between the name and the channel's topic (text_presentation.cpp writes the topic).
        ShellHeaderTopic topic{};
        if (navigation && measure.state &&
            shell_header_topic(scene, *navigation, visual_selected_channel_id, *measure.state, measure.cache,
                               theme.scale.space_4, &topic) &&
            !paint_stream_push(stream, topic.geometry.divider, theme.tokens.border.strong))
            return false;
        // A content page's row glyph leads its name, as in the official client's header.
        const float middle = (line.top + line.bottom) * .5f;
        if (navigation_page_row(visual_selected_channel_id) &&
            !ui_icon_paint(stream,
                           visual_selected_channel_id == kNavigationHubRowId     ? UiIcon::home
                           : visual_selected_channel_id == kNavigationGuideRowId ? UiIcon::compass
                                                                                 : UiIcon::list_search,
                           {line.left, middle - 10, line.left + 20, middle + 10}, theme.text_secondary))
            return false;
#if defined(MAICORD_TOUCH_SHELL)
        const ChannelRecord* channel =
            measure.state && navigation
                ? chat_state_store_find_channel(*measure.state, visual_selected_channel_id
                                                                     ? visual_selected_channel_id
                                                                     : navigation->selected_channel_id)
                : nullptr;
        if ((scene.layout_flags & ui_shell_layout_touch) && member_toggle && channel &&
            !channel_is_private(channel->type)) {
            const Utf8View name = chat_state_store_channel_name(*measure.state, *channel);
            // A thread (Discord's): its glyph, and its channel's name under it instead of the online count.
            const bool thread = channel->type >= 10 && channel->type <= 12;
            const auto g = shell_touch_title_geometry(
                title_label->rectangle, title->rectangle, true, thread || navigation->touch_online != 0,
                shell_text_width(measure.cache, channel->id, kShellMeasureTouchTitle, name, kShellTouchTitleStyle,
                                 ui_rect_width(title_label->rectangle)),
                !thread);
            if (!ui_icon_paint(stream, thread ? UiIcon::thread : channel->type == 5 ? UiIcon::megaphone : UiIcon::channel,
                               g.glyph, theme.text_secondary) ||
                !ui_icon_paint(stream, UiIcon::chevron_right, g.chevron, theme.text_secondary) ||
                // A channel @everyone cannot view wears a small lock at its glyph's top corner.
                ((navigation->touch_traits & navigation_touch_locked) &&
                 !ui_icon_paint(stream, UiIcon::lock, {g.glyph.right - 8, g.glyph.top - 3, g.glyph.right + 2, g.glyph.top + 7},
                                theme.text_secondary)) ||
                (ui_rect_has_area(g.dot) &&
                 !paint_stream_push_rounded(stream, g.dot, theme.tokens.status.online, theme.scale.radius_full)))
                return false;
        }
#endif
    }
    // On touch the members toggle holds the chat's name (the channel details): it shows no icon.
    if (member_toggle && !touch_chrome) {
        // A one-to-one DM's toggle shows the recipient's profile.
        if (!ui_button_icon_paint(stream, scene.widgets, ui_scene_widget(scene, UiSemantic::member_toggle),
                                  scene.side_panel_profile ? UiIcon::user_circle : UiIcon::members, theme,
                                  members != nullptr, false, UiButtonSurface::palette))
            return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's pushed page header, under its buttons (You's has no height).
    if (const auto* header = ui_scene_node(scene, UiSemantic::page_header);
        header && !ui_background_paint_canvas(stream, header->rectangle, theme, theme.base_lower))
        return false;
#endif
    static constexpr struct {
        UiSemantic semantic;
        UiIcon icon;
        UiButtonSurface surface;
    } toolbar_buttons[]{{UiSemantic::pins_toggle, UiIcon::pin, UiButtonSurface::palette},
                        {UiSemantic::inbox_toggle, UiIcon::inbox, UiButtonSurface::palette},
                        {UiSemantic::settings, UiIcon::settings, UiButtonSurface::opaque},
                        {UiSemantic::private_add, UiIcon::user_plus, UiButtonSurface::palette},
                        {UiSemantic::private_call, UiIcon::phone, UiButtonSurface::palette}};
    for (const auto& item : toolbar_buttons) {
        if (const auto* button = ui_scene_node(scene, item.semantic);
            button && !ui_button_icon_paint(stream, scene.widgets, ui_scene_widget(scene, item.semantic),
                                            touch_chrome && item.semantic == UiSemantic::inbox_toggle
                                                ? UiIcon::bell
                                                : item.icon,
                                            theme, false, false,
                                            touch_chrome ? UiButtonSurface::opaque : item.surface))
            return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's back buttons and the chat's search: bare glyphs on the header, as Discord's (no plate on a
    // gradient theme either; a pressed button still shows its state fill).
    const struct {
        UiSemantic semantic;
        UiIcon icon;
    } page_buttons[]{{UiSemantic::back_button, UiIcon::arrow_left},
                     {UiSemantic::page_back, UiIcon::arrow_left},
                     {UiSemantic::chat_search, UiIcon::search},
                     {UiSemantic::page_bookmarks, UiIcon::bookmark},
                     {UiSemantic::page_reminders, UiIcon::recent}};
    for (const auto& item : page_buttons)
        if (ui_scene_node(scene, item.semantic) &&
            !ui_button_icon_paint(stream, scene.widgets, ui_scene_widget(scene, item.semantic), item.icon, theme, false,
                                  false, UiButtonSurface::opaque))
            return false;
    // Touch: Discord's channel panel rounds its top-left corner off the rail's floor under a hairline border, and a
    // hairline 16 DIPs in from its sides closes the server header. A flat theme fills the corner with the rail's and
    // the panel's colours; a gradient theme shows one gradient behind both, which those fills would cover with a
    // flat disc, so only the hairline rounds it there.
    if (const auto* header = ui_scene_node(scene, UiSemantic::channel_header); touch_chrome && channels && header) {
        const UiRect p = channels->rectangle, h = header->rectangle;
        constexpr float radius = 24;
        Color clear = theme.base_lower;
        clear.alpha = 0;
        const bool flat = !ui_background_active(theme);
        if ((flat && !paint_stream_push(stream, {p.left, p.top, p.left + radius, p.top + radius}, theme.base_lowest)) ||
            (flat && !paint_stream_push_rounded(stream, {p.left, p.top, p.left + 2 * radius, p.top + 2 * radius},
                                                theme.base_lower, radius)) ||
            !paint_stream_push_clip(stream, p) ||
            !paint_stream_push_rounded_border(stream, {p.left, p.top, p.right + radius, p.bottom + radius}, clear,
                                              theme.tokens.border.subtle, radius, 1) ||
            !paint_stream_pop_clip(stream) ||
            (ui_scene_node(scene, UiSemantic::guild_menu) &&
             !paint_stream_push(stream, {h.left + 16, h.bottom - 1, h.right - 16, h.bottom}, theme.tokens.border.subtle)))
            return false;
    }
    // Touch Home's Messages header (Discord's sm buttons): search and Add Friends secondary (a 12% fill under a
    // hairline), New Message primary (the accent with a white plus), each rounded 8.
    const bool touch_home = touch_chrome && scene.view != UiShellView::guild_channel;
    if (touch_home) {
        const Color fill = theme.tokens.state.row_hover, border = theme.tokens.border.outline;
        const auto* search = ui_scene_node(scene, UiSemantic::private_search);
        const auto* friends = ui_scene_node(scene, UiSemantic::friends_button);
        const auto* create = ui_scene_node(scene, UiSemantic::private_create);
        if (search && (!paint_stream_push_rounded_border(stream, search->rectangle, fill, border,
                                                         kShellTouchButtonRadius, 1) ||
                       !ui_icon_paint(stream, UiIcon::search, ui_rect_centered(search->rectangle, kShellTouchButtonGlyph),
                                      theme.text_primary)))
            return false;
        if (friends) {
            const auto g = shell_touch_add_friends_geometry(
                friends->rectangle, shell_text_width(measure.cache, 0, kShellMeasureTouchAddFriends,
                                                     utf8_literal("Add Friends"), kShellTouchButtonStyle,
                                                     ui_rect_width(friends->rectangle)));
            if (!paint_stream_push_rounded_border(stream, friends->rectangle, fill, border, kShellTouchButtonRadius,
                                                  1) ||
                !ui_icon_paint(stream, UiIcon::user_plus, g.glyph, theme.text_primary))
                return false;
        }
        if (create && (!paint_stream_push_rounded(stream, create->rectangle, theme.tokens.emphasis.fill,
                                                  kShellTouchButtonRadius) ||
                       !ui_icon_paint(stream, UiIcon::plus, ui_rect_centered(create->rectangle, kShellTouchButtonGlyph),
                                      theme.tokens.emphasis.text)))
            return false;
        // Active Now: each card (a 12% fill under a hairline), its art tile (the card fill under the subtle border; the
        // activity's glyph, or a speech bubble for a plain text status, unless a picture or an emoji shows, which the
        // media and the text draw) and the avatar's placeholder under its picture, clipped to the strip.
        const auto* strip = ui_scene_node(scene, UiSemantic::active_now);
        const NavigationActiveNow* now = navigation ? navigation->touch_active_now : nullptr;
        if (strip && now && now->count) {
            if (!paint_stream_push_clip(stream, strip->rectangle)) return false;
            ShellTouchActiveGeometry g{};
            for (u32 i = 0; shell_touch_active_card(strip->rectangle, *now, i, &g); ++i) {
                if (!ui_rect_intersects(g.card, strip->rectangle)) continue;
                const NavigationActiveCard& card = now->cards[i];
                if (!paint_stream_push_rounded_border(stream, g.card, fill, border, kShellTouchActiveRadius, 1) ||
                    !paint_stream_push_rounded_border(stream, g.art, fill, theme.tokens.border.subtle,
                                                      kShellTouchActiveArtRadius, 1) ||
                    (!card.art && !card.emoji.bytes &&
                     !ui_icon_paint(stream,
                                    card.glyph ? ui_activity_glyph_icon(static_cast<UiActivityGlyph>(card.glyph))
                                               : UiIcon::message_text,
                                    ui_rect_centered(g.art, 32), theme.text_secondary)) ||
                    !paint_stream_push_rounded(stream, g.avatar, theme.avatar_placeholder,
                                               ui_rect_width(g.avatar) * .5f))
                    return false;
            }
            if (!paint_stream_pop_clip(stream)) return false;
        }
    }
#else
    constexpr bool touch_home = false;
#endif
    if (const auto* search = touch_home ? nullptr : ui_scene_node(scene, UiSemantic::private_search)) {
        const bool hovered = ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::private_search));
#if defined(MAICORD_TOUCH_SHELL)
        // Touch: Discord's search field and the server's invite square beside it, the Messages header's sm buttons (a
        // 12% fill under a hairline, rounded 8), the glyph before "Search".
        const auto* invite = ui_scene_node(scene, UiSemantic::guild_invite);
        if (touch_chrome) {
            const Color fill = theme.tokens.state.row_hover, border = theme.tokens.border.outline;
            if (!paint_stream_push_rounded_border(stream, search->rectangle, fill, border, kShellTouchButtonRadius, 1) ||
                !ui_icon_paint(stream, UiIcon::search, shell_touch_search_glyph(search->rectangle), theme.text_primary) ||
                (invite && !paint_stream_push_rounded_border(stream, invite->rectangle, fill, border,
                                                             kShellTouchButtonRadius, 1)))
                return false;
        } else
#endif
        if (!paint_stream_push_rounded(stream, search->rectangle,
                                       hovered ? ui_background_hover_color(theme, theme.surface_high, .36f)
                                               : ui_background_surface_color(theme, theme.base_lowest, .9f),
                                       theme.scale.radius_sm))
            return false;
    }
    if (const auto* create = touch_home ? nullptr : ui_scene_node(scene, UiSemantic::private_create)) {
        const bool hovered = ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::private_create));
        if (!ui_icon_paint(stream, UiIcon::plus, ui_rect_shrink(create->rectangle, 4),
                           hovered ? theme.text_primary : theme.text_secondary))
            return false;
    }
    // Server header: the dropdown's hover (and open) fill, the chevron after
    // the name (an X while the popout is open), then Invite People.
    if (!banner.visible &&
        !paint_guild_header(stream, scene, navigation, measure, theme,
                            ui_background_hover_color(theme, theme.surface_high, .20f),
                            ui_background_hover_color(theme, theme.surface_high, .28f), theme.text_primary,
                            theme.text_secondary))
        return false;
    // The touch shell has no voice card or You Bar voice buttons (a call collapses to its floating tile).
    if (channel_footer && navigation && navigation->voice_panel && !touch_chrome) {
        const auto& voice = *navigation->voice_panel;
        const UiRect footer = channel_footer->rectangle;
        if (!ui_voice_panel_paint(stream, voice, footer, theme) ||
            !ui_voice_account_controls_paint(stream, voice, footer, theme))
            return false;
        UiPluginSlotNode plugin_nodes[kUiPluginSlotAccountButtons];
        const u32 plugin_count = ui_plugin_slot_account_buttons({plugin_nodes, kUiPluginSlotAccountButtons});
        for (u32 i = 0; i < plugin_count; ++i) {
            const UiRect r = ui_plugin_slot_account_button(footer, i);
            const bool hovered = g_ui_plugin_slot_hover.active &&
                                 g_ui_plugin_slot_hover.surface == kUiPluginSlotAccountPanel &&
                                 g_ui_plugin_slot_hover.index == i;
            const UiPluginSlotNode& node = plugin_nodes[i];
            const bool disabled = (node.state & kUiPluginSlotDisabled) != 0;
            const bool on = !disabled && (node.state & kUiPluginSlotActive) != 0;
            if (((hovered && !disabled) || on) &&
                !paint_stream_push_rounded(stream, r,
                                           on ? ui_background_hover_color(theme, theme.interactive, .28f)
                                              : ui_background_hover_color(theme, theme.surface_high, .20f),
                                           theme.scale.radius_sm))
                return false;
            if (!ui_icon_paint(stream, ui_plugin_slot_icon(node), ui_rect_shrink(r, 7),
                               disabled ? ui_background_muted_text_color(theme)
                                        : ui_plugin_slot_ink(theme, node.tone, theme.text_secondary)) ||
                (node.badge && !ui_plugin_slot_count_paint(stream, r, node.badge, theme)))
                return false;
        }
    }
    if (const auto* friends = touch_home ? nullptr : ui_scene_node(scene, UiSemantic::friends_button)) {
        const bool hovered = ui_widget_handle_equal(scene.widgets.hovered, ui_scene_widget(scene, UiSemantic::friends_button));
        // The Message Requests page shares the view; its own sidebar row is the selected one then.
        const bool selected = scene.view == UiShellView::friends && !(navigation && navigation->requests_mode);
        if (!paint_stream_push_rounded(stream, friends->rectangle, selected
            ? ui_background_hover_color(theme, theme.interactive, .28f)
        : hovered ? ui_background_hover_color(theme, theme.surface_high, .20f)
                  : ui_background_surface_color(theme, theme.base_lower, .12f), theme.scale.radius_sm))
            return false;
        // The people glyph leads the label, as on the official client's Friends row.
        const UiRect content = friends->content_rectangle;
        const float middle = (content.top + content.bottom) * .5f;
        if (!ui_icon_paint(stream, UiIcon::members, {content.left, middle - 10.f, content.left + 20.f, middle + 10.f},
                           selected || hovered ? theme.text_primary : theme.text_secondary))
            return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's details page: its header, then the members in cards under it (channel_details_scene.hpp).
    const UiChannelDetails* details = members && member_scene ? member_scene->details : nullptr;
    if (details && !ui_channel_details_paint(*details, member_scene->scroll_dips, theme, stream))
        return false;
#endif
    if (members && member_scene && member_scene->active) {
#if defined(MAICORD_TOUCH_SHELL)
        if (!paint_stream_push_clip(stream, details ? member_scene->viewport : members->rectangle)) {
#else
        if (!paint_stream_push_clip(stream, members->rectangle)) {
#endif
            return false;
        }
        for (u32 index = 0; index < member_scene->count; ++index) {
            const MemberListRowWidget& row = member_scene->rows[index];
            const UiLayoutNode* row_layout = member_list_scene_layout_node(*member_scene, row.widget);
            if (!row_layout) return false;
            const bool resident = member_list_scene_row_resident(*member_scene, index);
            if (resident && row.kind == MemberListRowKind::group) continue;
#if defined(MAICORD_TOUCH_SHELL)
            if (details && !ui_channel_details_paint_row(*member_scene, index, row_layout->rectangle, theme, stream))
                return false;
#endif
            const UiLayoutNode* avatar_layout = member_list_scene_layout_node(*member_scene, row.avatar);
            if (!avatar_layout ||
                !paint_stream_push_rounded(stream, avatar_layout->rectangle, theme.avatar_placeholder, theme.scale.radius_xl))
                return false;
            if (const auto* label = resident ? nullptr : member_list_scene_layout_node(*member_scene, row.label);
                !resident && (!label || !paint_stream_push_rounded(
                                            stream, label->content_rectangle.left, label->content_rectangle.top + 9.0f,
                                            minimum(label->content_rectangle.right, label->content_rectangle.left + 92.0f),
                                            label->content_rectangle.top + 17.0f, theme.avatar_placeholder,
                                            theme.scale.radius_sm)))
                return false;
        }
        if (!paint_stream_pop_clip(stream) ||
            !ui_scrollbar_paint(stream,
                                ui_scrollbar_geometry(member_scene->viewport, member_scene->scroll_dips,
                                                      member_scene->content_height),
                                theme))
            return false;
    }
    const ChannelViewRow* selected_row =
        navigation ? navigation_view_find_channel(*navigation, navigation->selected_channel_id)
                   : nullptr;
    const bool composer_enabled =
        selected_row && (selected_row->actions & channel_action_send_messages) != 0;
    // Follow raises the card as if it could post: its button is live.
    const bool follow =
        composer_scene && composer_scene->active && composer_scene->follow != MessageComposerFollow::none;
    const bool raised = composer_enabled || follow;
    if (!composer) return true;
#if defined(MAICORD_TOUCH_SHELL)
    // A page in the chat's place (Channels & Roles, the Server Hub, the Server Guide, the thread list) passes no
    // composer: the touch shell has no empty box under it.
    if (!composer_scene) return true;
#endif
    const UiLayoutNode* composer_surface =
        composer_scene && composer_scene->active
            ? ui_widget_manager_layout_node(composer_scene->widgets, composer_scene->surface)
            : nullptr;
    if (composer_scene && composer_scene->active && !composer_surface) return false;
    UiRect composer_rectangle = composer_surface ? composer_surface->rectangle : composer->rectangle;
    // One rounded input surface: focus lifts the outer border instead of
    // nesting a second outlined field inside.
    const bool composer_focused =
        composer_scene && composer_scene->active && composer_scene->model && composer_scene->model->focused;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's box: Discord mobile's rounder corners.
    static_assert(kUiTouchSendRadius == kMessageComposerTouchRadius - kMessageComposerTouchInset);
    // The suggestion card over the box takes the box's corners.
    static_assert(kUiTouchSuggestionRadius == kMessageComposerTouchRadius);
    const bool touch_box =
        composer_scene && composer_scene->active && message_composer_scene_touch_box(*composer_scene);
    const float box_radius = touch_box ? kMessageComposerTouchRadius : ui_theme_metrics(theme.styles).edit_radius;
    // The strip lies over the box.
    if (touch_box && message_composer_scene_attachment_row(*composer_scene) == message_composer_attachment_row_touch)
        composer_rectangle.top =
            ui_widget_manager_layout_node(composer_scene->widgets, composer_scene->attachments)->rectangle.bottom;
    // On a flat theme Discord mobile's box (its chat input tokens): the neutral grey #97979F at 10.6% composed onto the
    // surface (Onyx #19191C; the dark preset's surface_high), under the grey at 16% (20% focused) for its border.
    const bool touch_flat = touch_box && raised && !ui_background_active(theme);
#else
    constexpr bool touch_flat = false;
    const float box_radius = ui_theme_metrics(theme.styles).edit_radius;
#endif
    constexpr Color kNeutral{151 / 255.f, 151 / 255.f, 159 / 255.f, 1};
    const Color& s = theme.surface;
    const Color box_fill = touch_flat ? Color{s.red + (kNeutral.red - s.red) * .106f,
                                              s.green + (kNeutral.green - s.green) * .106f,
                                              s.blue + (kNeutral.blue - s.blue) * .106f, 1}
                           : raised ? theme.surface_high
                                    : theme.base_low;
    const Color box_border = touch_flat         ? Color{kNeutral.red, kNeutral.green, kNeutral.blue,
                                                        composer_focused ? .2f : .16f}
                             : !raised          ? theme.base_lower
                             : composer_focused ? theme.interactive_hover
                                                : theme.interactive;
    const Color& edit_fill = touch_flat ? box_fill : theme.surface_high;
    if (!ui_background_paint_surface(stream, composer_rectangle, theme, box_fill, box_border, box_radius, 1, 1,
                                     UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                     UiBackgroundBorderTone::palette))
        return false;
    if (!composer_scene || !composer_scene->active) return true;
    const UiLayoutNode* attachment =
        message_composer_scene_layout_node(*composer_scene, MessageComposerControl::add_attachment);
    const UiLayoutNode* reply =
        ui_widget_manager_layout_node(composer_scene->widgets, composer_scene->reply);
    const UiLayoutNode* edit =
        message_composer_scene_layout_node(*composer_scene, MessageComposerControl::edit);
    const UiLayoutNode* emoji =
        message_composer_scene_layout_node(*composer_scene, MessageComposerControl::emoji);
    const UiLayoutNode* send =
        message_composer_scene_layout_node(*composer_scene, MessageComposerControl::send);
    const UiLayoutNode* typing =
        message_composer_scene_layout_node(*composer_scene, MessageComposerControl::typing_indicator);
    // Voice messages: the microphone replaces Send on an empty draft; while a
    // recording exists Add deletes it and Emoji stops or plays it.
    const UiComposerVoiceMode voice_mode = message_composer_scene_voice_mode(*composer_scene);
    const bool voice_bar = ui_composer_voice_bar_visible(voice_mode) && composer_scene->voice;
    const UiIcon voice_secondary = voice_mode == UiComposerVoiceMode::recording ? UiIcon::stop
                                   : voice_mode == UiComposerVoiceMode::sending ? UiIcon::sending
                                   : composer_scene->voice && composer_scene->voice->playing ? UiIcon::pause
                                                                                            : UiIcon::play;
#if defined(MAICORD_TOUCH_SHELL)
    // A touch send waiting for its uploads shows the sending icon.
    const UiIcon send_icon = composer_scene->send_waiting                     ? UiIcon::sending
                             : voice_mode == UiComposerVoiceMode::available ? UiIcon::mic
                             : voice_mode == UiComposerVoiceMode::sending   ? UiIcon::sending
                                                                            : UiIcon::send;
#else
    const UiIcon send_icon = voice_mode == UiComposerVoiceMode::available ? UiIcon::mic
                             : voice_mode == UiComposerVoiceMode::sending ? UiIcon::sending
                                                                          : UiIcon::send;
#endif
    const bool send_ready = voice_mode == UiComposerVoiceMode::none ? message_composer_scene_can_send(*composer_scene)
                            : voice_mode == UiComposerVoiceMode::available
                                ? composer_enabled
                                : voice_mode != UiComposerVoiceMode::sending;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's Send is Discord mobile's accent-filled square; the microphone at rest is a plain icon there.
    const UiButtonSurface send_surface =
        !(scene.layout_flags & ui_shell_layout_touch) ? UiButtonSurface::send
        : voice_mode == UiComposerVoiceMode::available ? UiButtonSurface::opaque
                                                       : UiButtonSurface::accent;
    const bool send_selected = send_ready && send_surface != UiButtonSurface::opaque;
    // The open media sheet turns the box's add button into its close button.
    const UiIcon add_icon = !touch_box                    ? UiIcon::attachment
                            : composer_scene->media_sheet ? UiIcon::close
                                                          : UiIcon::plus;
#else
    constexpr UiButtonSurface send_surface = UiButtonSurface::send;
    const bool send_selected = send_ready;
    constexpr UiIcon add_icon = UiIcon::attachment;
#endif
    if (follow) {
        if (!send || !typing || !paint_follow_button(*composer_scene, send->rectangle, theme, stream))
            return false;
    } else if (!attachment || !edit || !emoji || !send || !typing ||
        (!background && !paint_stream_push_rounded_border(stream, edit->rectangle,
                                                          composer_enabled ? edit_fill : theme.base_low,
                                                          Color{}, ui_theme_metrics(theme.styles).control_radius,
                                                          0.0f)) ||
        (voice_bar && !ui_composer_voice_bar_paint(*composer_scene->voice, edit->content_rectangle, theme, stream)) ||
        (composer_scene->command.avatar.kind == MediaAssetKind::none &&
         !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->add_attachment,
                              composer_scene->command.name_bytes ? UiIcon::command :
                              voice_bar ? UiIcon::trash : add_icon, theme)) ||
        (message_composer_scene_control_visible(*composer_scene, MessageComposerControl::gif) &&
         !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->gif, UiIcon::gif, theme)) ||
        (message_composer_scene_control_visible(*composer_scene, MessageComposerControl::sticker) &&
         !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->sticker, UiIcon::sticker,
                               theme)) ||
        !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->emoji,
                              voice_bar ? voice_secondary
#if defined(MAICORD_TOUCH_SHELL)
                              : composer_scene->expression_keyboard ? UiIcon::keyboard
#endif
                                        : UiIcon::emoji,
                              theme) ||
        !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->send, send_icon, theme,
                              send_selected, false, send_surface)) {
        return false;
    }
    UiPluginSlotNode plugin_nodes[kMessageComposerPluginSlots];
    const u32 plugin_count = follow ? 0u : minimum<u32>(
        composer_scene->plugin_count,
        ui_plugin_slot_toolbar(kUiPluginSlotComposerToolbar, {plugin_nodes, kMessageComposerPluginSlots}));
    for (u32 i = 0; i < plugin_count; ++i) {
        const UiPluginSlotNode& node = plugin_nodes[i];
        const UiLayoutNode* cell = ui_widget_manager_layout_node(composer_scene->widgets, composer_scene->plugin_slots[i]);
        if (node.state & kUiPluginSlotDisabled) {
            // A disabled button keeps its place, dimmed, and ignores the pointer.
            if (!cell || !ui_icon_paint(stream, ui_plugin_slot_icon(node), ui_rect_shrink(cell->rectangle, 7),
                                        ui_background_muted_text_color(theme)))
                return false;
        } else if (!ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->plugin_slots[i],
                                         ui_plugin_slot_icon(node), theme, (node.state & kUiPluginSlotActive) != 0)) {
            return false;
        }
        if (node.badge && cell && !ui_plugin_slot_count_paint(stream, cell->rectangle, node.badge, theme))
            return false;
    }
    if (message_composer_scene_attachment_row(*composer_scene) &&
        !ui_composer_attachment_strip_paint_base(message_composer_scene_attachment_view(*composer_scene, true), theme,
                                                 stream))
        return false;
#if defined(MAICORD_TOUCH_SHELL)
    if (composer_scene->reply_message_id != 0 && touch_box) {
        if (!reply || !paint_touch_reply_strip(*composer_scene, *reply, theme, stream) ||
            (composer_scene->reply_mention_visible &&
             !shell_presentation_paint_reply_mention(*composer_scene, theme, stream)))
            return false;
    } else
#endif
    if (composer_scene->reply_message_id != 0) {
        if (!reply ||
            !ui_background_paint_surface(stream, reply->rectangle, theme, theme.base_lower,
                                         theme.interactive, ui_theme_metrics(theme.styles).compact_radius,
                                         0, 1, UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                         UiBackgroundBorderTone::palette))
            return false;
        const auto* cancel =
            message_composer_scene_layout_node(*composer_scene, MessageComposerControl::cancel_reply);
        if (!cancel ||
            !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->reply_cancel,
                                  UiIcon::close, theme, false, true, UiButtonSurface::palette))
            return false;
        if (composer_scene->reply_mention_visible &&
            !shell_presentation_paint_reply_mention(*composer_scene, theme, stream))
            return false;
    }
    if (message_composer_scene_command_bar_name(*composer_scene).bytes) {
        const auto* bar = ui_widget_manager_layout_node(composer_scene->widgets, composer_scene->command_bar);
        if (!bar ||
            !ui_background_paint_surface(stream, bar->rectangle, theme, theme.base_lower, theme.interactive,
                                         ui_theme_metrics(theme.styles).compact_radius, 0, 1,
                                         UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                         UiBackgroundBorderTone::palette) ||
            !ui_button_icon_paint(stream, composer_scene->widgets, composer_scene->command_close, UiIcon::circle_x,
                                  theme, false, true, UiButtonSurface::palette))
            return false;
    }
    // Typing dots animate in the composer overlay; a notice keeps resting ones.
    if (message_composer_scene_typing_label(*composer_scene).bytes != 0 && !composer_scene->typing_dots &&
        !ui_typing_dots_paint(stream, typing_dots_box(*typing),
                              composer_scene->status_is_error ? theme.notification : theme.text_primary,
                              kUiTypingDotsRest))
        return false;
    // The selected command's option chips (1 DIP
    // border): the value segment frames the chip and the name segment sits on
    // its leading end. The active chip's border is the focus colour, a chip
    // that failed its check the danger colour.
    if (composer_presentation && composer_presentation->geometry_active && composer_presentation->chips.count) {
        // A chip is taller than its line (text_pill_extent): its clip reaches into the editor's padding for the overshoot.
        const float overshoot = ui_theme_metrics(theme.styles).composer_padding;
        const UiRect chip_clip{edit->content_rectangle.left, edit->content_rectangle.top - overshoot,
                               edit->content_rectangle.right, edit->content_rectangle.bottom + overshoot};
        if (!paint_stream_push_clip(stream, chip_clip)) return false;
        const float radius = theme.scale.radius_sm;
        for (u32 i = 0; i < composer_presentation->chips.count; ++i) {
            const auto& chip = composer_presentation->chips[i];
            const bool key = ui_rect_has_area(chip.key), value = ui_rect_has_area(chip.value);
            const UiRect box = !key     ? chip.value
                               : !value ? chip.key
                                        : UiRect{minimum(chip.key.left, chip.value.left),
                                                 minimum(chip.key.top, chip.value.top),
                                                 maximum(chip.key.right, chip.value.right),
                                                 maximum(chip.key.bottom, chip.value.bottom)};
            const Color border = chip.flags & message_composer_chip_error    ? theme.tokens.text.danger
                                 : chip.flags & message_composer_chip_active ? theme.tokens.border.focus
                                                                             : theme.tokens.option.border;
            if (!paint_stream_push_rounded_border(stream, box, theme.tokens.option.fill, border, radius, 1))
                return false;
            if (!key) continue;
            const UiRect name{chip.key.left + 1, chip.key.top + 1, value ? chip.key.right : chip.key.right - 1,
                              chip.key.bottom - 1};
            if (!paint_stream_push_rounded(stream, name, theme.tokens.option.key, maximum(0.f, radius - 1)) ||
                (value && !paint_stream_push(stream, minimum(name.right, name.left + radius), name.top, name.right,
                                             name.bottom, theme.tokens.option.key)))
                return false;
        }
        if (!paint_stream_pop_clip(stream)) return false;
    }
    if (composer_presentation && composer_presentation->geometry_active && composer_scene->model->focused) {
        for (u32 i = 0; i < composer_presentation->composition.count; ++i) {
            auto mark = composer_presentation->composition[i];
            mark.attributes.line_style = TextCompositionLineStyle::none;
            if (!text_composition_paint_mark(stream, mark, edit->content_rectangle, theme.text_primary))
                return false;
        }
    }
    return true;
}

UiRect caret_pixel_rectangle(const UiRect& caret, const UiRect& clip, u32 dpi) noexcept {
    if (!ui_rect_valid_or_empty(caret) || !ui_rect_has_area(clip)) return {};
    const auto floor_pixel = [](float value) noexcept {
        const auto integer = static_cast<i32>(value);
        return static_cast<float>(integer - (value < integer ? 1 : 0));
    };
    const float scale = maximum(dpi, 1u) / 96.0f;
    const float left_limit = -floor_pixel(-clip.left * scale);
    const float right_limit = floor_pixel(clip.right * scale) - 1;
    if (right_limit < left_limit) return {};
    const float x = maximum(left_limit, minimum(right_limit, floor_pixel(caret.left * scale + .5f)));
    const float top = floor_pixel(maximum(caret.top, clip.top) * scale + .5f);
    const float bottom = floor_pixel(minimum(caret.bottom, clip.bottom) * scale + .5f);
    return bottom > top ? UiRect{x / scale, top / scale, (x + 1) / scale, bottom / scale} : UiRect{};
}
bool shell_presentation_build_composer_overlay(const MessageComposerScene* scene,
                                               const MessageComposerPresentationInput& input,
                                               const Theme& theme, PaintStream* paint, u32 dpi,
                                               UiTypingDotsPaint* dots) noexcept {
    if (dots) reset_value(dots);
    // Typing dots: always three quads, so a step patches only their geometry
    // (renderer_step_typing_dots).
    if (scene && scene->active && scene->typing_dots && message_composer_scene_typing_label(*scene).bytes) {
        const auto* typing = message_composer_scene_layout_node(*scene, MessageComposerControl::typing_indicator);
        const UiRect row = typing ? typing_dots_box(*typing) : UiRect{};
        const u32 first = paint->count;
        if (typing && (!paint_stream_push_clip(paint, {typing->rectangle.left, typing->rectangle.top,
                                                       typing->rectangle.right,
                                                       typing->rectangle.bottom + kUiTypingLabelDrop}) ||
                       !ui_typing_dots_paint(paint, row, theme.text_primary, scene->typing_phase)))
            return false;
        if (typing && dots) {
            const PaintClip& clip = paint->clips[paint->clip_stack[paint->clip_depth - 1]];
            *dots = {row, {clip.left, clip.top, clip.right, clip.bottom}, theme.text_primary, first,
                     paint->count - first, scene->typing_phase};
        }
        if (typing && !paint_stream_pop_clip(paint)) return false;
    }
    // Spelling marks stay visible without focus; the caret needs it.
    const bool focused = scene && scene->model && scene->model->focused;
    if (!scene || !scene->active || !scene->model || !input.geometry_active || (!focused && !input.composition.count))
        return true;
    const auto* edit = message_composer_scene_layout_node(*scene, MessageComposerControl::edit);
    if (!edit || !paint_stream_push_clip(paint, edit->content_rectangle)) return false;
    bool ok = true;
    for (u32 i = 0; ok && i < input.composition.count; ++i) {
        const auto& attributes = input.composition[i].attributes;
        // Uncoloured error marks (misspellings) use the danger token.
        const Color fallback =
            attributes.attribute == TextCompositionAttribute::input_error ? theme.tokens.accent.danger : theme.text_primary;
        ok = text_composition_paint_line(
            paint, ui_rect_intersection(input.composition[i].rectangle, edit->content_rectangle), attributes, fallback);
    }
    if (ok && focused) {
        // A hidden caret keeps a transparent quad, so a blink changes one
        // quad's colour rather than the batch structure and the renderer can
        // limit its damage to the caret.
        const auto r = caret_pixel_rectangle(input.caret, edit->content_rectangle, dpi);
        Color color = theme.text_primary;
        if (!input.caret_visible) color.alpha = 0;
        if (ui_rect_has_area(r)) ok = paint_stream_push(paint, r, color);
    }
    return paint_stream_pop_clip(paint) && ok;
}

// Out of line: inlined into the shell text build, it makes that build too large for the renderer to inline.
__declspec(noinline) bool shell_presentation_guild_banner_visible(const UiScene& scene,
                                                                  const ShellNavigationScene* channel_scene) noexcept {
    const UiLayoutNode* channels = ui_scene_node(scene, UiSemantic::channel_sidebar);
    const UiLayoutNode* header = ui_scene_node(scene, UiSemantic::channel_header);
    return channel_scene && channel_scene->banner_inset > 0 && channels && header &&
           ui_guild_banner_geometry(channels->rectangle, header->rectangle, channel_scene->scroll_dips, false).visible;
}

bool shell_presentation_build_guild_banner_overlay(const UiScene& scene, const NavigationView* navigation,
                                                   const ShellNavigationScene* channel_scene, const Theme& theme,
                                                   PaintStream* stream, ShellTextMeasure measure) noexcept {
    const UiLayoutNode* channels = ui_scene_node(scene, UiSemantic::channel_sidebar);
    const UiLayoutNode* header = ui_scene_node(scene, UiSemantic::channel_header);
    if (!channel_scene || channel_scene->banner_inset <= 0 || !channels || !header) return true;
    const auto banner = ui_guild_banner_geometry(channels->rectangle, header->rectangle, channel_scene->scroll_dips,
                                                 channel_scene->banner_header_hovered);
    if (!banner.visible) return true;
    const UiRect bar = banner.header;
    // Header shade: a blurred 52% black ellipse behind the header
    // text, fading with the banner; a top-down scrim of the same strength.
    Color shade = theme.tokens.overlay.scrim_light;
    shade.alpha *= banner.scrim;
    Color clear = shade;
    clear.alpha = 0;
    if (shade.alpha > 0 &&
        !paint_stream_push_gradient(stream, {bar.left, bar.top, bar.right, bar.bottom + 4}, shade, clear))
        return false;
    // Header glass: its 1 DIP lower edge comes in with the glass.
    Color edge = ui_separator_color(theme);
    edge.alpha *= banner.glass;
    if (edge.alpha > 0 && !paint_stream_push(stream, bar.left, bar.bottom, bar.right, bar.bottom + 1, edge))
        return false;
    return paint_guild_header(stream, scene, navigation, measure, theme, theme.tokens.state.hover,
                              theme.tokens.state.pressed, theme.tokens.text.on_accent, theme.tokens.text.on_accent);
}

bool shell_presentation_build_member_status_overlay(const MemberListScene* member_scene, const Theme& theme,
                                                    PaintStream* stream) noexcept {
    if (!member_scene || !member_scene->active) return true;
    if (!ui_rect_has_area(member_scene->viewport) ||
        !paint_stream_push_clip(stream, member_scene->viewport))
        return false;
    const MemberListRowWidget* hovered_row = member_list_scene_resolve(*member_scene, member_scene->widgets.hovered);
    const u64 media_stamp = member_media_scene_stamp(*member_scene);
    // The account's own row shows the frame's own status, as other rows show their live record.
    const UiPresence self = member_scene->self_presence ? *member_scene->self_presence : UiPresence::unknown;
    const u64 self_user = self != UiPresence::unknown && member_scene->state ? member_scene->state->self_user_id : 0;
    for (u32 index = 0; index < member_scene->count; ++index) {
        const MemberListRowWidget& row = member_scene->rows[index];
        if (!member_list_scene_row_resident(*member_scene, index) ||
            row.kind != MemberListRowKind::member)
            continue;
        const UiLayoutNode* status = member_list_scene_layout_node(*member_scene, row.status);
        if (!status) return false;
        if (hovered_row == &row) {
            const auto* node = member_list_scene_layout_node(*member_scene, row.widget);
            if (node && !paint_stream_push_rounded(stream, node->rectangle.left + 4,
                                                   node->rectangle.top + 2, node->rectangle.right - 4,
                                                   node->rectangle.bottom - 2, theme.tokens.state.hover,
                                                   theme.scale.radius_md))
                return false;
        }
        const auto tag = member_list_badge(*member_scene, media_stamp, index);
        if (tag.owner.generation && !ui_badge_paint(tag, member_scene->widgets, theme, stream))
            return false;
        if (!ui_plugin_slot_badge_paint(member_list_plugin_badge(*member_scene, index), member_scene->widgets, theme,
                                        stream))
            return false;
        const GuildMemberRecord* member = member_scene->members && row.source_row.member_slot < member_scene->members->capacity
                                              ? &member_scene->members->records[row.source_row.member_slot]
                                              : nullptr;
        // Rows without a server record (private conversations) carry their resolved status.
        const auto presence = row.user_id == self_user ? self
                              : static_cast<UiPresence>(member ? member->status : row.source_row.status);
        const bool mobile =
            member_scene->users &&
            ui_presence_mobile(presence, user_store_client_status(*member_scene->users, row.user_id));
        if (!ui_presence_paint(stream, status->rectangle, presence, theme.base_lower, theme, mobile))
            return false;
        // The activity glyph leads the status line (shell_text_presentation).
        UiActivityStatus activity{};
        const UiLayoutNode* label = member_list_scene_layout_node(*member_scene, row.label);
        if (label && member_list_row_status(*member_scene, index, {}, &activity) &&
            activity.glyph != UiActivityGlyph::none &&
            !ui_icon_paint(stream, ui_activity_glyph_icon(activity.glyph),
                           ui_activity_glyph_rectangle(member_list_row_status_line(label->content_rectangle)),
                           theme.tokens.status.online))
            return false;
    }
    return paint_stream_pop_clip(stream);
}

bool shell_presentation_build_guild_rail_overlay(const UiScene& scene, const GuildRailScene* guild_scene,
                                                 const Theme& theme, PaintStream* stream) noexcept {
    const UiLayoutNode* guild = ui_scene_node(scene, UiSemantic::guild_rail);
    const UiLayoutNode* navigation = ui_scene_node(scene, UiSemantic::guild_navigation);
    if (!guild_scene || !guild_scene->active || !guild || !navigation) return true;
    if (!paint_stream_push_clip(stream, navigation->rectangle)) return false;
    // A rail-coloured ring drawn over the icon's media separates the lower
    // badge from the icon.
    for (u32 index = 0; index < guild_scene->count; ++index) {
        const GuildRailRowWidget& row_widget = guild_scene->rows[index];
        const GuildViewRow& row = row_widget.view;
        const UiLayoutNode* layout = guild_rail_scene_layout_node(*guild_scene, row_widget);
        if (!layout) return false;
        const UiRect rectangle = guild_rail_icon_rectangle(layout->rectangle);
        const bool outside = scene.layout_flags & ui_shell_layout_rail_top
                                 ? rectangle.right <= guild->rectangle.left || rectangle.left >= guild->rectangle.right
                                 : rectangle.bottom <= guild->rectangle.top || rectangle.top >= guild->rectangle.bottom;
        if (outside || (row.folder_role == GuildFolderRole::header && row.folder_expanded)) continue;
        if (row.mention_count != 0 &&
            !paint_rail_badge(stream, ui_mention_badge_guild_rectangle(rectangle, row.mention_count), theme))
            return false;
        // Plugin badge on the opposite (top-right) corner.
        UiPluginSlotCorner plugin{};
        if (guild_rail_plugin_corner(*guild_scene, index, &plugin) &&
            !ui_plugin_slot_corner_paint(plugin, theme.base_lowest, theme, stream))
            return false;
#if defined(MAICORD_TOUCH_SHELL)
        // The server of the call you are in (captures 47, 48): Discord's 16 green disc in the icon's top-right corner,
        // cut 3 out of the rail, with a 10 white speaker.
        if (row.id && row.id == guild_scene->touch_voice_guild && row.folder_role != GuildFolderRole::header) {
            constexpr float disc = 16, cut = 3, glyph = 10;
            constexpr Color green{0, 133.f / 255, 69.f / 255, 1}; // measured on capture 47: #008545
            const UiRect r{rectangle.right - disc, rectangle.top, rectangle.right, rectangle.top + disc};
            if (!paint_stream_push_rounded_border(stream, r.left - cut, r.top - cut, r.right + cut, r.bottom + cut,
                                                  green, theme.base_lowest, disc * .5f + cut, cut) ||
                !ui_icon_paint(stream, UiIcon::speaker, ui_rect_centered(r, glyph), kDefaultTheme.tokens.text.on_accent))
                return false;
        }
#endif
    }
    return paint_stream_pop_clip(stream);
}

#if defined(MAICORD_TOUCH_SHELL)
namespace {
// Touch Home's Active Now: each shown card's status at its avatar's corner.
bool active_now_statuses(const UiScene& scene, const NavigationView* navigation, const Theme& theme,
                         PaintStream* stream) noexcept {
    const UiLayoutNode* strip = ui_scene_node(scene, UiSemantic::active_now);
    const NavigationActiveNow* now = navigation ? navigation->touch_active_now : nullptr;
    if (!strip || !now || !now->count) return true;
    if (!paint_stream_push_clip(stream, strip->rectangle)) return false;
    ShellTouchActiveGeometry g{};
    bool ok = true;
    for (u32 i = 0; ok && shell_touch_active_card(strip->rectangle, *now, i, &g); ++i)
        ok = !ui_rect_intersects(g.card, strip->rectangle) ||
             ui_presence_paint(stream, ui_private_row_status_rectangle(g.avatar),
                               static_cast<UiPresence>(now->cards[i].presence), theme.base_lower, theme);
    return paint_stream_pop_clip(stream) && ok;
}
} // namespace
#endif

bool shell_presentation_build_account_status_overlay(const UiScene& scene, const NavigationView* navigation,
                                                     const Theme& theme, PaintStream* stream) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (!active_now_statuses(scene, navigation, theme, stream)) return false;
#endif
    const UiLayoutNode* footer = ui_scene_node(scene, UiSemantic::channel_footer);
    if (!footer || !navigation || navigation->self_presence == UiPresence::unknown) return true;
    // The corner of conversation rows, cut from the panel's fill (on touch the You Bar's).
#if defined(MAICORD_TOUCH_SHELL)
    const Color& cut = scene.layout_flags & ui_shell_layout_touch ? theme.surface : theme.surface_high;
#else
    const Color& cut = theme.surface_high;
#endif
    return ui_presence_paint(stream, ui_private_row_status_rectangle(ui_account_avatar_rectangle(footer->rectangle)),
                             navigation->self_presence, cut, theme);
}

} // namespace maicord
#pragma clang attribute pop
