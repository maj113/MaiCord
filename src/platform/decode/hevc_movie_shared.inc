// The HEVC movie decoder's acknowledgement of a frame, its source bytes and its description of the movie, included inside
// namespace maicord by src/platform/decode/hevc_gpu_decoder.cpp (Windows and Linux) and android/movie.cpp after their
// State, which has the demuxer (demux) and the output queue (output).

bool hevc_gpu_decoder_acknowledge_frame(H264GpuDecoder* handle) noexcept {
    if (!handle->state) return false;
    static_cast<State*>(handle->state)->output.leased = 255;
    return true;
}

ConstSlice<u8> hevc_gpu_decoder_source(const H264GpuDecoder& handle) noexcept {
    const auto* s = static_cast<const State*>(handle.state);
    return s ? s->demux.encoded : ConstSlice<u8>{};
}

H264GpuMovie hevc_gpu_decoder_movie(const H264GpuDecoder& handle) noexcept {
    const auto* s = static_cast<const State*>(handle.state);
    if (!s || !s->demux.ready) return {};
    Mp4Demuxer cursor;
    copy_value(&cursor, s->demux);
    mp4_demux_reset(&cursor);
    const auto first = mp4_demux_next(&cursor);
    return {s->demux.duration_us, s->demux.sample_count, s->demux.has_edit_list, first.presentation_time_us_signed,
            first.ok()};
}
