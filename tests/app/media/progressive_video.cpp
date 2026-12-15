// A progressive video's ranged CDN requests: the exact Range header, the answers it takes (an exact Content-Range, no
// multipart body, a whole entity when the server ignores Range), expiry as 403 or 410, and a bounded number of URL
// refreshes, with no refresh loop for a source that cannot be refreshed.
#include "maicord/app/media/progressive_video_fetch.hpp"
#include "maicord/media/core/progressive_source.hpp"
#include "maicord/protocol/media/cdn_http.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
constexpr u32 kSampleCount = 60;
constexpr u32 kSamplesPerChunk = 5;
constexpr u32 kGop = 10;
constexpr u64 kNow = 1'700'000'000ull;

struct Fixture {
    u8* bytes;
    u32 count;
    u32 capacity;
    u32 sample_bytes;
    u32 stco_entries;
    u32 mdat_payload;
    bool ok;
};

void put_u8(Fixture* f, u8 value) noexcept {
    if (!f->ok || f->count >= f->capacity) {
        f->ok = false;
        return;
    }
    f->bytes[f->count++] = value;
}
void put_u32(Fixture* f, u32 value) noexcept {
    for (u32 i = 0; i < 4; ++i) put_u8(f, static_cast<u8>(value >> (24 - 8 * i)));
}
template <u32 N> void put_u32(Fixture* f, const u32 (&values)[N]) noexcept {
    for (u32 value : values) put_u32(f, value);
}
void patch_u32(Fixture* f, u32 at, u32 value) noexcept {
    for (u32 i = 0; i < 4; ++i) f->bytes[at + i] = static_cast<u8>(value >> (24 - 8 * i));
}
u32 begin_box(Fixture* f, const char* type) noexcept {
    const u32 at = f->count;
    put_u32(f, 0);
    for (u32 i = 0; i < 4; ++i) put_u8(f, static_cast<u8>(type[i]));
    return at;
}
void end_box(Fixture* f, u32 at) noexcept {
    if (f->ok) patch_u32(f, at, f->count - at);
}
u8 payload_byte(u32 sample, u32 index) noexcept { return static_cast<u8>(sample * 31u + index * 7u + 3u); }
void put_moov(Fixture* f) noexcept {
    const u32 moov = begin_box(f, "moov");
    const u32 trak = begin_box(f, "trak");
    const u32 mdia = begin_box(f, "mdia");
    const u32 mdhd = begin_box(f, "mdhd");
    put_u32(f, {0, 0, 0, 1'000, kSampleCount * 100, 0});
    end_box(f, mdhd);
    const u32 hdlr = begin_box(f, "hdlr");
    put_u32(f, {0, 0, 0x76696465u});
    end_box(f, hdlr);
    const u32 minf = begin_box(f, "minf");
    const u32 stbl = begin_box(f, "stbl");
    const u32 stsd = begin_box(f, "stsd");
    put_u32(f, {0, 1});
    const u32 avc1 = begin_box(f, "avc1");
    for (u32 i = 0; i < 78; ++i) put_u8(f, i == 25 || i == 27 ? 16 : 0);
    const u32 avcc = begin_box(f, "avcC");
    constexpr u8 configuration[]{1, 66, 0, 30, 0xff, 0xe1, 0, 2, 0x67, 0, 1, 0, 2, 0x68, 0};
    for (u8 value : configuration) put_u8(f, value);
    end_box(f, avcc);
    end_box(f, avc1);
    end_box(f, stsd);
    const u32 stts = begin_box(f, "stts");
    put_u32(f, {0, 1, kSampleCount, 100});
    end_box(f, stts);
    const u32 stsc = begin_box(f, "stsc");
    put_u32(f, {0, 1, 1, kSamplesPerChunk, 1});
    end_box(f, stsc);
    const u32 stsz = begin_box(f, "stsz");
    put_u32(f, {0, 0, kSampleCount});
    for (u32 i = 0; i < kSampleCount; ++i) put_u32(f, f->sample_bytes);
    end_box(f, stsz);
    const u32 stco = begin_box(f, "stco");
    put_u32(f, {0, kSampleCount / kSamplesPerChunk});
    f->stco_entries = f->count;
    for (u32 i = 0; i < kSampleCount / kSamplesPerChunk; ++i) put_u32(f, 0);
    end_box(f, stco);
    const u32 stss = begin_box(f, "stss");
    put_u32(f, {0, kSampleCount / kGop});
    for (u32 i = 0; i < kSampleCount; i += kGop) put_u32(f, i + 1);
    end_box(f, stss);
    end_box(f, stbl);
    end_box(f, minf);
    end_box(f, mdia);
    end_box(f, trak);
    end_box(f, moov);
}
void put_mdat(Fixture* f) noexcept {
    const u32 mdat = begin_box(f, "mdat");
    f->mdat_payload = f->count;
    for (u32 s = 0; s < kSampleCount; ++s) {
        put_u32(f, f->sample_bytes - 4);
        put_u8(f, s % kGop == 0 ? u8{0x65} : u8{0x41});
        for (u32 i = 5; i < f->sample_bytes && f->ok; ++i) f->bytes[f->count++] = payload_byte(s, i);
    }
    end_box(f, mdat);
}
// ftyp, then moov and mdat in either order; one avc1 track, ten GOPs.
bool build(Fixture* f, u32 sample_bytes, bool moov_at_end) noexcept {
    const u32 capacity = 4096 + kSampleCount * (sample_bytes + 8);
    *f = {};
    f->bytes = static_cast<u8*>(VirtualAlloc(nullptr, capacity, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    f->capacity = capacity;
    f->sample_bytes = sample_bytes;
    f->ok = f->bytes != nullptr;
    const u32 ftyp = begin_box(f, "ftyp");
    put_u32(f, {0x69736f6du, 0x200u});
    end_box(f, ftyp);
    if (moov_at_end) {
        put_mdat(f);
        put_moov(f);
    } else {
        put_moov(f);
        put_mdat(f);
    }
    for (u32 i = 0; f->ok && i < kSampleCount / kSamplesPerChunk; ++i)
        patch_u32(f, f->stco_entries + i * 4, f->mdat_payload + i * kSamplesPerChunk * sample_bytes);
    return f->ok;
}
void release(Fixture* f) noexcept {
    if (f->bytes) VirtualFree(f->bytes, 0, MEM_RELEASE);
    *f = {};
}

u32 put_text(char* out, u32 at, const char* text) noexcept {
    while (*text) out[at++] = *text++;
    return at;
}
u32 put_number(char* out, u32 at, u64 value) noexcept {
    char digits[24];
    u32 count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) out[at++] = digits[--count];
    return at;
}
ConstSlice<u8> head(const char* text) noexcept {
    return {reinterpret_cast<const u8*>(text), c_string_length(text)};
}

struct FakeServer {
    const Fixture* source;
    char head[512];
    u32 requests;
    u32 expire_at_request; // 1-based; answers 403 once
    bool ignore_range;
    bool short_answers;
};
struct FakeAnswer {
    CdnResponseResult policy;
    ConstSlice<u8> body;
};
FakeAnswer serve(FakeServer* server, CdnByteRange range) noexcept {
    ++server->requests;
    u32 at = 0;
    ConstSlice<u8> body{};
    if (server->expire_at_request == server->requests) {
        at = put_text(server->head, at, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
    } else if (server->ignore_range) {
        body = {server->source->bytes, server->source->count};
        at = put_text(server->head, at, "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: ");
        at = put_number(server->head, at, body.count);
        at = put_text(server->head, at, "\r\n\r\n");
    } else {
        const u64 last = minimum<u64>(range.first + range.bytes, server->source->count) - 1;
        u64 bytes = last - range.first + 1;
        if (server->short_answers && bytes >= 2 * kProgressiveBlockBytes)
            bytes = bytes / 2 + 1; // Not block-aligned: the trailing partial block is refetched.
        body = {server->source->bytes + range.first, static_cast<u32>(bytes)};
        at = put_text(server->head, at, "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\n"
                                        "Cache-Control: max-age=3600\r\nContent-Length: ");
        at = put_number(server->head, at, bytes);
        at = put_text(server->head, at, "\r\nContent-Range: bytes ");
        at = put_number(server->head, at, range.first);
        at = put_text(server->head, at, "-");
        at = put_number(server->head, at, range.first + bytes - 1);
        at = put_text(server->head, at, "/");
        at = put_number(server->head, at, server->source->count);
        at = put_text(server->head, at, "\r\n\r\n");
    }
    const auto policy = validate_cdn_range_response(
        CdnImageType::mp4, {reinterpret_cast<const u8*>(server->head), at}, body.count, range, kNow);
    return {policy, body};
}

ProgressiveVideoAccept pump(ProgressiveVideoFetch* fetch, FakeServer* server, bool read_ahead, u64* id,
                            ProgressiveVideoStep* step) noexcept {
    const auto next = progressive_video_fetch_next(fetch, read_ahead, kNow);
    *step = next.step;
    if (next.step != ProgressiveVideoStep::submit) return ProgressiveVideoAccept::ignored;
    progressive_video_fetch_submitted(fetch, ++*id, next.range);
    const auto answer = serve(server, next.range);
    return progressive_video_fetch_accept(fetch, *id, true, answer.policy, answer.body);
}

int http_tests() noexcept {
    u8 output[kCdnMaximumRequestHeadBytes];
    const auto target = head("/attachments/1/2/movie.mp4");
    const auto written = write_static_cdn_get_request(CdnImageType::mp4, CdnHost::cdn,
                                                      target, {}, {output, sizeof(output)},
                                                      {1048576, 2097152});
    const auto expected = head("Range: bytes=1048576-3145727\r\n");
    bool found = false;
    for (u32 i = 0; written.ok() && i + expected.count <= written.bytes; ++i)
        found = found || bytes_equal(output + i, expected.data, expected.count);
    if (!found) return 101;
    const auto audio_head = head("HTTP/1.1 206 Partial Content\r\nContent-Type: audio/mp4\r\nContent-Length: 16\r\nContent-Range: bytes 0-15/1000\r\n\r\n");
    if (!write_static_cdn_get_request(CdnImageType::m4a, CdnHost::cdn, target, {},
                                      {output, sizeof(output)}, {0, 16}).ok() ||
        !validate_cdn_range_response(CdnImageType::m4a, audio_head, 16, {0, 16}, kNow).ok() ||
        validate_cdn_range_response(CdnImageType::mp4, audio_head, 16, {0, 16}, kNow).ok())
        return 120;
    if (write_static_cdn_get_request(CdnImageType::mp4, CdnHost::cdn, target,
                                     head("\"e\""), {output, sizeof(output)}, {0, 16})
            .ok() ||
        write_static_cdn_get_request(CdnImageType::png, CdnHost::cdn, target, {},
                                     {output, sizeof(output)}, {0, 16})
            .ok())
        return 102;
    const auto validate = [](const char* text, u32 body, CdnByteRange range) noexcept {
        return validate_cdn_range_response(CdnImageType::mp4, head(text), body, range, kNow);
    };
    const CdnByteRange range{100, 50};
    auto valid = validate("HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Length: 50\r\n"
                          "Content-Range: bytes 100-149/1000\r\n\r\n",
                          50, range);
    if (!valid.ok() || valid.disposition != CdnResponseDisposition::accept_partial ||
        valid.range_first != 100 || valid.entity_bytes != 1000 || valid.body_bytes != 50)
        return 103;
    // A short answer at the entity end is still a valid prefix of the request.
    valid = validate("HTTP/1.1 206 Partial Content\r\nContent-Type: video/quicktime\r\n"
                     "Content-Range: bytes 100-119/120\r\n\r\n",
                     20, range);
    if (!valid.ok() || valid.entity_bytes != 120) return 104;
    const char* invalid[]{
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 101-150/1000\r\n\r\n",
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 100-148/1000\r\n\r\n",
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 100-150/1000\r\n\r\n",
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\n\r\n",
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 100-149/*\r\n\r\n",
        "HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 100-149/120\r\n\r\n",
        ("HTTP/1.1 206 Partial Content\r\nContent-Type: multipart/byteranges; boundary=x\r\n"
         "Content-Range: bytes 100-149/1000\r\n\r\n"),
    };
    for (const char* text : invalid)
        if (validate(text, 50, range).ok()) return 105;
    if (validate("HTTP/1.1 206 Partial Content\r\nContent-Type: video/mp4\r\nContent-Range: bytes 100-149/1000\r\n"
                 "Content-Range: bytes 100-149/1000\r\n\r\n",
                 50, range)
            .error != CdnHttpError::duplicate_field)
        return 106;
    // A server that ignores Range sends the whole entity with 200.
    const auto ignored = validate("HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nContent-Length: 700\r\n\r\n",
                                  700, range);
    if (!ignored.ok() || ignored.disposition != CdnResponseDisposition::accept_body ||
        ignored.entity_bytes != 700 || ignored.range_first != 0)
        return 107;
    const char* expired[]{"HTTP/1.1 403 Forbidden\r\nContent-Length: 9\r\n\r\n",
                          "HTTP/1.1 410 Gone\r\nContent-Length: 9\r\n\r\n"};
    for (const char* text : expired)
        if (validate(text, 9, range).disposition != CdnResponseDisposition::source_expired) return 108;
    if (validate("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */1000\r\n\r\n", 0, range).ok() ||
        validate_static_image_response(CdnImageType::mp4,
                                       head("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n"), 0,
                                       kNow)
            .ok())
        return 109;
    return 0;
}

int refresh_tests() noexcept {
    Fixture f{};
    if (!build(&f, 100 * 1024, true)) return 701;
    auto* fetch = static_cast<ProgressiveVideoFetch*>(
        VirtualAlloc(nullptr, sizeof(ProgressiveVideoFetch), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    int failure = 0;
    FakeServer server{&f, {}, 0, 2, false, false};
    u64 id = 0;
    ProgressiveVideoStep step{};
    if (!progressive_video_fetch_begin(fetch, head("/attachments/1/2/old.mp4"), CdnHost::cdn, kNow + 60) ||
        pump(fetch, &server, false, &id, &step) != ProgressiveVideoAccept::progress)
        failure = 702;
    if (!failure && (pump(fetch, &server, false, &id, &step) != ProgressiveVideoAccept::refresh_required ||
                     progressive_video_fetch_next(fetch, false, kNow).step != ProgressiveVideoStep::refresh_required))
        failure = 703;
    if (!failure && (!progressive_video_fetch_refresh(fetch, head("/attachments/1/2/new.mp4"), CdnHost::media,
                                                      kNow + 3600) ||
                     fetch->host != CdnHost::media ||
                     pump(fetch, &server, false, &id, &step) != ProgressiveVideoAccept::progress ||
                     progressive_video_fetch_next(fetch, false, kNow).step != ProgressiveVideoStep::ready))
        failure = 704;
    if (!failure) {
        progressive_video_fetch_submitted(fetch, ++id, {0, 16});
        progressive_video_fetch_cancelling(fetch);
        const auto answer = serve(&server, {0, 16});
        if (progressive_video_fetch_accept(fetch, id + 1, true, answer.policy, answer.body) !=
                ProgressiveVideoAccept::ignored ||
            progressive_video_fetch_accept(fetch, id, false, {}, {}) != ProgressiveVideoAccept::ignored ||
            fetch->state == ProgressiveVideoFetchState::failed)
            failure = 705;
    }
    if (!failure) {
        progressive_video_fetch_submitted(fetch, ++id, {0, 16});
        f.count -= 1;
        const auto answer = serve(&server, {0, 16});
        f.count += 1;
        if (progressive_video_fetch_accept(fetch, id, true, answer.policy, answer.body) !=
                ProgressiveVideoAccept::failed ||
            progressive_video_fetch_next(fetch, true, kNow).step != ProgressiveVideoStep::failed)
            failure = 706;
    }
    if (!failure && (!progressive_video_fetch_begin(fetch, head("/a"), CdnHost::cdn, kNow) ||
                     progressive_video_fetch_next(fetch, false, kNow).step != ProgressiveVideoStep::refresh_required))
        failure = 707;
    for (u32 i = 0; !failure && i < kProgressiveVideoMaximumRefreshes; ++i)
        if (!progressive_video_fetch_refresh(fetch, head("/a"), CdnHost::cdn, kNow)) failure = 708;
        else progressive_video_fetch_next(fetch, false, kNow);
    if (!failure && fetch->state != ProgressiveVideoFetchState::failed) failure = 709;
    server = {&f, {}, 0, 0, true, false};
    if (!failure && (!progressive_video_fetch_begin(fetch, head("/b"), CdnHost::cdn, kNow + 60) ||
                     pump(fetch, &server, false, &id, &step) != ProgressiveVideoAccept::whole_entity))
        failure = 710;
    // An external embed has no signed-attachment refresh route. A denied
    // range ends the source without an endless refresh/loading cycle.
    server = {&f, {}, 0, 1, false, false};
    if (!failure && !progressive_video_fetch_begin(fetch,
            head("/external/test/https/media.example/video.mp4"), CdnHost::images_ext_1, ~u64{0}))
        failure = 711;
    fetch->refreshable = false;
    const auto first = progressive_video_fetch_next(fetch, false, kNow);
    if (!failure && (fetch->source.base || first.step != ProgressiveVideoStep::submit ||
                     first.range.first || first.range.bytes != kProgressiveHeadProbeBytes ||
                     pump(fetch, &server, false, &id, &step) != ProgressiveVideoAccept::failed ||
                     server.requests != 1 ||
                     progressive_video_fetch_next(fetch, false, kNow).step != ProgressiveVideoStep::failed))
        failure = 712;
    progressive_video_fetch_release(fetch);
    VirtualFree(fetch, 0, MEM_RELEASE);
    release(&f);
    return failure;
}

int run() noexcept {
    int (*const tests[])() noexcept{http_tests, refresh_tests};
    for (auto test : tests)
        if (const int failure = test()) {
            char text[48];
            u32 at = put_number(text, put_text(text, 0, "progressive_video failure "), failure);
            text[at++] = '\n';
            DWORD written = 0;
            WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, at, &written, nullptr);
            return failure;
        }
    return 0;
}

} // namespace
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_progressive_video_tests_entry() noexcept {
    maicord::test_process_exit(static_cast<UINT>(maicord::run()));
}
