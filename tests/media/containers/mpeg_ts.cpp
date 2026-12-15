#include "maicord/media/containers/mpeg_ts.hpp"
#include "maicord/media/containers/mpeg_ts_codec.hpp"
#include "maicord/media/containers/mpeg_ts_segment_store.hpp"
#include "maicord/media/containers/mp4_fragment_source.hpp"
#include "maicord/media/video/h264_parameters.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/test_check.hpp"
#include "../../support/h264_stream_fixture.hpp"

namespace maicord {
namespace {
using E = MpegTsError;
struct Bytes {
    u8 data[4096]{}; u32 size{};
    void byte(u8 value) noexcept { data[size++] = value; }
    void add(ConstSlice<u8> b) noexcept { copy_bytes(data + size, b.data, b.count); size += b.count; }
    ConstSlice<u8> view() const noexcept { return {data, size}; }
};
void checksum(Bytes& b) noexcept {
    const u32 length = b.size + 4 - 3;
    b.data[1] = static_cast<u8>(176 | (length >> 8)); b.data[2] = static_cast<u8>(length);
    u32 value = 0xffffffff;
    for (u32 i = 0; i < b.size; ++i) {
        value ^= u32{b.data[i]} << 24;
        for (u32 j = 0; j < 8; ++j) value = (value << 1) ^ ((value & 0x80000000) ? 0x04c11db7u : 0);
    }
    for (i32 shift = 24; shift >= 0; shift -= 8) b.byte(static_cast<u8>(value >> shift));
}
Bytes pat(bool two = false) noexcept {
    Bytes b{}; const u8 h[]{0,176,0,0,1,193,0,0,0,1,240,0}; b.add({h,sizeof(h)});
    if (two) { const u8 p[]{0,2,240,1}; b.add({p,4}); }
    checksum(b); return b;
}
Bytes pmt(bool encrypted = false) noexcept {
    Bytes b{}; const u8 h[]{2,176,0,0,1,193,0,0,225,1,240,0,27,225,1,240,0,15,225,0,240,0}; b.add({h,sizeof(h)});
    if (encrypted) { b.data[21] = 2; b.byte(9); b.byte(0); }
    checksum(b); return b;
}
void packet(Bytes& b, u16 pid, u8 cc, bool start, ConstSlice<u8> payload, u8 flags = 0) noexcept {
    const u32 at = b.size; for (u32 i = 0; i < 188; ++i) b.byte(255);
    auto* p = b.data + at; p[0] = 71; p[1] = static_cast<u8>((pid >> 8) | (start ? 64 : 0)); p[2] = static_cast<u8>(pid);
    p[3] = static_cast<u8>(cc | (!payload.count ? 32 : payload.count == 184 ? 16 : 48));
    const u32 offset = 188 - payload.count;
    if (offset > 4) { p[4] = static_cast<u8>(offset - 5); if (offset > 5) p[5] = flags; }
    if (flags & 16) { for (u32 i = 6; i < 12; ++i) p[i] = 0; p[10] = 126; }
    copy_bytes(p + offset, payload.data, payload.count);
}
void psi(Bytes& b, u16 pid, const Bytes& table, bool split = false) noexcept {
    u8 payload[184]{}; payload[0] = 0;
    const u32 first = split ? 7 : table.size;
    copy_bytes(payload + 1, table.data, first); packet(b, pid, 0, true, {payload, first + 1});
    if (split) packet(b, pid, 1, false, {table.data + first, table.size - first});
}
void stamp(Bytes& b, u64 value, u8 prefix) noexcept {
    b.byte(static_cast<u8>(prefix | ((value >> 29) & 14) | 1)); b.byte(static_cast<u8>(value >> 22));
    b.byte(static_cast<u8>((value >> 14) | 1)); b.byte(static_cast<u8>(value >> 7)); b.byte(static_cast<u8>((value << 1) | 1));
}
Bytes pes(u64 pts, u64 dts, u32 payload = 250, bool audio = false) noexcept {
    Bytes b{}; const u8 h[]{0,0,1,224,0,0,128,192,10}; b.add({h,sizeof(h)});
    if (audio) b.data[3] = 192;
    stamp(b, pts, 48); stamp(b, dts, 16);
    for (u32 i = 0; i < payload; ++i) b.byte(static_cast<u8>(i));
    if (audio) { b.data[4] = static_cast<u8>((b.size - 6) >> 8); b.data[5] = static_cast<u8>(b.size - 6); }
    return b;
}
Bytes fixture(bool split = false) noexcept {
    Bytes b{}; psi(b,0,pat(),split); psi(b,4096,pmt(),split);
    const auto a = pes(93000,90000), z = pes(96000,93000,12);
    packet(b,257,15,true,{a.data,100},80);
    packet(b,257,0,false,{a.data+100,a.size-100});
    packet(b,257,1,true,z.view()); return b;
}
void run() noexcept {
    auto bytes = fixture(); MpegTsProgram program{};
    check(mpeg_ts_program(bytes.view(), &program) == E::none && program.number == 1 && program.pmt_pid == 4096 &&
        program.pcr_pid == 257 && program.video_pid == 257 && program.audio_pid == 256, "clear single-program AVC/AAC selection");
    const auto split = fixture(true);
    check(mpeg_ts_program(split.view(), &program) == E::none, "split PAT and PMT assemble with validated CRC and continuity");
    Bytes audio_first{}; audio_first.add({bytes.data,2*188}); const auto early = pes(90000,90000,10,true);
    packet(audio_first,256,0,true,early.view()); audio_first.add({bytes.data+2*188,3*188});
    check(mpeg_ts_program(audio_first.view(),&program) == E::none,
        "Twitch audio may precede the video PID's first PCR within a complete segment");
    MpegTsReader reader{bytes.view(),0,~u32{0},257}; MpegTsPes result{}; u8 storage[1024]{};
    check(mpeg_ts_next(&reader,{storage,sizeof(storage)},&result) == E::none && result.pts == 93000 && result.dts == 90000 &&
        result.payload.count == 250 && result.payload.data[249] == 249 && reader.offset == 4 * 188,
        "PES spans transport packets and preserves independent DTS/PTS plus exact payload bytes");
    check(mpeg_ts_next(&reader,{storage,sizeof(storage)},&result) == E::none && result.pts == 96000 && result.payload.count == 12,
        "following PES starts at the retained lookahead packet");
    const auto saved = reader; const auto output = result;
    check(mpeg_ts_next(&reader,{storage,sizeof(storage)},&result) == E::end_of_stream &&
        bytes_equal(&saved,&reader,sizeof(reader)) && bytes_equal(&output,&result,sizeof(result)), "EOF preserves cursor and result");
    const auto reject = [&](Bytes bad, E expected, const char* name) noexcept {
        const auto prior = program;
        check(mpeg_ts_program(bad.view(),&program) == expected && bytes_equal(&program,&prior,sizeof(program)), name);
    };
    auto bad = bytes; bad.data[0] = 0; reject(bad,E::malformed,"bad transport sync is rejected transactionally");
    bad = bytes; --bad.size; reject(bad,E::invalid_input,"partial transport packet cannot enter parser");
    bad = bytes; bad.data[1] |= 128; reject(bad,E::malformed,"transport error indicator is rejected");
    bad = bytes; bad.data[3] |= 128; reject(bad,E::unsupported,"scrambled transport is unsupported");
    bad = bytes; bad.data[4] = 184; reject(bad,E::malformed,"adaptation cannot exceed packet bounds");
    bad = bytes; bad.data[187] ^= 1; reject(bad,E::malformed,"PAT CRC corruption is rejected");
    bad = bytes; bad.data[2*188+5] |= 128; reject(bad,E::unsupported,"transport discontinuity requires caller resynchronization");
    Bytes multiple{}; psi(multiple,0,pat(true)); reject(multiple,E::unsupported,"multiple programs are unsupported");
    Bytes protected_stream{}; psi(protected_stream,0,pat()); psi(protected_stream,4096,pmt(true));
    reject(protected_stream,E::unsupported,"conditional-access descriptor is rejected");
    auto no_clock_table=pmt();no_clock_table.size-=4;no_clock_table.data[8]=no_clock_table.data[9]=255;checksum(no_clock_table);
    Bytes no_clock{};psi(no_clock,0,pat());psi(no_clock,4096,no_clock_table);
    const auto clocked_payload=pes(93000,90000,32);packet(no_clock,257,0,true,clocked_payload.view());
    MpegTsProgram no_clock_program{};
    check(mpeg_ts_program(no_clock.view(),&no_clock_program)==E::none && no_clock_program.pcr_pid==kMpegTsNoPid,
        "a track may explicitly omit PCR while preserving its PES timing");
    const u32 stuffing_at=no_clock.size;packet(no_clock,257,1,false,{});no_clock.data[stuffing_at+3]|=16;
    MpegTsReader padded{no_clock.view(),0,~u32{0},257};MpegTsPes padded_pes{};
    check(mpeg_ts_program(no_clock.view(),&no_clock_program)==E::none &&
        mpeg_ts_next(&padded,{storage,sizeof(storage)},&padded_pes)==E::none && padded_pes.payload.count==32 &&
        padded_pes.pts==93000 && padded_pes.dts==90000,
        "empty payload-marked trailing stuffing advances continuity without extending PES bytes");
    no_clock.data[stuffing_at+1]|=64;
    check(mpeg_ts_program(no_clock.view(),&no_clock_program)==E::malformed,
        "an empty stuffing packet cannot claim to start a PES");
    Bytes missing_clock{};psi(missing_clock,0,pat());psi(missing_clock,4096,pmt());packet(missing_clock,257,0,true,clocked_payload.view());
    reject(missing_clock,E::malformed,"a declared PCR still must be supplied");
    const auto reject_pes = [&](Bytes bad, u32 capacity, E expected, const char* name) noexcept {
        MpegTsReader r{bad.view(),0,~u32{0},257}; const auto old = r; MpegTsPes p{}; const auto before = p;
        check(mpeg_ts_next(&r,{storage,capacity},&p) == expected && bytes_equal(&r,&old,sizeof(r)) &&
            bytes_equal(&p,&before,sizeof(p)), name);
    };
    reject_pes(bytes,32,E::capacity,"insufficient output space preserves the PES cursor");
    bad = bytes; bad.data[3*188+3] = 50; reject_pes(bad,sizeof(storage),E::malformed,"missing continuation packet is rejected");
    bad = bytes; bad.data[2*188+88+9] &= 254; reject_pes(bad,sizeof(storage),E::malformed,"PTS marker bit is required");
    bad = bytes; bad.data[2*188+88+7] = 64; reject_pes(bad,sizeof(storage),E::malformed,"DTS without PTS is invalid");
    bad = bytes; bad.data[2*188+88+8] = 255; reject_pes(bad,sizeof(storage),E::malformed,"truncated PES optional header is rejected");
    Bytes duplicate{}; duplicate.add({bytes.data,3*188}); duplicate.add({bytes.data+2*188,188}); duplicate.add({bytes.data+3*188,2*188});
    MpegTsReader dup{duplicate.view(),0,~u32{0},257};
    check(mpeg_ts_next(&dup,{storage,sizeof(storage)},&result) == E::none && result.payload.count == 250,
        "one exact duplicate start packet does not duplicate elementary payload");
    duplicate.data[3*188+6] = 1; // Legal refreshed PCR inside a duplicate.
    dup = {duplicate.view(),0,~u32{0},257};
    check(mpeg_ts_next(&dup,{storage,sizeof(storage)},&result) == E::none && result.payload.count == 250,
        "duplicate transport packet may carry a refreshed PCR without changing its payload");
    Bytes triple{}; triple.add({duplicate.data,4*188}); triple.add({duplicate.data+3*188,188}); triple.add({duplicate.data+4*188,2*188});
    reject_pes(triple,sizeof(storage),E::malformed,"a third copy of a continuity counter is rejected");
    Bytes adaptation{}; adaptation.add({bytes.data,3*188}); packet(adaptation,257,15,false,{});
    adaptation.add({bytes.data+3*188,2*188}); MpegTsReader adapted{adaptation.view(),0,~u32{0},257};
    check(mpeg_ts_next(&adapted,{storage,sizeof(storage)},&result) == E::none && result.payload.count == 250,
        "adaptation-only packet keeps the previous payload continuity counter");
    adaptation.data[3*188+3] = 32;
    reject_pes(adaptation,sizeof(storage),E::malformed,"adaptation-only packet cannot advance continuity");
    Bytes split_pes{}; split_pes.add({bytes.data,2*188}); const auto short_header = pes(93000,90000,40);
    packet(split_pes,257,0,true,{short_header.data,7},80);
    packet(split_pes,257,1,false,{short_header.data+7,short_header.size-7});
    MpegTsReader header_reader{split_pes.view(),0,~u32{0},257};
    check(mpeg_ts_next(&header_reader,{storage,sizeof(storage)},&result) == E::none && result.pts == 93000 &&
        result.dts == 90000 && result.payload.count == 40, "PES timestamps may span transport packet boundaries");
    constexpr u64 wrap = u64{1} << 33; u64 timestamp = 123;
    check(mpeg_ts_unwrap(5,wrap-10,&timestamp) && timestamp == wrap+5 &&
        mpeg_ts_unwrap(wrap-5,wrap+10,&timestamp) && timestamp == wrap-5,
        "33-bit timestamp rollover maps to the nearest accepted epoch in either direction");
    timestamp = 123;
    check(!mpeg_ts_unwrap(wrap,0,&timestamp) && !mpeg_ts_unwrap(wrap/2,0,&timestamp) &&
        !mpeg_ts_unwrap(wrap-1,0,&timestamp) && !mpeg_ts_unwrap(1,~u64{0},&timestamp) && timestamp == 123,
        "invalid ambiguous negative and overflowing timestamp mappings preserve output");
}
void codecs() noexcept {
    const u8 encoded[]{255,241,76,128,1,95,252,11,22,33,255,241,76,128,1,31,252,44};
    MpegTsAacFrame frame{};
    check(mpeg_ts_aac_frame({encoded,sizeof(encoded)},&frame)==E::none && frame.bytes==10 &&
        frame.payload.count==3 && frame.payload.data==encoded+7 && frame.sample_rate==48000 && frame.channels==2 &&
        frame.configuration[0]==17 && frame.configuration[1]==144,
        "ADTS frame borrows raw AAC and derives native stereo48k ASC");
    const u8 low_rate[]{255,241,92,64,1,95,252,11,22,33};
    MpegTsAacFrame implicit{};
    check(mpeg_ts_aac_frame({low_rate,sizeof(low_rate)},&implicit)==E::none && implicit.configuration[0]==19 &&
        implicit.configuration[1]==136 && implicit.sample_rate==44100 && implicit.channels==2 &&
        implicit.frames_per_packet==2048 && frame.frames_per_packet==1024,
        "a mono 22.05 kHz ADTS frame is implicit HE-AAC: 44.1 kHz stereo output of 2048 frames per packet");
    check(mpeg_ts_aac_frame({encoded+frame.bytes,static_cast<u32>(sizeof(encoded)-frame.bytes)},&frame)==E::none && frame.bytes==8 &&
        frame.payload.count==1 && frame.payload.data[0]==44, "multiple ADTS frames in one PES are split at their declared lengths");
    const auto saved=frame; u8 invalid[sizeof(encoded)];
    const auto reject=[&](u32 index,u8 value,E error,const char* label) noexcept {
        copy_bytes(invalid,encoded,sizeof(encoded)); invalid[index]=value;
        check(mpeg_ts_aac_frame({invalid,sizeof(invalid)},&frame)==error && bytes_equal(&frame,&saved,sizeof(frame)),label);
    };
    reject(0,0,E::malformed,"ADTS sync required"); reject(1,243,E::malformed,"ADTS layer must be zero");
    reject(1,240,E::unsupported,"CRC-bearing ADTS is explicit unsupported");
    reject(2,12,E::unsupported,"AAC Main cannot be mislabeled as AAC-LC");
    reject(2,116,E::unsupported,"reserved ADTS frequency rejected");
    reject(3,0,E::unsupported,"ADTS PCE channel layout unsupported");
    reject(6,253,E::unsupported,"multiple raw blocks require a different clock path");
    reject(4,255,E::malformed,"ADTS length cannot exceed PES payload");
    check(mpeg_ts_aac_frame({encoded,6},&frame)==E::malformed && bytes_equal(&frame,&saved,sizeof(frame)),
        "truncated ADTS header preserves output");
    u8 raw[2048]{}, bits_data[2048]{}, packed[2048]{};
    h264_fixture::Output generated{raw,sizeof(raw),0,true}; h264_fixture::Bits bits{bits_data,sizeof(bits_data),0,true};
    h264_fixture::Sps sps{0,66,1,1,0,1,true,0,0,31}; h264_fixture::Pps pps{};
    h264_fixture::write_sps(&generated,&bits,sps); h264_fixture::write_pps(&generated,&bits,pps);
    const u32 headers=generated.count;
    h264_fixture::write_idr(&generated,&bits,sps,pps,1,0,1,false);
    MpegTsAvcConfiguration configuration{}; u32 count=0; H264Sps parsed_sps{}; H264Pps parsed_pps{};
    check(generated.ok && mpeg_ts_avc_configuration({raw,generated.count},&configuration)==E::none &&
        h264_select_parameters({configuration.bytes,configuration.count},0,&parsed_sps,&parsed_pps)==H264Error::none &&
        configuration.width==16 && configuration.height==16,
        "Annex B SPS/PPS become validated native AVC configuration without parameter tables");
    check(mpeg_ts_avc_sample({raw,generated.count},{packed,sizeof(packed)},&count)==E::none && count,
        "Annex B access unit converts to existing four-byte AVC lengths");
    H264NalCursor cursor{{packed,count},0,4}; u32 nals=0; bool idr=false;
    for (;;) { const auto nal=h264_next_nal(&cursor); if(nal.error==H264Error::end) break;
        if(nal.error!=H264Error::none) {check(false,"converted NAL boundary");break;} ++nals; idr=idr||nal.type==5; }
    check(nals==4 && idr,"all original SPS PPS AUD and IDR NALs survive repacking");
    u8 compacted[4096]{}; copy_bytes(compacted+512,raw,generated.count); u32 compacted_count{};
    check(mpeg_ts_avc_sample({compacted+512,generated.count},{compacted,sizeof(compacted)},&compacted_count)==E::none &&
        compacted_count==count && bytes_equal(compacted,packed,count),"bounded in-place AVC compaction preserves every converted byte");
    const u32 prior=count;
    check(mpeg_ts_avc_sample({raw,generated.count},{packed,4},&count)==E::capacity && count==prior &&
        mpeg_ts_avc_sample({raw,headers},{packed,sizeof(packed)},&count)==E::malformed && count==prior,
        "AVC repacking rejects capacity and header-only units without publishing a new byte count");
    h264_fixture::write_aud(&generated,&bits,true);
    check(mpeg_ts_avc_sample({raw,generated.count},{packed,sizeof(packed)},&count)==E::unsupported && count==prior,
        "a PES containing a second access unit is not silently assigned one timestamp");
    const auto old_configuration=configuration;
    ++sps.width_mbs; h264_fixture::write_sps(&generated,&bits,sps);
    check(mpeg_ts_avc_configuration({raw,generated.count},&configuration)==E::unsupported &&
        bytes_equal(&configuration,&old_configuration,sizeof(configuration)),
        "conflicting parameter sets preserve the retained decoder configuration");
}
Bytes packed_audio(u64 timestamp,u8 version=3) noexcept {
    Bytes b{};const u8 header[]{'I','D','3',version,0,0,0,0,0,0,'P','R','I','V',0,0,0,0,0,0};b.add({header,sizeof(header)});
    constexpr char owner[]="com.apple.streaming.transportStreamTimestamp";
    b.add({reinterpret_cast<const u8*>(owner),sizeof(owner)});
    for(i32 shift=56;shift>=0;shift-=8) b.byte(static_cast<u8>(timestamp>>shift));
    b.data[9]=static_cast<u8>(b.size-10);b.data[17]=static_cast<u8>(b.size-20);
    const u8 aac[]{255,241,76,128,1,95,252,11,22,33,255,241,76,128,1,31,252,44};b.add({aac,sizeof(aac)});return b;
}
void packed_audio_tests() noexcept {
    constexpr u64 wrap=u64{1}<<33;
    auto bytes=packed_audio(wrap-1000);PackedAudioSegment segment{};
    check(packed_aac_segment(bytes.view(),&segment)==E::none && segment.timestamp==wrap-1000 && segment.payload.count==18,
        "HLS packed AAC obtains its real 33-bit timestamp and borrows ADTS after ID3");
    auto version4=packed_audio(90000,4);
    check(packed_aac_segment(version4.view(),&segment)==E::none && segment.timestamp==90000,
        "ID3v2.4 synchsafe frame lengths retain the same packed audio contract");
    const auto saved=segment;
    const auto reject=[&](Bytes bad,E error,const char* label) noexcept {
        check(packed_aac_segment(bad.view(),&segment)==error && bytes_equal(&segment,&saved,sizeof(segment)),label);
    };
    auto bad=bytes;bad.data[6]=128;reject(bad,E::malformed,"invalid ID3 synchsafe sizes preserve output");
    bad=bytes;bad.data[5]=128;reject(bad,E::unsupported,"unsynchronized ID3 cannot silently alter audio or timestamp bytes");
    bad=bytes;bad.data[18]=1;reject(bad,E::unsupported,"ID3 frame transformations are explicit unsupported");
    bad=bytes;bad.data[20]='x';reject(bad,E::malformed,"packed audio requires the standard timestamp owner");
    bad=packed_audio(wrap);reject(bad,E::malformed,"packed timestamp upper31 bits must be zero");
    bad=bytes;const u32 tag_end=10+bad.data[9],frame_bytes=tag_end-10;
    copy_bytes(bad.data+tag_end+frame_bytes,bad.data+tag_end,bad.size-tag_end);
    copy_bytes(bad.data+tag_end,bad.data+10,frame_bytes);bad.size+=frame_bytes;
    bad.data[9]=static_cast<u8>(bad.data[9]+frame_bytes);
    reject(bad,E::malformed,"duplicate packed timestamps cannot create an ambiguous audio clock");
    for(u32 i=1;i<bytes.size-18+7;++i) {
        bad=bytes;bad.size=i;reject(bad,E::malformed,"truncated ID3 timestamp or first ADTS frame is never published");
    }
    using D=Mp4DemuxError;Mp4SegmentStore store{};Mp4FragmentSource source{};Mp4FragmentPacket packet{};
    check(mpeg_ts_segment_store_initialize(&store,bytes.view(),true,2,42667)==D::none && store.track.sample_rate==48000 &&
        store.track.channels==2 && store.received_count==1 && store.initialization.committed==65536,
        "packed audio uses the existing bounded sample store and one configuration allocation");
    check(mp4_fragment_source_initialize_segments(&store,&source)==D::none && mp4_fragment_source_peek(&source,&packet)==D::none &&
        packet.bytes.count==3 && packet.bytes.data[0]==11 && packet.sample.duration==1024,
        "packed ADTS headers and ID3 metadata do not reach the AAC decoder payload");
    mp4_fragment_source_release(&source);mp4_segment_store_release(&store);
}
void split_video_units() noexcept {
    u8 raw[1024]{}, bits_data[512]{}, packed[1024]{};
    h264_fixture::Output generated{raw,sizeof(raw),0,true};
    h264_fixture::Bits bits{bits_data,sizeof(bits_data),0,true};
    h264_fixture::Sps sps{0,66,1,1,0,1,true,0,0,31};h264_fixture::Pps pps{};
    h264_fixture::write_idr(&generated,&bits,sps,pps,1,0,1,true);
    u32 expected{};
    check(mpeg_ts_avc_sample({raw,generated.count},{packed,sizeof(packed)},&expected)==E::none,
          "split video fixture has a complete AVC access unit");
    constexpr u32 carries[]{1,7,15};
    for(u32 carry : carries) {
        Bytes transport{};psi(transport,0,pat());psi(transport,4096,pmt());packet(transport,257,15,false,{},16);
        u8 counter=0;
        for(u32 i=0;i<2;++i) {
            auto unit=pes(93000+i*3000,90000+i*3000,0);
            if(i) unit.add({raw+generated.count-carry,carry});
            unit.add({raw,generated.count-(i?0:carry)});
            for(u32 at=0;at<unit.size;) {
                const auto n=minimum(184u,unit.size-at);packet(transport,257,counter,at==0,{unit.data+at,n});
                counter=static_cast<u8>((counter+1)&15);at+=n;
            }
        }
        Mp4SegmentStore store{};
        const auto error=mpeg_ts_segment_store_initialize(&store,transport.view(),false,1,66667);
        const auto* slot=mp4_segment_store_find(store,0);
        bool valid=error==Mp4DemuxError::none && slot && slot->media.samples==2;
        if(valid) {
            auto cursor=slot->media.fragment;Mp4FragmentSample sample{};
            for(u32 i=0;i<2;++i)
                valid=valid && mp4_fragment_next(&cursor,&sample)==Mp4DemuxError::none && sample.bytes==expected &&
                    bytes_equal(slot->storage.base+sample.offset,packed,expected) && sample.duration==3000 &&
                    sample.presentation_time-static_cast<i64>(sample.decode_time)==3000;
        }
        check(valid,"AVC frames spanning PES packets preserve complete bytes and each access unit's DTS/PTS");
        mp4_segment_store_release(&store);
    }
}
void store_expansion() noexcept {
    // Three-byte start codes grow by one byte per NAL. Enough short filler
    // units make the converted samples larger than their transport container.
    ReservedBytes input{};
    if(!reserved_bytes_initialize(&input,1024*1024) || !reserved_bytes_commit(&input,1024*1024)) {
        check(false,"transport expansion fixture allocation"); reserved_bytes_release(&input); return;
    }
    u8 raw[4096]{},bits_data[2048]{},packed[4096]{};
    h264_fixture::Output generated{raw,sizeof(raw),0,true}; h264_fixture::Bits bits{bits_data,sizeof(bits_data),0,true};
    h264_fixture::Sps sps{0,66,1,1,0,1,true,0,0,31}; h264_fixture::Pps pps{};
    h264_fixture::write_sps(&generated,&bits,sps); h264_fixture::write_pps(&generated,&bits,pps);
    h264_fixture::write_idr(&generated,&bits,sps,pps,1,0,1,false);
    const u8 filler[]{0,0,1,12,128};
    for(u32 i=0;i<500;++i) {copy_bytes(raw+generated.count,filler,sizeof(filler));generated.count+=sizeof(filler);}
    u32 sample_bytes{};
    check(generated.ok && mpeg_ts_avc_sample({raw,generated.count},{packed,sizeof(packed)},&sample_bytes)==E::none,
        "transport expansion fixture converts within the bounded NAL count");
    Bytes tables{}; psi(tables,0,pat()); psi(tables,4096,pmt()); packet(tables,257,15,false,{},16);
    copy_bytes(input.base,tables.data,tables.size); u32 length=tables.size; u8 counter=0;
    constexpr u32 frames=256;
    for(u32 i=0;i<frames;++i) {
        auto unit=pes(90000+i*3000,90000+i*3000,0); unit.add({raw,generated.count});
        for(u32 at=0;at<unit.size;) {
            const u32 bytes=minimum(184u,unit.size-at); Bytes transport{};
            packet(transport,257,counter,at==0,{unit.data+at,bytes});counter=static_cast<u8>((counter+1)&15);
            copy_bytes(input.base+length,transport.data,transport.size);length+=transport.size;at+=bytes;
        }
    }
    const u32 initial_commit=(length+1024*16+512+65535)&~65535u;
    const u32 compacted=1024*16+frames*sample_bytes;
    Mp4SegmentStore store{};
    const auto error=mpeg_ts_segment_store_initialize(&store,{input.base,length},false,1,8533333);
    const auto* slot=mp4_segment_store_find(store,0);
    bool valid=error==Mp4DemuxError::none && slot && slot->bytes==compacted && slot->media.samples==frames;
    if(valid) {
        auto cursor=slot->media.fragment; Mp4FragmentSample sample{};u32 count=0;
        while(mp4_fragment_next(&cursor,&sample)==Mp4DemuxError::none) {
            valid=valid && sample.bytes==sample_bytes && bytes_equal(slot->storage.base+sample.offset,packed,sample_bytes);
            ++count;
        }
        valid=valid && count==frames && slot->storage.committed>initial_commit &&
            slot->storage.committed<=compacted+65536+512 && !store.slots[1].storage.base;
    }
    check(valid,"transport store grows only its candidate pages and preserves every expanded sample");
    mp4_segment_store_release(&store);reserved_bytes_release(&input);
}
} // namespace
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_mpeg_ts_entry() noexcept {
    maicord::run(); maicord::codecs(); maicord::packed_audio_tests(); maicord::split_video_units(); maicord::store_expansion();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
