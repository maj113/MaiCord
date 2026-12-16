#include "channel_topic.hpp"
#include "composer/text_form.hpp"
#include "composer/text_form_state.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../account/profile.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "maicord/ui/shell/channel_topic.hpp"
#include "maicord/ui/shell/navigation_view.hpp"

namespace maicord::app_detail {
namespace {

// Labels that mentions resolve to may lengthen the text past its source (message_markdown_parse).
constexpr u32 kTopicLabelRoom = 1'024, kTopicStyles = 256, kTopicSemantics = 64;

// The parsed topic and what it was parsed from: one heap block of the source, the text, the line, the spans and the
// semantics.
struct ParsedTopic {
    UiChannelTopicText view;
    void* block;
    u64 channel_id;
    // What the view shows (its text, spans and semantics), so a parse that changes nothing presents nothing.
    u64 signature;
    u32 topics, users, members, channels, emojis;
    bool shown;
} g_topic;

struct EntityContext {
    const AccountUiRuntime* ui;
    u64 guild_id;
};

// The names mentions show, as messages resolve them: a member's nickname in the channel's server, else the user's name.
Utf8View topic_entity(void* opaque, MessageMarkdownEntityKind kind, u64 id) noexcept {
    const auto& context = *static_cast<const EntityContext*>(opaque);
    const AccountUiRuntime& ui = *context.ui;
    switch (kind) {
    case MessageMarkdownEntityKind::user: {
        if (const auto* member = guild_member_store_find(ui.guild_member_store, context.guild_id, id)) {
            const Utf8View nickname = guild_member_store_nickname(*member);
            if (nickname.bytes) return nickname;
        }
        const UserRecord* user = user_store_find(ui.user_store, id);
        return user ? user_store_name(ui.user_store, *user) : Utf8View{};
    }
    case MessageMarkdownEntityKind::channel: {
        const ChannelRecord* channel = chat_state_store_find_channel(ui.chat_state, id);
        return channel ? chat_state_store_channel_name(ui.chat_state, *channel) : Utf8View{};
    }
    case MessageMarkdownEntityKind::role: {
        const RoleRecord* role = chat_state_store_find_role(ui.chat_state, context.guild_id, id);
        return role ? chat_state_store_role_name(ui.chat_state, *role) : Utf8View{};
    }
    default: return {};
    }
}

void drop() noexcept {
    if (g_topic.block) heap_free(g_topic.block);
    g_topic.block = nullptr;
    reset_value(&g_topic.view);
}

// Parses `source` into a new block; false (with no topic) when memory is exhausted.
bool parse(const AccountUiRuntime& ui, const ChannelRecord& channel, Utf8View source) noexcept {
    const u32 text_capacity = source.bytes + kTopicLabelRoom;
    const usize bytes = usize{kTopicStyles} * sizeof(TextStyleSpan) +
                        usize{kTopicSemantics} * sizeof(MessageMarkdownSemantic) + source.bytes + 2 * usize{text_capacity};
    auto* block = static_cast<u8*>(heap_allocate(bytes));
    auto* scratch = static_cast<u32*>(heap_allocate(usize{source.bytes} * sizeof(u32)));
    if (!block || !scratch) {
        if (block) heap_free(block);
        if (scratch) heap_free(scratch);
        return false;
    }
    auto* styles = reinterpret_cast<TextStyleSpan*>(block);
    auto* semantics = reinterpret_cast<MessageMarkdownSemantic*>(styles + kTopicStyles);
    char* stored = reinterpret_cast<char*>(semantics + kTopicSemantics);
    char* text = stored + source.bytes;
    copy_bytes(stored, source.data, source.bytes);
    // The header's inline rules: block quotes stay literal, code blocks read as inline code and headings as bold.
    EntityContext context{&ui, channel.guild_id};
    MessageMarkdownOptions options{};
    options.context = &context;
    options.resolve_entity = topic_entity;
    options.inline_reply = true;
    options.text_sizes = true;
    options.base_size = text_size_sm;
    const MessageMarkdownResult parsed = message_markdown_parse({stored, source.bytes}, {text, text_capacity},
                                                                {scratch, source.bytes}, {styles, kTopicStyles},
                                                                options, {semantics, kTopicSemantics});
    heap_free(scratch);
    u32 text_bytes = parsed.text.bytes, style_count = parsed.span_count, semantic_count = parsed.semantic_count;
    if (!parsed.ok()) {
        // An unparsable topic shows its source plainly.
        copy_bytes(text, stored, source.bytes);
        text_bytes = source.bytes;
        styles[0] = {0, text_bytes, 0, text_size_sm, {}};
        style_count = 1;
        semantic_count = 0;
    }
    // Custom emoji draw their static frame, clipped to the topic's command (the renderer's channel_topic_clip).
    for (u32 i = 0; i < semantic_count; ++i)
        if (semantics[i].kind == MessageMarkdownSemanticKind::custom_emoji)
            semantics[i].reserved = static_cast<u8>((semantics[i].reserved & ~1u) | kUiChannelTopicSemanticFlag);
    char* line = text + text_capacity;
    for (u32 i = 0; i < text_bytes; ++i) line[i] = text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
    g_topic.block = block;
    g_topic.view = {channel.id, {stored, source.bytes}, {text, text_bytes}, {line, text_bytes}, {styles, style_count},
                    {semantics, semantic_count}};
    return true;
}

// The header topic for the frame, as text_presentation.cpp and presentation.cpp lay it out.
bool header_topic(ShellHeaderTopic* topic) noexcept {
    if (!g_app.account_ui || !g_topic.shown || g_app.login.visible) return false;
    AccountUiRuntime& ui = *g_app.account_ui;
    return shell_header_topic(g_app.shell_scene, ui.navigation_view, 0, ui.chat_state, &ui.text_measure_cache,
                              application_theme().scale.space_4, topic);
}

// The topic's link or mention under the point (the renderer published its semantics with message id zero) within
// `area`; false for anywhere else.
bool semantic_at(const UiRect& area, float x, float y, MessageTextSemantic* hit) noexcept {
    const auto* text = g_app.renderer.content_text;
    if (!text || !ui_rect_contains(area, x, y)) return false;
    for (u32 i = text->content_hit_region_count; i > 0; --i) {
        const auto& r = text->content_hit_regions[i - 1];
        if (x < r.left || x >= r.right || y < r.top || y >= r.bottom || r.semantic_index >= text->content_semantic_count)
            continue;
        const auto& semantic = text->content_semantics[r.semantic_index];
        if (semantic.message_id) continue;
        *hit = semantic;
        return true;
    }
    return false;
}

// A link opens through the link rules, a user mention opens the profile, a channel mention the channel; true when the
// semantic acted.
bool activate(const MessageTextSemantic& hit, float x, float y) noexcept {
    const Utf8View source = g_topic.view.source;
    switch (hit.kind) {
    case MessageMarkdownSemanticKind::link:
    case MessageMarkdownSemanticKind::message_link:
        if (u32{hit.source_offset} + hit.source_bytes <= source.bytes)
            application_open_content_url({source.data + hit.source_offset, hit.source_bytes});
        return true;
    case MessageMarkdownSemanticKind::user_mention: return application_profile_open(hit.target, {x, y, x + 1, y + 1}) || true;
    case MessageMarkdownSemanticKind::channel_mention:
        return application_navigate_known_message(hit.target, 0) || true;
    default: return false;
    }
}

} // namespace

void application_channel_topic_navigation(NavigationView* view) noexcept {
    const AccountUiRuntime& ui = *g_app.account_ui;
    const ChatStateStore& state = ui.chat_state;
    const ChannelRecord* channel = chat_state_store_find_channel(state, state.selected_channel_id);
    const bool has = channel && !channel_is_private(channel->type) && !channel_is_thread(channel->type);
    const u64 channel_id = has ? channel->id : 0;
    if (g_topic.channel_id == channel_id && g_topic.topics == ui.channel_topics.revision &&
        g_topic.users == ui.user_store.revision &&
        g_topic.members == ui.guild_member_store.revision && g_topic.channels == state.channel_mutations &&
        g_topic.emojis == state.emoji_mutations) {
        g_app.renderer.channel_topic = view->channel_topic;
        return;
    }
    const u64 before = g_topic.shown ? g_topic.signature : 0;
    g_topic.channel_id = channel_id;
    g_topic.topics = ui.channel_topics.revision;
    g_topic.users = ui.user_store.revision;
    g_topic.members = ui.guild_member_store.revision;
    g_topic.channels = state.channel_mutations;
    g_topic.emojis = state.emoji_mutations;
    // The shown topic stays in its block until the new parse differs: the header's text borrows it.
    void* const kept = g_topic.block;
    const UiChannelTopicText kept_view = g_topic.view;
    g_topic.block = nullptr;
    const Utf8View source = has ? channel_topic_store_find(ui.channel_topics, channel->guild_id, channel->id) : Utf8View{};
    g_topic.shown = source.bytes && parse(ui, *channel, source);
    const auto& v = g_topic.view;
    u64 signature = 0;
    if (g_topic.shown) {
        signature = hash64_words(hash64_mix(kHash64Seed, v.channel_id), v.text.data, v.text.bytes);
        signature = hash64_words(signature, v.styles.data, v.styles.count * u32{sizeof(TextStyleSpan)});
        signature = hash64_words(signature, v.semantics.data, v.semantics.count * u32{sizeof(MessageMarkdownSemantic)});
    }
    if (kept && g_topic.shown && signature == before) {
        heap_free(g_topic.block);
        g_topic.block = kept;
        g_topic.view = kept_view;
    } else if (kept) {
        heap_free(kept);
    }
    if (!g_topic.shown) reset_value(&g_topic.view);
    g_topic.signature = signature;
    view->channel_topic = g_topic.shown ? &g_topic.view : nullptr;
    g_app.renderer.channel_topic = view->channel_topic;
    // The header's text and the details page follow the navigation view's revision.
    if (signature != before) ++view->revision;
}

bool application_channel_topic_hit(float x, float y) noexcept {
    ShellHeaderTopic topic{};
    return header_topic(&topic) && ui_rect_contains(topic.geometry.topic, x, y);
}

bool application_channel_topic_click(float x, float y) noexcept {
    ShellHeaderTopic topic{};
    if (!header_topic(&topic) || !ui_rect_contains(topic.geometry.topic, x, y)) return false;
    MessageTextSemantic hit{};
    if (semantic_at(topic.geometry.topic, x, y, &hit) && activate(hit, x, y)) return true;
    return application_channel_topic_dialog() || true;
}

bool application_channel_topic_tap(float x, float y) noexcept {
    MessageTextSemantic hit{};
    return g_topic.shown && semantic_at(g_app.renderer.channel_topic_clip, x, y, &hit) && activate(hit, x, y);
}

bool application_channel_topic_dialog() noexcept {
    if (!g_app.account_ui || !g_topic.shown) return false;
    const ChannelRecord* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, g_topic.view.channel_id);
    if (!channel) return false;
    // The title is the channel's name after its #, as the official dialog's.
    char title[2 + 400];
    title[0] = '#';
    const Utf8View name = chat_state_store_channel_name(g_app.account_ui->chat_state, *channel);
    const u32 title_bytes = 1 + utf8_copy_truncated(title + 1, sizeof(title) - 1, name);
    // The dialog draws no pictures: a custom emoji's cell (U+FFFC) reads as its :name: from the source, as a bio's does.
    // The text moves after each such cell, and the spans with it.
    const Utf8View text = g_topic.view.text, source = g_topic.view.source;
    char detail[kApplicationTextFormDetailBytes + 64];
    u32 bytes = 0, from = 0, shifts = 0;
    struct Shift {
        u32 at;
        i32 by;
    } shift[kTopicSemantics];
    const auto copy = [&](const char* data, u32 count) noexcept {
        const u32 room = static_cast<u32>(sizeof(detail)) - bytes, taken = count < room ? count : room;
        copy_bytes(detail + bytes, data, taken);
        bytes += taken;
    };
    for (u32 i = 0; i < g_topic.view.semantics.count; ++i) {
        const MessageMarkdownSemantic& s = g_topic.view.semantics[i];
        if (s.kind != MessageMarkdownSemanticKind::custom_emoji || s.byte_offset < from || s.byte_count != 3 ||
            u32{s.source_offset} + s.source_bytes > source.bytes)
            continue;
        // <:name:id> or <a:name:id>: the name is between the first two colons.
        const Utf8View tag{source.data + s.source_offset, s.source_bytes};
        u32 begin = 0;
        while (begin < tag.bytes && tag.data[begin] != ':') ++begin;
        u32 end = begin + 1;
        while (end < tag.bytes && tag.data[end] != ':') ++end;
        if (end >= tag.bytes) continue;
        copy(text.data + from, s.byte_offset - from);
        copy(tag.data + begin, end + 1 - begin);
        shift[shifts++] = {s.byte_offset + 3, static_cast<i32>(end + 1 - begin) - 3};
        from = s.byte_offset + 3;
    }
    copy(text.data + from, text.bytes - from);
    bytes = utf8_truncated_length({detail, bytes}, kApplicationTextFormDetailBytes);
    const auto moved = [&](u32 offset) noexcept {
        i32 by = 0;
        for (u32 i = 0; i < shifts && shift[i].at <= offset; ++i) by += shift[i].by;
        return static_cast<u32>(static_cast<i32>(offset) + by);
    };
    // Its spoilers show (a dialog reveals nothing on a click); a span past the cut ends there.
    TextStyleSpan styles[kApplicationTextFormDetailStyles];
    u32 count = 0;
    for (u32 i = 0; i < g_topic.view.styles.count && count < kApplicationTextFormDetailStyles; ++i) {
        const TextStyleSpan& span = g_topic.view.styles[i];
        const u32 begin = minimum(moved(span.byte_offset), bytes);
        const u32 end = minimum(moved(span.byte_offset + span.byte_count), bytes);
        if (begin >= end) continue;
        styles[count] = span;
        styles[count].byte_offset = begin;
        styles[count].byte_count = end - begin;
        styles[count].flags &= ~u32{text_style_spoiler | text_style_custom_emoji};
        ++count;
    }
    ApplicationTextFormRequest request{};
    request.title = {title, title_bytes};
    request.detail = {detail, bytes};
    request.detail_styles = {styles, count};
    request.accept = utf8_literal("Close");
    request.owner = {g_app.plugin_account_scope_serial, 0, 0};
    request.valid = [](TextFormOwnerKey) noexcept { return true; };
    request.save = [](TextFormOwnerKey, Utf8View) noexcept { return true; };
    request.confirmation_only = true;
    request.single_action = true;
    request.accept_focused = true;
    return application_text_form_open(request);
}

u32 application_channel_topic_emoji_media(MediaAssetKey* keys, u32 capacity) noexcept {
    u32 count = 0;
    for (u32 i = 0; g_topic.shown && i < g_topic.view.semantics.count && count < capacity; ++i)
        if (g_topic.view.semantics[i].kind == MessageMarkdownSemanticKind::custom_emoji)
            keys[count++] = media_asset_custom_emoji(g_topic.view.semantics[i].target, false);
    return count;
}

void application_channel_topic_release() noexcept {
    drop();
    reset_value(&g_topic);
    g_app.renderer.channel_topic = nullptr;
}

}
