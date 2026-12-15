#include "maicord/protocol/messages/pins.hpp"
#include "maicord/protocol/encoding/writer.hpp"

namespace maicord {
namespace {

MessagePinsCursor cursor(Utf8View value) noexcept {
    MessagePinsCursor result{};
    if (value.bytes <= kMessagePinsCursorMaximumBytes) {
        copy_bytes(result.timestamp, value.data, value.bytes);
        result.bytes = static_cast<u8>(value.bytes);
    }
    return result;
}

struct PinsFixture {
    u32 page_structurals[4096];
    char text[8192];
    MessagePin items[50];
    GatewayMessageNamedUser mentions[6];
    GatewayMessageAttachment attachments[6];
    GatewayMessageEmbed embeds[6];
    GatewayMessageEmbedField fields[6];
};

// The client always decodes pins with the rich pools and a mention pool.
MessagePinsDecodeResult decode(PinsFixture* fixture, Utf8View body, const MessagePinsQuery& query,
                               u32 structurals = 4096) noexcept {
    const MessageHistoryRichScratch scratch{{}, {fixture->attachments, 6}, {fixture->embeds, 6},
                                                  {fixture->fields, 6}, {}, {}, {}};
    return decode_message_pins_page(body, query, {fixture->page_structurals, structurals},
        32, {fixture->text, 8192}, {fixture->items, 50},
        {fixture->mentions, 6}, scratch);
}

bool append_item(ProtocolWriter* writer, u64 message_id, u64 channel_id, Utf8View pinned_at) noexcept {
    return protocol_writer_append_literal(writer, "{\"pinned_at\":\"") &&
        protocol_writer_append_bytes(writer, {reinterpret_cast<const u8*>(pinned_at.data), pinned_at.bytes}) &&
        protocol_writer_append_literal(writer, "\",\"message\":{\"id\":\"") &&
        protocol_writer_append_u64(writer, message_id) &&
        protocol_writer_append_literal(writer, "\",\"channel_id\":\"") &&
        protocol_writer_append_u64(writer, channel_id) &&
        protocol_writer_append_literal(writer,
            "\",\"author\":{\"id\":\"3\",\"username\":\"Synthetic\"},\"content\":\"pin\\ntext\","
            "\"timestamp\":\"2026-01-01T00:00:00Z\"}}");
}

MessagePinsDecodeResult generated_page(PinsFixture* fixture, const MessagePinsQuery& query,
    u32 count, bool has_more, u64 channel_id = 7, bool duplicate = false, bool ascending = false) noexcept {
    u8 body[16384]{};
    ProtocolWriter writer{{body, sizeof(body)}, 0};
    bool written = protocol_writer_append_literal(&writer, "{\"items\":[");
    for (u32 at = 0; at < count; ++at) {
        const auto timestamp = ascending && at
            ? utf8_literal("2026-10-05T12:34:56.123456790Z")
            : (at ? utf8_literal("2026-10-05T12:34:56.123456788Z")
                  : utf8_literal("2026-10-05T12:34:56.123456789Z"));
        written = written && (!at || protocol_writer_append_byte(&writer, ',')) &&
            append_item(&writer, duplicate ? 30 : 30 + at, channel_id, timestamp);
    }
    written = written && protocol_writer_append_literal(&writer, "],\"has_more\":") &&
        protocol_writer_append_c_string(&writer, has_more ? "true}" : "false}");
    if (!written) return {{}, MessagePinsDecodeError::invalid_input};
    return decode(fixture, {reinterpret_cast<const char*>(body), writer.used}, query);
}

} // namespace

void test_message_pins(void (*check)(bool, const char*) noexcept) noexcept {
    MessagePinsQuery query{7, {}, 50};
    u8 target[kMessagePinsMaximumTargetBytes]{};
    auto written = write_message_pins_target(query, {target, sizeof(target)});
    check(written.ok() && utf8_equal({reinterpret_cast<const char*>(target), written.bytes},
        utf8_literal("/api/v9/channels/7/messages/pins?limit=50")),
        "pins: modern first-page route has explicit bounded limit");
    query.before = cursor(utf8_literal("2026-10-05T12:34:56.123456+01:00"));
    written = write_message_pins_target(query, {target, sizeof(target)});
    check(written.ok() && utf8_equal({reinterpret_cast<const char*>(target), written.bytes},
        utf8_literal("/api/v9/channels/7/messages/pins?limit=50&before=2026-10-05T12%3A34%3A56.123456%2B01%3A00")),
        "pins: ISO cursor precision and positive timezone survive safe query encoding");
    written = write_message_pin_target(7, 30, {target, sizeof(target)});
    check(written.ok() && utf8_equal({reinterpret_cast<const char*>(target), written.bytes},
        utf8_literal("/api/v9/channels/7/messages/pins/30")), "pins: PUT and DELETE share modern bodyless message route");
    check(!write_message_pin_target(0, 30, {target, sizeof(target)}).ok() &&
          !write_message_pin_target(7, 0, {target, sizeof(target)}).ok(),
          "pins: mutation zero identities rejected");
    auto invalid = query;
    invalid.limit = 51;
    check(!write_message_pins_target(invalid, {target, sizeof(target)}).ok(), "pins: maximum page limit enforced");
    invalid.limit = 0;
    check(!write_message_pins_target(invalid, {target, sizeof(target)}).ok(), "pins: zero page limit rejected");
    invalid = query;
    invalid.before = cursor(utf8_literal("2026-02-30T00:00:00Z"));
    check(!write_message_pins_target(invalid, {target, sizeof(target)}).ok(), "pins: impossible calendar cursor rejected");
    invalid.before = cursor(utf8_literal("2026-10-05T00:00:00Z&x=1"));
    check(!write_message_pins_target(invalid, {target, sizeof(target)}).ok(), "pins: delimiter cursor cannot inject a query");
    invalid.before.bytes = 41;
    check(!message_pins_cursor_valid(invalid.before), "pins: cursor length is checked before storage access");
    check(message_pins_cursor_valid({}) && !message_pins_cursor_valid({}, false),
        "pins: empty cursor identifies first page only");

    query.before = {};
    PinsFixture fixture{};
    auto result = generated_page(&fixture, query, 2, true);
    check(result.ok() && result.page.count == 2 && result.page.has_more && result.page.channel_id == 7 &&
        fixture.items[0].message.id == 30 && fixture.items[1].message.id == 31 &&
        utf8_equal(fixture.items[0].message.author_name, utf8_literal("Synthetic")) &&
        utf8_equal(fixture.items[0].message.content, utf8_literal("pin\ntext")) &&
        utf8_equal({result.page.next_before.timestamp, result.page.next_before.bytes},
                   utf8_literal("2026-10-05T12:34:56.123456788Z")),
        "pins: wrapped messages reuse Gateway decoder and preserve exact last-pin cursor independently of message ID order");
    check(result.ok() && fixture.items[0].pinned_at_ms == fixture.items[1].pinned_at_ms &&
          fixture.items[0].message.mention_roles.count == 0,
          "pins: submillisecond ordering survives display milliseconds and no stack role view escapes");
    result = generated_page(&fixture, query, 50, false);
    check(result.ok() && result.page.count == 50 && !result.page.has_more, "pins: full fifty-item terminal page accepted");
    check(generated_page(&fixture, query, 51, false).error == MessagePinsDecodeError::item_capacity,
        "pins: fifty-one response items exceed page admission");
    query.limit = 1;
    check(generated_page(&fixture, query, 2, false).error == MessagePinsDecodeError::item_capacity,
        "pins: server page cannot exceed the requested window");
    query.limit = 50;
    check(generated_page(&fixture, query, 0, false).ok(), "pins: empty terminal page is explicit");
    check(generated_page(&fixture, query, 0, true).error == MessagePinsDecodeError::invalid_cursor,
        "pins: empty continuing page cannot create a nonprogressing pagination loop");
    check(generated_page(&fixture, query, 2, false, 8).error == MessagePinsDecodeError::channel_mismatch,
        "pins: foreign-channel message cannot cross scoped page ownership");
    check(generated_page(&fixture, query, 2, false, 7, true).error == MessagePinsDecodeError::duplicate_message,
        "pins: duplicate pin identity rejected within one page");
    check(generated_page(&fixture, query, 2, false, 7, false, true).error == MessagePinsDecodeError::invalid_order,
        "pins: ascending submillisecond pin timestamps rejected");
    query.before = cursor(utf8_literal("2026-10-05T12:34:56.123456789Z"));
    check(generated_page(&fixture, query, 1, false).error == MessagePinsDecodeError::invalid_order,
        "pins: a repeated boundary timestamp cannot advance the before cursor");
    query.before = cursor(utf8_literal("2026-10-05T13:34:56.123456790+01:00"));
    check(generated_page(&fixture, query, 1, false).ok(), "pins: equivalent timezone instants compare before full precision");
    query.before = {};
    check(decode(&fixture, utf8_literal("{\"items\":[],\"has_more\":false,\"has_more\":true}"), query).error ==
        MessagePinsDecodeError::duplicate_field, "pins: duplicate page authority rejected");
    check(decode(&fixture, utf8_literal("{\"items\":[]}"), query).error == MessagePinsDecodeError::missing_field,
        "pins: missing continuation authority rejected");
    check(decode(&fixture, utf8_literal("{\"items\":[],\"has_more\":\"false\"}"), query).error ==
        MessagePinsDecodeError::invalid_field, "pins: continuation flag must be boolean");
    check(decode(&fixture, utf8_literal("{\"items\":[{\"pinned_at\":null,\"message\":{}}],\"has_more\":false}"), query).error ==
        MessagePinsDecodeError::invalid_cursor, "pins: pin timestamp cannot be absent or null");
    check(decode(&fixture, utf8_literal("{\"items\":[{\"pinned_at\":\"2026-10-05T00:00:00Z\",\"pinned_at\":\"2026-10-04T00:00:00Z\",\"message\":{}}],\"has_more\":false}"), query).error ==
        MessagePinsDecodeError::duplicate_field, "pins: duplicate item cursor cannot overwrite authority");

    constexpr auto rich_page = utf8_literal(
        R"({"has_more":false,"items":[{"pinned_at":"2026-10-05T00:00:00Z","message":{"id":"30","channel_id":"7","author":{"id":"3","username":"Synthetic"},"content":"rich","timestamp":"2026-01-01T00:00:00Z","mentions":[{"id":"4","username":"Fixture"}],"attachments":[{"id":"9","filename":"synthetic.png","size":42,"url":"https://cdn.discordapp.com/attachments/7/9/synthetic.png","content_type":"image/png","width":16,"height":8}],"embeds":[{"type":"rich","title":"Synthetic","description":"Bounded","fields":[{"name":"Field","value":"Value","inline":true}]}]}}]})");
    result = decode(&fixture, rich_page, query);
    check(result.ok() && fixture.items[0].message.attachments.count == 1 &&
        fixture.items[0].message.embeds.count == 1 && fixture.items[0].message.embed_fields.count == 1 &&
        fixture.items[0].message.mention_users.count == 1 &&
        utf8_equal(fixture.items[0].message.attachments[0].filename, utf8_literal("synthetic.png")),
        "pins: rich Gateway fields reuse caller-owned history scratch without isolated media decoding");
    if (result.ok()) {
        const auto label = fixture.items[0].message.attachments[0].filename;
        check(label.data >= fixture.text && label.data + label.bytes <= fixture.text + result.page.text_bytes,
            "pins: rich filename owns text arena storage rather than borrowing REST body");
    }
    check(decode(&fixture, utf8_literal("{\"items\":[],\"has_more\":false}"), query, 1).error ==
              MessagePinsDecodeError::scan_failed,
        "pins: structural capacity failure remains categorical");
}

namespace {
struct ForwardPageFixture {
    u32 page_structurals[32768];
    u8 body[65536]; char text[65536];
    GatewayMessageEvent messages[2]; MessagePin pins[2];
    GatewayMessageAttachment outer_attachments[20], child_attachments[20];
    GatewayMessageEmbed outer_embeds[20], child_embeds[20];
    GatewayMessageEmbedField outer_fields[128], child_fields[128];
    GatewayMessageSticker outer_stickers[6], child_stickers[6];
    GatewayMessageComponent outer_components[80], child_components[80];
    GatewayMessageNamedUser outer_mentions[200], child_mentions[200];
    MessageHistoryRichScratch scratch() noexcept {
        return {{}, {outer_attachments, 20}, {outer_embeds, 20}, {outer_fields, 128},
            {outer_stickers, 6}, {outer_components, 80}, {},
            {{child_attachments, 20}, {child_embeds, 20}, {child_fields, 128},
             {child_stickers, 6}, {child_components, 80}, {child_mentions, 200}}};
    }
} page_fixture{};
bool append(ProtocolWriter* writer, const char* text) noexcept { return protocol_writer_append_c_string(writer, text); }
bool media(ProtocolWriter* writer, u64 first) noexcept {
    bool ok = append(writer, ",\"attachments\":[");
    for (u32 i = 0; i < 10; ++i) ok = ok && (!i || append(writer, ",")) && append(writer, "{\"id\":\"") &&
        protocol_writer_append_u64(writer, first + i) && append(writer, "\",\"filename\":\"file.png\",\"size\":64,\"url\":\"https://example.com/file.png\"}");
    ok = ok && append(writer, "],\"embeds\":[");
    for (u32 i = 0; i < 10; ++i) {
        ok = ok && (!i || append(writer, ",")) && append(writer, "{\"type\":\"rich\",\"title\":\"embed title\",\"fields\":[");
        const u32 fields = i == 9 ? 10 : 6;
        for (u32 j = 0; j < fields; ++j) ok = ok && (!j || append(writer, ",")) && append(writer, "{\"name\":\"name\",\"value\":\"value\"}");
        ok = ok && append(writer, "]}");
    }
    ok = ok && append(writer, "],\"sticker_items\":[");
    for (u32 i = 0; i < 3; ++i) ok = ok && (!i || append(writer, ",")) && append(writer, "{\"id\":\"") &&
        protocol_writer_append_u64(writer, first + 20 + i) && append(writer, "\",\"name\":\"sticker\",\"format_type\":1}");
    ok = ok && append(writer, "],\"components\":[");
    for (u32 i = 0; i < 40; ++i) ok = ok && (!i || append(writer, ",")) && append(writer, "{\"type\":10,\"content\":\"component\"}");
    ok = ok && append(writer, "],\"mentions\":[");
    for (u32 i = 0; i < 100; ++i) ok = ok && (!i || append(writer, ",")) && append(writer, "{\"id\":\"") &&
        protocol_writer_append_u64(writer, first + 100 + i) && append(writer, "\",\"username\":\"named user\"}");
    return ok && append(writer, "]");
}
bool message(ProtocolWriter* writer, u64 id, bool full) noexcept {
    bool ok = append(writer, "{\"id\":\"") && protocol_writer_append_u64(writer, id) &&
        append(writer, "\",\"channel_id\":\"7\",\"author\":{\"id\":\"11\",\"username\":\"sender\"},\"content\":\"outer text\",\"timestamp\":\"2026-01-01T00:00:00Z\",\"message_reference\":{\"type\":1,\"channel_id\":\"8\",\"message_id\":\"100\"}");
    if (full) ok = ok && media(writer, id * 100);
    ok = ok && append(writer, ",\"message_snapshots\":[{\"message\":{\"content\":\"child text\",\"timestamp\":\"2025-01-01T00:00:00Z\"");
    if (full) ok = ok && media(writer, id * 100 + 50000);
    return ok && append(writer, "}}]}");
}
Utf8View history_body(bool full) noexcept {
    ProtocolWriter writer{{page_fixture.body, sizeof(page_fixture.body)}, 0};
    const bool ok = append(&writer, "[") && message(&writer, 900, full) && append(&writer, ",") &&
        message(&writer, 800, full) && append(&writer, "]");
    return ok ? Utf8View{reinterpret_cast<const char*>(page_fixture.body), writer.used} : Utf8View{};
}
Utf8View pins_body() noexcept {
    ProtocolWriter writer{{page_fixture.body, sizeof(page_fixture.body)}, 0};
    const bool ok = append(&writer, "{\"items\":[{\"pinned_at\":\"2026-10-05T00:00:00Z\",\"message\":") &&
        message(&writer, 900, true) && append(&writer, "},{\"pinned_at\":\"2026-10-04T00:00:00Z\",\"message\":") &&
        message(&writer, 800, true) && append(&writer, "}],\"has_more\":false}");
    return ok ? Utf8View{reinterpret_cast<const char*>(page_fixture.body), writer.used} : Utf8View{};
}
MessageHistoryDecodeResult history(Utf8View body, const MessageHistoryRichScratch& scratch) noexcept {
    return decode_message_history_page(body, {page_fixture.page_structurals, 32768}, 32,
        {page_fixture.text, sizeof(page_fixture.text)},
        {page_fixture.messages, 2}, 0, {page_fixture.outer_mentions, 200}, scratch);
}
bool complete(const GatewayMessageEvent& event) noexcept {
    return event.attachments.count == 10 && event.embeds.count == 10 && event.embed_fields.count == 64 &&
        event.stickers.count == 3 && event.components.count == 40 && event.mention_users.count == 100 &&
        event.snapshot.present && event.snapshot.attachments.count == 10 && event.snapshot.embeds.count == 10 &&
        event.snapshot.embed_fields.count == 64 && event.snapshot.stickers.count == 3 &&
        event.snapshot.components.count == 40 && event.snapshot.mention_users.count == 100 &&
        !event.rich_truncations && !event.snapshot.rich_truncations && !event.mentions_current_user;
}
bool distinct(const GatewayMessageEvent& first, const GatewayMessageEvent& second) noexcept {
    return first.attachments.data == page_fixture.outer_attachments && second.attachments.data == page_fixture.outer_attachments + 10 &&
        first.snapshot.attachments.data == page_fixture.child_attachments && second.snapshot.attachments.data == page_fixture.child_attachments + 10 &&
        second.snapshot.embeds.data == page_fixture.child_embeds + 10 && second.snapshot.embed_fields.data == page_fixture.child_fields + 64 &&
        second.snapshot.stickers.data == page_fixture.child_stickers + 3 && second.snapshot.components.data == page_fixture.child_components + 40 &&
        second.snapshot.mention_users.data == page_fixture.child_mentions + 100 &&
        first.content.data != first.snapshot.content.data && first.snapshot.content.data != second.snapshot.content.data &&
        utf8_equal(first.content, utf8_literal("outer text")) && utf8_equal(first.snapshot.content, utf8_literal("child text")) &&
        utf8_equal(second.snapshot.content, utf8_literal("child text")) &&
        first.snapshot.attachments[0].id == first.id * 100 + 50000 && second.snapshot.attachments[0].id == second.id * 100 + 50000;
}
} // namespace
void test_forwarded_message_pages(void (*check)(bool, const char*) noexcept) noexcept {
    auto scratch = page_fixture.scratch(); auto body = history_body(true);
    auto result = history(body, scratch);
    check(body.bytes && result.ok() && result.page.count == 2 && complete(page_fixture.messages[0]) && complete(page_fixture.messages[1]),
        "history forwards retain full outer and child attachment/embed/field/sticker/component/mention capacity");
    check(result.ok() && distinct(page_fixture.messages[0], page_fixture.messages[1]) &&
        page_fixture.messages[1].snapshot.content.data >= page_fixture.text + page_fixture.messages[0].transient_bytes &&
        page_fixture.messages[0].transient_bytes + page_fixture.messages[1].transient_bytes <= sizeof(page_fixture.text) &&
        !page_fixture.messages[0].mention_roles.data,
        "history packs child descriptors and text independently across adjacent forwarded messages without escaping stack role IDs");
    body = pins_body();
    const auto pinned = decode_message_pins_page(body, {7, {}, 50}, {page_fixture.page_structurals, 32768},
        32, {page_fixture.text, sizeof(page_fixture.text)},
        {page_fixture.pins, 2}, {page_fixture.outer_mentions, 200}, scratch);
    check(body.bytes && pinned.ok() && pinned.page.count == 2 && complete(page_fixture.pins[0].message) && complete(page_fixture.pins[1].message) &&
        distinct(page_fixture.pins[0].message, page_fixture.pins[1].message) && pinned.page.text_bytes ==
        page_fixture.pins[0].message.transient_bytes + page_fixture.pins[1].message.transient_bytes,
        "pins preserve full independent forwarded media pools and include all child text in the page arena accounting");
    body = history_body(false);
    const auto legacy = decode_message_history_page(body, {page_fixture.page_structurals, 32768}, 32,
        {page_fixture.text, sizeof(page_fixture.text)}, {page_fixture.messages, 2}, 0);
    check(legacy.ok() && !page_fixture.messages[0].snapshot.present && utf8_equal(page_fixture.messages[0].content, utf8_literal("outer text")),
        "legacy non-rich history continues accepting forwarded messages without snapshot storage");
    const Utf8View empty_snapshots[] = {
        utf8_literal(R"([{"id":"900","channel_id":"7","author":{"id":"11"},"content":"","timestamp":"2026-01-01T00:00:00Z","message_snapshots":[]}])"),
        utf8_literal(R"([{"id":"900","channel_id":"7","author":{"id":"11"},"content":"","timestamp":"2026-01-01T00:00:00Z","message_snapshots":null}])")};
    for (const auto empty : empty_snapshots) {
        result = history(empty, scratch);
        check(result.ok() && (page_fixture.messages[0].fields & gateway_message_field_message_snapshots) && !page_fixture.messages[0].snapshot.present,
            "explicit empty or null REST snapshots retain the replacement field without fabricating a child");
    }
    result = history(utf8_literal(R"([{"id":"900","channel_id":"7","author":{"id":"11"},"content":"","timestamp":"2026-01-01T00:00:00Z","message_snapshots":[{"message":{"content":"partial"}}]}])"), scratch);
    check(result.ok() && page_fixture.messages[0].snapshot.present &&
        page_fixture.messages[0].snapshot.fields == gateway_message_field_content &&
        utf8_equal(page_fixture.messages[0].snapshot.content, utf8_literal("partial")) && !page_fixture.messages[0].snapshot.type,
        "partial forwarded child does not acquire required outer identity fields or a fabricated message type");
    // Child-only scratch must activate rich parsing even when every outer pool is empty.
    MessageHistoryRichScratch child_only{}; child_only.snapshot.mention_users = {page_fixture.child_mentions, 200};
    result = history(history_body(false), child_only);
    check(result.ok() && page_fixture.messages[0].snapshot.present && page_fixture.messages[1].snapshot.present,
        "snapshot-only scratch activates forwarded decoding without an outer media pool");
}
} // namespace maicord
