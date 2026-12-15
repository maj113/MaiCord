// The embed resolver's requests to YouTube and the other providers: public origins only, never an account
// credential, no header injection or framing override through the HTTPS request head, and no retry loop.
#include "maicord/app/media/embed_resolver.hpp"
#include "maicord/app/net/cdn_client.hpp"
#include "maicord/core/memory.hpp"
#include "../../support/embed_exchange_fake.hpp"
#include "../../support/test_check.hpp"

namespace maicord {
namespace {
UpdateTransportError reply(const UpdateHttpRequest& request, UpdateHttpResponse* response, Utf8View body) noexcept {
    response->status = 200;
    return request.sink(request.sink_context, {reinterpret_cast<const u8*>(body.data), body.bytes})
        ? UpdateTransportError::none : UpdateTransportError::sink;
}
template <class T> T* allocate() noexcept {
    return static_cast<T*>(VirtualAlloc(nullptr, sizeof(T), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
}
constexpr auto kId = utf8_literal("aB_01234-xy");
constexpr auto kPage = utf8_literal("<html><script>ytcfg.set({\"VISITOR_DATA\" : \"public_visitor-123%3D\",\"other\":1});</script></html>");
constexpr auto kPlayer = utf8_literal(R"({"playabilityStatus":{"status":"OK","playableInEmbed":true},"videoDetails":{"videoId":"aB_01234-xy"},"streamingData":{"expiresInSeconds":"21600","adaptiveFormats":[{"url":"https://rr1.googlevideo.com/videoplayback?id=v","mimeType":"video/mp4; codecs=\"avc1.4d401e\"","contentLength":"1000000","bitrate":100000,"width":640,"height":360},{"url":"https://rr1.googlevideo.com/videoplayback?id=a","mimeType":"audio/mp4; codecs=\"mp4a.40.2\"","contentLength":"100000","bitrate":128000,"audioChannels":2}]}})");
struct Fake { u32 calls, bootstrap, player; bool login, rate_limited; };
UpdateTransportError exchange(void* context, const UpdateHttpRequest& request,
    const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
    auto& f = *static_cast<Fake*>(context);
    ++f.calls;
    check(utf8_equal(request.host_name, utf8_literal("www.youtube.com")), "metadata stays on YouTube origin");
    *response = {};
    response->status = 200;
    Utf8View bytes{};
    if (!options.body.count) {
        ++f.bootstrap;
        check(request.target.count == 1 && request.target[0] == '/', "bootstrap only on first resolution");
        bytes = kPage;
    } else {
        ++f.player;
        check(utf8_equal({request.target.data, request.target.count},
            utf8_literal("/youtubei/v1/player?prettyPrint=false")), "player endpoint");
        check(options.headers.count == 7 && options.body.count < 512, "bounded native request metadata");
        check(utf8_equal(options.headers[0].value, kYoutubeNativeUserAgent) &&
              utf8_equal(options.headers[4].value, utf8_literal("101")) &&
              utf8_equal(options.headers[5].value, utf8_literal("1.02")),
              "player headers match the native client context");
        for (u32 i = 0; i < options.headers.count; ++i)
            check(!utf8_equal(options.headers[i].name, utf8_literal("Authorization")),
                  "anonymous resolver never borrows account credentials");
        if (f.rate_limited) {
            response->status = 429;
            response->retry_after_seconds = 120;
            return UpdateTransportError::none;
        }
        bytes = f.login ? utf8_literal(R"({"playabilityStatus":{"status":"LOGIN_REQUIRED"}})") : kPlayer;
    }
    for (u32 i = 0; i < bytes.bytes; ++i) {
        ++response->body_bytes;
        if (!request.sink(request.sink_context, {reinterpret_cast<const u8*>(bytes.data + i), 1}))
            return UpdateTransportError::sink;
    }
    return UpdateTransportError::none;
}
void scanner() noexcept {
    for (u32 split = 0; split <= kPage.bytes; ++split) {
        YoutubeBootstrap s{};
        youtube_bootstrap_feed(&s, {reinterpret_cast<const u8*>(kPage.data), split});
        youtube_bootstrap_feed(&s, {reinterpret_cast<const u8*>(kPage.data + split), kPage.bytes - split});
        check(s.complete && !s.failed && utf8_equal({s.visitor, s.bytes}, utf8_literal("public_visitor-123%3D")),
              "visitor scanner handles every boundary without keeping the page");
    }
    YoutubeBootstrap s{};
    constexpr char invalid[] = "\"visitorData\":\"bad\\nvalue\"";
    check(!youtube_bootstrap_feed(&s, {reinterpret_cast<const u8*>(invalid), sizeof(invalid) - 1}) && s.failed,
          "escaped visitor cannot become an HTTP header");
}
bool sink(void* context, ConstSlice<u8> bytes) noexcept {
    *static_cast<u32*>(context) += bytes.count;
    return true;
}
void headers() noexcept {
    u8 out[1024];
    u32 delivered = 0;
    constexpr char target[] = "/youtubei/v1/player";
    const UpdateHttpRequest request{UpdateHost::provider, utf8_literal("www.youtube.com"),
        {target, sizeof(target) - 1}, 1024, sink, &delivered};
    constexpr u8 body[]{'{', '}'};
    HttpsHeader header{utf8_literal("Content-Type"), utf8_literal("application/json")};
    HttpsExchangeOptions options{{&header, 1}, {body, sizeof(body)}};
    const auto bytes = https_exchange_head(request, options, {out, sizeof(out)});
    const auto expected = utf8_literal("POST /youtubei/v1/player HTTP/1.1\r\nHost: www.youtube.com\r\nAccept-Encoding: identity\r\nConnection: close\r\nContent-Type: application/json\r\nUser-Agent: MaiCord-Updater\r\nAccept: */*\r\nContent-Length: 2\r\n\r\n");
    check(utf8_equal({reinterpret_cast<const char*>(out), bytes}, expected), "native HTTPS request framing");
    out[0] = 42;
    header = {utf8_literal("hOsT"), utf8_literal("evil.test")};
    check(!https_exchange_head(request, options, {out, sizeof(out)}) && !out[0], "no Host override");
    header = {utf8_literal("Cookie"), utf8_literal("test\r\nInjected: value")};
    check(!https_exchange_head(request, options, {out, sizeof(out)}) && !out[0], "no header injection");
    header = {utf8_literal("Transfer-Encoding"), utf8_literal("chunked")};
    check(!https_exchange_head(request, options, {out, sizeof(out)}), "no request smuggling framing override");
    constexpr char error[] = "HTTP/1.1 400 Bad Request\r\nContent-Length: 2\r\n\r\n{}";
    for (u32 pass = 0; pass < 2; ++pass) {
        const bool read_error = pass != 0;
        copy_bytes(out, error, sizeof(error) - 1);
        u32 size = sizeof(error) - 1;
        delivered = 0;
        UpdateHttpReader reader{};
        UpdateHttpResponse response{};
        check(update_http_read(&reader, request, &response, out, &size, sizeof(out), true, read_error) ==
            UpdateTransportError::none && reader.complete && response.status == 400 &&
            delivered == (read_error ? 2u : 0u), "error bodies are opt-in; updater behavior preserved");
    }
}
void resolver() noexcept {
    auto* r = allocate<EmbedResolver>();
    check(r != nullptr, "resolver allocation");
    if (!r) return;
    Fake f{};
    EmbedStreams streams{};
    g_embed_exchange_fake = {&f, exchange};
    auto result = youtube_resolve(r, kId, 480, &streams);
    check(result.ok() && f.calls == 2 && f.bootstrap == 1 && f.player == 1 &&
          streams.video.height == 360 && streams.audio.bitrate == 128000 && !r->response.committed &&
          !r->structurals.committed && !r->response_bytes,
          "native resolution uses two requests and releases all response/scratch pages");
    u32 marked = 0;
    for (u32 i = 0; i < r->offer.count; ++i)
        marked += (r->offer.formats[i].flags & embed_format_picked) != 0;
    check(r->offer.count >= 2 && marked == 2, "the resolver keeps the offered list with the two picked formats marked");
    result = youtube_resolve(r, kId, 480, &streams);
    check(result.ok() && f.calls == 3 && f.bootstrap == 1, "bootstrap reused without background traffic");
    f.login = true;
    auto prior = streams;
    result = youtube_resolve(r, kId, 480, &streams);
    check(result.error == EmbedPlayerError::login_required && f.calls == 4 &&
          bytes_equal(&prior, &streams, sizeof(streams)) && !r->response.committed && !r->offer.count,
          "login challenge neither loops nor replaces prior source, and leaves no offer to report");
    f.rate_limited = true;
    result = youtube_resolve(r, kId, 480, &streams);
    check(!result.ok() && result.status == 429 && result.retry_after_seconds == 120 && f.calls == 5,
          "rate limit reported without retries");
    u32 clip_calls = 0;
    const auto clip_exchange = +[](void* opaque, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        check(utf8_equal(request.host_name, utf8_literal("www.tiktok.com")) && !options.body.count &&
              options.headers.count == 2 && utf8_equal(options.headers[1].name, utf8_literal("Referer")),
              "TikTok is one public GET with no YouTube visitor, cookie or account credential");
        const auto body = utf8_literal(R"({"status_code":0,"items":[]})");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&clip_calls, clip_exchange};
    result = tiktok_resolve(r, utf8_literal("6718335390845095173"), 720, 1000, &streams);
    check(result.error == EmbedPlayerError::unsupported && clip_calls == 1 &&
          !r->response.committed && !r->structurals.committed && bytes_equal(&prior, &streams, sizeof(streams)),
          "provider switch isolates metadata and keeps output transactional");
    const auto twitch_exchange = +[](void* opaque, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        check(utf8_equal(request.host_name, utf8_literal("gql.twitch.tv")) && options.body.count &&
              options.headers.count == 3 && utf8_equal(options.headers[2].name, utf8_literal("Client-ID")),
              "clip metadata uses one bounded public query, without account credentials or cookies");
        const auto body = utf8_literal(R"({"data":{"clip":null}})");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&clip_calls, twitch_exchange};
    result = twitch_clip_resolve(r, utf8_literal("IncredulousAbstemiousFennelImGlitch"), 720, 1000, &streams);
    check(result.error == EmbedPlayerError::unavailable && clip_calls == 2 &&
          !r->response.committed && !r->structurals.committed && bytes_equal(&prior, &streams, sizeof(streams)),
          "removed clip neither retries nor changes the selected source");
    const auto spotify_exchange = +[](void* opaque, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        check(utf8_equal(request.host_name, utf8_literal("open.spotify.com")) && !options.body.count &&
              options.headers.count == 1 && utf8_equal(options.headers[0].name, utf8_literal("User-Agent")) &&
              request.maximum_body_bytes == kSpotifyEmbedMaximumBytes,
              "Spotify metadata has one bounded public GET without other providers' state");
        const auto body = utf8_literal("<html>Unavailable</html>");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&clip_calls, spotify_exchange};
    result = spotify_preview_resolve(r, utf8_literal("11dFghVXANMlKmJXsNCbNl"), 1000, &streams);
    check(result.error == EmbedPlayerError::unsupported && clip_calls == 3 &&
          !r->response.committed && !r->structurals.committed && bytes_equal(&prior, &streams, sizeof(streams)),
          "missing preview neither retries nor changes the selected source");
    const auto streamable_exchange = +[](void* opaque, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        check(utf8_equal(request.host_name, utf8_literal("api.streamable.com")) &&
              utf8_equal({request.target.data, request.target.count}, utf8_literal("/videos/hn8hq")) &&
              !options.body.count && options.headers.count == 1 &&
              utf8_equal(options.headers[0].name, utf8_literal("User-Agent")) &&
              request.maximum_body_bytes == kStreamableMetadataMaximumBytes,
              "Streamable uses one bounded metadata GET without account or other provider headers");
        const auto body = utf8_literal(R"({"status":1})");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&clip_calls, streamable_exchange};
    result = streamable_resolve(r, utf8_literal("hn8hq"), 480, 1000, &streams);
    check(result.error == EmbedPlayerError::unavailable && clip_calls == 4 &&
          !r->response.committed && !r->structurals.committed && bytes_equal(&prior, &streams, sizeof(streams)),
          "processing video returns without polling, retaining output and releasing all scratch pages");
    u32 ph_calls = 0;
    const auto ph_exchange = +[](void* context, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        const auto step = ++*static_cast<u32*>(context);
        check(utf8_equal(request.host_name, utf8_literal("www.pornhub.com")) && !options.body.count &&
              options.headers.count == 2 && request.maximum_body_bytes == kPornhubMetadataMaximumBytes &&
              utf8_equal(options.headers[1].name, utf8_literal("Referer")) &&
              utf8_equal(options.headers[1].value, utf8_literal("https://www.pornhub.com/")) &&
              utf8_equal({request.target.data, request.target.count}, step == 1
                  ? utf8_literal("/embed/683dbe0849d99") : utf8_literal("/video/get_media?s=fixture&v=1&e=2000&t=fixture")),
              "PH resolver makes two identity-bound public GETs without account credentials");
        const auto body = step == 1
            ? utf8_literal(R"(<script>var flashvars = {"link_url":"https://www.pornhub.com/view_video.php?viewkey=683dbe0849d99","video_unavailable":"false","mediaDefinitions":[{"format":"mp4","remote":true,"videoUrl":"https://www.pornhub.com/video/get_media?s=fixture&v=1&e=2000&t=fixture"}]};</script>)")
            : utf8_literal(R"([{"format":"mp4","width":854,"height":480,"videoUrl":"https://ee.phncdn.com/videos/fixture/video.mp4?validto=2000&hash=fixture"}])");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&ph_calls, ph_exchange};
    result = pornhub_resolve(r, utf8_literal("683dbe0849d99"), 720, 1000, &streams);
    check(result.ok() && ph_calls == 2 && streams.combined && streams.video.height == 480 &&
          !r->response.committed && !r->structurals.committed,
          "PH resolver releases all temporary metadata after publishing a combined native source");
    streams = prior;
    const auto apple_exchange = +[](void* opaque, const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        check(utf8_equal(request.host_name, utf8_literal("itunes.apple.com")) &&
              utf8_equal({request.target.data, request.target.count}, utf8_literal("/lookup?id=255145362&country=us")) &&
              !options.body.count && options.headers.count == 1 &&
              utf8_equal(options.headers[0].name, utf8_literal("User-Agent")) &&
              request.maximum_body_bytes == kAppleMusicMetadataMaximumBytes,
              "Apple lookup uses one bounded public GET with no account or other provider credentials");
        const auto body = utf8_literal(R"({"resultCount":0,"results":[]})");
        return reply(request, response, body);
    };
    g_embed_exchange_fake = {&clip_calls, apple_exchange};
    result = apple_music_preview_resolve(r, utf8_literal("255145362"), utf8_literal("us"), 1000, &streams);
    check(result.error == EmbedPlayerError::unavailable && clip_calls == 5 &&
          !r->response.committed && !r->structurals.committed && bytes_equal(&prior, &streams, sizeof(streams)),
          "absent storefront track releases scratch and leaves the selected stream unchanged");
    u32 twitter_calls=0;
    const auto twitter_exchange=+[](void* opaque,const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options,UpdateHttpResponse* response) noexcept {
        ++*static_cast<u32*>(opaque);
        u8 target[128];const auto n=twitter_video_target(utf8_literal("123"),{target,sizeof(target)});
        check(utf8_equal(request.host_name,utf8_literal("cdn.syndication.twimg.com")) &&
            utf8_equal({request.target.data,request.target.count},{reinterpret_cast<const char*>(target),n}) &&
            !options.body.count && options.headers.count==1 &&
            utf8_equal(options.headers[0].name,utf8_literal("User-Agent")) &&
            request.maximum_body_bytes==kTwitterMetadataMaximumBytes,
            "public post resolution uses one bounded GET with no account credentials");
        const auto body=utf8_literal(R"({"__typename":"Tweet","id_str":"123","mediaDetails":[{"type":"video","video_info":{"variants":[{"content_type":"video/mp4","url":"https://video.twimg.com/ext_tw_video/456/pu/vid/640x360/a.mp4"}]}}]})");
        return reply(request,response,body);
    };
    g_embed_exchange_fake = {&twitter_calls, twitter_exchange};
    result=twitter_resolve(r,utf8_literal("123"),360,1000,&streams);
    check(result.ok() && twitter_calls==1 && streams.video.height==360 && streams.combined &&
        !r->response.committed && !r->structurals.committed,"post resolver publishes media and releases metadata scratch");
    const auto twitter_prior=streams;
    result=twitter_resolve(r,utf8_literal("123"),360,1000,&streams,2);
    check(result.error==EmbedPlayerError::unsupported && twitter_calls==2 &&
        bytes_equal(&streams,&twitter_prior,sizeof(streams)),"resolver retains explicit media ordinal without fallback");
    result=twitter_resolve(r,utf8_literal("../123"),360,1000,&streams);
    check(result.error==EmbedPlayerError::invalid_input && twitter_calls==2,"invalid post identity does no network work");
    struct AmazonProbe {u32 calls, mode;};AmazonProbe amazon{};
    const auto amazon_exchange=+[](void* opaque,const UpdateHttpRequest& request,
        const HttpsExchangeOptions& options,UpdateHttpResponse* response) noexcept {
        auto& p=*static_cast<AmazonProbe*>(opaque);const u32 hop=p.calls++;
        check(utf8_equal(request.host_name,hop?utf8_literal("d2usgkmxlnua9y.cloudfront.net"):utf8_literal("music.amazon.com")) &&
            utf8_equal({request.target.data,request.target.count},hop?utf8_literal("/US/B000VBH2R2"):utf8_literal("/getSampleTrack/B000VBH2R2")) &&
            request.maximum_body_bytes==1 && !options.body.count && options.headers.count==1 &&
            utf8_equal(options.headers[0].name,utf8_literal("User-Agent")),"Amazon preview follows only the two bounded credential-free redirect requests");
        u8 body=0;
        check(!request.sink(request.sink_context,{&body,1}),"preview redirect exchange refuses a metadata body");
        auto redirect=hop?utf8_literal("https://d28julafmv4ekl.cloudfront.net/64%2F30%2F123_S64.mp3?Expires=2000")
            :utf8_literal("https://d2usgkmxlnua9y.cloudfront.net/US/B000VBH2R2");
        if(p.mode==1) redirect=utf8_literal("https://d2usgkmxlnua9y.cloudfront.net/US/B076YT2CBT");
        if(p.mode==2 && hop) redirect=utf8_literal("https://d2usgkmxlnua9y.cloudfront.net/US/B000VBH2R2");
        copy_bytes(response->location,redirect.data,redirect.bytes);response->location_bytes=redirect.bytes;response->status=302;
        if(p.mode==3) {response->status=429;response->retry_after_seconds=60;}
        return UpdateTransportError::none;
    };
    constexpr auto amazon_page=utf8_literal("https://music.amazon.com/albums/B000VBJ504?trackAsin=B000VBH2R2");
    g_embed_exchange_fake = {&amazon, amazon_exchange};
    result=amazon_music_preview_resolve(r,amazon_page,1000,&streams);
    check(result.ok() && amazon.calls==2 && streams.audio.url_bytes && !streams.video.url_bytes &&
        !r->response.committed && !r->structurals.committed,"Amazon preview uses no response or JSON scratch pages");
    const auto amazon_prior=streams;
    for(u32 mode=1;mode<=3;++mode) {
        amazon={0,mode};result=amazon_music_preview_resolve(r,amazon_page,1000,&streams);
        check(!result.ok() && amazon.calls==(mode==2?2u:1u) && bytes_equal(&streams,&amazon_prior,sizeof(streams)) &&
            (mode!=3 || result.retry_after_seconds==60),"changed track redirect loops and throttling stop without publishing or retrying");
    }
    embed_resolver_release(r);
    check(!r->response.base && !r->structurals.base && !r->bootstrap.bytes, "joined resolver release");
    embed_resolver_cancel(r);
    result = youtube_resolve(r, kId, 480, &streams);
    check(result.transport_error == UpdateTransportError::cancelled && !r->https.winsock &&
          !r->response.base && !r->structurals.base,
          "stop before publication cannot start a new connection or allocate scratch");
    VirtualFree(r, 0, MEM_RELEASE);
}
} // namespace
}
extern "C" __declspec(noreturn) void WINAPI maicord_youtube_resolver_entry() noexcept {
    maicord::scanner();
    maicord::headers();
    maicord::resolver();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
