#pragma once

#include "maicord/ui/shell/navigation_view.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/chat/messages/typing_indicator.hpp"

namespace maicord {
struct GuildRailScene;
struct MemberListScene;
struct MessageComposerPresentationInput;
struct MessageComposerScene;
struct ShellNavigationScene;
struct UiTextMeasureCache;

// Names the chrome places a glyph after (the server name's chevron, a
// category's chevron) are measured in the shell text's own style; both the
// chrome and the text pass take the same width from the cache.
struct ShellTextMeasure {
    const ChatStateStore* state;
    UiTextMeasureCache* cache;
};
inline constexpr u16 kShellMeasureCategoryName = 1, kShellMeasureGuildName = 2, kShellMeasureBoostCount = 3;
// Width of `text` in `style_flags` on one line, at most `maximum_width`;
// `maximum_width` without a cache or when measuring fails.
float shell_text_width(UiTextMeasureCache* cache, u64 source_id, u16 item, const Utf8View& text, u32 style_flags,
                       float maximum_width) noexcept;
// The server header: the server's badge (16 DIPs, when it has one) with the name 6 DIPs after it, the name (`name`
// DIPs wide at most) then the chevron 4 DIPs after it, inside the dropdown's 8-DIP padding.
struct ShellGuildHeaderGeometry {
    UiRect name, chevron, hover, badge;
};
ShellGuildHeaderGeometry shell_guild_header_geometry(const UiRect& menu, float name_width, bool badge) noexcept;
// The available name width in the dropdown.
float shell_guild_header_name_space(UiRect menu, bool badge) noexcept;
// A category's name line, ending before its create control, and its chevron.
struct ShellCategoryGeometry {
    UiRect name, chevron;
};
ShellCategoryGeometry shell_category_geometry(const UiRect& row, const ChannelViewRow& view, float name_width) noexcept;
float shell_category_name_space(const UiRect& row, const ChannelViewRow& view) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch chat's header (Discord's): the name in the heading style (a server channel's glyph before it), the chevron
// to the channel details 4 DIPs after it, and under it, when known, the online count after a green dot.
inline constexpr u16 kShellMeasureTouchTitle = 4;
// The phone call sheet's channel title (UiCallContent::title_width) measures in the same style under this item.
inline constexpr u16 kShellMeasureTouchCallTitle = 11;
inline constexpr u32 kShellTouchTitleStyle = text_style_heading_3 | text_style_bold;
// A tile's name pill (the call sheet's body-sm semibold label; UiCallParticipant::name_width) measures under this item.
inline constexpr u16 kShellMeasureTouchCallName = 12;
inline constexpr u32 kShellTouchCallNameStyle = kTextStyleSizeCodeSm | text_style_bold;
struct ShellTouchTitleGeometry {
    UiRect glyph, name, chevron, dot, online;
};
// `dot`: the line under the name starts with the online dot (a channel's count); a thread's parent channel has none.
ShellTouchTitleGeometry shell_touch_title_geometry(const UiRect& label, const UiRect& bar, bool glyph, bool online,
                                                   float name_width, bool dot = true) noexcept;
// The touch server header (the guild menu, 42 high): the name in the heading style, the verified badge and the
// chevron to the server sheet after it, the members line under it.
inline constexpr u16 kShellMeasureTouchGuild = 5;
inline constexpr u32 kShellTouchGuildStyle = text_style_heading_2 | text_style_bold;
struct ShellTouchGuildGeometry {
    UiRect name, badge, chevron, members;
};
ShellTouchGuildGeometry shell_touch_guild_geometry(const UiRect& menu, bool badge, float name_width) noexcept;
// A touch search pill: the 18-DIP glyph, then "Search" from 6 DIPs after it, the pair centred on the pill.
inline UiRect shell_touch_search_glyph(const UiRect& pill) noexcept {
    const float x = (pill.left + pill.right) * .5f - 36.f, y = (pill.top + pill.bottom) * .5f;
    return {x, y - 9.f, x + 18.f, y + 9.f};
}
// The touch You Bar's name line, after its avatar and short of the bell; the status line takes the 16 DIPs under it.
// The chevron to the account sheet follows the name (NavigationView::touch_you_name, kShellMeasureTouchYou, bold).
inline constexpr u16 kShellMeasureTouchYou = 6;
UiRect shell_touch_you_name(const UiRect& bar) noexcept;
// In a call the status line reads "In voice" after a 14 speaker in the success colour (captures 47, 48): the glyph's
// box at the line's start, the words 18 after it.
inline constexpr float kShellTouchYouVoiceGlyph = 14.f, kShellTouchYouVoiceText = 18.f;
inline UiRect shell_touch_you_voice_glyph(const UiRect& name) noexcept {
    const float y = name.bottom + 8.f;
    return {name.left, y - kShellTouchYouVoiceGlyph * .5f, name.left + kShellTouchYouVoiceGlyph,
            y + kShellTouchYouVoiceGlyph * .5f};
}
// The touch Messages header (Discord's, capture 05): the title in the heading style on its 24 line at the header's
// content top; Add Friends (an sm secondary button) holds the 18-DIP person-plus glyph and its label 4 DIPs after it
// (14, semibold), the pair centred on the button; search and New Message hold their 18-DIP glyphs centred.
inline constexpr u16 kShellMeasureTouchAddFriends = 7;
inline constexpr u32 kShellTouchButtonStyle = text_style_subtext | text_style_bold;
inline constexpr float kShellTouchButtonGlyph = 18.f, kShellTouchButtonRadius = 8.f;
inline UiRect shell_touch_messages_title(const UiRect& header_content) noexcept {
    return {header_content.left, header_content.top, header_content.right, header_content.top + kUiTouchGuildName};
}
struct ShellTouchButtonGeometry {
    UiRect glyph, label;
};
inline ShellTouchButtonGeometry shell_touch_add_friends_geometry(const UiRect& button, float label) noexcept {
    const float width = minimum(kShellTouchButtonGlyph + 4.f + label, ui_rect_width(button));
    const float x = (button.left + button.right - width) * .5f, y = (button.top + button.bottom) * .5f;
    const float half = kShellTouchButtonGlyph * .5f;
    return {{x, y - half, x + kShellTouchButtonGlyph, y + half},
            {x + kShellTouchButtonGlyph + 4.f, button.top, minimum(button.right, x + width + 1.f), button.bottom}};
}
// Touch Home's Active Now cards (Discord's, PhoenixRE; capture 05): 88 high, rounded 16 under a hairline. Inside, the
// 72 art tile (rounded 8 under a subtle border), then the stack of the 24 avatar, the name and the status line under
// it, centred on the card. A card is as wide as that (the name and the line measured in kShellMeasureTouchActive),
// from 88 to 232.
inline constexpr float kShellTouchActiveInset = 16, kShellTouchActiveGap = 8, kShellTouchActivePadding = 8,
                       kShellTouchActiveEnd = 12, kShellTouchActiveArt = 72, kShellTouchActiveAvatar = 24,
                       kShellTouchActiveMinimum = 88, kShellTouchActiveMaximum = 232, kShellTouchActiveRadius = 16,
                       kShellTouchActiveArtRadius = 8, kShellTouchActivePictureRadius = 7,
                       kShellTouchActiveEmojiInset = 12;
inline constexpr u16 kShellMeasureTouchActiveName = 9, kShellMeasureTouchActiveLine = 10;
// A touch sheet's filled button's label (PopupScene::sheet_button_width) measures under this item.
inline constexpr u16 kShellMeasureTouchSheetButton = 13;
inline constexpr u32 kShellTouchActiveLineStyle = text_style_subtext;
struct ShellTouchActiveGeometry {
    UiRect card, art, picture, avatar, name, line;
};
// Card `index` of `now` in the strip (scrolled by now.scroll, measured by now.measure); false past the last card.
bool shell_touch_active_card(const UiRect& strip, const NavigationActiveNow& now, u32 index,
                             ShellTouchActiveGeometry* output) noexcept;
// How far the strip scrolls: its cards' extent past its width, 0 when they fit.
float shell_touch_active_scroll_limit(const UiRect& strip, const NavigationActiveNow& now) noexcept;
#endif

struct ShellPresentationRegions {
    UiRect message_view;
    u16 overlay_first; // the paint batch where the overlays over the shell's media start (the renderer's)
};
UiRect caret_pixel_rectangle(const UiRect& caret, const UiRect& clip, u32 dpi) noexcept;
// The reply bar's mention switch (no button box): tinted @ icon and divider.
bool shell_presentation_paint_reply_mention(const MessageComposerScene& scene, const Theme& theme,
                                            PaintStream* stream) noexcept;
// `dots`, when given, receives where animated typing dots were painted
// (quads 0 when none were).
bool shell_presentation_build_composer_overlay(const MessageComposerScene* scene,
    const MessageComposerPresentationInput& input, const Theme& theme, PaintStream* paint, u32 dpi,
    UiTypingDotsPaint* dots = nullptr) noexcept;

// A nonzero visual selection only changes the sidebar location highlight.
// Navigation admission and composer permissions still use their ordinary owners.
bool shell_presentation_build_chrome(
    const UiScene& scene, const NavigationView* navigation,
    const GuildRailScene* guild_scene,
    const ShellNavigationScene* channel_scene,
    const MessageComposerScene* composer_scene,
    const MemberListScene* member_scene,
    const Theme& theme, float viewport_width, float viewport_height,
    PaintStream* stream, ShellPresentationRegions* regions,
    const MessageComposerPresentationInput* composer_presentation = nullptr,
    u64 visual_selected_channel_id = 0, ShellTextMeasure measure = {}) noexcept;

// Status badges are composited after avatar media so the avatar texture cannot
// cover them; a distinct retained pass keeps the layer order independent of
// whether an avatar is resident.
bool shell_presentation_build_member_status_overlay(
    const MemberListScene* member_scene, const Theme& theme,
    PaintStream* stream) noexcept;
// Server rail mention badges (with their rail-coloured cutout ring) and
// plugin corner badges, likewise composited after the server icons' media.
bool shell_presentation_build_guild_rail_overlay(const UiScene& scene, const GuildRailScene* guild_scene,
                                                 const Theme& theme, PaintStream* stream) noexcept;
// The account's own status (navigation->self_presence) at the account panel avatar's corner, likewise after the
// avatar's media; nothing while the status is unknown. On touch Home also the Active Now cards' statuses, after their
// avatars.
bool shell_presentation_build_account_status_overlay(const UiScene& scene, const NavigationView* navigation,
                                                     const Theme& theme, PaintStream* stream) noexcept;

// The selected server's banner layers above its picture (media): the header
// scrim, the glass edge, and the header dropdown's hover fill and chevron,
// which the chrome leaves out while the banner shows.
bool shell_presentation_build_guild_banner_overlay(const UiScene& scene, const NavigationView* navigation,
                                                   const ShellNavigationScene* channel_scene, const Theme& theme,
                                                   PaintStream* stream, ShellTextMeasure measure = {}) noexcept;
// Whether the banner shows behind the header (white header content).
bool shell_presentation_guild_banner_visible(const UiScene& scene, const ShellNavigationScene* channel_scene) noexcept;

} // namespace maicord
