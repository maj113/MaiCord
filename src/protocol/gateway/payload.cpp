#include "maicord/protocol/gateway/payload.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/gateway/etf.hpp"
#include "../encoding/json_field_lists.hpp"

namespace maicord {
namespace {

enum GatewayField : u32 {
    gateway_field_opcode = 1u << 0,
    gateway_field_data = 1u << 1,
    gateway_field_sequence = 1u << 2,
    gateway_field_event_name = 1u << 3,
};

struct GatewayVisitorContext {
    GatewayEnvelope envelope;
    GatewayDecodeError error;
    u32 fields;
};

bool reject(GatewayVisitorContext* context, GatewayDecodeError error) noexcept {
    context->error = error;
    return false;
}

bool accept_once(GatewayVisitorContext* context, u32 field) noexcept {
    if ((context->fields & field) != 0) return reject(context, GatewayDecodeError::duplicate_field);
    context->fields |= field;
    return true;
}

// The position of the name in op, d, s, t, else 4. The names are one or two characters: a name without escapes is
// compared whole, in place of a lookup call for each member of every message. Only the name table's escape-aware
// comparison reads a name with escapes.
u32 gateway_field_index(const JsonString& name) noexcept {
    if (name.has_escapes) return protocol_detail::member_index<"op", "d", "s", "t">(name);
    const char* text = name.encoded.data;
    if (name.encoded.bytes == 1) return text[0] == 'd' ? 1 : text[0] == 's' ? 2 : text[0] == 't' ? 3 : 4;
    return name.encoded.bytes == 2 && text[0] == 'o' && text[1] == 'p' ? 0 : 4;
}

bool visit_gateway_member(void* opaque, JsonString name, JsonValue value) noexcept {
    auto* context = static_cast<GatewayVisitorContext*>(opaque);
    switch (gateway_field_index(name)) {
    case 0: {
        if (!accept_once(context, gateway_field_opcode)) return false;
        u32 opcode = 0;
        if (!json_value_to_u32(value, &opcode)) return reject(context, GatewayDecodeError::invalid_opcode);
        context->envelope.opcode = opcode;
        return true;
    }
    case 1:
        if (!accept_once(context, gateway_field_data)) return false;
        context->envelope.data = value;
        return true;
    case 2: {
        if (!accept_once(context, gateway_field_sequence)) return false;
        if (value.kind == JsonValueKind::null_value) {
            context->envelope.has_sequence = false;
            return true;
        }
        u64 sequence = 0;
        if (!json_value_to_u64(value, &sequence))
            return reject(context, GatewayDecodeError::invalid_sequence);
        context->envelope.sequence = sequence;
        context->envelope.has_sequence = true;
        return true;
    }
    case 3:
        if (!accept_once(context, gateway_field_event_name)) return false;
        if (value.kind == JsonValueKind::null_value) {
            context->envelope.has_event_name = false;
            return true;
        }
        if (!json_value_as_string(value, &context->envelope.event_name))
            return reject(context, GatewayDecodeError::invalid_event_name);
        context->envelope.has_event_name = true;
        return true;
    default: return true;
    }
}

// The envelope that `read`, a visit of `document`'s root with visit_gateway_member, left in `context`.
GatewayDecodeResult read_envelope(const JsonReadResult& read, const GatewayVisitorContext& context,
                                  const JsonIndexedDocument& document, GatewayEnvelope* output) noexcept {
    if (!read.ok()) {
        if (read.error == JsonReadError::visitor_rejected && context.error != GatewayDecodeError::none)
            return GatewayDecodeResult{context.error, JsonScanError::none, read.error};
        return GatewayDecodeResult{GatewayDecodeError::invalid_json, JsonScanError::none, read.error};
    }
    if ((context.fields & gateway_field_opcode) == 0)
        return GatewayDecodeResult{GatewayDecodeError::missing_opcode, JsonScanError::none, JsonReadError::none};
    if ((context.fields & gateway_field_data) == 0)
        return GatewayDecodeResult{GatewayDecodeError::missing_data, JsonScanError::none, JsonReadError::none};

    *output = context.envelope;
    output->document = document;
    return GatewayDecodeResult{GatewayDecodeError::none, JsonScanError::none, JsonReadError::none};
}

} // namespace

GatewayDecodeResult gateway_decode_envelope(Utf8View input, Slice<u32> structural_scratch,
                                            u32 maximum_depth, GatewayEnvelope* output) noexcept {
    reset_value<GatewayEnvelope>(output);

    const JsonScanResult scan = json_scan_structurals_avx1(input, structural_scratch);
    if (!scan.ok())
        return GatewayDecodeResult{GatewayDecodeError::scan_failed, scan.error, JsonReadError::none};
    // The validating visit writes the table of bracket ends where the ETF transcoder leaves it.
    u32* const ends = etf_index_ends(structural_scratch, scan.count);
    const ConstSlice<u32> structurals{structural_scratch.data, scan.count};
    GatewayVisitorContext context{};
    return read_envelope(
        json_visit_root_object(input, structurals, maximum_depth, visit_gateway_member, &context, ends), context,
        {input, structurals, 0, ends}, output);
}

GatewayDecodeResult gateway_decode_envelope_indexed(Utf8View input, ConstSlice<u32> structurals, u32 maximum_depth,
                                                    GatewayEnvelope* output, const u32* ends) noexcept {
    reset_value<GatewayEnvelope>(output);
    GatewayVisitorContext context{};
    return read_envelope(json_visit_value_object(JsonValue{input, 0, JsonValueKind::object, true}, structurals,
                                                 maximum_depth, visit_gateway_member, &context, ends),
                         context, {input, structurals, 0, ends}, output);
}

} // namespace maicord
