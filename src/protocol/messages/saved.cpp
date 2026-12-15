#include "maicord/protocol/messages/saved.hpp"

#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/protocol/guild/admin.hpp"

namespace maicord {
namespace {

constexpr u64 kSavedListRouteId = 0x5356444c49535431ull, kSavedBookmarksRouteId = 0x5356444245424d31ull,
              kSavedMessageRouteId = 0x5356444d53473031ull;
constexpr u32 kDepth = 64;

// One saved message while it is read: its save data, and its message decoded after.
struct Saved {
    const JsonIndexedDocument* document;
    SavedMessageInput input;
    JsonValue message;
    bool has_message, valid;
};
bool save_data_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& saved = *static_cast<Saved*>(context);
    auto& input = saved.input;
    if (json_name_is(name, utf8_literal("channel_id")))
        return saved.valid = json_value_to_snowflake(value, &input.channel_id);
    if (json_name_is(name, utf8_literal("message_id")))
        return saved.valid = json_value_to_snowflake(value, &input.message_id);
    if (json_name_is(name, utf8_literal("guild_id")))
        return saved.valid = json_value_to_nullable_snowflake(value, &input.guild_id);
    if (json_name_is(name, utf8_literal("author_id")))
        return saved.valid = json_value_to_nullable_snowflake(value, &input.author_id);
    if (json_name_is(name, utf8_literal("due_at")))
        return saved.valid =
                   value.kind == JsonValueKind::null_value || json_value_to_timestamp(value, &input.due_at_ms);
    if (json_name_is(name, utf8_literal("saved_at"))) {
        JsonString text{};
        saved.valid = json_value_as_string(value, &text) && !text.has_escapes &&
                      text.encoded.bytes <= kSavedMessageCursorBytes && parse_iso_timestamp(text, &input.saved_at_ms);
        input.saved_at = text.encoded;
        return saved.valid;
    }
    return true;
}
bool saved_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& saved = *static_cast<Saved*>(context);
    if (json_name_is(name, utf8_literal("message"))) {
        saved.has_message = value.kind == JsonValueKind::object;
        saved.message = value;
        return saved.valid = saved.has_message || value.kind == JsonValueKind::null_value;
    }
    if (json_name_is(name, utf8_literal("save_data")))
        return saved.valid = value.kind == JsonValueKind::object &&
                             json_visit_indexed_object(*saved.document, value, kDepth, save_data_member, &saved).ok() &&
                             saved.valid;
    return true;
}

struct Answer {
    const JsonIndexedDocument* document;
    const SavedMessagesScratch* scratch;
    const SavedMessagesVisitor* visitor;
    JsonValue items, bookmark_ids;
    bool* has_more;
    SavedMessagesShape shape;
    bool refused, has_items, has_bookmarks;
};
// Hands a saved message whose members were read (`read`) to the visitor; false when it was left out (malformed, or
// its message did not decode) or the visitor refused it (answer.refused).
bool deliver(Answer& answer, Saved& saved, bool read) noexcept {
    if (!read || !saved.valid || !saved.input.channel_id || !saved.input.message_id || !saved.input.saved_at.bytes)
        return false;
    GatewayMessageEvent message;
    if (saved.has_message) {
        u64 roles[kGatewayMessageMentionRoleMaximumIds];
        if (!gateway_decode_message_create(*answer.document, saved.message, kDepth, answer.scratch->text,
                                           {roles, kGatewayMessageMentionRoleMaximumIds},
                                           answer.scratch->mention_users, 0, &message)
                 .ok())
            return false;
        reset_value(&message.mention_roles);
        saved.input.message = &message;
    }
    answer.refused = !answer.visitor->saved(answer.visitor->context, saved.input);
    return !answer.refused;
}
// A saved message of an array: a malformed one is left out, the others still show.
bool saved_item(void* context, u32, JsonValue value) noexcept {
    auto& answer = *static_cast<Answer*>(context);
    if (value.kind != JsonValueKind::object) return true;
    Saved saved{answer.document, {}, {}, false, true};
    deliver(answer, saved, json_visit_indexed_object(*answer.document, value, kDepth, saved_member, &saved).ok());
    return !answer.refused;
}
bool bookmark_item(void* context, u32, JsonValue value) noexcept {
    auto& answer = *static_cast<Answer*>(context);
    u64 id = 0;
    if (!json_value_to_snowflake(value, &id)) return true;
    answer.refused = !answer.visitor->bookmark(answer.visitor->context, id);
    return !answer.refused;
}
// {"reminders":[...],"bookmark_ids":[...]} or {"results":[...],"has_more":bool}: the arrays are kept and visited
// after the root, which validates the whole answer first.
bool root_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& answer = *static_cast<Answer*>(context);
    const bool list = answer.shape == SavedMessagesShape::list;
    if (json_name_is(name, list ? utf8_literal("reminders") : utf8_literal("results"))) {
        answer.items = value;
        return answer.has_items = value.kind == JsonValueKind::array;
    }
    if (list && json_name_is(name, utf8_literal("bookmark_ids"))) {
        answer.bookmark_ids = value;
        return answer.has_bookmarks = value.kind == JsonValueKind::array;
    }
    if (!list && json_name_is(name, utf8_literal("has_more")))
        return json_value_to_bool(value, answer.has_more);
    return true;
}

struct Delete {
    u64 *channel_id, *message_id;
    bool valid;
};
bool delete_member(void* context, JsonString name, JsonValue value) noexcept {
    auto& d = *static_cast<Delete*>(context);
    if (json_name_is(name, utf8_literal("channel_id")))
        return d.valid = json_value_to_snowflake(value, d.channel_id);
    if (json_name_is(name, utf8_literal("message_id")))
        return d.valid = json_value_to_snowflake(value, d.message_id);
    return true;
}

} // namespace

SavedMessagesWriteResult saved_messages_write(const SavedMessagesRequest& request, Slice<u8> target,
                                              Slice<u8> body) noexcept {
    ProtocolWriter path{target, 0}, json{body, 0};
    bool ok = false;
    switch (request.operation) {
    case SavedMessagesOperation::list:
        ok = protocol_write(&path, "/api/v9/users/@me/saved-messages?bookmark_ids=true");
        break;
    case SavedMessagesOperation::bookmarks: {
        u64 instant = 0;
        const Utf8View before{request.before, request.before_bytes};
        if (before.bytes &&
            (before.bytes > kSavedMessageCursorBytes || !parse_iso_timestamp({before, 0, false}, &instant)))
            return {};
        ok = protocol_write(&path, "/api/v9/users/@me/saved-messages/bookmarks?") &&
             (!before.bytes || protocol_write(&path, "before=", percent_text(before), '&')) &&
             protocol_write(&path, "limit=", kSavedBookmarksPageLimit);
        break;
    }
    case SavedMessagesOperation::save:
    case SavedMessagesOperation::unsave: {
        if (!request.channel_id || !request.message_id) return {};
        ok = protocol_write(&path, "/api/v9/users/@me/saved-messages/", request.channel_id, '/', request.message_id);
        if (request.operation == SavedMessagesOperation::unsave) break;
        char due[24];
        const Utf8View source = request.source == SavedMessageSource::for_later_list
                                    ? utf8_literal("for_later_list")
                                    : utf8_literal("long_press_action_sheet");
        ok = ok && protocol_write(&json, '{') &&
             (!request.due_at_ms ||
              (guild_admin_format_timestamp_ms(request.due_at_ms, {due, sizeof(due)}) == sizeof(due) &&
               protocol_write(&json, "\"due_at\":", json_text({due, sizeof(due)}), ','))) &&
             protocol_write(&json, "\"source\":", json_text(source), '}');
        break;
    }
    }
    return ok ? SavedMessagesWriteResult{path.used, json.used, true} : SavedMessagesWriteResult{};
}

RestRouteKey saved_messages_route(SavedMessagesOperation operation) noexcept {
    return {operation == SavedMessagesOperation::list        ? kSavedListRouteId
            : operation == SavedMessagesOperation::bookmarks ? kSavedBookmarksRouteId
                                                             : kSavedMessageRouteId,
            0,
            operation == SavedMessagesOperation::save     ? RestMethod::put
            : operation == SavedMessagesOperation::unsave ? RestMethod::delete_method
                                                          : RestMethod::get,
            RestMajorParameter::none};
}

bool saved_messages_decode(Utf8View body, SavedMessagesShape shape, const SavedMessagesScratch& scratch,
                           const SavedMessagesVisitor& visitor, bool* has_more) noexcept {
    const auto scan = json_scan_structurals_avx1(body, scratch.structurals);
    if (!scan.ok()) return false;
    const JsonIndexedDocument document{body, {scratch.structurals.data, scan.count}, 0, nullptr};
    Answer answer{&document, &scratch, &visitor, {}, {}, has_more, shape};
    if (shape == SavedMessagesShape::saved) {
        Saved saved{&document, {}, {}, false, true};
        return deliver(answer, saved,
                       json_visit_root_object(body, document.structurals, kDepth, saved_member, &saved).ok());
    }
    if (shape == SavedMessagesShape::bookmarks) *has_more = false;
    if (!json_visit_root_object(body, document.structurals, kDepth, root_member, &answer).ok() || !answer.has_items ||
        (shape == SavedMessagesShape::list && !answer.has_bookmarks))
        return false;
    return json_visit_indexed_array(document, answer.items, kDepth, saved_item, &answer).ok() && !answer.refused &&
           (shape != SavedMessagesShape::list ||
            (json_visit_indexed_array(document, answer.bookmark_ids, kDepth, bookmark_item, &answer).ok() &&
             !answer.refused));
}

bool saved_message_delete_decode(Utf8View body, Slice<u32> structurals, u64* channel_id, u64* message_id) noexcept {
    const auto scan = json_scan_structurals_avx1(body, structurals);
    *channel_id = *message_id = 0;
    Delete d{channel_id, message_id, true};
    return scan.ok() &&
           json_visit_root_object(body, {structurals.data, scan.count}, kDepth, delete_member, &d).ok() && d.valid &&
           *channel_id && *message_id;
}

} // namespace maicord
