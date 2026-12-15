#include "maicord/protocol/guild/channel_overview.hpp"
#include "maicord/protocol/encoding/writer.hpp"

namespace maicord {
void test_channel_overview(void (*check)(bool, const char*) noexcept) noexcept {
    ChannelOverviewSnapshot value{};
    auto decoded = channel_overview_decode(
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"general\"}"), &value);
    check(
        decoded.ok() && decoded.fields == channel_overview_name &&
            value.known_fields == channel_overview_all && value.channel_id == 20 && value.guild_id == 10 &&
            !value.topic_bytes && !value.nsfw && !value.slowmode_seconds,
        "channel overview codec: full authority defaults absent optional fields and owns all four values");
    const auto saved = value;
    const Utf8View invalid[] = {
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":5,\"name\":\"x\"}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"\"}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"bad\\nname\"}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"na\\u006de\":\"y\"}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"nsfw\":7}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"rate_limit_per_user\":21601}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"unknown\":[true,]}"),
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"topic\":\"\\uD800\"}")};
    bool atomic = true;
    for (const auto input : invalid)
        atomic = !channel_overview_decode(input, &value).ok() && bytes_equal(&value, &saved, sizeof(value)) && atomic;
    check(atomic, "channel overview codec: identity type duplicate malformed Unicode and field failures "
                  "preserve the entire output atomically");
    check(!channel_overview_decode(utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0}"), &value)
                  .ok() &&
              bytes_equal(&value, &saved, sizeof(value)),
          "channel overview codec: full response cannot invent a missing channel name");
    u8 output[kChannelOverviewMaximumBodyBytes]{};
    ChannelOverviewPatch patch{utf8_literal("ignored"), utf8_literal("quote \"\\\n\t"), 0,
                               channel_overview_topic, false};
    auto written = channel_overview_write_patch(patch, {output, sizeof(output)});
    check(written.ok() && utf8_equal({reinterpret_cast<char*>(output), written.bytes},
                                     utf8_literal("{\"topic\":\"quote \\\"\\\\\\n\\t\"}")),
          "channel overview codec: dirty-only PATCH correctly escapes quotes slash newline and tab");
    written = channel_overview_write_target(~u64{0}, {output, sizeof(output)});
    check(written.ok() && utf8_equal({reinterpret_cast<char*>(output), written.bytes},
                                     utf8_literal("/api/v9/channels/18446744073709551615")),
          "channel overview codec: exact channel route accepts the full snowflake range");
    char emoji_name[404]{};
    for (u32 i = 0; i < 101; ++i) {
        emoji_name[i * 4] = static_cast<char>(0xF0);
        emoji_name[i * 4 + 1] = static_cast<char>(0x9F);
        emoji_name[i * 4 + 2] = static_cast<char>(0x98);
        emoji_name[i * 4 + 3] = static_cast<char>(0x80);
    }
    patch = {{emoji_name, 400}, {}, 0, channel_overview_name, false};
    check(channel_overview_patch_valid(patch),
          "channel overview codec: 100 four-byte Unicode scalars fit the name limit");
    patch.name.bytes = 404;
    check(!channel_overview_patch_valid(patch) &&
              !channel_overview_write_patch(patch, {output, sizeof(output)}).ok(),
          "channel overview codec: Unicode field limit counts scalars and rejects the 101st atomically");
    patch = {{}, {}, 0, channel_overview_name, false};
    check(
        !channel_overview_patch_valid(patch) && !channel_overview_patch_valid({{}, {}, 0, 0, false}) &&
            !channel_overview_patch_valid({{}, {}, 0, 16, false}),
        "channel overview codec: wire name cannot be empty and empty or unknown patch masks are rejected");
    char many[12'000]{};
    ProtocolWriter builder{{reinterpret_cast<u8*>(many), sizeof(many)}, 0};
    bool built = protocol_writer_append_literal(
        &builder, "{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\",\"unknown\":[0");
    for (u32 i = 0; i < 5'000; ++i) built = protocol_writer_append_literal(&builder, ",0") && built;
    built = protocol_writer_append_literal(&builder, "]}") && built;
    check(built &&
              channel_overview_decode({many, builder.used}, &value).error ==
                  ChannelOverviewError::capacity &&
              bytes_equal(&value, &saved, sizeof(value)),
          "channel overview codec: bounded structural overflow rejects an entire otherwise valid unknown "
          "subtree");
#if defined(MAICORD_TOUCH_SHELL)
    // Discord mobile's Hide After Inactivity and Change Category (Userdoccers, Modify Channel: a text channel's
    // default_auto_archive_duration is 60, 1440, 4320 or 10080 minutes; parent_id is a category or null).
    decoded = channel_overview_decode(
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"general\","
                     "\"default_auto_archive_duration\":4320,\"parent_id\":\"30\"}"),
        &value);
    check(decoded.ok() && value.archive_minutes == 4320 && value.parent_id == 30 &&
              (decoded.fields & (channel_overview_archive | channel_overview_parent)) ==
                  (channel_overview_archive | channel_overview_parent),
          "channel overview codec: a channel's inactivity duration and category decode");
    decoded = channel_overview_decode(
        utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"general\",\"parent_id\":null}"), &value);
    check(decoded.ok() && !value.archive_minutes && !value.parent_id,
          "channel overview codec: an uncategorized channel without a duration reads as zeros");
    const auto kept = value;
    check(!channel_overview_decode(utf8_literal("{\"id\":\"20\",\"guild_id\":\"10\",\"type\":0,\"name\":\"x\","
                                                "\"default_auto_archive_duration\":30}"),
                                   &value)
               .ok() &&
              bytes_equal(&value, &kept, sizeof(value)),
          "channel overview codec: a duration Discord does not offer fails atomically");
    patch = {};
    patch.fields = channel_overview_archive | channel_overview_parent;
    patch.archive_minutes = 10080;
    patch.parent_id = 30;
    written = channel_overview_write_patch(patch, {output, sizeof(output)});
    check(written.ok() &&
              utf8_equal({reinterpret_cast<char*>(output), written.bytes},
                         utf8_literal("{\"default_auto_archive_duration\":10080,\"parent_id\":\"30\"}")),
          "channel overview codec: Hide After Inactivity and the category PATCH their members");
    patch.fields = channel_overview_parent;
    patch.parent_id = 0;
    written = channel_overview_write_patch(patch, {output, sizeof(output)});
    check(written.ok() && utf8_equal({reinterpret_cast<char*>(output), written.bytes},
                                     utf8_literal("{\"parent_id\":null}")),
          "channel overview codec: Uncategorized PATCHes a null parent");
    patch.fields = channel_overview_archive;
    patch.archive_minutes = 120;
    check(!channel_overview_patch_valid(patch), "channel overview codec: only Discord's four durations are sent");
#endif
}
} // namespace maicord
