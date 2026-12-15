#include "maicord/protocol/gateway/commands.hpp"
#include "maicord/protocol/gateway/voice.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/decimal.hpp"

#include "../encoding/json_command_writer.hpp"

namespace maicord {
namespace {

using protocol_detail::encoded_string;
using protocol_detail::EncodedString;
using Writer = protocol_detail::JsonCommandWriter;

// A command measured before it is written: output stays untouched and the result carries no bytes unless the
// whole command fits.
template <typename Emit> GatewayCommandWriteResult write_command(Slice<u8> output, Emit emit) noexcept {
    GatewayCommandWriteResult result = protocol_detail::write_json_command(output, emit);
    if (!result.ok()) result.bytes = 0;
    return result;
}

// Why encoded_string refused a required string: an absent or empty one is invalid input, else its UTF-8.
GatewayCommandWriteResult invalid_string_result(const Utf8View& value) noexcept {
    return {0, !value.data || value.bytes == 0 ? GatewayCommandError::invalid_input : GatewayCommandError::invalid_utf8};
}

GatewayCommandWriteResult encode_bounded(Utf8View value, u32 maximum, EncodedString* output) noexcept {
    if (value.bytes > maximum) return GatewayCommandWriteResult{0, GatewayCommandError::value_too_large};
    if (!encoded_string(value, true, output)) return invalid_string_result(value);
    return GatewayCommandWriteResult{0, GatewayCommandError::none};
}

bool launch_id_valid(Utf8View value) noexcept {
    if (!value.data || value.bytes != kGatewayUserLaunchIdBytes) return false;
    for (u32 index = 0; index < value.bytes; ++index) {
        const bool separator = index == 8 || index == 13 || index == 18 || index == 23;
        if (separator ? value.data[index] != '-' : !ascii_is_hex_digit(value.data[index])) return false;
    }
    return true;
}

} // namespace

GatewayCommandWriteResult gateway_write_voice_state(const GatewayVoiceStateUpdate& state, u32 flags,
                                                    Slice<u8> output) noexcept {
    return write_command(output, [&](Writer& writer) noexcept {
        const auto id = [&](u64 value) noexcept {
            if (value) writer.id(value);
            else writer.put("null");
        };
        writer.put("{\"op\":4,\"d\":{\"guild_id\":");
        id(state.guild_id);
        writer.put(",\"channel_id\":");
        id(state.channel_id);
        writer.put(",\"self_mute\":", state.self_mute, ",\"self_deaf\":", state.self_deaf, ",\"self_video\":",
                   state.self_video, ",\"flags\":", flags, "}}");
    });
}

namespace {

// One key and its value: an encoded string, or `raw` bytes (numbers and
// literals) copied as they are. Keys carry the separator before them.
struct PropertySegment {
    Utf8View key;
    Utf8View value;
    u32 maximum;
    bool raw;
};

#if !defined(__ANDROID__)
// A member of the properties, in the live client's order: os_version, os_version_is_release, then on Windows
// os_sdk_version, os_arch ... browser_version, os_build_revision. The Linux desktop client sends no os_sdk_version
// and adds the host's window manager, distro, runtime environment and display server after browser_version. The
// members up to browser_version are required; the later ones are omitted when empty. A row without a member is the
// literal true.
enum PropertyFlags : u8 { property_windows = 1, property_linux = 2, property_both = 3, property_optional = 4 };
struct PropertyRow {
    Utf8View key;
    Utf8View GatewayUserProperties::*value;
    u32 maximum;
    u8 flags;
};
constexpr PropertyRow kPropertyRows[] = {
    {utf8_literal("{\"os\":"), &GatewayUserProperties::operating_system, kGatewayUserMaximumOperatingSystemBytes,
     property_both},
    {utf8_literal(",\"browser\":"), &GatewayUserProperties::browser, kGatewayUserMaximumBrowserBytes, property_both},
    {utf8_literal(",\"release_channel\":"), &GatewayUserProperties::release_channel,
     kGatewayUserMaximumReleaseChannelBytes, property_both},
    {utf8_literal(",\"client_version\":"), &GatewayUserProperties::client_version, kGatewayUserMaximumVersionBytes,
     property_both},
    {utf8_literal(",\"os_version\":"), &GatewayUserProperties::os_version, kGatewayUserMaximumVersionBytes,
     property_both},
    {utf8_literal(",\"os_version_is_release\":"), nullptr, 0, property_both},
    {utf8_literal(",\"os_sdk_version\":"), &GatewayUserProperties::os_sdk_version, kGatewayUserMaximumVersionBytes,
     property_windows},
    {utf8_literal(",\"os_arch\":"), &GatewayUserProperties::os_arch, kGatewayUserMaximumArchitectureBytes,
     property_both},
    {utf8_literal(",\"app_arch\":"), &GatewayUserProperties::app_arch, kGatewayUserMaximumArchitectureBytes,
     property_both},
    {utf8_literal(",\"system_locale\":"), &GatewayUserProperties::system_locale, kGatewayUserMaximumLocaleBytes,
     property_both},
    {utf8_literal(",\"has_client_mods\":false,\"client_launch_id\":"), &GatewayUserProperties::client_launch_id,
     kGatewayUserLaunchIdBytes, property_both},
    {utf8_literal(",\"browser_user_agent\":"), &GatewayUserProperties::browser_user_agent,
     kGatewayUserMaximumUserAgentBytes, property_both},
    {utf8_literal(",\"browser_version\":"), &GatewayUserProperties::browser_version, kGatewayUserMaximumVersionBytes,
     property_both},
    {utf8_literal(",\"window_manager\":"), &GatewayUserProperties::window_manager, kGatewayUserMaximumHostBytes,
     property_linux | property_optional},
    {utf8_literal(",\"distro\":"), &GatewayUserProperties::distro, kGatewayUserMaximumHostBytes,
     property_linux | property_optional},
    {utf8_literal(",\"runtime_environment\":"), &GatewayUserProperties::runtime_environment,
     kGatewayUserMaximumRuntimeBytes, property_linux | property_optional},
    {utf8_literal(",\"display_server\":"), &GatewayUserProperties::display_server, kGatewayUserMaximumRuntimeBytes,
     property_linux | property_optional},
    {utf8_literal(",\"os_build_revision\":"), &GatewayUserProperties::os_build_revision,
     kGatewayUserMaximumVersionBytes, property_windows | property_optional},
};
#endif

// Properties of a user identify, or with identify null of the request-time
// header. A fast-connect identify carries the page's reduced object. The build number is the constant
// kClientBuildNumber; the launch ID, the launch signature and the heartbeat session are uuid4_write output
// (user_client_configuration.cpp; a restored heartbeat session passes client_heartbeat_session_valid first).
GatewayCommandWriteResult write_properties(const GatewayUserProperties& properties,
                                           const GatewayUserIdentify* identify, Slice<u8> output) noexcept {
    const bool fast = identify && identify->fast_connect;
#if defined(__ANDROID__)
    char build[20];
    const Utf8View build_text{build, decimal_write(build, properties.client_build_number)};
#else
    char build[10];
    char native_build[10];
    const Utf8View build_text{build, decimal_write(build, properties.client_build_number)};
    const Utf8View native_text{
        native_build,
        properties.native_build_number ? decimal_write(native_build, properties.native_build_number) : 0u};
#endif
    const Utf8View app_state = fast                                      ? Utf8View{}
                               : identify && identify->client_app_state.bytes ? identify->client_app_state
                                                                             : properties.client_app_state;
    // A normal identify reports a heartbeat session it does not have yet as null, as the page's properties do.
    const bool heartbeat_null = identify && !fast && !properties.client_heartbeat_session_id.bytes;
    const Utf8View heartbeat = fast             ? Utf8View{}
                               : heartbeat_null ? utf8_literal("null")
                                                : properties.client_heartbeat_session_id;
    const PropertySegment markers =
        fast ? PropertySegment{utf8_literal(",\"is_fast_connect\":"), utf8_literal("true"), 0, true}
        : identify
            ? PropertySegment{utf8_literal(",\"is_fast_connect\":false,\"gateway_connect_reasons\":"),
                              identify->connect_reasons.bytes ? identify->connect_reasons : utf8_literal("COLD_START"),
                              kGatewayUserMaximumConnectReasonsBytes, false}
            : PropertySegment{};
    const PropertySegment app_state_segment{utf8_literal(",\"client_app_state\":"), app_state,
                                            kGatewayUserMaximumAppStateBytes, false};
    const PropertySegment heartbeat_segment{utf8_literal(",\"client_heartbeat_session_id\":"), heartbeat,
                                            kGatewayUserLaunchIdBytes, heartbeat_null};
    constexpr u32 segment_capacity = 25;
    PropertySegment segments[segment_capacity];
    u32 segment_count = 0, required_count = 0;
    const auto add = [&](const PropertySegment& segment) { segments[segment_count++] = segment; };
#if defined(__ANDROID__)
    // The Android client's object, in its serializer's order: no architectures, an empty browser user agent and
    // version, design_id 2 (the layout with tabs), and the launch ID after the event source.
    add({utf8_literal("{\"os\":"), properties.operating_system, kGatewayUserMaximumOperatingSystemBytes, false});
    add({utf8_literal(",\"browser\":"), properties.browser, kGatewayUserMaximumBrowserBytes, false});
    add({utf8_literal(",\"device\":"), properties.device, kGatewayUserMaximumDeviceBytes, false});
    add({utf8_literal(",\"device_model_name\":"), properties.device_model_name, kGatewayUserMaximumDeviceBytes, false});
    add({utf8_literal(",\"system_locale\":"), properties.system_locale, kGatewayUserMaximumLocaleBytes, false});
    add({utf8_literal(",\"has_client_mods\":false,\"client_version\":"), properties.client_version,
         kGatewayUserMaximumVersionBytes, false});
    add({utf8_literal(",\"release_channel\":"), properties.release_channel, kGatewayUserMaximumReleaseChannelBytes,
         false});
    add({utf8_literal(",\"device_vendor_id\":"), properties.device_vendor_id, kGatewayUserLaunchIdBytes, false});
    add({utf8_literal(",\"design_id\":2,\"browser_user_agent\":\"\",\"browser_version\":\"\",\"os_version\":"),
         properties.os_version, kGatewayUserMaximumVersionBytes, false});
    add({utf8_literal(",\"os_version_is_release\":true,\"os_sdk_version\":"), properties.os_sdk_version,
         kGatewayUserMaximumVersionBytes, false});
    add({utf8_literal(",\"client_build_number\":"), build_text, 0, true});
    add({utf8_literal(",\"client_event_source\":null,\"client_launch_id\":"), properties.client_launch_id,
         kGatewayUserLaunchIdBytes, false});
    required_count = segment_count;
#else
    const u8 host = properties.linux_desktop ? property_linux : property_windows;
    for (const PropertyRow& row : kPropertyRows) {
        if (!(row.flags & host)) continue;
        add({row.key, row.value ? properties.*row.value : utf8_literal("true"), row.maximum, !row.value});
        if (!(row.flags & property_optional)) required_count = segment_count;
    }
    add({utf8_literal(",\"client_build_number\":"), build_text, 0, true});
    add({utf8_literal(",\"native_build_number\":"), native_text, 0, true});
    add({utf8_literal(",\"client_event_source\":"), utf8_literal("null"), 0, true});
#endif
    add({utf8_literal(",\"launch_signature\":"), fast ? Utf8View{} : properties.launch_signature,
         kGatewayUserLaunchIdBytes, false});
    add(heartbeat_segment);
    add(app_state_segment);
    add(markers);
    add({utf8_literal(",\"installation_id\":"), identify ? identify->installation_id : Utf8View{},
         kGatewayUserMaximumInstallationIdBytes, false});
    EncodedString encoded[segment_capacity]{};
    for (u32 index = 0; index < segment_count; ++index) {
        const PropertySegment& segment = segments[index];
        if (segment.raw || (index >= required_count && segment.value.bytes == 0)) continue;
        const GatewayCommandWriteResult field = encode_bounded(segment.value, segment.maximum, &encoded[index]);
        if (!field.ok()) return field;
    }
    const auto emit = [&](Writer& writer) noexcept {
        for (u32 index = 0; index < segment_count; ++index) {
            const PropertySegment& segment = segments[index];
            if (index >= required_count && segment.value.bytes == 0) continue;
            writer.put(segment.key);
            if (segment.raw) writer.put(segment.value);
            else writer.put(encoded[index]);
        }
        writer.byte('}');
    };
    Writer measure{};
    emit(measure);
    if (!output.data)
        return GatewayCommandWriteResult{static_cast<u32>(measure.at), GatewayCommandError::none};
    if (measure.at > output.count)
        return GatewayCommandWriteResult{0, GatewayCommandError::output_too_small};
    Writer writer{output.data, 0};
    emit(writer);
    return GatewayCommandWriteResult{static_cast<u32>(writer.at), GatewayCommandError::none};
}

} // namespace

GatewayCommandWriteResult gateway_write_user_properties(const GatewayUserProperties& properties,
                                                        const Slice<u8>& output) noexcept {
    return write_properties(properties, nullptr, output);
}

GatewayCommandWriteResult gateway_write_user_identify(const GatewayUserIdentify& identify,
                                                      const Slice<u8>& output) noexcept {
    const GatewayCommandWriteResult properties =
        write_properties(identify.properties, &identify, {});
    if (!properties.ok()) return properties;
    EncodedString token{};
    const GatewayCommandWriteResult token_field =
        encode_bounded(identify.token, kGatewayUserMaximumTokenBytes, &token);
    if (!token_field.ok()) return token_field;
    // The status is one of its five named values (the self status owner and the account menu bound it); the QoS
    // token is gateway_qos_token_write's padded base64, at most 700 bytes.
    const auto emit = [&](Writer& writer) noexcept {
        writer.put("{\"op\":2,\"d\":{\"token\":", token, ",\"capabilities\":", kGatewayUserCapabilitiesDefault,
                   ",\"properties\":");
        if (writer.output)
            write_properties(identify.properties, &identify, {writer.output + writer.at, properties.bytes});
        writer.at += properties.bytes;
        if (identify.fast_connect) {
            writer.put(",\"client_state\":{\"guild_versions\":{}}}}");
            return;
        }
        // The presence in the desktop client's order; since is 0 unless idle.
        writer.put(",\"presence\":{\"status\":\"", gateway_user_status_name(identify.status),
                   "\",\"since\":", identify.has_since ? identify.since_ms : u64{0},
                   ",\"activities\":[],\"afk\":", identify.afk,
                   "},\"compress\":false,\"client_state\":{\"guild_versions\":{}}");
        if (identify.qos_token.bytes) writer.put(",\"qos_token\":\"", identify.qos_token, '"');
        writer.put("}}");
    };
    Writer measure{};
    emit(measure);
    if (measure.at > kGatewayUserMaximumCommandBytes)
        return GatewayCommandWriteResult{0, GatewayCommandError::value_too_large};
    if (measure.at > output.count)
        return GatewayCommandWriteResult{0, GatewayCommandError::output_too_small};
    Writer writer{output.data, 0};
    emit(writer);
    return GatewayCommandWriteResult{static_cast<u32>(writer.at), GatewayCommandError::none};
}

GatewayCommandWriteResult gateway_write_resume(const GatewayResume& resume, Slice<u8> output) noexcept {
    EncodedString token{}, session{};
    if (!encoded_string(resume.token, true, &token)) return invalid_string_result(resume.token);
    if (!encoded_string(resume.session_id, true, &session)) return invalid_string_result(resume.session_id);
    return write_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":6,\"d\":{\"token\":", token, ",\"session_id\":", session, ",\"seq\":", resume.sequence,
                   "}}");
    });
}

GatewayCommandWriteResult gateway_write_time_spent_session(u64 initialization_ms, Utf8View session_id,
                                                           Utf8View client_launch_id,
                                                           Slice<u8> output) noexcept {
    if (!launch_id_valid(session_id) || !launch_id_valid(client_launch_id))
        return {0, GatewayCommandError::invalid_input};
    return write_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":41,\"d\":{\"initialization_timestamp\":", initialization_ms, ",\"session_id\":\"", session_id,
                   "\",\"client_launch_id\":\"", client_launch_id, "\"}}");
    });
}

GatewayCommandWriteResult gateway_write_guild_subscriptions_bulk(
    const GatewayGuildSubscription& subscription, Slice<u8> output) noexcept {
    return write_command(output, [&](Writer& writer) noexcept {
        const auto ranges = [&](const GatewayMemberSubscriptionRange* list, u32 count) noexcept {
            for (u32 i = 0; i < count; ++i) {
                if (i) writer.byte(',');
                writer.put('[', list[i].first, ',', list[i].last, ']');
            }
        };
        writer.put("{\"op\":37,\"d\":{\"subscriptions\":{");
        if (subscription.clear_thread_guild_id)
            writer.put('"', subscription.clear_thread_guild_id, "\":{\"thread_member_lists\":[]},");
        writer.put('"', subscription.guild_id, "\":{");
        bool comma = false;
        if (!subscription.omit_features) {
            writer.put("\"typing\":", subscription.typing, ",\"activities\":", subscription.activities,
                       ",\"threads\":", subscription.threads);
            comma = true;
        }
        if (subscription.members_present) {
            if (comma) writer.byte(',');
            writer.put("\"members\":[");
            for (u32 i = 0; i < subscription.member_count; ++i) {
                if (i) writer.byte(',');
                writer.id(subscription.members[i]);
            }
            writer.byte(']');
            comma = true;
        }
#if defined(MAICORD_ACCOUNT_IMAGE)
        // No channel withdraws the guild's member list ranges: an empty channels map.
        if (!subscription.omit_channel_ranges && !subscription.channel_id) {
            if (comma) writer.byte(',');
            writer.put("\"channels\":{}");
            comma = true;
        } else
#endif
        if (!subscription.omit_channel_ranges) {
            if (comma) writer.byte(',');
            writer.put("\"channels\":{\"", subscription.channel_id, "\":[");
            ranges(subscription.ranges, subscription.range_count);
            writer.byte(']');
            for (u32 c = 0; c < subscription.channel_count; ++c) {
                const auto& other = subscription.channels[c];
                writer.put(",\"", other.channel_id, "\":[");
                ranges(other.ranges, other.range_count);
                writer.byte(']');
            }
            writer.byte('}');
            comma = true;
        }
        if (subscription.thread_member_lists_present) {
            if (comma) writer.byte(',');
            writer.put("\"thread_member_lists\":[");
            if (subscription.thread_id) writer.id(subscription.thread_id);
            writer.byte(']');
        }
        writer.put("}}}}");
    });
}

#if defined(MAICORD_ACCOUNT_IMAGE)
GatewayCommandWriteResult gateway_write_guild_subscriptions_clear(const u64* guild_ids, u32 count,
                                                                  const GatewayParkedList& parked,
                                                                  Slice<u8> output) noexcept {
    return write_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":37,\"d\":{\"subscriptions\":{");
        for (u32 i = 0; i < count; ++i) {
            if (i) writer.byte(',');
            writer.put('"', guild_ids[i],
                       "\":{\"typing\":false,\"threads\":false,\"activities\":false,\"members\":[],"
                       "\"member_updates\":false,\"channels\":{");
            for (u32 c = 0; guild_ids[i] == parked.guild_id && c < parked.channel_count; ++c) {
                if (c) writer.byte(',');
                writer.put('"', parked.channel_ids[c], "\":[[", parked.first_row, ',',
                           parked.first_row + (kGatewayParkedRows - 1), "]]");
            }
            writer.put("},\"thread_member_lists\":[]}");
        }
        writer.put("}}}");
    });
}
#endif

bool gateway_guild_member_request_valid(const GatewayGuildMemberRequest& request) noexcept {
    if (gateway_guild_member_request_is_query(request))
        return request.guild_id && request.channel_id && request.nonce &&
               request.limit <= kGatewayGuildMemberRequestMaximum &&
               request.query_bytes <= kGatewayGuildMemberQueryMaximumBytes &&
               utf8_validate(Utf8View{request.query, request.query_bytes}).valid;
    if (!request.guild_id || !request.channel_id || !request.nonce || !request.user_count ||
        request.user_count > kGatewayGuildMemberRequestMaximum)
        return false;
    for (u32 i = 0; i < request.user_count; ++i) {
        if (!request.user_ids[i]) return false;
        for (u32 j = 0; j < i; ++j)
            if (request.user_ids[i] == request.user_ids[j]) return false;
    }
    return true;
}

GatewayCommandWriteResult gateway_write_guild_member_request(const GatewayGuildMemberRequest& request,
                                                             Slice<u8> output) noexcept {
    if (!gateway_guild_member_request_valid(request)) return {0, GatewayCommandError::invalid_input};
    EncodedString text{};
    const bool query = gateway_guild_member_request_is_query(request);
    if (query && !encoded_string(Utf8View{request.query, request.query_bytes}, false, &text))
        return {0, GatewayCommandError::invalid_utf8};
    if (!output.data) return {0, GatewayCommandError::output_too_small};
    return write_command(output, [&](Writer& writer) noexcept {
        writer.put("{\"op\":8,\"d\":{\"guild_id\":\"", request.guild_id);
        if (query) {
            // The composer's member search: {"guild_id","query","limit","presences":false,"nonce"}.
            writer.put("\",\"query\":", text, ",\"limit\":", request.limit, ",\"presences\":false,\"nonce\":\"");
        } else {
            writer.put("\",\"presences\":false,\"user_ids\":[");
            for (u32 i = 0; i < request.user_count; ++i) {
                if (i) writer.byte(',');
                writer.id(request.user_ids[i]);
            }
            writer.put("],\"nonce\":\"");
        }
        writer.put(request.nonce, "\"}}");
    });
}
} // namespace maicord
