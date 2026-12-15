#include "../../support/gateway_message_decode.hpp"

namespace maicord {
namespace {
// Checkpoint cards (component 20). The 2026 fixtures have the shape of real version 1 cards: the character, then
// "stats", then the palette; voice minutes and the power level are doubles; a Unicode top emoji has a small numeric
// emoji_id. A card shared as "Character" has no "stats". The 2025 fixture has the version 0 shape of docs.discord.food.
// Every value, name, ID and hash is invented.
constexpr Utf8View kCheckpoint2026 = utf8_literal(
    R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":1,)"
    R"("character":{"base":1,"shoes":2,"outfit":3,"face":4,"hat":5,"wearable":6,"aura":7},)"
    R"("stats":{"total_voice_minutes":5123.716666666667,"num_messages_sent":48213,"num_emojis_sent":1907,)"
    R"("total_days_played":17,"top_emoji":{"emoji_id":41,"emoji_name":"\ud83d\ude2d"},)"
    R"("top_guild":{"guild_id":"1000000000000000001","guild_name":"Pixel Garden",)"
    R"("guild_icon":"a1b2c3d4e5f60718293a4b5c6d7e8f90"},"top_guild_num_days_interacted":212,)"
    R"("top_game":{"application_id":"1000000000000000002","application_name":"Star Courier",)"
    R"("application_image_id":"0f1e2d3c4b5a69788796a5b4c3d2e1f0"},"power_level":91234.5678,)"
    R"("power_level_percentile":97.25},"card_color_palette":2}}]})");
constexpr Utf8View kCheckpoint2026Character = utf8_literal(
    R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":1,)"
    R"("character":{"base":3,"shoes":9,"outfit":12,"face":5,"hat":11,"wearable":4,"aura":8},)"
    R"("card_color_palette":4}}]})");
// The ETF Gateway writes doubles with an exponent.
constexpr Utf8View kCheckpoint2025 = utf8_literal(
    R"({"components":[{"type":20,"id":1,"checkpoint_data":{"version":0,"card_id":5,"num_messages_sent":53146,)"
    R"("total_voice_minutes":6.3231166666666665e2,"num_emojis_sent":13096,)"
    R"("top_emoji":{"emoji_id":"1000000000000000003","emoji_name":"blob_wave"},)"
    R"("top_guild":{"guild_id":"1000000000000000001","guild_name":"Pixel Garden","guild_icon":null},)"
    R"("top_game":{"application_id":"1000000000000000002","application_name":"Star Courier",)"
    R"("application_image_id":"0f1e"},"power_level":83732.3,"power_level_percentile":96.71}}]})");

struct CheckpointDecode {
    u32 structurals[1024];
    char text[4096];
    GatewayMessageComponent components[16];
    GatewayMessageEvent message;
    u32 used;
    GatewayEventDecodeResult decode(Utf8View body, u32 capacity = 16) noexcept {
        used = 0;
        reset_value(&message);
        const GatewayMessageRichScratch storage{{}, {}, {}, {}, {}, {components, capacity}};
        return gateway_decode_message_rich_fields({body, 0, JsonValueKind::object}, {structurals, 1024}, 32,
                                                  {text, sizeof(text)}, &used, storage, &message);
    }
};

bool stat_is(const GatewayMessageComponent& stat, u16 kind, u16 parent, u16 order) noexcept {
    return stat.type == gateway_component_checkpoint_stat && stat.style == kind && stat.parent == parent &&
           stat.order == order;
}

void test_checkpoint_cards(void (*check)(bool, const char*) noexcept) noexcept {
    static CheckpointDecode d;
    const GatewayMessageComponent* c = d.components;
    bool ok = d.decode(kCheckpoint2026).ok() && d.message.components.count == 9;
    check(ok && c[0].type == gateway_component_checkpoint_card && c[0].style == 1 && c[0].min_values == 2 &&
              d.message.rich_truncations == 0,
          "checkpoint_2026_card");
    check(ok && stat_is(c[1], gateway_checkpoint_voice_minutes, 0, 0) && c[1].id == 5123 &&
              stat_is(c[2], gateway_checkpoint_messages, 0, 1) && c[2].id == 48213 &&
              stat_is(c[3], gateway_checkpoint_top_guild, 0, 2) &&
              utf8_equal(c[3].label, utf8_literal("Pixel Garden")) &&
              c[3].emoji_id == 1000000000000000001ull &&
              utf8_equal(c[3].custom_id, utf8_literal("a1b2c3d4e5f60718293a4b5c6d7e8f90")) &&
              stat_is(c[4], gateway_checkpoint_guild_days, 0, 3) && c[4].id == 212 &&
              stat_is(c[5], gateway_checkpoint_emojis, 0, 4) && c[5].id == 1907 &&
              stat_is(c[6], gateway_checkpoint_top_emoji, 0, 5) &&
              utf8_equal(c[6].label, utf8_literal("\xF0\x9F\x98\xAD")) && c[6].emoji_id == 0 &&
              stat_is(c[7], gateway_checkpoint_game_days, 0, 6) && c[7].id == 17 &&
              stat_is(c[8], gateway_checkpoint_top_game, 0, 7) &&
              utf8_equal(c[8].label, utf8_literal("Star Courier")) &&
              c[8].emoji_id == 1000000000000000002ull && c[8].custom_id.bytes == 32,
          "checkpoint_2026_stats_in_card_order");

    ok = d.decode(kCheckpoint2026Character).ok() && d.message.components.count == 1;
    check(ok && c[0].type == gateway_component_checkpoint_card && c[0].style == 1 && c[0].min_values == 4 &&
              d.message.rich_truncations == 0,
          "checkpoint_2026_character_card_has_no_stats");

    ok = d.decode(kCheckpoint2025).ok() && d.message.components.count == 7;
    check(ok && c[0].style == 0 && c[0].min_values == 0 && stat_is(c[1], gateway_checkpoint_voice_minutes, 0, 0) &&
              c[1].id == 632 && stat_is(c[2], gateway_checkpoint_messages, 0, 1) && c[2].id == 53146 &&
              stat_is(c[3], gateway_checkpoint_top_guild, 0, 2) && c[3].custom_id.bytes == 0 &&
              stat_is(c[4], gateway_checkpoint_emojis, 0, 3) && c[4].id == 13096 &&
              stat_is(c[5], gateway_checkpoint_top_emoji, 0, 4) && c[5].emoji_id == 1000000000000000003ull &&
              utf8_equal(c[5].label, utf8_literal("blob_wave")) && stat_is(c[6], gateway_checkpoint_top_game, 0, 5) &&
              utf8_equal(c[6].custom_id, utf8_literal("0f1e")),
          "checkpoint_2025_flat_stats");

    // Stats past the caller's capacity are cut and reported.
    ok = d.decode(kCheckpoint2026, 3).ok() && d.message.components.count == 3;
    check(ok && c[0].style == 1 && stat_is(c[2], gateway_checkpoint_messages, 0, 1) &&
              (d.message.rich_truncations & gateway_message_rich_truncated_components),
          "checkpoint_stats_bounded_by_capacity");

    // Hostile values drop only themselves: wrong kinds, negative and out-of-range counts, an over-long name, a hash
    // that is no hash, an unknown palette and version, and checkpoint_data missing or of the wrong kind.
    static char hostile[2048];
    u32 bytes = 0;
    const auto put = [&](Utf8View part) noexcept {
        copy_bytes(hostile + bytes, part.data, part.bytes);
        bytes += part.bytes;
    };
    put(utf8_literal(R"({"components":[{"type":20,"checkpoint_data":{"version":1,"card_color_palette":9,"stats":{)"
                     R"("total_voice_minutes":-5,"num_messages_sent":"131390","num_emojis_sent":4294967296,)"
                     R"("total_days_played":1e2,"top_emoji":{"emoji_name":7},"top_guild_num_days_interacted":3.9e-1,)"
                     R"("top_game":{"application_id":"2","application_name":"Game","application_image_id":"../x"},)"
                     R"("top_guild":{"guild_id":"1","guild_icon":"abc","guild_name":")"));
    for (u32 i = 0; i < 401; ++i) put(utf8_literal("x"));
    put(utf8_literal(R"("}}}},{"type":20,"checkpoint_data":"card"},{"type":20,"checkpoint_data":{"version":7,)"
                     R"("num_messages_sent":5}},{"type":20,"checkpoint_data":{"version":1,"stats":null}},)"
                     R"({"type":20,"checkpoint_data":{"version":0,"top_guild":{"guild_id":"1"},"top_emoji":null}},)"
                     R"({"type":20}]})"));
    ok = d.decode({hostile, bytes}).ok() && d.message.components.count == 9;
    check(ok && c[0].style == 1 && c[0].min_values == 0 && stat_is(c[1], gateway_checkpoint_guild_days, 0, 0) &&
              c[1].id == 0 && stat_is(c[2], gateway_checkpoint_game_days, 0, 1) && c[2].id == 100 &&
              stat_is(c[3], gateway_checkpoint_top_game, 0, 2) && c[3].custom_id.bytes == 0 &&
              (d.message.rich_truncations & gateway_message_rich_truncated_text),
          "checkpoint_hostile_values_dropped");
    check(ok && c[4].type == gateway_component_checkpoint_card && c[4].style == kGatewayCheckpointVersionUnknown &&
              c[5].style == 7 && c[6].style == 1 && c[7].style == 0 && c[8].style == kGatewayCheckpointVersionUnknown,
          "checkpoint_hostile_cards_keep_only_their_title");
}
} // namespace

void test_message_rich_index(void (*check)(bool, const char*) noexcept) noexcept {
    test_checkpoint_cards(check);
    constexpr Utf8View body = utf8_literal(R"({"ignored":{"deep":[{"value":"before"}]},"message_reference":{"message_id":"10","channel_id":"20"},"referenced_message":{"id":"10","channel_id":"20","content":"old text","author":{"id":"30","username":"old author"}},"reactions":[{"count":2,"me":false,"emoji":{"id":null,"name":"ok"}}],"embeds":[{"title":"title","fields":[{"name":"first","value":"one","inline":true},{"name":"second","value":"two"}],"thumbnail":{"url":"https://example.test/icon.png","width":32,"height":32}}],"components":[{"type":1,"components":[{"type":2,"style":1,"label":"Go","custom_id":"go"}]}],"attachments":[]})");
    u32 original[512]{}, scratch[512]{};
    char text[2048]{};
    GatewayMessageReaction reactions[1]{};
    GatewayMessageEmbed embeds[1]{};
    GatewayMessageEmbedField fields[2]{};
    GatewayMessageComponent components[2]{};
    const GatewayMessageRichScratch storage{{reactions, 1}, {}, {embeds, 1}, {fields, 2}, {}, {components, 2}};
    const auto scanned = json_scan_structurals_avx1(body, {original, 512});
    u32 used = 0;
    GatewayMessageEvent message{};
    auto result = gateway_decode_message_rich_fields({body, 1234, JsonValueKind::object},
        {scratch, 512}, 32, {text, sizeof(text)}, &used, storage, &message);
    check(scanned.ok() && result.ok(), "rich_index_nested_decode");
    check(scanned.ok() && bytes_equal(original, scratch, scanned.count * sizeof(u32)),
          "rich_index_children_preserve_full_document_index");
    check(message.reference.state == GatewayMessageReferenceState::available &&
          message.reference.author_id == 30 && message.reactions.count == 1 &&
          reactions[0].count == 2 && message.embeds.count == 1 && embeds[0].field_count == 2 &&
          fields[0].inline_field && fields[1].value.bytes == 3 &&
          embeds[0].thumbnail.width == 32 && message.components.count == 2 &&
          components[1].parent == 0 && components[1].custom_id.bytes == 2,
          "rich_index_nested_siblings_and_owned_output");

    constexpr Utf8View empty = utf8_literal("{\"reactions\":[ \n\t ],\"attachments\":[],\"embeds\":[ ],\"components\":[\r\n]}");
    used = 0;
    result = gateway_decode_message_rich_fields({empty, 0, JsonValueKind::object},
        {scratch, 512}, 32, {text, sizeof(text)}, &used, storage, &message);
    check(result.ok() && message.reactions.count == 0 && message.attachments.count == 0 &&
          message.embeds.count == 0 && message.components.count == 0,
          "rich_index_empty_arrays_with_json_whitespace");

    constexpr Utf8View wrong = utf8_literal(R"({"embeds":[{"title":"valid","fields":[{"name":"field","value":7}]}]})");
    used = 0;
    result = gateway_decode_message_rich_fields({wrong, 0, JsonValueKind::object},
        {scratch, 512}, 32, {text, sizeof(text)}, &used, storage, &message);
    check(!result.ok() && result.read_error == JsonReadError::visitor_rejected &&
          bytes_equal(result.schema_field, "value", 6), "rich_index_nested_schema_diagnostic");

    constexpr Utf8View malformed = utf8_literal(R"({"embeds":[ ],"components":[,]})");
    used = 0;
    result = gateway_decode_message_rich_fields({malformed, 0, JsonValueKind::object},
        {scratch, 512}, 32, {text, sizeof(text)}, &used, storage, &message);
    check(!result.ok() && result.error == GatewayEventDecodeError::invalid_json,
          "rich_index_empty_fast_path_does_not_bypass_root_validation");
    used = 0;
    result = gateway_decode_message_rich_fields({body, 0, JsonValueKind::object},
        {scratch, 512}, 2, {text, sizeof(text)}, &used, storage, &message);
    check(!result.ok() && result.read_error == JsonReadError::depth_limit,
          "rich_index_preserves_document_depth_limit");

    // A reply to a Checkpoint card names the card.
    constexpr Utf8View checkpoint_reply = utf8_literal(
        R"({"message_reference":{"message_id":"10","channel_id":"20"},"referenced_message":{"id":"10",)"
        R"("channel_id":"20","content":"","author":{"id":"30","username":"a"},)"
        R"("components":[{"type":1,"components":[]},{"type":20,"checkpoint_data":{"version":1}}]}})");
    used = 0;
    result = gateway_decode_message_rich_fields({checkpoint_reply, 0, JsonValueKind::object},
        {scratch, 512}, 32, {text, sizeof(text)}, &used, storage, &message);
    check(result.ok() && utf8_equal(message.reference.content, utf8_literal("Checkpoint 2026")) &&
              (message.reference.content_flags & gateway_reference_summary),
          "checkpoint_reply_preview_names_card");
}
} // namespace maicord
