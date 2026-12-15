// The REST requests a message's actions send and how their responses are read: the attachment URL refresh (only
// Discord's CDN, with the user session's client metadata), a command card's interaction-data GET, the interaction
// and modal submit bodies with their Gateway replies, and the reaction users list (route, response decode, and the
// 429 that waits for its retry time).
#include "maicord/app/chat/messages/reaction_viewer_controller.hpp"
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/model/chat/message_rich_store.hpp"
#include "maicord/protocol/media/attachment_refresh.hpp"
#include "maicord/protocol/messages/interaction.hpp"
#include "maicord/protocol/messages/interaction_data.hpp"
#include "maicord/protocol/messages/reaction_users.hpp"
#include "maicord/ui/chat/messages/reaction_viewer.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

bool view_contains(Utf8View text, Utf8View needle) noexcept {
    for (u32 at = 0; at + needle.bytes <= text.bytes; ++at)
        if (bytes_equal(text.data + at, needle.data, needle.bytes)) return true;
    return false;
}

void attachment_refresh(Check check) noexcept {
    const Utf8View expired = utf8_literal(
        "https://cdn.discordapp.com/attachments/7/70/report.pdf?ex=6ae4d1df&is=6ae3805f&hm="
        "eff4daf7c0566db422e09ae10383f042447f5a0827922a441ddd8bf7a2d8a674&");
    constexpr u64 ex = 0x6ae4d1df;
    u8 body[1024]{};
    const u32 body_bytes = attachment_refresh_body(expired, {body, sizeof(body)});
    const Utf8View json{reinterpret_cast<const char*>(body), body_bytes};
    check(attachment_refresh_needed(expired, ex - 3599) && !attachment_refresh_needed(expired, ex - 3601) &&
              !attachment_refresh_needed(utf8_literal("https://example.com/attachments/7/70/report.pdf?ex=1"), ex) &&
              view_contains(json, utf8_literal("{\"attachment_urls\":[\"https://cdn.discordapp.com/attachments/7/70/"
                                               "report.pdf?ex=6ae4d1df&is=6ae3805f&hm=")),
          "attachment refresh: within an hour of ex the chip URL is refreshed; other hosts never are");
    constexpr char token[] = "fixture";
    constexpr char properties[] = "e30=";
    const RestUserRequestHeaders headers{{reinterpret_cast<const u8*>(properties), sizeof(properties) - 1},
                                         utf8_literal("en-US"), utf8_literal("Europe/Ljubljana"),
                                         utf8_literal("en-US")};
    const RestRequestHead head{{reinterpret_cast<const u8*>(kAttachmentRefreshTarget.data), kAttachmentRefreshTarget.bytes},
                               {reinterpret_cast<const u8*>(token), sizeof(token) - 1},
                               body_bytes,
                               kAttachmentRefreshRoute.method,
                               RestAuthorization::normal_user,
                               true,
                               &headers};
    static u8 output[4096];
    const auto written = write_rest_request_head(head, {output, sizeof(output)});
    const Utf8View request{reinterpret_cast<const char*>(output), written.bytes};
    check(written.ok() && rest_route_valid(kAttachmentRefreshRoute) &&
              kAttachmentRefreshRoute.major == RestMajorParameter::none && !kAttachmentRefreshRoute.major_key &&
              utf8_starts_with(request, utf8_literal("POST /api/v9/attachments/refresh-urls HTTP/1.1\r\n")) &&
              view_contains(request, utf8_literal("\r\nAuthorization: fixture\r\n")) &&
              view_contains(request, utf8_literal("\r\nContent-Type: application/json\r\n")) &&
              view_contains(request, utf8_literal("\r\nOrigin: https://discord.com\r\n")) &&
              view_contains(request, utf8_literal("\r\nReferer: https://discord.com/channels/@me\r\n")) &&
              view_contains(request, utf8_literal("\r\nX-Super-Properties: e30=\r\n")),
          "attachment refresh: POST /attachments/refresh-urls carries the user session's client metadata");
}

// The command card's request: its target and its rate-limit route are the request metadata.
void interaction_data(Check check) noexcept {
    u8 target[kInteractionDataTargetBytes];
    const u32 bytes = interaction_data_write_target(1234567890123ull, 98765432109876ull, {target, sizeof(target)});
    const Utf8View expected = utf8_literal("/api/v9/channels/1234567890123/messages/98765432109876/interaction-data");
    const RestRouteKey route = interaction_data_route(1234567890123ull);
    u8 small[16];
    check(bytes == expected.bytes && bytes_equal(target, expected.data, bytes) && rest_route_valid(route) &&
              route.method == RestMethod::get && route.major == RestMajorParameter::channel &&
              route.major_key == 1234567890123ull && route.route_id == kInteractionDataRouteId &&
              interaction_data_write_target(0, 9, {target, sizeof(target)}) == 0 &&
              interaction_data_write_target(9, 0, {target, sizeof(target)}) == 0 &&
              interaction_data_write_target(9, 9, {small, sizeof(small)}) == 0,
          "interaction data request: a bodyless GET of the message's interaction-data, one route per channel; zero ids and short buffers are refused");
}

// Component and modal interactions: the data and body bytes the official client sends, its event reply and the modal
// it opens.
void interactions(Check check) noexcept {
    char data_bytes[512];
    ProtocolWriter data{{reinterpret_cast<u8*>(data_bytes), sizeof(data_bytes)}, 0};
    check(message_interaction_write_component_data(2, utf8_literal("ok"), {}, &data) &&
              utf8_equal({data_bytes, data.used}, utf8_literal(R"({"component_type":2,"custom_id":"ok"})")),
          "interaction_button_data");
    const Utf8View values[]{utf8_literal("r"), utf8_literal("b")};
    data.used = 0;
    check(message_interaction_write_component_data(3, utf8_literal("pick"), {values, 2}, &data) &&
              utf8_equal({data_bytes, data.used},
                    utf8_literal(R"({"component_type":3,"custom_id":"pick","type":3,"values":["r","b"]})")),
          "interaction_select_data");
    data.used = 0;
    check(!message_interaction_write_component_data(2, utf8_literal("ok"), {values, 1}, &data),
          "interaction_button_rejects_values");

    static MessageInteractionRequest request{};
    request = {};
    request.application_id = 9;
    request.guild_id = 3;
    request.channel_id = 7;
    request.message_id = 100;
    request.nonce = 555;
    request.message_flags = 32768;
    request.type = MessageInteractionType::message_component;
    const auto button = utf8_literal(R"({"component_type":2,"custom_id":"ok"})");
    copy_bytes(request.data, button.data, button.bytes);
    request.data_bytes = button.bytes;
    char body[1024];
    ProtocolWriter writer{{reinterpret_cast<u8*>(body), sizeof(body)}, 0};
    check(message_interaction_write_body(request, utf8_literal("sess"), &writer) &&
              utf8_equal({body, writer.used},
                    utf8_literal(R"({"type":3,"nonce":"555","guild_id":"3","channel_id":"7","message_flags":32768,)"
                                 R"("message_id":"100","application_id":"9","session_id":"sess",)"
                                 R"("data":{"component_type":2,"custom_id":"ok"}})")),
          "interaction_component_body_matches_official_client");
    request.message_id = 0;
    check(!message_interaction_request_valid(request), "interaction_component_requires_message");
    request.type = MessageInteractionType::modal_submit;
    request.guild_id = 0;
    writer.used = 0;
    check(message_interaction_write_body(request, utf8_literal("sess"), &writer) &&
              utf8_equal({body, writer.used},
                    utf8_literal(R"({"type":5,"nonce":"555","channel_id":"7","application_id":"9",)"
                                 R"("session_id":"sess","data":{"component_type":2,"custom_id":"ok"}})")),
          "interaction_modal_body_omits_message");

    u32 structurals[512];
    MessageInteractionEvent event{};
    check(message_interaction_event_decode(utf8_literal(R"({"id":"77","nonce":"555"})"), {structurals, 512}, &event) &&
              event.id == 77 && event.nonce == 555,
          "interaction_event_decode");
    check(message_interaction_event_decode(utf8_literal(R"({"id":"78","nonce":"opaque","reason_code":5})"),
                                           {structurals, 512}, &event) &&
              event.nonce == 0,
          "interaction_event_opaque_nonce");

    const auto modal_json = utf8_literal(R"({"id":"900","nonce":"555","channel_id":"7","custom_id":"form",
        "title":"Feedback","application":{"id":"9","name":"Helper"},"components":[
          {"type":10,"content":"Tell us more."},
          {"type":1,"components":[{"type":4,"custom_id":"name","style":1,"label":"Name","min_length":2,"max_length":20,"placeholder":"You"}]},
          {"type":18,"label":"Details","description":"Optional","component":{"type":4,"custom_id":"body","style":2,"required":false,"value":"Hi"}}]})");
    char pool[kMessageModalPoolBytes];
    static MessageModal modal{};
    const bool modal_ok = message_modal_decode(modal_json, {structurals, 512}, {pool, sizeof(pool)}, &modal);
    check(modal_ok && modal.interaction_id == 900 && modal.nonce == 555 && modal.application_id == 9 &&
              modal.field_count == 2 && modal.paragraph_count == 1 && !modal.unsupported &&
              utf8_equal(modal.title, utf8_literal("Feedback")) && utf8_equal(modal.application_name, utf8_literal("Helper")),
          "modal_decode_fields_and_paragraphs");
    if (!modal_ok) return;
    const auto& name = modal.fields[0];
    const auto& details = modal.fields[1];
    check(name.style == MessageModalInputStyle::short_text && name.required && name.min_length == 2 &&
              name.max_length == 20 && !name.labelled && details.labelled &&
              details.style == MessageModalInputStyle::paragraph && !details.required &&
              utf8_equal(details.label, utf8_literal("Details")) && utf8_equal(details.value, utf8_literal("Hi")),
          "modal_field_properties");
    Utf8View reason{};
    check(!message_modal_value_valid(name, utf8_literal("A"), &reason) && utf8_equal(reason, utf8_literal("Too short")) &&
              !message_modal_value_valid(name, {}, &reason) && message_modal_value_valid(details, {}, &reason) &&
              message_modal_value_valid(name, utf8_literal("Ana"), &reason),
          "modal_value_validation");
    const Utf8View answers[]{utf8_literal("Ana"), utf8_literal("All \"good\"")};
    char submit[1024];
    ProtocolWriter submit_writer{{reinterpret_cast<u8*>(submit), sizeof(submit)}, 0};
    check(message_modal_write_submit_data(modal, {answers, 2}, &submit_writer) &&
              utf8_equal({submit, submit_writer.used},
                    utf8_literal(R"({"id":"900","custom_id":"form","components":[)"
                                 R"({"type":1,"components":[{"type":4,"custom_id":"name","value":"Ana"}]},)"
                                 R"({"type":18,"component":{"type":4,"custom_id":"body","value":"All \"good\""}}]})")),
          "modal_submit_data_mirrors_structure");
    check(!message_modal_decode(utf8_literal(R"({"id":"1","custom_id":"x","components":[]})"), {structurals, 512},
                                {pool, sizeof(pool)}, &modal),
          "modal_requires_fields");
}

void reaction_users(Check check) noexcept {
    u8 target[kReactionUsersMaximumTargetBytes]{};
    const ReactionUsersWriteResult shark_route = write_reaction_users_target(
        1212343456567878909ull, 1357913579246802468ull, 0, utf8_literal("🦈"),
        MessageReactionType::normal, 0, 100, Slice<u8>{target, sizeof(target)});
    const Utf8View expected_shark =
        utf8_literal("/api/v9/channels/1212343456567878909/messages/1357913579246802468/reactions/"
                     "%F0%9F%A6%88?limit=100&type=0");
    check(shark_route.ok() && shark_route.bytes == expected_shark.bytes &&
              utf8_equal(Utf8View{reinterpret_cast<const char*>(target), shark_route.bytes}, expected_shark),
          "reaction_users_v10_route_preserves_observed_query_shape");
    const ReactionUsersWriteResult custom_route = write_reaction_users_target(
        7, 11, 123, utf8_literal("wave"), MessageReactionType::burst, 456, 100, Slice<u8>{target, sizeof(target)});
    check(custom_route.ok() &&
              utf8_equal(Utf8View{reinterpret_cast<const char*>(target), custom_route.bytes},
                         utf8_literal("/api/v9/channels/7/messages/11/reactions/wave:123?limit=100&after=456&type=1")),
          "reaction_users_custom_emoji_after_pagination_route");

    constexpr Utf8View response_body =
        utf8_literal("[{\"id\":\"1\",\"username\":\"wren042\",\"global_name\":\"Wren042\","
                     "\"avatar\":\"a_hash\",\"bot\":false,\"display_name_styles\":{\"font_id\":1},"
                     "\"clan\":null},{\"id\":\"2\",\"username\":\"claudia\","
                     "\"global_name\":null,\"avatar\":null,\"bot\":true,"
                     "\"primary_guild\":{\"tag\":\"APP\"}}]");
    static u32 page_scratch[256];
    ReactionUser decoded_users[4]{};
    char decoded_text[256]{};
    const ReactionUsersDecodeResult decoded = decode_reaction_users(
        response_body, Slice<u32>{page_scratch, 256}, 16, Slice<ReactionUser>{decoded_users, 4},
        Slice<char>{decoded_text, 256});
    check(decoded.ok() && decoded.user_count == 2 && decoded.text_bytes != 0 && decoded_users[0].id == 1 &&
              !decoded_users[0].bot && utf8_equal(decoded_users[0].username, utf8_literal("wren042")) &&
              utf8_equal(decoded_users[0].display_name, utf8_literal("Wren042")) &&
              utf8_equal(decoded_users[0].avatar_hash, utf8_literal("a_hash")) && decoded_users[1].id == 2 &&
              decoded_users[1].bot && utf8_equal(decoded_users[1].display_name, utf8_literal("claudia")) &&
              decoded_users[1].avatar_hash.bytes == 0,
          "reaction_users_stream_decode_rich_unknown_fields");
    char short_text[2]{};
    check(decode_reaction_users(response_body, Slice<u32>{page_scratch, 256}, 16,
                                Slice<ReactionUser>{decoded_users, 4}, Slice<char>{short_text, 2})
                  .error == ReactionUsersDecodeError::text_capacity,
          "reaction_users_decode_text_capacity_is_precise");
    check(decode_reaction_users(response_body, Slice<u32>{page_scratch, 256}, 16,
                                Slice<ReactionUser>{decoded_users, 1}, Slice<char>{decoded_text, 256})
                  .error == ReactionUsersDecodeError::user_capacity,
          "reaction_users_decode_user_capacity_is_bounded");

    // A message with one reaction, for the viewer whose controller sends the request.
    u8 rich_text[16]{};
    const Utf8View shark = utf8_literal("🦈");
    for (u32 index = 0; index < shark.bytes; ++index) rich_text[index] = static_cast<u8>(shark.data[index]);
    MessageRichStore rich_store{};
    rich_store.text = rich_text;
    rich_store.text_capacity = sizeof(rich_text);
    rich_store.text_used = shark.bytes;
    MessageRichReaction reactions[1]{};
    MessageRichRecord rich{};
    rich.reactions = reactions;
    rich.occupied = true;
    rich.message_id = 11;
    rich.reaction_count = 1;
    reactions[0].name = MessageRichString{0, static_cast<u16>(shark.bytes), 0};
    reactions[0].count = 6;
    reactions[0].normal_count = 6;
    static ReactionViewerUser viewer_users[128];
    static char viewer_text[4 * 1024];
    static ReactionViewer viewer;
    static ReactionUser controller_page_users[kReactionUsersMaximumPage];
    static ReactionViewerController controller;
    const bool ready = reaction_viewer_initialize(&viewer, Slice<ReactionViewerUser>{viewer_users, 128},
                                                  Slice<char>{viewer_text, sizeof(viewer_text)});
    reaction_viewer_controller_initialize(&controller, &viewer,
                                          Slice<ReactionUser>{controller_page_users, kReactionUsersMaximumPage});
    ReactionViewerQuery query{};
    const bool query_ready =
        ready &&
        reaction_viewer_controller_open(&controller, 5, 7, 11, rich_store, rich, UiRect{0.0f, 0.0f, 1600.0f, 900.0f})
            .ok() &&
        reaction_viewer_controller_prepare_request(&controller, 30, &query) &&
        reaction_viewer_controller_mark_submitted(&controller, query.epoch).ok();
    RestClientResponse limited{};
    limited.status_code = 429;
    limited.rate_limited = true;
    limited.retry_at_ms = GetTickCount64() + 10'000;
    const ReactionViewerControllerResult retry =
        query_ready ? reaction_viewer_controller_accept_response(&controller, limited, ConstSlice<u8>{},
                                                                 Slice<u32>{page_scratch, 256})
                    : ReactionViewerControllerResult{};
    check(query_ready && retry.ok() && controller.phase == ReactionViewerRequestPhase::retry_wait &&
              reaction_viewer_controller_next_wake_at(controller) == limited.retry_at_ms,
          "reaction_viewer_controller_rate_limit_retry_contract");
}
} // namespace

void test_message_requests(Check check) noexcept {
    attachment_refresh(check);
    interaction_data(check);
    interactions(check);
    reaction_users(check);
}
} // namespace maicord
