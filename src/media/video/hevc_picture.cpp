#include "maicord/media/video/hevc.hpp"
#include "maicord/core/memory.hpp"
#include "hevc_bits.hpp"
// Header parsing, once per picture and no byte loop: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#include "hevc_slice_header.hpp"

namespace maicord {
namespace {
inline bool supported_vcl(u8 type) noexcept { return type <= 9 || (type >= 16 && type <= 21); }
} // namespace
HevcError hevc_parse_slice(const HevcNal& n, const HevcConfiguration& c, const HevcPictureHeader* previous,
                           HevcSlice* output) noexcept {
    // Both callers read *output only after success: parse in place.
    reset_value(output);
    return hevc_slice_header::parse<false>(n, c, previous, output);
}
bool hevc_picture_header_same(const HevcPictureHeader& a, const HevcPictureHeader& b) noexcept {
    if (!(a.poc_lsb == b.poc_lsb && a.nal_type == b.nal_type && a.temporal_id == b.temporal_id &&
          a.pps_id == b.pps_id && a.output == b.output && a.no_output_prior == b.no_output_prior &&
          a.long_term_count == b.long_term_count &&
          bytes_equal(&a.short_term, &b.short_term, sizeof(a.short_term))))
        return false;
    for (u32 i = 0; i < a.long_term_count; ++i) {
        const auto& x = a.long_term[i];
        const auto& y = b.long_term[i];
        if (x.poc_lsb != y.poc_lsb || x.delta_msb_cycles != y.delta_msb_cycles ||
            x.delta_msb_present != y.delta_msb_present || x.used != y.used)
            return false;
    }
    return true;
}
HevcError hevc_picture_parameter_id(ConstSlice<u8> unit, u8 length, u8* id) noexcept {
    HevcNalCursor cursor{unit, 0, length};
    for (u32 count = 0; count < 256; ++count) {
        const auto n = hevc_next_nal(&cursor);
        if (n.error != HevcError::none) return n.error;
        if (n.type > 31) continue;
        if (!supported_vcl(n.type)) return HevcError::unsupported;
        auto b = hevc_payload(n.bytes, n.type);
        if (!b.bit()) return HevcError::malformed;
        if (n.type >= 16 && n.type <= 23) b.bit();
        const u32 value = b.ue(63);
        if (b.error != HevcError::none) return b.error;
        *id = static_cast<u8>(value);
        return HevcError::none;
    }
    return HevcError::unsupported;
}
HevcError hevc_parse_picture(ConstSlice<u8> unit, const HevcConfiguration& c,
                             HevcPicture* output) noexcept {
    HevcPicture v; // Spans below slice_count are written before they are read.
    HevcNalCursor cursor{unit, 0, c.nal_length_bytes};
    u32 nals{}, last_address{};
    bool seen{};
    for (;;) {
        const auto n = hevc_next_nal(&cursor);
        if (n.error == HevcError::end) break;
        if (n.error != HevcError::none) return n.error;
        if (++nals > 256) return HevcError::unsupported;
        if (n.type > 31) {
            if (n.type == 32 || n.type == 33 || n.type == 34) {
                const auto e = hevc_validate_parameter(n.bytes, c);
                if (e != HevcError::none) return e;
                continue;
            }
            if (n.type == 35 || n.type == 36 || n.type == 37 || n.type == 38 || n.type == 39 ||
                n.type == 40)
                continue;
            return HevcError::unsupported;
        }
        if (!supported_vcl(n.type) || n.temporal_id > c.sps.max_sub_layers) return HevcError::unsupported;
        if (v.slice_count == kHevcMaximumSlices) return HevcError::unsupported;
        HevcSlice parsed;
        const auto e = hevc_parse_slice(n, c, seen ? &v : nullptr, &parsed);
        if (e != HevcError::none) return e;
        if (parsed.first == seen) return HevcError::malformed;
        if (!seen) {
            static_cast<HevcPictureHeader&>(v) = parsed.header;
            seen = true;
        } else if (!hevc_picture_header_same(v, parsed.header) || parsed.address <= last_address)
            return HevcError::malformed;
        v.slices[v.slice_count++] = {static_cast<u32>(n.bytes.data - unit.data), n.bytes.count};
        last_address = parsed.address;
        if (n.bytes.count > 0xffffffffu - 3 - v.bitstream_bytes) return HevcError::unsupported;
        v.bitstream_bytes += n.bytes.count + 3;
    }
    if (!seen) return HevcError::malformed;
    static_cast<HevcPictureHeader&>(*output) = v;
    output->bitstream_bytes = v.bitstream_bytes;
    output->slice_count = v.slice_count;
    copy_bytes(output->slices, v.slices, v.slice_count * u32{sizeof(HevcSliceSpan)});
    return HevcError::none;
}
} // namespace maicord
#pragma clang attribute pop
