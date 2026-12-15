// Header parsing, once per slice and no byte loop: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#include "h264_slice_header.hpp"

namespace maicord {

H264Error h264_parse_slice_detail(ConstSlice<u8> nal, const H264Sps& sps, const H264Pps& pps,
                                  H264SliceDetail* output) noexcept {
    return h264_slice_header::parse<true>(nal, sps, pps, output);
}

} // namespace maicord
#pragma clang attribute pop
