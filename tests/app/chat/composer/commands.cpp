#include "maicord/protocol/messages/application_commands.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "maicord/core/memory.hpp"
#include "../../../../src/app/chat/composer/command_request.hpp"
namespace maicord {
void test_application_commands(void (*check)(bool, const char*) noexcept) noexcept {
    // The controller's fake account callback cannot observe the transport
    // flags. Exercise the same request factory as Account and the real HTTP
    // head validator, without starting a client or sending any bytes.
    constexpr auto interaction = utf8_literal("{\"type\":2,\"data\":{}}");
    constexpr auto fixture_token = utf8_literal("offline-fixture");
    constexpr auto fixture_properties = utf8_literal("e30=");
    const RestUserRequestHeaders fixture_headers{
        {reinterpret_cast<const u8*>(fixture_properties.data), fixture_properties.bytes},
        utf8_literal("en-US"), {}};
    u8 request_head[2048]{};
    const bool variants[]{false, true};
    for (bool autocomplete : variants) {
        const auto request = app_detail::application_command_interaction_request(
            {reinterpret_cast<const u8*>(interaction.data), interaction.bytes}, 1, autocomplete);
        RestRequestHead head{request.target,
            {reinterpret_cast<const u8*>(fixture_token.data), fixture_token.bytes}, request.body.count,
            request.route.method, RestAuthorization::normal_user, request.json_body, &fixture_headers, false};
        const auto written = write_rest_request_head(head, {request_head, sizeof(request_head)});
        constexpr auto json_header = utf8_literal("Content-Type: application/json\r\n");
        bool has_json_header = false;
        for (u32 at = 0; written.ok() && at + json_header.bytes <= written.bytes; ++at)
            if (bytes_equal(request_head + at, json_header.data, json_header.bytes)) has_json_header = true;
        check(request.route.method == RestMethod::post && request.json_body && written.ok() &&
              has_json_header && request.timeout_ms == (autocomplete ? 3000u : kRestClientDefaultTimeoutMs),
              "command execution and autocomplete construct admitted JSON interaction requests");
        head.json_body = false;
        check(write_rest_request_head(head, {request_head, sizeof(request_head)}).error ==
                  RestRequestError::invalid_input,
              "real HTTP validator rejects the former nonempty non-JSON interaction request");
    }
    {
        constexpr auto nick_body = utf8_literal(R"({"nick":"Maj"})");
        constexpr auto thread_body =
            utf8_literal(R"({"name":"Plans","type":11,"auto_archive_duration":4320,"location":"Slash Command"})");
        u8 target[96];
        const auto nick = app_detail::builtin_command_request(
            app_detail::kBuiltinCommandNick, 55, 9, {reinterpret_cast<const u8*>(nick_body.data), nick_body.bytes}, 3,
            {target, sizeof(target)});
        RestRequestHead head{nick.target,
            {reinterpret_cast<const u8*>(fixture_token.data), fixture_token.bytes}, nick.body.count,
            nick.route.method, RestAuthorization::normal_user, nick.json_body, &fixture_headers, false};
        check(utf8_equal({reinterpret_cast<const char*>(nick.target.data), nick.target.count},
                         utf8_literal("/api/v9/guilds/55/members/@me/nick")) &&
                  nick.route.method == RestMethod::patch && nick.route.major == RestMajorParameter::guild &&
                  nick.route.major_key == 55 && nick.json_body && rest_route_valid(nick.route) &&
                  write_rest_request_head(head, {request_head, sizeof(request_head)}).ok(),
              "built-in /nick patches the server nickname endpoint with a JSON body");
        u8 thread_target[96];
        const auto thread = app_detail::builtin_command_request(
            app_detail::kBuiltinCommandThread, 55, 9,
            {reinterpret_cast<const u8*>(thread_body.data), thread_body.bytes}, 4, {thread_target, sizeof(thread_target)});
        head.target = thread.target;
        head.content_length = thread.body.count;
        head.method = thread.route.method;
        check(utf8_equal({reinterpret_cast<const char*>(thread.target.data), thread.target.count},
                         utf8_literal("/api/v9/channels/9/threads")) &&
                  thread.route.method == RestMethod::post && thread.route.major == RestMajorParameter::channel &&
                  thread.route.major_key == 9 && thread.route.route_id == kThreadCreationRouteId && thread.json_body &&
                  write_rest_request_head(head, {request_head, sizeof(request_head)}).ok(),
              "built-in /thread posts to the channel's threads with the thread creation bucket");
    }
    u8 written_body[512];
    struct BodyCase {
        bool autocomplete;
        u64 guild;
        Utf8View expected;
    };
    const BodyCase body_cases[]{
        {false, 55,
         utf8_literal(R"({"type":2,"application_id":"10","guild_id":"55","channel_id":"9","session_id":"s\"1","data":{"id":"1"},"nonce":"77","analytics_location":"slash_ui"})")},
        {false, 0,
         utf8_literal(R"({"type":2,"application_id":"10","channel_id":"9","session_id":"s\"1","data":{"id":"1"},"nonce":"77","analytics_location":"slash_ui"})")},
        {true, 55,
         utf8_literal(R"({"type":4,"application_id":"10","guild_id":"55","channel_id":"9","session_id":"s\"1","data":{"id":"1"},"nonce":"77"})")},
    };
    for (const auto& test : body_cases) {
        ProtocolWriter writer{{written_body, sizeof(written_body)}, 0};
        check(app_detail::application_command_interaction_body(test.autocomplete, 10, test.guild, 9,
                                                               utf8_literal("s\"1"), 77,
                                                               utf8_literal(R"({"id":"1"})"), &writer) &&
                  utf8_equal({reinterpret_cast<const char*>(written_body), writer.used}, test.expected),
              "command interaction bodies match the official client's fields and order");
    }
    {
        u32 failure_scratch[256];
        char failure_text[128];
        CommandInteractionFailure failure{};
        const auto failed = [&](Utf8View json) noexcept {
            return command_interaction_failure(json, {failure_scratch, 256}, {failure_text, sizeof(failure_text)},
                                               &failure);
        };
        check(failed(utf8_literal(R"({"code":50035,"errors":{"data":{"options":{"0":{"_errors":[{"code":"INTERACTION_APPLICATION_COMMAND_INVALID","message":"Unknown command"}]}}}},"message":"Invalid Form Body"})")) &&
                  failure.code == 50035 && failure.stale_index &&
                  utf8_equal(failure.message, utf8_literal("Unknown command")),
              "an invalid command form error shows its nested message and refetches the index");
        check(failed(utf8_literal(R"({"code":10005,"message":"Unknown Integration"})")) && failure.stale_index &&
                  utf8_equal(failure.message, utf8_literal("Unknown Integration")),
              "an unknown integration refetches the index and shows the API message");
        check(failed(utf8_literal(R"({"code":50001,"message":"Missing Access"})")) && !failure.stale_index &&
                  utf8_equal(failure.message, utf8_literal("Missing Access")),
              "other refusals keep the index and show the API message");
        check(failed(utf8_literal(R"({"code":50035,"errors":{},"message":"Invalid Form Body"})")) &&
                  !failure.message.bytes && !failure.stale_index,
              "a form error without entries falls back to the generic failure text");
        check(!failed(utf8_literal("oops")), "a non-JSON refusal has no API message");
    }
    constexpr auto body = utf8_literal(
        R"({"applications":[{"id":"10","name":"First","bot":{"id":"11","avatar":"abc"}},{"id":"20","name":"Second"}],"application_commands":[{"id":"100","application_id":"10","version":"7","name":"bump","description":"Bump first","type":1},{"id":"200","application_id":"20","version":"8","name":"bump","description":"Bump second","type":1},{"id":"300","application_id":"10","version":"9","name":"admin","description":"Admin","type":1,"options":[{"name":"member","type":2,"options":[{"name":"set","description":"Set member","type":1,"options":[{"name":"user","type":6,"required":true},{"name":"reason","type":3},{"name":"count","type":4},{"name":"enabled","type":5},{"name":"ratio","type":10}]}]}]}]})");
    u32 scratch[2048];
    CommandIndex index{};
    check(command_index_decode(body, &index), "command_index_decodes");
    if (index.command_count != 3) {
        check(false, "command_leaf_count");
        command_index_release(&index);
        return;
    }
    check(index.commands[0].application_id != index.commands[1].application_id &&
              utf8_equal(index.commands[0].name, index.commands[1].name),
          "same_command_name_retains_app_identity");
    const auto& command = index.commands[2];
    check(utf8_equal(command.name, utf8_literal("admin member set")) &&
              utf8_equal(command.group_name, utf8_literal("member")) && command.id == 300,
          "command_nested_leaf_retains_root_identity");
    u8 data[8192];
    ProtocolWriter w{{data, sizeof(data)}, 0};
    Utf8View error{};
    check(
        command_arguments(
            index, command,
            utf8_literal(R"(user:<@123> reason:a "quote" and spaces count:-2 enabled:true ratio:1.5)"),
            &w, &error),
        "command_named_arguments_typed_and_escaped");
    const auto expected = utf8_literal(
        R"([{"name":"user","type":6,"value":"123"},{"name":"reason","type":3,"value":"a \"quote\" and spaces"},{"name":"count","type":4,"value":-2},{"name":"enabled","type":5,"value":true},{"name":"ratio","type":10,"value":1.5}])");
    check(utf8_equal({reinterpret_cast<const char*>(data), w.used}, expected),
          "command_values_preserve_wire_types");
    u8 payload[16384];
    ProtocolWriter out{{payload, sizeof(payload)}, 0};
    check(command_data(command, {reinterpret_cast<const char*>(data), w.used}, &out),
          "command_payload_serializes_nested_options");
    const auto scan =
        json_scan_structurals_avx1({reinterpret_cast<const char*>(payload), out.used}, {scratch, 2048});
    const JsonIndexedDocument doc{{reinterpret_cast<const char*>(payload), out.used},
                                  {scratch, scan.count}};
    const JsonValue root{doc.input, 0, JsonValueKind::object};
    check(scan.ok() && command_member(doc, root, utf8_literal("application_command")).kind ==
                           JsonValueKind::object,
          "interaction_contains_original_versioned_command");
    const Utf8View invalid[] = {
        utf8_literal("reason:missing user"),    utf8_literal("user:123 user:456"),
        utf8_literal("user:123 count:2.2"),     utf8_literal("user:123 enabled:yes"),
        utf8_literal("user:123 unknown:hello"), utf8_literal("user:123 ratio:")};
    for (const auto input : invalid) {
        w.used = 0;
        check(!command_arguments(index, command, input, &w, &error) && error.bytes,
              "command_invalid_arguments_rejected_before_network");
    }
    w.used = 0;
    check(command_arguments(index, index.commands[0], {}, &w, &error) && w.used == 2,
          "zero_option_command_executes_empty_options");
    const auto* retained = index.commands;
    check(!command_index_decode(utf8_literal("{broken"), &index) &&
              index.commands == retained,
          "bad_index_does_not_replace_loaded_commands");
    command_index_release(&index);
    {
        constexpr auto chooser = utf8_literal(
            R"({"applications":[{"id":"10","name":"First","bot":{"id":"11","username":"first_bot","global_name":"First Bot"}}],"application_commands":[{"id":"400","application_id":"10","version":"1","name":"size","type":1,"nsfw":true,"options":[{"name":"size","type":3,"choices":[{"name":"Extra large","value":"xl"}]},{"name":"count","type":4,"choices":[{"name":"Two","value":2}]},{"name":"flag","type":5}]}]})");
        CommandIndex choices{};
        check(command_index_decode(chooser, &choices) && choices.command_count == 1 &&
                  choices.commands[0].nsfw && choices.application_count == 1 &&
                  utf8_equal(choices.applications[0].bot_name, utf8_literal("First Bot")),
              "command index keeps the nsfw flag and the bot's display name");
        w.used = 0;
        check(choices.command_count == 1 &&
                  command_arguments(choices, choices.commands[0],
                                    utf8_literal(R"(size:Extra large count:Two flag:True)"), &w, &error) &&
                  utf8_equal({reinterpret_cast<const char*>(data), w.used},
                             utf8_literal(R"([{"name":"size","type":3,"value":"xl"},{"name":"count","type":4,"value":2},{"name":"flag","type":5,"value":true}])")),
              "choice names send their values and booleans accept the official True/False labels");
        w.used = 0;
        check(choices.command_count == 1 &&
                  !command_arguments(choices, choices.commands[0], utf8_literal("size:custom count:3"), &w,
                                     &error) &&
                  utf8_equal(error, utf8_literal("Pick one of the choices.")),
              "text that names no choice is refused like the client");
        command_index_release(&choices);
    }
    {
        constexpr auto uploader = utf8_literal(
            R"({"applications":[{"id":"10","name":"First"}],"application_commands":[{"id":"500","application_id":"10","version":"3","guild_id":"55","name":"send","type":1,"options":[{"name":"main","type":11,"required":true},{"name":"note","type":3},{"name":"extra","type":11}]}]})");
        CommandIndex uploads{};
        const Utf8View files[]{utf8_literal("a.png"), utf8_literal("b.png")};
        CommandAttachmentPlan plan{};
        w.used = 0;
        const bool decoded = command_index_decode(uploader, &uploads) && uploads.command_count == 1;
        check(decoded && command_arguments(uploads, uploads.commands[0], utf8_literal("extra:b.png note:hi"), &w,
                                           &error, {}, {}, {files, 2}, &plan) &&
                  plan.count == 2 && plan.file[0] == 0 && plan.file[1] == 1 &&
                  utf8_equal({reinterpret_cast<const char*>(data), w.used},
                             utf8_literal(R"([{"name":"main","type":11,"value":0},{"name":"note","type":3,"value":"hi"},{"name":"extra","type":11,"value":1}])")),
              "attachment options take the named upload, and a required one the next unused upload");
        w.used = 0;
        check(decoded && !command_arguments(uploads, uploads.commands[0], {}, &w, &error, {}, {}, {}, &plan) &&
                  utf8_equal(error, utf8_literal("Please attach a file")),
              "a required attachment option without an upload asks for a file");
        u8 sent[4096];
        ProtocolWriter sent_writer{{sent, sizeof(sent)}, 0};
        constexpr auto head = utf8_literal(
            R"({"version":"3","id":"500","guild_id":"55","name":"send","type":1,"options":[],"application_command":{)");
        constexpr auto tail = utf8_literal(R"(},"attachments":[]})");
        const char* sent_text = reinterpret_cast<const char*>(sent);
        check(decoded && command_data(uploads.commands[0], utf8_literal("[]"), &sent_writer, utf8_literal("[]")) &&
                  sent_writer.used > head.bytes + tail.bytes && utf8_equal({sent_text, head.bytes}, head) &&
                  utf8_equal({sent_text + sent_writer.used - tail.bytes, tail.bytes}, tail),
              "command data follows the client's key order and ends with its attachments");
        command_index_release(&uploads);
    }
    {
        constexpr u64 day = 24ull * 60 * 60 * 1000, start = 1'700'000'000'000ull;
        constexpr auto key = utf8_literal("42\0sub:9");
        CommandFrecencyEntry table[2]{};
        u32 count = 0;
        command_frecency_track({table, 2}, &count, key, start);
        command_frecency_track({table, 2}, &count, key, start + 1);
        count = command_frecency_compute({table, 2}, count, start + 20 * day);
        check(count == 1 && table[0].total_uses == 2 && table[0].recent_count == 2 && table[0].score == 100 &&
                  table[0].frecency == 1,
              "command frecency weighs uses by age like the client (20 days: 50% each)");
        u8 proto[1024];
        const u32 bytes = command_frecency_write({table, count}, {proto, sizeof(proto)});
        CommandFrecencyEntry decoded[2]{};
        u32 decoded_count = 0;
        check(bytes && bytes <= sizeof(proto) &&
                  command_frecency_decode(user_settings_proto_group({proto, bytes}, 7), {decoded, 2},
                                          &decoded_count) &&
                  decoded_count == 1 && decoded[0].key_bytes == key.bytes &&
                  bytes_equal(decoded[0].key, key.data, key.bytes) && decoded[0].total_uses == 2 &&
                  decoded[0].recent_count == 2 && decoded[0].recent_uses[1] == start + 1,
              "command frecency round-trips application_command_frecency with subcommand keys");
    }
    {
        static CommandFrecencyUse uses[kCommandFrecencyPendingUses], read[kCommandFrecencyPendingUses];
        uses[0] = {1700000000123ull, 2, {'-', '1'}};
        uses[1] = {1700000000456ull, 3, {'1', '0', '1'}};
        u8 record[kCommandFrecencyPendingFileBytes];
        const u32 bytes = command_frecency_pending_encode({uses, 2}, {record, sizeof(record)});
        u32 count = 0;
        const bool decoded = bytes && command_frecency_pending_decode({record, bytes}, {read, 16}, &count);
        check(decoded && count == 2 && read[0].at == uses[0].at && read[1].key_bytes == 3 &&
                  bytes_equal(read[1].key, "101", 3),
              "pending command uses round-trip through their record");
        record[7] ^= 1;
        u32 untouched = 9;
        check(!command_frecency_pending_decode({record, bytes}, {read, 16}, &untouched) && untouched == 9,
              "a damaged pending-use record is ignored");
    }
}
} // namespace maicord
