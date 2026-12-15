#include "maicord/protocol/gateway/qos_token.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#include "../encoding/proto_wire.hpp"

namespace maicord {
namespace {

using namespace protocol_detail;

void length_field(ProtoWriter& w, u32 field, const u8* data, u32 bytes) noexcept {
    w.tag(field, 2);
    w.varint(bytes);
    w.bytes(data, bytes);
}

struct Span {
    const u8* data;
    u32 bytes;
};

bool reencode(const u8* raw, u32 size, Slice<u8> output, u32* bytes) noexcept {
    const ProtoSource source = proto_source({raw, size});
    Span claims{}, signature{};
    u32 key_id = 0;
    Span unknown[16];
    u32 unknown_count = 0;
    for (u32 at = 0; at < size;) {
        const u32 start = at;
        u32 field = 0, wire = 0, stop = 0;
        u64 value = 0;
        if (!proto_tag(source, at, size, field, wire)) return false;
        const bool read = wire == 0   ? proto_varint(source, at, size, value)
                          : wire == 2 ? proto_length(source, at, size, stop)
                                      : wire != 3 && proto_skip(source, at, size, wire, field);
        if (!read) return false;
        const Span payload{raw + at, stop - at};
        if (wire == 2) at = stop;
        if ((field == 1 || field == 2) && wire == 2) {
            (field == 1 ? claims : signature) = payload;
        } else if (field == 3 && wire == 0) {
            key_id = static_cast<u32>(value);
        } else if (field <= 3) {
            return false; // A known field of the wrong type does not decode.
        } else {
            if (unknown_count == 16) return false;
            unknown[unknown_count++] = {raw + start, at - start};
        }
    }
    u8 out[kGatewayQosDerivedMaximumBytes + 32];
    ProtoWriter w{{out, sizeof(out)}, 0, true};
    if (claims.bytes) length_field(w, 1, claims.data, claims.bytes);
    if (signature.bytes) length_field(w, 2, signature.data, signature.bytes);
    if (key_id) w.scalar(3, key_id);
    for (u32 i = 0; i < unknown_count; ++i) w.bytes(unknown[i].data, unknown[i].bytes);
    const bool fits = w.ok && w.at <= output.count;
    if (fits) {
        copy_bytes(output.data, out, w.at);
        *bytes = w.at;
    }
    secure_clear_bytes(out, sizeof(out));
    return fits;
}

} // namespace

bool gateway_qos_derived_from_ready(Utf8View base64, Slice<u8> output, u32* bytes) noexcept {
    u8 raw[kGatewayQosDerivedMaximumBytes];
    const Base64Result decoded = base64_decode(base64, {raw, sizeof(raw)});
    const bool ok = decoded.ok() && reencode(raw, decoded.bytes, output, bytes);
    secure_clear_bytes(raw, sizeof(raw));
    return ok;
}

u32 gateway_qos_token_write(bool active, bool has_derived, ConstSlice<u8> derived, Slice<char> output) noexcept {
    u8 token[kGatewayQosDerivedMaximumBytes + 16];
    ProtoWriter w{{token, sizeof(token)}, 0, true};
    w.tag(1, 2);
    w.varint(active ? 2 : 0);
    if (active) w.scalar(1, 1);
    if (has_derived) length_field(w, 2, derived.data, derived.count);
    const u32 encoded = base64_encode({token, w.at}, output).bytes;
    secure_clear_bytes(token, sizeof(token));
    return encoded;
}

} // namespace maicord
