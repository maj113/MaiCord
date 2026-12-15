// The parts of the H.264 movie decoder that are the same on both systems, included inside namespace maicord by
// src/platform/decode/h264_gpu_decoder.cpp (Windows) and src/platform/decode/linux/h264_file_decoder.cpp. Each defines
// before it a State with picture, demux, fragmented, first_presentation, output, display and seek, and reset_decoding,
// which forgets the references, the output queue and the pictures the decoder still holds.

namespace {

// The state of a new movie, with a copy of a source that is not borrowed, its configuration from the container (or the
// fragment source) and *allocation, the bytes of the state. probe->parse_error and demux_error refuse a movie the
// decoders cannot take; null without a source, for an oversized one or without memory.
State* open_movie(H264GpuDecoder* probe, ConstSlice<u8> encoded, Mp4SourceAvailability availability,
                  Mp4FragmentSource* fragmented, usize* allocation) noexcept {
    if (!encoded.data || !encoded.count) return nullptr;
    h264_gpu_decoder_release(probe);
    // A progressive source is borrowed in place; its owner outlives release.
    const bool borrowed = availability.available != nullptr;
    if (encoded.count > (borrowed ? kMediaMaximumProgressiveVideoBytes : kMp4DemuxMaximumEncodedBytes)) {
        probe->status = E_INVALIDARG;
        probe->parse_error = H264Error::unsupported;
        probe->demux_error = Mp4DemuxError::unsupported;
        return nullptr;
    }
    constexpr u32 input_offset = (sizeof(State) + 15u) & ~15u;
    *allocation = usize{input_offset} + (borrowed ? 0 : encoded.count);
    auto* s = static_cast<State*>(commit_pages(*allocation));
    if (!s) {
        probe->status = E_OUTOFMEMORY;
        return nullptr;
    }
    probe->state = s;
    s->fragmented = fragmented;
    s->output.leased = 255;
    const u8* owned = encoded.data;
    if (!borrowed) {
        auto* copy = reinterpret_cast<u8*>(s) + input_offset;
        copy_bytes(copy, encoded.data, encoded.count);
        owned = copy;
    }
    if (fragmented) {
        probe->parse_error = h264_gpu_configuration_from_fragment(fragmented, encoded, availability, &s->demux,
                                                                  &s->picture, &probe->demux_error,
                                                                  &s->first_presentation);
    } else {
        probe->demux_error = mp4_demux_initialize(&s->demux, {owned, encoded.count}, availability);
        probe->parse_error = probe->demux_error == Mp4DemuxError::none
                                 ? h264_gpu_configuration_from_demux(s->demux, &s->picture, &probe->demux_error)
                                 : H264Error::malformed;
    }
    if (probe->parse_error == H264Error::none) {
        const auto& picture = s->picture.sps;
        s->display = video_display_rotated(
            video_display_extent(picture.width, picture.height,
                                 s->demux.sar_width ? s->demux.sar_width : picture.sar_width,
                                 s->demux.sar_height ? s->demux.sar_height : picture.sar_height),
            s->demux.rotation);
        if (!s->display.width) probe->parse_error = H264Error::unsupported;
    }
    if (probe->parse_error == H264Error::none &&
        (!gpu_video_frame_visible_valid(s->picture.sps.width, s->picture.sps.height) ||
         s->picture.sps.coded_width > kMp4DecodeMaximumDimension + 32u ||
         s->picture.sps.coded_height > kMp4DecodeMaximumDimension + 32u || s->picture.sps.transform_bypass))
        probe->parse_error = H264Error::unsupported;
    return s;
}

// Each system's decoder over open_movie: the fragment source is null for an MP4 file.
bool initialize_decoder(H264GpuDecoder* probe, ConstSlice<u8> encoded, GpuDevice* device,
                        Mp4SourceAvailability availability, Mp4FragmentSource* fragmented) noexcept;

} // namespace

bool h264_gpu_decoder_initialize(H264GpuDecoder* probe, ConstSlice<u8> encoded, GpuDevice* device,
                                 Mp4SourceAvailability availability) noexcept {
    return initialize_decoder(probe, encoded, device, availability, nullptr);
}

// A fragment source starts a decoder when it is a valid video source at its initial packet; decoder->demux_error
// says why the source refused that packet.
bool h264_gpu_decoder_initialize_fragmented(H264GpuDecoder* decoder, Mp4FragmentSource* source,
                                            GpuDevice* device) noexcept {
    if (!mp4_fragment_source_valid(*source) || source->track.audio || source->ended || source->segment.index ||
        (source->loaded && source->fragment.index))
        return false;
    Mp4AccessUnit first{};
    if (const auto error = mp4_fragment_source_unit(source, &first); error != Mp4DemuxError::none) {
        decoder->demux_error = error;
        return false;
    }
    const auto availability = source->segments ? Mp4SourceAvailability{h264_fragment_bytes_available, source}
                                               : progressive_source_reader(source->source, source->reader);
    return initialize_decoder(decoder, mp4_fragment_source_bytes(*source), device, availability, source);
}

// A fragment source reports its live horizon and the first presentation recorded at initialization.
H264GpuMovie h264_gpu_decoder_movie(const H264GpuDecoder& decoder) noexcept {
    const auto* s = static_cast<const State*>(decoder.state);
    if (!s || !s->demux.ready) return {};
    const auto& demux = s->demux;
    H264GpuMovie movie{demux.duration_us, demux.sample_count, demux.has_edit_list};
    if (const auto* fragmented = s->fragmented) {
        if (const auto* store = fragmented->segments; store && store->live) {
            if (!mp4_fragment_source_duration(*fragmented, &movie.duration_us)) return {};
            movie.live = true;
            movie.duration_complete = store->ended && store->received_count == store->count;
        }
        movie.first_presentation_time_us = s->first_presentation;
        movie.first_presentation_valid = true;
        return movie;
    }
    Mp4Demuxer first;
    copy_value(&first, demux);
    mp4_demux_reset(&first);
    const auto unit = mp4_demux_next(&first);
    if (unit.ok()) {
        movie.first_presentation_time_us = unit.presentation_time_us_signed;
        movie.first_presentation_valid = true;
    }
    return movie;
}

ConstSlice<u8> h264_gpu_decoder_source(const H264GpuDecoder& decoder) noexcept {
    const auto* s = static_cast<const State*>(decoder.state);
    return s && s->demux.ready ? s->demux.encoded : ConstSlice<u8>{};
}

bool h264_gpu_decoder_acknowledge_frame(H264GpuDecoder* decoder) noexcept {
    if (!decoder->state) return false;
    auto* s = static_cast<State*>(decoder->state);
    if (!s->demux.ready) return false;
    s->output.leased = 255;
    return true;
}

Mp4DemuxError h264_gpu_decoder_seek(H264GpuDecoder* decoder, i64 target, Mp4SeekPoint* point) noexcept {
    if (!decoder->state) return Mp4DemuxError::invalid_input;
    auto* s = static_cast<State*>(decoder->state);
    if (!s->demux.ready || s->output.leased != 255) return Mp4DemuxError::invalid_input;
    Mp4Demuxer next;
    copy_value(&next, s->demux);
    Mp4SeekPoint selected{};
    const auto result = s->fragmented
                            ? h264_fragment_seek(*s->fragmented, &s->seek, s->picture, target, &selected, false)
                            : mp4_demux_seek_sync(&next, target, &selected);
    if (result != Mp4DemuxError::none) return result;
    if (s->fragmented) next.sample_index = selected.sample_index;
    copy_value(&s->demux, next);
    reset_decoding(s);
    decoder->status = S_OK;
    decoder->parse_error = H264Error::none;
    decoder->demux_error = Mp4DemuxError::none;
    *point = selected;
    return Mp4DemuxError::none;
}

bool h264_gpu_decoder_rewind(H264GpuDecoder* decoder) noexcept {
    if (!decoder->state) return false;
    auto* s = static_cast<State*>(decoder->state);
    if (s->fragmented) {
        Mp4SeekPoint point{};
        decoder->demux_error = h264_fragment_seek(*s->fragmented, &s->seek, s->picture, 0, &point, true);
        if (decoder->demux_error != Mp4DemuxError::none) return false;
        s->demux.sample_index = 0;
        reset_decoding(s);
        return true;
    }
    Mp4Demuxer next;
    copy_value(&next, s->demux);
    mp4_demux_reset(&next);
    if (!next.ready) return false;
    copy_value(&s->demux, next);
    reset_decoding(s);
    return true;
}

bool h264_gpu_decoder_seek_start(H264GpuDecoder* decoder) noexcept {
    if (!decoder->state) return false;
    const auto* s = static_cast<const State*>(decoder->state);
    if (!s->demux.ready || s->output.leased != 255) return false;
    if (!h264_gpu_decoder_rewind(decoder)) return false;
    decoder->status = S_OK;
    decoder->parse_error = H264Error::none;
    return true;
}
