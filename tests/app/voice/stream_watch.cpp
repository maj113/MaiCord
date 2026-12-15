#include "maicord/app/voice/stream_preview_cache.hpp"
#include "maicord/media/core/asset.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

GatewayStreamKey key(u64 owner, u64 channel = 20) noexcept {
    return gateway_stream_key_for(10, channel, owner);
}
const StreamPreviewEntry* preview(const StreamPreviewCache& cache, const GatewayStreamKey& stream) noexcept {
    for (const auto& entry : cache.entries)
        if (entry.key.type != GatewayStreamType::none && entry.key == stream) return &entry;
    return nullptr;
}

void preview_cache(Check check) noexcept {
    static StreamPreviewCache cache;
    stream_preview_clear(&cache);
    const auto a = key(1);
    check(!stream_preview_want(&cache, GatewayStreamKey{}, 1000) && !stream_preview_next_due(cache, 1000),
          "stream preview: invalid keys are never cached or fetched");
    auto* entry = stream_preview_want(&cache, a, 1000);
    check(entry && stream_preview_next_due(cache, 1000) == entry && !stream_preview_ready(*entry) &&
              !media_asset_key_valid(stream_preview_media_key(*entry)),
          "stream preview: a shown stream is due at once and has no image yet");
    check(stream_preview_submitted(&cache, a, 77, 1000) && !stream_preview_next_due(cache, 1001) &&
              !stream_preview_submitted(&cache, a, 78, 1001),
          "stream preview: one fetch per stream is in flight at a time");
    const auto url = utf8_literal("https://media.example/preview/1.jpg");
    const auto* done = stream_preview_complete(&cache, 77, 200, url, 0, 1200);
    const MediaAssetKey first = done ? stream_preview_media_key(*done) : MediaAssetKey{};
    check(done && stream_preview_ready(*done) && media_asset_key_valid(first) && first.kind == MediaAssetKind::embed &&
              first.id == 1 && done->next_ms == 1200 + kStreamPreviewCacheMs,
          "stream preview: a fetched URL becomes an embed image keyed by owner and fetch serial");
    stream_preview_want(&cache, a, 60'000);
    check(!stream_preview_next_due(cache, 60'000) && stream_preview_next_wake(cache, 60'000) == 1200 + kStreamPreviewCacheMs,
          "stream preview: the official 120 s cache holds the image and schedules the refresh");
    stream_preview_want(&cache, a, 121'300);
    check(stream_preview_next_due(cache, 121'300) == done, "stream preview: a still-shown preview refreshes after 120 s");
    stream_preview_submitted(&cache, a, 79, 121'300);
    done = stream_preview_complete(&cache, 79, 200, url, 0, 121'400);
    check(done && media_asset_key_equal(stream_preview_media_key(*done), first),
          "stream preview: an unchanged URL keeps its image identity");
    stream_preview_want(&cache, a, 241'500);
    stream_preview_submitted(&cache, a, 80, 241'500);
    done = stream_preview_complete(&cache, 80, 200, utf8_literal("https://media.example/preview/2.jpg"), 0, 241'600);
    check(done && !media_asset_key_equal(stream_preview_media_key(*done), first) && stream_preview_ready(*done),
          "stream preview: a new URL is a new image");

    // Failures back off 10 s x attempts; the last image stays.
    const auto b = key(2);
    stream_preview_want(&cache, b, 300'000);
    stream_preview_submitted(&cache, b, 90, 300'000);
    done = stream_preview_complete(&cache, 90, 404, {}, 0, 300'100);
    check(done && done->attempts == 1 && done->next_ms == 310'100 && !stream_preview_ready(*done),
          "stream preview: no thumbnail yet (404) retries after 10 s");
    stream_preview_want(&cache, b, 310'100);
    stream_preview_submitted(&cache, b, 91, 310'100);
    done = stream_preview_complete(&cache, 91, 0, {}, 0, 310'200);
    check(done && done->attempts == 2 && done->next_ms == 330'200, "stream preview: the second failure waits 20 s");
    stream_preview_want(&cache, b, 330'200);
    stream_preview_submitted(&cache, b, 92, 330'200);
    done = stream_preview_complete(&cache, 92, 429, {}, 400'000, 330'300);
    check(done && done->next_ms == 400'000, "stream preview: a 429 waits for retry_after when that is longer");
    for (u64 i = 0; i < 10; ++i) {
        stream_preview_want(&cache, b, 500'000 + i);
        stream_preview_submitted(&cache, b, 100 + i, 500'000 + i);
        done = stream_preview_complete(&cache, 100 + i, 500, {}, 0, 500'000 + i);
    }
    check(done && done->attempts == kStreamPreviewMaximumAttempts &&
              done->next_ms == 500'009 + kStreamPreviewRetryMs * kStreamPreviewMaximumAttempts,
          "stream preview: backoff stops growing at the attempt cap");
    stream_preview_deferred(&cache, b, 600'000);
    check(preview(cache, b)->next_ms == 600'000 && preview(cache, b)->attempts == done->attempts,
          "stream preview: a busy lane defers without counting a failure");
    check(!stream_preview_next_due(cache, 700'000 + kStreamPreviewWantMs) &&
              !stream_preview_complete(&cache, 4242, 200, url, 0, 1),
          "stream preview: streams no longer shown are not fetched and unknown responses are ignored");
    for (u64 owner = 3; owner < 3 + kStreamPreviewEntries; ++owner)
        stream_preview_want(&cache, key(owner), 800'000 + owner);
    check(preview(cache, key(2 + kStreamPreviewEntries)) && !preview(cache, a),
          "stream preview: the least recently shown stream is recycled");
}
} // namespace

void test_stream_watch(Check check) noexcept { preview_cache(check); }
} // namespace maicord
