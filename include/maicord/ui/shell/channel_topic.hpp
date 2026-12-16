#pragma once

#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/core/geometry.hpp"

namespace maicord {
struct ChatStateStore;
struct NavigationView;
struct UiScene;
struct UiTextMeasureCache;

// The selected channel's topic as the chat shows it: parsed by the chat's markdown in its inline rules (block quotes
// stay literal, code blocks read as inline code, headings as bold), every byte at text-sm. The host owns the storage;
// `text` keeps the line breaks (the touch details page, the topic dialog) and `line` has a space for each (the desktop
// header's one line), so both share the spans and semantics. A semantic's source offset indexes `source`, the topic as
// stored. The renderer gives a command whose text is `line` or `text` these semantics (links, mentions and custom
// emoji hit and draw as in messages).
struct UiChannelTopicText {
    u64 channel_id;
    Utf8View source, text, line;
    ConstSlice<TextStyleSpan> styles;
    ConstSlice<MessageMarkdownSemantic> semantics;
};
// A custom emoji semantic of the header's topic draws clipped to the header (MessageMarkdownSemantic::reserved).
inline constexpr u8 kUiChannelTopicSemanticFlag = 0x40u;

// The desktop header's title line: the name, a divider and the topic, which takes the room the name leaves before the
// header's trailing controls (`line`: the title label across the bar's height). The name keeps its width; the topic
// goes first, and shows only when at least kShellChannelTopicMinimum DIPs remain for it.
inline constexpr float kShellChannelTopicDivider = 24, kShellChannelTopicMinimum = 32;
struct ShellChannelTopicGeometry {
    UiRect divider, topic;
};
ShellChannelTopicGeometry shell_channel_topic_geometry(const UiRect& line, float name_width, float gap) noexcept;
// The header name's width as the header measures it (kShellMeasureTitleName, the title's style).
inline constexpr u16 kShellMeasureTitleName = 20;
// The desktop header's topic for the frame: the shown channel's (`visual_selected_channel_id`, else the navigation's
// selection) when it is a server channel with a topic and the title line leaves it room. `line` is the title's line
// (short of a plugin's header badge) and `name_width` the name's measured width. Text, paint and input all ask here.
struct ShellHeaderTopic {
    const UiChannelTopicText* topic;
    UiRect line;
    float name_width;
    ShellChannelTopicGeometry geometry;
};
bool shell_header_topic(const UiScene&, const NavigationView&, u64 visual_selected_channel_id, const ChatStateStore&,
                        UiTextMeasureCache*, float gap, ShellHeaderTopic*) noexcept;

} // namespace maicord
