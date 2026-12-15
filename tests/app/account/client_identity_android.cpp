// The Android client identity (src/app/account/android/client_identity.cpp) and the request metadata the Android build
// sends with it, byte for byte: the properties object of X-Super-Properties and of Identify, the REST request head,
// the WebSocket opening request, the Gateway query and its JSON over zstd-stream, the device properties and the
// device_vendor_id the install keeps. The random bytes are this test's (secure_random_fill below).
#include "maicord/app/account/client_identity_android.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/json_scan.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/crypto/random.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "maicord/protocol/gateway/endpoint.hpp"
#include "maicord/protocol/gateway/session.hpp"
#include "maicord/protocol/http/rest.hpp"
#include "maicord/protocol/http/client_user_agent.hpp"
#include "maicord/protocol/http/websocket_handshake.hpp"
#include "../../support/test_check.hpp"

namespace maicord {

// The vendor ID's random bytes: a counter, so that a second UUID differs from the first.
SecureRandomResult secure_random_fill(Slice<u8> output) noexcept {
    static u8 next = 1;
    for (u32 index = 0; index < output.count; ++index) output.data[index] = next++;
    return {0, SecureRandomError::none};
}

namespace {

template <u32 N> constexpr ConstSlice<u8> bytes_of(const char (&text)[N]) noexcept {
    return {reinterpret_cast<const u8*>(text), N - 1};
}

template <u32 N> bool equals(ConstSlice<u8> written, const char (&expected)[N]) noexcept {
    return written.count == N - 1 && bytes_equal(written.data, expected, N - 1);
}

constexpr char kVendorId[] = "17503929-a4b8-4490-87bf-0222adfdadc8";
constexpr char kLaunchId[] = "9a65c85b-401d-4cf0-9c17-9676a68a482c";
constexpr char kSignature[] = "477bea01-90cb-422d-9a38-aaa66ed3e25e";
constexpr char kHeartbeat[] = "2fc3cabd-3ca0-4716-b399-496780c302d1";

// The object of 358200's serializer: device fields after the browser, the launch ID after the event source.
#define MAICORD_ANDROID_PROPERTIES                                                                                     \
    "{\"os\":\"Android\",\"browser\":\"Discord Android\",\"device\":\"emu64xa16k\","                                 \
    "\"device_model_name\":\"sdk_gphone16k_x86_64\",\"system_locale\":\"sl-SI\",\"has_client_mods\":false,"          \
    "\"client_version\":\"358.0 - rn\",\"release_channel\":\"googleRelease\","                                        \
    "\"device_vendor_id\":\"17503929-a4b8-4490-87bf-0222adfdadc8\",\"design_id\":2,\"browser_user_agent\":\"\","     \
    "\"browser_version\":\"\",\"os_version\":\"17\",\"os_version_is_release\":true,\"os_sdk_version\":\"37\","        \
    "\"client_build_number\":35820000000000,\"client_event_source\":null,"                                            \
    "\"client_launch_id\":\"9a65c85b-401d-4cf0-9c17-9676a68a482c\","                                                  \
    "\"launch_signature\":\"477bea01-90cb-422d-9a38-aaa66ed3e25e\""

bool build(UserClientConfigurationStorage* storage, GatewayUserProperties* properties) noexcept {
    AndroidClientDevice device{"emu64xa16k", "sdk_gphone16k_x86_64", "17", "37", "sl-SI"};
    const auto built = android_client_identity_build(device, utf8_literal(kVendorId), storage, properties);
    properties->client_launch_id = utf8_literal(kLaunchId);
    properties->launch_signature = utf8_literal(kSignature);
    return built.ok();
}

void test_properties() noexcept {
    static UserClientConfigurationStorage storage{};
    GatewayUserProperties properties{};
    check(build(&storage, &properties), "the identity builds from the device");
    check(utf8_equal({storage.locale, 5}, utf8_literal("sl-SI")) &&
              utf8_equal({storage.discord_locale, storage.discord_locale_bytes}, utf8_literal("en-US")) &&
              utf8_equal({storage.accept_language, storage.accept_language_bytes}, utf8_literal("sl-SI")),
          "the system locale is the device's tag; Discord has no Slovenian, so its locale is en-US");

    GatewayUserProperties request = properties;
    request.client_heartbeat_session_id = utf8_literal(kHeartbeat);
    request.client_app_state = utf8_literal(MAICORD_CLIENT_APP_STATE_FOCUSED);
    static constexpr char expected[] = MAICORD_ANDROID_PROPERTIES
        ",\"client_heartbeat_session_id\":\"2fc3cabd-3ca0-4716-b399-496780c302d1\",\"client_app_state\":\"active\"}";
    u8 json[2048];
    const auto object = gateway_write_user_properties(request, {json, sizeof(json)});
    check(object.ok() && equals({json, object.bytes}, expected), "the properties object of the Android client");
    u8 header[4096];
    char encoded[4096];
    u8 scratch[4096];
    const auto written = write_rest_user_super_properties(request, {scratch, sizeof(scratch)}, {header, sizeof(header)});
    const Base64Result base64 = base64_encode({json, object.bytes}, {encoded, sizeof(encoded)});
    check(written.ok() && written.bytes == base64.bytes && bytes_equal(header, encoded, base64.bytes),
          "X-Super-Properties is the object in base64");

    // Identify: the same object, a heartbeat session it does not have yet as null, the presence after it.
    static constexpr char identify_expected[] =
        "{\"op\":2,\"d\":{\"token\":\"token\",\"capabilities\":1734653,\"properties\":" MAICORD_ANDROID_PROPERTIES
        ",\"client_heartbeat_session_id\":null,\"client_app_state\":\"active\",\"is_fast_connect\":false,"
        "\"gateway_connect_reasons\":\"COLD_START\"},\"presence\":{\"status\":\"online\",\"since\":0,\"activities\":[],"
        "\"afk\":false},\"compress\":false,\"client_state\":{\"guild_versions\":{}}}}";
    GatewayUserIdentify identify{utf8_literal("token"), properties, 0, GatewayUserStatus::online, false, false,
                                 utf8_literal(MAICORD_CLIENT_APP_STATE_FOCUSED)};
    u8 command[4096];
    const auto identified = gateway_write_user_identify(identify, {command, sizeof(command)});
    check(identified.ok() && equals({command, identified.bytes}, identify_expected), "the Android client's Identify");

    AndroidClientDevice unnamed{"emu64xa16k", "sdk_gphone16k_x86_64", "", "37", ""};
    static UserClientConfigurationStorage failed{};
    check(android_client_identity_build(unnamed, utf8_literal(kVendorId), &failed, &properties).error ==
              UserClientConfigurationError::version,
          "a device without its release is refused");
}

void test_request_heads() noexcept {
    // A REST request: the Android client's user agent and no browser headers (client hints, origin, fetch metadata).
    const RestUserRequestHeaders user{bytes_of("e30="), utf8_literal("sl"), utf8_literal("Europe/Ljubljana"),
                                      utf8_literal("sl-SI")};
    RestRequestHead request{};
    request.target = bytes_of("/api/v9/users/@me");
    request.token = bytes_of("token");
    request.method = RestMethod::post;
    request.authorization = RestAuthorization::normal_user;
    request.user_headers = &user;
    request.accept_encoding = true;
    static constexpr char rest_expected[] =
        "POST /api/v9/users/@me HTTP/1.1\r\nHost: discord.com\r\nConnection: keep-alive\r\nContent-Length: 0\r\n"
        "Authorization: token\r\nX-Super-Properties: e30=\r\nAccept-Language: sl-SI\r\nX-Discord-Locale: sl\r\n"
        "X-Discord-Timezone: Europe/Ljubljana\r\nX-Debug-Options: bugReporterEnabled\r\n"
        "User-Agent: Discord-Android/358200;RNA\r\nAccept: */*\r\nAccept-Encoding: gzip, deflate\r\n\r\n";
    u8 head[1024];
    const auto rest = write_rest_request_head(request, {head, sizeof(head)});
    check(rest.ok() && equals({head, rest.bytes}, rest_expected), "the REST request head of the Android client");

    // The WebSocket opening request of OkHttp, with the client's user agent.
    static constexpr char socket_expected[] =
        "GET /?encoding=json&v=9&compress=zstd-stream HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
        "User-Agent: Discord-Android/358200;RNA\r\nHost: gateway.discord.gg\r\nAccept-Encoding: gzip\r\n\r\n";
    GatewayEndpoint endpoint{};
    check(gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway.discord.gg"),
                                             GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                             &endpoint) == GatewayEndpointError::none &&
              utf8_equal({endpoint.target, endpoint.target_bytes}, utf8_literal("/?encoding=json&v=9&compress=zstd-stream")),
          "the Gateway query asks for JSON over zstd-stream");
    const WebSocketPageFields page{bytes_of("sl-SI"), {}};
    const auto opened = websocket_write_opening_request(
        {reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
        {reinterpret_cast<const u8*>(endpoint.authority), endpoint.authority_bytes},
        bytes_of("dGhlIHNhbXBsZSBub25jZQ=="), {head, sizeof(head)}, &page);
    check(opened.error == WebSocketHandshakeError::none && equals({head, opened.bytes}, socket_expected),
          "the WebSocket opening request of the Android client");

    // The QR code's socket: the official Android client never opens it, and remote-auth-gateway answers 403 to an
    // opening without the page's Origin, so this one request adds it.
    static constexpr char remote_auth_expected[] =
        "GET /?v=2 HTTP/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\nUser-Agent: Discord-Android/358200;RNA\r\nOrigin: https://discord.com\r\n"
        "Host: remote-auth-gateway.discord.gg\r\nAccept-Encoding: gzip\r\n\r\n";
    const WebSocketPageFields remote_auth{{}, {}, true};
    const auto remote = websocket_write_opening_request(bytes_of("/?v=2"), bytes_of("remote-auth-gateway.discord.gg"),
                                                        bytes_of("dGhlIHNhbXBsZSBub25jZQ=="), {head, sizeof(head)},
                                                        &remote_auth);
    check(remote.error == WebSocketHandshakeError::none && equals({head, remote.bytes}, remote_auth_expected),
          "the remote-auth opening request carries the page's Origin");
}

// One server frame: final, unmasked, a payload below 126 bytes.
u32 server_frame(ConstSlice<u8> payload, u8* output) noexcept {
    output[0] = 0x82; // final binary
    output[1] = static_cast<u8>(payload.count);
    copy_bytes(output + 2, payload.data, payload.count);
    return 2 + payload.count;
}

// A zstd raw block carrying `text` (the stream's first message also carries the frame header).
u32 raw_block(ConstSlice<u8> text, bool first, u8* output) noexcept {
    u32 at = 0;
    if (first) {
        const u8 frame[] = {0x28, 0xb5, 0x2f, 0xfd, 0x00, 0x30};
        copy_bytes(output, frame, sizeof(frame));
        at = sizeof(frame);
    }
    const u32 header = text.count << 3; // raw, not the last block
    output[at++] = static_cast<u8>(header);
    output[at++] = static_cast<u8>(header >> 8);
    output[at++] = 0;
    copy_bytes(output + at, text.data, text.count);
    return at + text.count;
}

void test_json_stream() noexcept {
    static u8 input[16384];
    static u8 message[8192];
    static u8 compressed[8192];
    static u32 structurals[1024];
    static u8 storage[512 * 1024];
    static ZstdStreamDecoder decoder;
    static GatewaySession session;
    check(gateway_session_initialize(&session, {input, sizeof(input)}, {message, sizeof(message)}, {structurals, 1024},
                                     bytes_of("dGhlIHNhbXBsZSBub25jZQ=="), 8192, 8192, false, false, 0) &&
              zstd_stream_initialize(&decoder, {storage, sizeof(storage)}, sizeof(storage), nullptr, nullptr) &&
              gateway_session_enable_zstd_etf(&session, &decoder, {compressed, sizeof(compressed)}) &&
              gateway_session_push(&session, bytes_of("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                                                      "Connection: Upgrade\r\n"
                                                      "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n")) &&
              gateway_session_next(&session, 0, 1000).kind == GatewaySessionEventKind::opened,
          "a Gateway session over zstd-stream opens");
    u8 block[128];
    u8 frame[160];
    u32 bytes = raw_block(bytes_of(R"({"op":10,"d":{"heartbeat_interval":41250},"s":null,"t":null})"), true, block);
    check(gateway_session_push(&session, {frame, server_frame({block, bytes}, frame)}), "push the hello");
    GatewaySessionEvent event = gateway_session_next(&session, 0, 1000);
    check(event.kind == GatewaySessionEventKind::hello && event.hello.heartbeat_interval_ms == 41250,
          "the JSON hello decodes");
    bytes = raw_block(bytes_of(R"({"t":"EXAMPLE_UPDATE","s":1,"op":0,"d":{"id":"7","ok":true}})"), false, block);
    check(gateway_session_push(&session, {frame, server_frame({block, bytes}, frame)}), "push a dispatch");
    event = gateway_session_next(&session, 0, 1001);
    check(event.kind == GatewaySessionEventKind::dispatch && event.envelope.sequence == 1 &&
              json_string_equals_ascii(event.envelope.event_name, utf8_literal("EXAMPLE_UPDATE")) &&
              utf8_equal(event.envelope.data.source, utf8_literal(R"({"id":"7","ok":true})")),
          "a JSON dispatch of the same stream decodes");
}

void test_device() noexcept {
    AndroidClientDevice device{};
    android_client_device_read(&device);
    check(device.release[0] && device.sdk[0] && device.device[0] && device.model[0], "the device names itself");
    char first[kGatewayUserLaunchIdBytes + 1];
    char second[kGatewayUserLaunchIdBytes + 1];
    wchar_t path[512];
    const DataPathResult located = data_path(path, 512, L"device-vendor-id", true);
    check(located.ok(), "the vendor ID's path");
    file_remove(path);
    check(android_client_vendor_id(first) && first[14] == '4' && android_client_vendor_id(second) &&
              bytes_equal(first, second, kGatewayUserLaunchIdBytes),
          "the install keeps the vendor ID it made");
    file_remove(path);
    check(android_client_vendor_id(second) && !bytes_equal(first, second, kGatewayUserLaunchIdBytes),
          "a new install makes another");
    file_remove(path);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_client_identity_android_entry) {
    using namespace maicord;
    test_properties();
    test_request_heads();
    test_json_stream();
    test_device();
    test_exit(g_failures, "client_identity_android");
}
