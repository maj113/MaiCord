#include "maicord/protocol/messages/preload.hpp"

#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/protocol/gateway/message_events.hpp"

namespace maicord {
namespace {

constexpr u64 kPreloadMessagesRouteId = 0x50524c4f41444d53ull;
constexpr u32 kDepth = 64;

struct Message {
    const JsonIndexedDocument* document;
    Slice<char> text;
    u32 used;
    // The account: a call it took part in lists it.
    u64 self_user_id;
    PrivatePreviewInput input;
    bool valid;
};

// Decodes `value` (a string) into the next part of the message's text.
bool decode(Message& message, JsonValue value, Utf8View* out) noexcept {
    JsonString string{};
    if (!json_value_as_string(value, &string)) return value.kind == JsonValueKind::null_value;
    const auto decoded = json_string_decode_utf8(
        string, {message.text.data + message.used, static_cast<u32>(message.text.count) - message.used});
    if (!decoded.ok()) return false;
    *out = {message.text.data + message.used, decoded.bytes};
    message.used += decoded.bytes;
    return true;
}

// The "id" of an object (the author), or one named string ("filename", "name") of the first object of an array.
struct Named {
    Message* message;
    Utf8View name;
    Utf8View* text;
    u64* id;
    bool valid;
};
bool named_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& named = *static_cast<Named*>(context);
    if (!json_string_equals_ascii(name, named.name)) return true;
    named.valid = named.id ? json_value_to_snowflake(value, named.id) : decode(*named.message, value, named.text);
    return named.valid;
}
bool first_item(void* context, u32 index, JsonValue value) noexcept {
    auto& named = *static_cast<Named*>(context);
    if (index || value.kind != JsonValueKind::object) return false;
    named.valid = json_visit_indexed_object(*named.message->document, value, kDepth, named_member, &named).ok();
    // Only the first item: the visit stops here either way.
    return false;
}
bool any_item(void* context, u32, JsonValue) noexcept {
    *static_cast<bool*>(context) = true;
    return false;
}

// The attachments or the embeds: their count and media, and the first embed's title, description and URL.
struct Items {
    Message* message;
    bool embeds;
    u32 index;
    u8 media;
    bool valid;
};
bool item_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& items = *static_cast<Items*>(context);
    auto& input = items.message->input;
    if (json_name_is(name, items.embeds ? utf8_literal("type") : utf8_literal("content_type"))) {
        JsonString kind{};
        if (json_value_as_string(value, &kind))
            items.media = items.embeds ? private_preview_embed_media(kind.encoded)
                                       : private_preview_attachment_media(kind.encoded);
        return true;
    }
    if (!items.embeds || items.index) return true;
    Utf8View* text = json_name_is(name, utf8_literal("title"))         ? &input.embed_title
                     : json_name_is(name, utf8_literal("description")) ? &input.embed_description
                     : json_name_is(name, utf8_literal("url"))         ? &input.embed_url
                                                                       : nullptr;
    return !text || (items.valid = decode(*items.message, value, text));
}
bool each_item(void* context, u32 index, JsonValue value) noexcept {
    auto& items = *static_cast<Items*>(context);
    if (value.kind != JsonValueKind::object) return true;
    items.index = index;
    items.media = private_preview_other;
    if (!json_visit_indexed_object(*items.message->document, value, kDepth, item_member, &items).ok() || !items.valid)
        return items.valid = false;
    auto& input = items.message->input;
    u8& count = items.embeds ? input.embeds : input.attachments;
    count = static_cast<u8>(count + (count < 255));
    (items.embeds ? input.embed_media : input.attachment_media) |= items.media;
    return true;
}

// The poll's question: {"question":{"text":...}}.
bool poll_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& named = *static_cast<Named*>(context);
    if (!json_name_is(name, utf8_literal("question")) || value.kind != JsonValueKind::object) return true;
    named.valid =
        json_visit_indexed_object(*named.message->document, value, kDepth, named_member, &named).ok() && named.valid;
    return named.valid;
}

// A call (type 3): {"participants":[...],"ended_timestamp":...}; it goes on while ended_timestamp is null.
struct Call {
    Message* message;
    bool ended, joined;
};
bool participant(void* context, u32, JsonValue value) noexcept {
    auto& call = *static_cast<Call*>(context);
    u64 id = 0;
    call.joined = call.joined || (json_value_to_snowflake(value, &id) && id == call.message->self_user_id);
    return true;
}
bool call_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& call = *static_cast<Call*>(context);
    if (json_name_is(name, utf8_literal("ended_timestamp")))
        call.ended = value.kind != JsonValueKind::null_value;
    else if (json_name_is(name, utf8_literal("participants")) && value.kind == JsonValueKind::array)
        json_visit_indexed_array(*call.message->document, value, kDepth, participant, &call);
    return true;
}

// Userdoccers, message flags: IS_VOICE_MESSAGE.
constexpr u64 kVoiceMessageFlag = 1u << 13;

bool message_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& message = *static_cast<Message*>(context);
    auto& input = message.input;
    if (json_name_is(name, utf8_literal("id")))
        return message.valid = json_value_to_snowflake(value, &input.message_id);
    if (json_name_is(name, utf8_literal("channel_id")))
        return message.valid = json_value_to_snowflake(value, &input.channel_id);
    if (json_name_is(name, utf8_literal("content")))
        return message.valid = decode(message, value, &input.content);
    if (json_name_is(name, utf8_literal("type"))) {
        u64 type = 0;
        message.valid = json_value_to_u64(value, &type) && type <= 0xFFFF;
        input.type = static_cast<u16>(type);
        return message.valid;
    }
    if (json_name_is(name, utf8_literal("flags"))) {
        u64 flags = 0;
        input.voice = json_value_to_u64(value, &flags) && (flags & kVoiceMessageFlag);
        return true;
    }
    if (json_name_is(name, utf8_literal("author"))) {
        Named author{&message, utf8_literal("id"), nullptr, &input.author_id, false};
        return message.valid = value.kind == JsonValueKind::object &&
                               json_visit_indexed_object(*message.document, value, kDepth, named_member, &author)
                                   .ok() &&
                               author.valid;
    }
    if (value.kind == JsonValueKind::array) {
        const bool attachments = json_name_is(name, utf8_literal("attachments"));
        if (attachments || json_name_is(name, utf8_literal("embeds"))) {
            Items items{&message, !attachments, 0, 0, true};
            json_visit_indexed_array(*message.document, value, kDepth, each_item, &items);
            return message.valid = items.valid;
        }
        if (json_name_is(name, utf8_literal("sticker_items"))) {
            Named first{&message, utf8_literal("name"), &input.sticker, nullptr, true};
            json_visit_indexed_array(*message.document, value, kDepth, first_item, &first);
            return message.valid = first.valid;
        }
        if (json_name_is(name, utf8_literal("mentions"))) {
            Named first{&message, utf8_literal("id"), nullptr, &input.member_id, true};
            json_visit_indexed_array(*message.document, value, kDepth, first_item, &first);
            return message.valid = first.valid;
        }
        u16 checkpoint = 0;
        if (json_name_is(name, utf8_literal("message_snapshots")))
            json_visit_indexed_array(*message.document, value, kDepth, any_item, &input.forwarded);
        else if (json_name_is(name, utf8_literal("components")) &&
                 gateway_components_checkpoint_version(*message.document, value, kDepth, &checkpoint))
            input.checkpoint = gateway_checkpoint_label(checkpoint);
        return true;
    }
    if (value.kind != JsonValueKind::object) return true;
    if (json_name_is(name, utf8_literal("poll"))) {
        Named question{&message, utf8_literal("text"), &input.poll, nullptr, true};
        return message.valid =
                   json_visit_indexed_object(*message.document, value, kDepth, poll_member, &question).ok() &&
                   question.valid;
    }
    if (json_name_is(name, utf8_literal("call"))) {
        Call call{&message, false, false};
        json_visit_indexed_object(*message.document, value, kDepth, call_member, &call);
        input.call_ongoing = !call.ended;
        input.call_joined = call.joined;
    }
    return true;
}

struct Answer {
    const JsonIndexedDocument* document;
    Slice<char> text;
    u64 self_user_id;
    PreloadMessagesVisitor visit;
    void* context;
    bool refused;
};
bool message_item(void* context, u32, JsonValue value) noexcept {
    auto& answer = *static_cast<Answer*>(context);
    if (value.kind != JsonValueKind::object) return true;
    Message message{answer.document, answer.text, 0, answer.self_user_id, {}, true};
    // A malformed message is left out; the others still show.
    if (!json_visit_indexed_object(*answer.document, value, kDepth, message_member, &message).ok() || !message.valid ||
        !message.input.message_id || !message.input.channel_id || !message.input.author_id)
        return true;
    answer.refused = !answer.visit(answer.context, message.input);
    return !answer.refused;
}

} // namespace

PreloadMessagesWriteResult preload_messages_write(const PreloadMessagesRequest& request, Slice<u8> target,
                                                  Slice<u8> body) noexcept {
    if (!request.count || request.count > kPreloadMessagesMaximumChannels) return {};
    for (u32 i = 0; i < request.count; ++i)
        if (!request.channel_ids[i]) return {};
    ProtocolWriter path{target, 0}, json{body, 0};
    if (!protocol_write(&path, "/api/v9/channels/preload-messages") ||
        !protocol_write(&json, "{\"channel_ids\":", snowflake_array(request.channel_ids, request.count), '}'))
        return {};
    return {path.used, json.used, true};
}

RestRouteKey preload_messages_route() noexcept {
    return {kPreloadMessagesRouteId, 0, RestMethod::post, RestMajorParameter::none};
}

bool preload_messages_decode(Utf8View body, Slice<u32> structurals, Slice<char> text, u64 self_user_id,
                             PreloadMessagesVisitor visit, void* context) noexcept {
    const auto scan = json_scan_structurals_avx1(body, structurals);
    if (!scan.ok()) return false;
    const JsonIndexedDocument document{body, {structurals.data, scan.count}, 0, nullptr};
    Answer answer{&document, text, self_user_id, visit, context, false};
    return json_visit_root_array(body, document.structurals, kDepth, message_item, &answer).ok() && !answer.refused;
}

} // namespace maicord
