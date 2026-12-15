#include "maicord/media/video/h264_slice.hpp"
#include "maicord/core/memory.hpp"
#include "h264_bits.hpp"
// Header parsing, once per picture and no byte loop: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#include "h264_slice_header.hpp"

namespace maicord {
H264Error h264_slice_parameter_id(ConstSlice<u8> nal, u8* output) noexcept {
    if (nal.count < 2) return H264Error::invalid_input;
    if (nal.data[0] & 0x80u) return H264Error::malformed;
    const u8 type = nal.data[0] & 31u;
    if (type != 1 && type != 5) return H264Error::unsupported;
    H264Bits b{{nal.data + 1, nal.count - 1}};
    b.ue(); b.ue(9); const u8 id = static_cast<u8>(b.ue(255));
    if (b.error == H264Error::none) *output = id;
    return b.error;
}

H264Error h264_parse_slice(ConstSlice<u8> nal, const H264Sps& sps,
    const H264Pps& pps, H264Slice* output) noexcept {
    return h264_slice_header::parse<false>(nal, sps, pps, output);
}

bool h264_same_picture(const H264Slice& a, const H264Slice& b) noexcept {
    return a.frame_num == b.frame_num && a.pps_id == b.pps_id &&
        (a.reference != 0) == (b.reference != 0) && a.idr == b.idr &&
        (!a.idr || a.idr_id == b.idr_id) && a.poc_lsb == b.poc_lsb &&
        a.delta_bottom == b.delta_bottom && a.delta_poc0 == b.delta_poc0 &&
        a.delta_poc1 == b.delta_poc1 &&
        (!(a.all_same_type || b.all_same_type) || a.type == b.type) &&
        a.discard_prior == b.discard_prior && a.long_term == b.long_term &&
        a.adaptive_marking == b.adaptive_marking && a.marking_count == b.marking_count &&
        bytes_equal(a.marking, b.marking, a.marking_count * sizeof(H264Marking));
}

} // namespace maicord
#pragma clang attribute pop
