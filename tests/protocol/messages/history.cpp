// A channel's message history page (protocol/messages/history.hpp): the request target, and the page decode with its
// nonces, authors, aggregates, capacity bounds, order and channel checks, and calls.
#include "../../support/test_main_shared.hpp"
#include "maicord/protocol/gateway/events.hpp"
#include "maicord/protocol/messages/history.hpp"

namespace maicord {

void test_message_history_protocol() noexcept {
    u8 target[128]{};
    const MessageHistoryTargetResult after = write_message_history_target(
        7, MessageHistoryQuery{100, 100, MessageHistoryPosition::after},
        Slice<u8>{target, 128});
    expect(after.ok() && bytes_equal(ConstSlice<u8>{target, after.bytes},
                                     byte_literal("/api/v9/channels/7/messages?after=100&limit=100")),
           "message_history_after_target");
    constexpr Utf8View page_body = utf8_literal(
        R"([{"id":"300","channel_id":"7","author":{"id":"11"},"nonce":"1234567890123456789","content":"three","timestamp":"2024-08-30T12:00:00Z","flags":1},{"id":"200","channel_id":"7","author":{"id":"12"},"nonce":1234567890123456788,"content":"tw\u006f","timestamp":"2024-08-30T11:00:00Z"},{"id":"100","channel_id":"7","author":{"id":"13"},"content":"","timestamp":"2024-08-30T10:00:00Z","future":{"nested":true}}])");
    u32 page_structurals[256]{};
    char content[32]{};
    GatewayMessageEvent messages[3]{};
    const MessageHistoryDecodeResult decoded = decode_message_history_page(
        page_body, Slice<u32>{page_structurals, 256}, 16,
        Slice<char>{content, 32}, Slice<GatewayMessageEvent>{messages, 3}, 0);
    expect(decoded.ok() && decoded.page.count == 3 && decoded.page.channel_id == 7 &&
               decoded.page.newest_id == 300 && decoded.page.oldest_id == 100 &&
               decoded.page.content_bytes == 8 && messages[0].id == 300 && messages[1].id == 200 &&
               messages[2].id == 100 && messages[0].flags == 1 &&
               utf8_equal(messages[0].content, utf8_literal("three")) &&
               utf8_equal(messages[1].content, utf8_literal("two")),
           "message_history_page_decode_and_pack");
    expect(messages[0].nonce == 1234567890123456789ull && messages[1].nonce == 1234567890123456788ull &&
        (messages[0].fields & gateway_message_field_nonce) && (messages[1].fields & gateway_message_field_nonce) &&
        !messages[2].nonce && !(messages[2].fields & gateway_message_field_nonce),
        "message_history_optional_string_and_integer_nonces_preserve_exact_identity");
    const auto opaque_nonce_page = decode_message_history_page(utf8_literal(
        R"([{"id":"300","channel_id":"7","author":{"id":"11"},"nonce":"other-client-request","content":"three","timestamp":"2024-08-30T12:00:00Z"},{"id":"200","channel_id":"7","author":{"id":"12"},"nonce":"9999999999999999999999999","content":"two","timestamp":"2024-08-30T11:00:00Z"},{"id":"100","channel_id":"7","author":{"id":"13"},"nonce":0,"content":"","timestamp":"2024-08-30T10:00:00Z"}])"),
        {page_structurals, 256}, 16, {content, 32}, {messages, 3}, 0);
    expect(opaque_nonce_page.ok() && opaque_nonce_page.page.count == 3 &&
        !messages[0].nonce && !messages[1].nonce && !messages[2].nonce,
        "message_history_opaque_overflow_and_zero_nonces_are_valid_but_cannot_match_outbox");

    constexpr Utf8View named_page_body = utf8_literal(
        R"([{"id":"400","channel_id":"7","author":{"id":"21","username":"alpha","global_name":"Display","avatar":"0123456789abcdef0123456789abcdef"},"content":"hi","timestamp":"2024-08-30T13:00:00Z","mentions":[{"id":"22","username":"Beta"}]}])");
    char named_content[64]{};
    GatewayMessageEvent named_messages[1]{};
    GatewayMessageNamedUser named_users[2]{};
    const MessageHistoryDecodeResult named_decoded = decode_message_history_page(
        named_page_body, Slice<u32>{page_structurals, 256}, 16,
        Slice<char>{named_content, 64}, Slice<GatewayMessageEvent>{named_messages, 1}, 0,
        Slice<GatewayMessageNamedUser>{named_users, 2});
    expect(named_decoded.ok() && named_messages[0].content.bytes == 2 &&
               utf8_equal(named_messages[0].author_name, utf8_literal("Display")) &&
               utf8_equal(named_messages[0].author_avatar_hash,
                          utf8_literal("0123456789abcdef0123456789abcdef")) &&
               named_messages[0].mention_users.count == 1 && named_messages[0].mention_users[0].id == 22 &&
               utf8_equal(named_messages[0].mention_users[0].name, utf8_literal("Beta")) &&
               named_messages[0].transient_bytes == 45,
           "message_history_page_author_and_mentions_pack");

    constexpr Utf8View rich_page_body = utf8_literal(
        R"([{"id":"500","channel_id":"7","author":{"id":"21","username":"alpha"},"content":"rich","timestamp":"2024-08-30T14:00:00Z","reactions":[{"count":2,"count_details":{"normal":2,"burst":0},"me":true,"emoji":{"id":"44","name":"party","animated":true}}],"attachments":[{"id":"70","filename":"clip.mp4","width":0,"height":null,"size":123,"url":"https://cdn.discordapp.com/attachments/7/70/clip.mp4"}],"embeds":[{"title":"Build","type":"rich","thumbnail":{"url":"https://example.com/thumb.png","width":null,"height":0},"fields":[{"name":"Target","value":"Release"}]}],"sticker_items":[{"id":"88","name":"Wave","format_type":2}],"components":[{"type":10,"id":1,"content":"Component"}]},{"id":"450","channel_id":"7","author":{"id":"22","username":"beta"},"content":"reply","timestamp":"2024-08-30T13:30:00Z","message_reference":{"message_id":"400","channel_id":"7"},"referenced_message":null,"reactions":[{"count":1,"me":false,"emoji":{"id":null,"name":"🔥"}}],"attachments":[],"embeds":[],"sticker_items":[],"components":[]}])");
    u32 rich_page_structurals[1'024]{};
    char rich_page_text[8 * 1024]{};
    GatewayMessageEvent rich_messages[2]{};
    GatewayMessageNamedUser rich_named_users[4]{};
    GatewayMessageReaction rich_reactions[4]{};
    GatewayMessageAttachment rich_attachments[2]{};
    GatewayMessageEmbed rich_embeds[2]{};
    GatewayMessageEmbedField rich_fields[4]{};
    GatewayMessageSticker rich_stickers[2]{};
    GatewayMessageComponent rich_components[4]{};
    const MessageHistoryDecodeResult rich_history_decoded = decode_message_history_page(
        rich_page_body, {rich_page_structurals, 1'024}, 32, {rich_page_text, 8 * 1024}, {rich_messages, 2}, 0,
        {rich_named_users, 4},
        {{rich_reactions, 4}, {rich_attachments, 2}, {rich_embeds, 2}, {rich_fields, 4}, {rich_stickers, 2},
         {rich_components, 4}});
    expect(rich_history_decoded.ok() && rich_history_decoded.page.count == 2 &&
               rich_messages[0].reactions.count == 1 && rich_messages[1].reactions.count == 1 &&
               rich_messages[0].reactions[0].me &&
               rich_messages[0].attachments.count == 1 && rich_messages[0].embeds.count == 1 &&
               rich_messages[0].embed_fields.count == 1 &&
               utf8_equal(rich_messages[0].embed_fields[0].value, utf8_literal("Release")) &&
               rich_messages[0].stickers.count == 1 && rich_messages[0].components.count == 1 &&
               rich_messages[1].reference.state == GatewayMessageReferenceState::deleted &&
               rich_messages[1].reference.message_id == 400,
           "message_history_rich_aggregate_slices");
    expect(rich_history_decoded.ok() && !rich_attachments[0].has_width &&
        !rich_attachments[0].has_height && !rich_embeds[0].thumbnail.has_width &&
        !rich_embeds[0].thumbnail.has_height,
        "pending_media_dimensions_do_not_reject_channel_history");

    GatewayMessageEvent small_messages[2]{};
    expect(decode_message_history_page(
               page_body, Slice<u32>{page_structurals, 256}, 16,
               Slice<char>{content, 32}, Slice<GatewayMessageEvent>{small_messages, 2}, 0)
                       .error == MessageHistoryDecodeError::message_capacity &&
               decode_message_history_page(
                   page_body, Slice<u32>{page_structurals, 256}, 16,
                   Slice<char>{content, 4}, Slice<GatewayMessageEvent>{messages, 3}, 0)
                       .message_error == GatewayEventDecodeError::message_content_capacity &&
               decode_message_history_page(
                   page_body, Slice<u32>{page_structurals, 1}, 16,
                   Slice<char>{content, 32}, Slice<GatewayMessageEvent>{messages, 3}, 0)
                       .error == MessageHistoryDecodeError::scan_failed,
           "message_history_page_capacity_bounds");

    constexpr Utf8View wrong_order = utf8_literal(
        R"([{"id":"100","channel_id":"7","author":{"id":"11"},"content":"a","timestamp":"2024-08-30T10:00:00Z"},{"id":"200","channel_id":"7","author":{"id":"12"},"content":"b","timestamp":"2024-08-30T11:00:00Z"}])");
    constexpr Utf8View wrong_channel = utf8_literal(
        R"([{"id":"200","channel_id":"7","author":{"id":"11"},"content":"a","timestamp":"2024-08-30T11:00:00Z"},{"id":"100","channel_id":"8","author":{"id":"12"},"content":"b","timestamp":"2024-08-30T10:00:00Z"}])");
    constexpr Utf8View invalid_message =
        utf8_literal(R"([{"id":"100","channel_id":"7","content":"a","timestamp":"2024-08-30T10:00:00Z"}])");
    expect(decode_message_history_page(
               wrong_order, Slice<u32>{page_structurals, 256}, 16,
               Slice<char>{content, 32}, Slice<GatewayMessageEvent>{messages, 3}, 0)
                       .error == MessageHistoryDecodeError::invalid_order &&
               decode_message_history_page(
                   wrong_channel, Slice<u32>{page_structurals, 256}, 16,
                   Slice<char>{content, 32}, Slice<GatewayMessageEvent>{messages, 3}, 0)
                       .error == MessageHistoryDecodeError::channel_mismatch &&
               decode_message_history_page(
                   invalid_message, Slice<u32>{page_structurals, 256}, 16,
                   Slice<char>{content, 32}, Slice<GatewayMessageEvent>{messages, 3}, 0)
                       .message_error == GatewayEventDecodeError::missing_required_field,
           "message_history_page_order_channel_and_message_validation");

    const MessageHistoryDecodeResult empty = decode_message_history_page(
        utf8_literal("[]"), Slice<u32>{page_structurals, 256}, 16,
        Slice<char>{nullptr, 0}, Slice<GatewayMessageEvent>{nullptr, 0}, 0);
    expect(empty.ok() && empty.page.count == 0 && empty.page.channel_id == 0, "message_history_empty_page");
    // A call loaded with the history is the account's own call when the account took part in it, and a missed call
    // only when it did not (the caller is among the participants).
    constexpr Utf8View call_page = utf8_literal(
        R"([{"id":"400","channel_id":"7","author":{"id":"6"},"content":"","timestamp":"2024-08-30T12:00:00Z","type":3,"call":{"participants":["6","5"],"ended_timestamp":"2024-08-30T13:00:00Z"}}])");
    const MessageHistoryDecodeResult caller = decode_message_history_page(
        call_page, {page_structurals, 256}, 16, {content, 32}, {messages, 1}, 6);
    const bool caller_joined = messages[0].call.present && messages[0].call.ended && messages[0].call.participated;
    const MessageHistoryDecodeResult other = decode_message_history_page(
        call_page, {page_structurals, 256}, 16, {content, 32}, {messages, 1}, 9);
    expect(caller.ok() && caller_joined && other.ok() && messages[0].call.ended && !messages[0].call.participated,
           "message_history_call_participated_by_the_account");
}

} // namespace maicord
