// The fragmented MP4 parsers on untrusted bytes: exact sample ranges and clocks, and each truncated or mutated
// metadata prefix fails without a change to the cursor, or keeps every sample inside the fetched span.
#include "maicord/media/containers/mp4_fragment.hpp"
#include "maicord/core/byte_order.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace {
struct Writer {
    u8 data[2048]{}; u32 size{};
    void word(u32 n) noexcept { byte_store_be32(data + size, n); size += 4; }
    void zero(u32 n) noexcept { for (u32 i = 0; i < n; ++i) data[size++] = 0; }
    u32 begin(const char* kind) noexcept {
        const u32 start = size; word(0);
        for (u32 i = 0; i < 4; ++i) data[size++] = static_cast<u8>(kind[i]);
        return start;
    }
    void end(u32 start) noexcept { byte_store_be32(data + start, size - start); }
    ConstSlice<u8> view() const noexcept { return {data, size}; }
};
struct InitFixture {
    Writer w;
    u32 track_id{}, trex_id{}, scale{}, reference{}, entry{}, config{}, stts{}, description{}, rate{}, edit{}, mvex{}, moov{}, trak{}, trak_bytes{};
};
InitFixture initialization(bool audio, bool wide = false) noexcept {
    InitFixture f{}; auto& w = f.w;
    u32 start = w.begin("ftyp"); w.word(0x64617368); w.word(0); w.word(0x69736f36); w.end(start);
    const u32 moov = w.begin("moov");
    f.moov = moov;
    start = w.begin("mvhd"); const u32 movie = w.size; w.zero(wide ? 112 : 100);
    byte_store_be32(w.data + movie, wide ? 0x01000000 : 0);
    byte_store_be32(w.data + movie + (wide ? 20 : 12), 1000); w.end(start);
    const u32 trak = w.begin("trak");
    f.trak = trak;
    start = w.begin("tkhd"); const u32 track = w.size; w.zero(wide ? 96 : 84);
    byte_store_be32(w.data + track, wide ? 0x01000003 : 3); f.track_id = track + (wide ? 20 : 12); byte_store_be32(w.data + f.track_id, 7);
    byte_store_be32(w.data + track + (wide ? 56 : 44), 0x10000);
    byte_store_be32(w.data + track + (wide ? 64 : 52), 0xffff0000); w.end(start);
    const u32 edts = w.begin("edts"); start = w.begin("elst"); w.word(wide ? 0x01000000 : 0); w.word(2);
    if (wide) w.word(0); w.word(1000); if (wide) w.word(0xffffffff); w.word(0xffffffff); w.word(0x10000);
    if (wide) w.word(0); w.word(0); if (wide) w.word(0);
    f.edit = w.size; w.word(1024); f.rate = w.size; w.word(0x10000); w.end(start); w.end(edts);
    const u32 mdia = w.begin("mdia");
    start = w.begin("mdhd"); const u32 mdhd = w.size; w.zero(wide ? 36 : 24); f.scale = mdhd + (wide ? 20 : 12);
    byte_store_be32(w.data + mdhd, wide ? 0x01000000 : 0);
    byte_store_be32(w.data + f.scale, audio ? 44100 : 15360); byte_store_be32(w.data + f.scale + 4, 0xffffffff);
    if (wide) byte_store_be32(w.data + f.scale + 8, 0xffffffff);
    w.end(start);
    start = w.begin("hdlr"); const u32 handler = w.size; w.zero(24);
    byte_store_be32(w.data + handler + 8, audio ? 0x736f756e : 0x76696465); w.end(start);
    const u32 minf = w.begin("minf"), dinf = w.begin("dinf"), dref = w.begin("dref");
    w.word(0); w.word(1); start = w.begin("url "); f.reference = w.size; w.word(1); w.end(start); w.end(dref); w.end(dinf);
    const u32 stbl = w.begin("stbl"), stsd = w.begin("stsd"); w.word(0); f.description = w.size; w.word(1);
    f.entry = w.begin(audio ? "mp4a" : "avc1"); const u32 entry = w.size; w.zero(audio ? 28 : 78);
    w.data[entry + 7] = 1;
    if (audio) {
        w.data[entry + 17] = 2; byte_store_be32(w.data + entry + 24, 44100u << 16);
        f.config = w.begin("esds"); w.word(0);
        const u8 esds[]{3,25,0,1,0,4,17,0x40,0x15,0,0,0,0,0,0xfa,0,0,0,0xfa,0,5,2,0x12,0x10,6,1,2};
        for (u8 b : esds) w.data[w.size++] = b;
        w.end(f.config);
    } else {
        w.data[entry + 24] = 2; w.data[entry + 25] = 128; w.data[entry + 26] = 1; w.data[entry + 27] = 104;
        f.config = w.begin("avcC");
        // Container-description fixture; actual SPS/PPS decode has separate tests.
        const u8 config[]{1,66,0,30,255,225,0,2,0x67,0,1,0,2,0x68,0};
        for (u8 b : config) w.data[w.size++] = b;
        w.end(f.config);
        start = w.begin("pasp"); w.word(4); w.word(3); w.end(start);
    }
    w.end(f.entry); w.end(stsd);
    f.stts = w.begin("stts"); w.word(0); w.word(0); w.end(f.stts);
    start = w.begin("stsc"); w.word(0); w.word(0); w.end(start);
    start = w.begin("stsz"); w.word(0); w.word(0); w.word(0); w.end(start);
    start = w.begin("stco"); w.word(0); w.word(0); w.end(start);
    w.end(stbl); w.end(minf); w.end(mdia); w.end(trak);
    f.trak_bytes = w.size - trak;
    f.mvex = w.begin("mvex"); start = w.begin("trex"); w.word(0); f.trex_id = w.size;
    w.word(7); w.word(1); w.word(audio ? 1024 : 512); w.word(0); w.word(0); w.end(start); w.end(f.mvex); w.end(moov);
    return f;
}
void track_tests() noexcept {
    using E = Mp4DemuxError;
    const bool variants[]{false, true};
    for (bool audio : variants) {
        const auto f = initialization(audio);
        Mp4FragmentTrack track{};
        check(mp4_fragment_track_initialize(f.w.view(), audio, &track) == E::none &&
              track.audio == audio && track.defaults.track_id == 7 &&
              track.timescale == (audio ? 44100u : 15360u) && track.movie_timescale == 1000 &&
              track.empty_edit == 1000 && !track.edit_duration && track.media_start == 1024 && track.edited &&
              track.rotation == 1 && track.configuration.data >= f.w.data &&
              track.configuration.data + track.configuration.count <= f.w.data + f.w.size,
              "fragmented initialization retains exact media/movie timing and borrowed codec configuration");
        check(audio ? track.configuration.count == 2 && track.sample_rate == 44100 && track.channels == 2 &&
                        track.frames_per_packet == 1024 && !track.nal_length_bytes
                    : track.configuration.count == 15 && track.nal_length_bytes == 4 && track.width == 640 &&
                        track.height == 360 && track.sar_width == 4 && track.sar_height == 3 && !track.channels,
              "fragmented initialization reuses validated AVC and AAC description interpretation");
        const auto saved = track;
        const auto wide = initialization(audio, true);
        Mp4FragmentTrack wide_track{};
        check(mp4_fragment_track_initialize(wide.w.view(), audio, &wide_track) == E::none &&
              wide_track.defaults.track_id == 7 && wide_track.timescale == track.timescale &&
              wide_track.movie_timescale == 1000 && wide_track.rotation == 1 &&
              wide_track.media_start == 1024 && wide_track.empty_edit == 1000 && !wide_track.edit_duration,
              "64-bit track/movie headers and edit lists preserve the same timeline");
        for (u32 n = 0; n < f.w.size; ++n)
            check(mp4_fragment_track_initialize({f.w.data, n}, audio, &track) != E::none &&
                  bytes_equal(&track, &saved, sizeof(track)), "truncated initialization cannot replace the retained track");
        const auto reject = [&](u32 offset, u32 value, E expected) noexcept {
            auto bad = f; byte_store_be32(bad.w.data + offset, value);
            check(mp4_fragment_track_initialize(bad.w.view(), audio, &track) == expected &&
                  bytes_equal(&track, &saved, sizeof(track)), "invalid initialization fails without changing borrowed track metadata");
        };
        reject(f.scale, 0, E::malformed);
        reject(f.track_id, 0, E::malformed);
        reject(f.trex_id, 8, E::malformed);
        reject(f.reference, 0, E::unsupported);
        reject(f.description, 2, E::malformed);
        reject(f.stts + 12, 1, E::malformed);
        reject(f.mvex + 4, 0x66726565, E::malformed);
        reject(f.rate, 0x20000, E::unsupported);
        reject(f.edit, 0xffffffff, E::unsupported);
        reject(f.config + 4, 0x73696e66, E::unsupported);
        reject(f.entry + 4, audio ? 0x656e6361 : 0x656e6376, E::unsupported);
        if (!audio) reject(f.config + 27, 0x61766343, E::malformed); // pasp becomes a duplicate avcC.
        auto duplicate = f;
        copy_bytes(duplicate.w.data + duplicate.w.size, f.w.data + f.trak, f.trak_bytes);
        duplicate.w.size += f.trak_bytes; duplicate.w.end(f.moov);
        check(mp4_fragment_track_initialize(duplicate.w.view(), audio, &track) == E::malformed &&
              bytes_equal(&track, &saved, sizeof(track)), "duplicate track identities cannot reuse the same fragment defaults");
        auto unknown = f; byte_store_be32(unknown.w.data + 8, 0); byte_store_be32(unknown.w.data + 16, 0);
        check(mp4_fragment_track_initialize(unknown.w.view(), audio, &track) == E::unsupported &&
              bytes_equal(&track, &saved, sizeof(track)), "unknown incompatible brands do not claim ISO fragment playback");
        check(mp4_fragment_track_initialize(f.w.view(), !audio, &track) == (audio ? E::no_video : E::no_audio) &&
              bytes_equal(&track, &saved, sizeof(track)), "initialization cannot substitute a different media handler");
    }
}
struct Fixture {
    Writer w;
    u32 tfhd{}, tfdt{}, trun{}, trun2{}, mfhd{}, mdat{}, span{};
};
Fixture fragment(bool second_offset = true, bool absolute_base = false, bool wide_mdat = false) noexcept {
    Fixture f{}; auto& w = f.w;
    const u32 moof = w.begin("moof");
    f.mfhd = w.begin("mfhd"); w.word(0); w.word(7); w.end(f.mfhd);
    const u32 traf = w.begin("traf");
    f.tfhd = w.begin("tfhd"); w.word(absolute_base ? 0x3b : 0x2003a); w.word(7);
    if (absolute_base) { w.word(0); w.word(1000); }
    w.word(1); w.word(100); w.word(4); w.word(0); w.end(f.tfhd);
    f.tfdt = w.begin("tfdt"); w.word(0x01000000); w.word(0); w.word(1000); w.end(f.tfdt);
    f.trun = w.begin("trun"); w.word(0x01000f01); w.word(3); const u32 offset = w.size; w.word(0);
    w.word(100); w.word(4); w.word(0); w.word(static_cast<u32>(-20));
    w.word(110); w.word(6); w.word(0x10000); w.word(30);
    w.word(90); w.word(5); w.word(0); w.word(0); w.end(f.trun);
    f.trun2 = w.begin("trun"); w.word(second_offset ? 5 : 4); w.word(2);
    const u32 second = w.size; if (second_offset) w.word(0);
    w.word(0x10000); w.end(f.trun2);
    w.end(traf); w.end(moof);
    f.mdat = w.size;
    const u32 payload = w.size + (wide_mdat ? 16 : 8);
    byte_store_be32(w.data + offset, payload);
    if (second_offset) byte_store_be32(w.data + second, payload + 17);
    w.word(wide_mdat ? 1 : second_offset ? 33 : 31); w.word(0x6d646174);
    if (wide_mdat) { w.word(0); w.word(second_offset ? 41 : 39); }
    f.span = w.size + (second_offset ? 25 : 23);
    return f;
}
void run() noexcept {
    using E = Mp4DemuxError;
    Writer trex{}; auto at = trex.begin("trex");
    trex.word(0); trex.word(7); trex.word(1); trex.word(33); trex.word(3); trex.word(0); trex.end(at);
    Mp4FragmentDefaults defaults{};
    check(mp4_fragment_defaults(trex.view(), &defaults) == E::none && defaults.track_id == 7 && defaults.duration == 33,
          "fragment defaults retain the actual track identity and sample defaults");
    const auto saved_defaults = defaults;
    byte_store_be32(trex.data + 16, 2);
    check(mp4_fragment_defaults(trex.view(), &defaults) == E::unsupported &&
          bytes_equal(&defaults, &saved_defaults, sizeof(defaults)), "description switches refuse transactionally");
    const bool variants[]{false, true};
    for (bool second_offset : variants) {
        auto f = fragment(second_offset);
        Mp4Fragment cursor{};
        check(mp4_fragment_initialize(f.w.view(), 1000, f.span, defaults, &cursor) == E::none &&
              cursor.count == 5 && cursor.run_count == 2 && cursor.duration == 500 && cursor.first_time == 1000,
              "fragment initializes from metadata only, without resident sample payload or sample index allocation");
        const u64 times[]{1000, 1100, 1210, 1300, 1400};
        const i64 presentation[]{980, 1130, 1210, 1300, 1400};
        const u32 sizes[]{4, 6, 5, 4, 4}, offsets[]{0, 4, 10, second_offset ? 17u : 15u, second_offset ? 21u : 19u};
        const bool sync[]{true, false, true, false, true};
        for (u32 pass = 0; pass < 2; ++pass) {
            for (u32 i = 0; i < 5; ++i) {
                Mp4FragmentSample sample{};
                check(mp4_fragment_next(&cursor, &sample) == E::none && sample.index == i &&
                      sample.decode_time == times[i] && sample.presentation_time == presentation[i] &&
                      sample.offset == 1000 + f.mdat + 8 + offsets[i] && sample.bytes == sizes[i] && sample.sync == sync[i],
                      "fragment cursor preserves signed composition, explicit/default durations, sizes and first flags");
            }
            const auto before = cursor;
            Mp4FragmentSample sample{77}; const auto old = sample;
            check(mp4_fragment_next(&cursor, &sample) == E::end_of_stream &&
                  bytes_equal(&old, &sample, sizeof(sample)) && bytes_equal(&before, &cursor, sizeof(cursor)),
                  "fragment EOF does not consume or fabricate another sample");
            mp4_fragment_reset(&cursor);
        }
    }
    auto fixture = fragment();
    const auto wide = fragment(true, true, true);
    Mp4Fragment wide_cursor{}; Mp4FragmentSample wide_sample{};
    check(mp4_fragment_initialize(wide.w.view(), 1000, wide.span, defaults, &wide_cursor) == E::none &&
          mp4_fragment_next(&wide_cursor, &wide_sample) == E::none &&
          wide_sample.offset == 1000 + wide.mdat + 16 && wide_sample.decode_time == 1000,
          "explicit absolute data base and 64-bit mdat header preserve the sample range");
    Mp4Fragment cursor{};
    mp4_fragment_initialize(fixture.w.view(), 1000, fixture.span, defaults, &cursor);
    const auto saved = cursor;
    for (u32 n = 0; n < fixture.w.size; ++n) {
        check(mp4_fragment_initialize({fixture.w.data, n}, 1000, fixture.span, defaults, &cursor) != E::none &&
              bytes_equal(&saved, &cursor, sizeof(cursor)), "every truncated metadata/header prefix preserves cursor");
    }
    const auto reject = [&](Fixture f, u32 offset, u32 value, E expected) noexcept {
        byte_store_be32(f.w.data + offset, value);
        check(mp4_fragment_initialize(f.w.view(), 1000, f.span, defaults, &cursor) == expected &&
              bytes_equal(&saved, &cursor, sizeof(cursor)), "invalid fragment cannot replace live cursor");
    };
    reject(fixture, fixture.tfhd + 12, 8, E::malformed); // Track mismatch.
    reject(fixture, fixture.tfhd + 16, 2, E::unsupported);
    reject(fixture, fixture.tfdt + 8, 2, E::unsupported);
    reject(fixture, fixture.tfdt + 12, 0x80000000, E::malformed);
    reject(fixture, fixture.trun + 12, 65537, E::malformed);
    reject(fixture, fixture.trun + 16, 0, E::malformed); // Sample points into metadata.
    reject(fixture, fixture.trun + 24, 1000, E::malformed); // Payload overrun.
    reject(fixture, fixture.trun + 20, 0, E::malformed); // Zero duration.
    reject(fixture, fixture.trun2 + 16, fixture.mdat + 8, E::malformed); // Overlapping runs.
    reject(fixture, fixture.trun2 + 4, 0x73656e63, E::unsupported); // senc.
    reject(fixture, fixture.mdat, 8, E::malformed);
    reject(fixture, fixture.trun + 8, 0x01000f05, E::malformed); // Conflicting sample flags.
    for (u32 position = 0; position < fixture.w.size; ++position) {
        auto mutated = fixture;
        mutated.w.data[position] ^= 0x80;
        auto candidate = saved;
        const auto status = mp4_fragment_initialize(mutated.w.view(), 1000, mutated.span, defaults, &candidate);
        if (status != E::none) {
            check(bytes_equal(&candidate, &saved, sizeof(candidate)), "mutated metadata failures are transactional");
            continue;
        }
        u64 previous = 1000 + mutated.mdat + 8, time = candidate.first_time;
        for (u32 n = 0; n < candidate.count; ++n) {
            Mp4FragmentSample sample{};
            const auto result = mp4_fragment_next(&candidate, &sample);
            check(result == E::none && sample.index == n && sample.offset >= previous &&
                  sample.offset + sample.bytes <= 1000 + mutated.span && sample.decode_time == time &&
                  sample.duration && sample.bytes, "accepted mutated metadata preserves bounded ordered sample ranges and clock");
            if (result != E::none) break;
            previous = sample.offset + sample.bytes; time += sample.duration;
        }
    }
    for (u32 version = 0; version < 2; ++version) {
        Writer w{}; at = w.begin("sidx"); w.word(version << 24); w.word(7); w.word(1000);
        if (version) w.word(0); w.word(1000);
        if (version) w.word(0); w.word(4);
        w.word(2); const u32 rows = w.size;
        w.word(1000); w.word(500); w.word(0x90000000);
        w.word(1000); w.word(500); w.word(0); w.end(at);
        const u64 source = version ? 0x100000000ull : 20;
        const u64 first = source + w.size + 4;
        Mp4FragmentIndex index{};
        check(mp4_fragment_index_initialize(w.view(), source, first + 2000, &index) == E::none &&
              index.count == 2 && index.duration == 1000 && index.first_time == 1000 && index.timescale == 1000,
              "flat sidx bounds exact track ticks and 32/64-bit absolute byte offsets");
        Mp4FragmentRange range{};
        check(mp4_fragment_index_range(index, 0, &range) && range.offset == first && range.bytes == 1000 &&
              mp4_fragment_index_seek(index, 1500, &range) && range.offset == first + 1000 && range.index == 1,
              "sidx lookup finds the containing segment");
        const auto previous = range; const auto old = index;
        check(!mp4_fragment_index_seek(index, 2000, &range) && !mp4_fragment_index_seek(index, 999, &range) &&
              !mp4_fragment_index_range(index, 2, &range) && bytes_equal(&range, &previous, sizeof(range)),
              "index endpoint and out-of-range lookups leave output unchanged");
        byte_store_be32(w.data + rows, 0x800003e8);
        check(mp4_fragment_index_initialize(w.view(), source, first + 2000, &index) == E::unsupported &&
              bytes_equal(&index, &old, sizeof(index)), "hierarchical references cannot be mistaken for media bytes");
        byte_store_be32(w.data + rows, 1000);
        check(mp4_fragment_index_initialize(w.view(), source, first + 1999, &index) == E::malformed &&
              bytes_equal(&index, &old, sizeof(index)), "index cannot reference bytes outside the fetched entity");
    }
}
}
}
extern "C" __declspec(noreturn) void WINAPI maicord_mp4_fragment_entry() noexcept {
    maicord::run(); maicord::track_tests();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
