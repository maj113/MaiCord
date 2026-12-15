// Header parsing, once per slice and no byte loop: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
#include "hevc_slice_header.hpp"

namespace maicord {

HevcError hevc_parse_slice_detail(const HevcNal& n, const HevcConfiguration& c, const HevcSliceDetail* previous,
                                  HevcSliceDetail* output) noexcept {
    HevcSliceDetail d{};
    const HevcError error = hevc_slice_header::parse<true>(n, c, previous, &d);
    if (error == HevcError::none) *output = d;
    return error;
}

} // namespace maicord
#pragma clang attribute pop
