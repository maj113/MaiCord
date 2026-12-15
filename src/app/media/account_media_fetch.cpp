#include "account_media_internal.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/render/effects/lottie_program.hpp"
#include "maicord/media/containers/hevc_mp4_demux.hpp"
#include "maicord/media/image/regional_flag_art.hpp"
#include "maicord/ui/text/regional_flag.hpp"

namespace maicord {
namespace account_media_detail {

// Drives the head probe, moov probe and first frame. True while a range is in
// flight; false once the poster is published or a failure was recorded.
bool continue_progressive(AccountMedia* media, u64 now_ms, u64 unix_now_seconds) noexcept {
    auto* fetch = media->progressive;
    const auto failure = [&](AccountMediaRequestResult value) noexcept {
        remember_failure(media, media->active_key, now_ms, value);
        return false;
    };
    for (u32 step = 0; step < 4; ++step) {
        ProgressiveVideoFetch* selected{};
        const auto next = account_media_progressive_next(media, false, unix_now_seconds, &selected);
        if (next.step == ProgressiveVideoStep::submit)
            return submit_progressive(media, next.range, selected) ||
                   failure(result(AccountMediaRequestState::failed, AccountMediaError::client));
        if (next.step == ProgressiveVideoStep::refresh_required) {
            // Not a cooldown: the owner refreshes the signed URL and asks again.
            auto refresh = result(AccountMediaRequestState::refresh_required);
            refresh.retry_at_ms = deadline_after(now_ms, 1'000);
            media->last_failure = refresh;
            return false;
        }
        if (next.step == ProgressiveVideoStep::failed) {
            // Unsupported layouts (fragmented, oversized moov) and exhausted
            // refreshes alike retry after the normal cooldown.
            auto value = result(AccountMediaRequestState::failed, AccountMediaError::decode);
            value.video_failure = AccountMediaVideoFailure::demux_unsupported;
            return failure(value);
        }
        if (next.step == ProgressiveVideoStep::ready && selected && selected->fell_back && media->quality.opus &&
            media_asset_key_equal(media->quality_key, media->active_key)) {
            media->quality.opus = false;
            media->quality.audio_bitrate = 0;
            LogEvent("audio_fallback").field("from", "opus").field("to", "aac").write(LogLevel::warning, "media");
        }
        if (next.step == ProgressiveVideoStep::ready || fetch->state != ProgressiveVideoFetchState::ready)
            continue;
        if (fetch->kind == ProgressiveVideoKind::fragmented_audio) {
            Mp4AudioSampleWindow window{};
            if (!mp4_audio_sample_window(fetch->audio.timeline, 0, &window))
                return failure(result(AccountMediaRequestState::failed, AccountMediaError::decode));
            account_media_release_audio_source(media);
            auto& source = media->audio_source;
            source.key = media->active_key;
            source.content_identity = encoded_media_new_content_identity();
            if (!++media->audio_generation) ++media->audio_generation;
            source.cache_generation = media->audio_generation;
            source.source_message_id = media->active_source_message_id;
            source.source_message_revision = media->active_source_message_revision;
            source.duration_us = static_cast<u64>(window.duration_100ns / 10);
            publish_audio_frame(media, source.key, media->active_request_id);
            return false;
        }
        const auto bytes = progressive_source_bytes(fetch->source);
        const auto reader = progressive_source_reader(&fetch->source, ProgressiveTrack::video);
        if (!media->mp4_decoder || !media->mp4_decoder->ready) {
            if (fetch->kind != ProgressiveVideoKind::movie) {
                if (!mp4_decoder_initialize_fragmented(ensure_mp4_decoder(media), &fetch->fragment, media->video_device)) {
                    if (media->mp4_decoder->native.demux_error == Mp4DemuxError::data_pending) continue;
                    return failure(video_failure(*media->mp4_decoder));
                }
            } else {
                // The decoder configuration reads the first sample; fetch it first.
                Mp4Demuxer first{};
                const auto error = hevc_container_present(bytes) ? hevc_demux_initialize(&first, bytes, reader)
                                                                 : mp4_demux_initialize(&first, bytes, reader);
                if (error != Mp4DemuxError::none) {
                    auto value = result(AccountMediaRequestState::unsupported, AccountMediaError::decode);
                    value.video_failure = error == Mp4DemuxError::no_video ? AccountMediaVideoFailure::demux_no_video
                                          : error == Mp4DemuxError::unsupported
                                              ? AccountMediaVideoFailure::demux_unsupported
                                              : AccountMediaVideoFailure::demux_malformed;
                    value.admit_state = static_cast<u8>(first.refusal);
                    value.retry_at_ms = ~0ull;
                    return failure(value);
                }
                progressive_source_set_duration(&fetch->source, first.duration_us);
                if (mp4_demux_next_ready(&first).error == Mp4DemuxError::data_pending) continue;
                if (!mp4_decoder_initialize(ensure_mp4_decoder(media), bytes, media->active_proxy_width,
                                            media->active_proxy_height, media->video_device, reader))
                    return failure(video_failure(*media->mp4_decoder));
            }
            adopt_mp4_source(media);
        }
        const Mp4DecodedFrame decoded = mp4_decoder_read(media->mp4_decoder);
        if (decoded.error == Mp4DecodeError::needs_service) { media->progressive_continue = true; return true; }
        if (decoded.error == Mp4DecodeError::data_pending) continue;
        if (!decoded.ok()) return failure(video_failure(*media->mp4_decoder));
        account_media_cache_progressive(media, media->active_key);
        publish_mp4_frame(media, media->active_key, decoded, media->active_request_id,
                          media->active_source_message_id, media->active_source_message_revision, 0);
        return false;
    }
    return failure(result(AccountMediaRequestState::failed, AccountMediaError::decode));
}

}
namespace {

// The failure of a response whose body went through a codec's admission.
// A missing codec workspace outranks a decode error, which outranks the HTTP status.
template <typename State>
AccountMediaRequestResult admit_failure(const CdnResponseResult& policy, State state,
                                        bool workspace_failed = false) noexcept {
    auto failure = result(AccountMediaRequestState::failed,
                          workspace_failed ? AccountMediaError::memory
                          : policy.ok()    ? AccountMediaError::decode
                                           : AccountMediaError::http);
    failure.http_error = policy.error;
    failure.admit_state = static_cast<u8>(state);
    return failure;
}

}
#if defined(__ANDROID__)
namespace {
usize g_picker_document_bytes, g_picker_document_peak;

void forget_picker_document(PickerLottieDocuments* set, PickerLottieDocument* slot) noexcept {
    const usize bytes = lottie_document_bytes(slot->document);
    lottie_document_release(&slot->document);
    reset_value(slot);
    set->bytes -= bytes;
    --set->count;
    __atomic_fetch_sub(&g_picker_document_bytes, bytes, __ATOMIC_RELAXED);
}

// The read document of a picker sticker's cache content: one kept, or one read now in place of the ones shown least
// recently. Null when the document does not read.
const LottieDocument* picker_document(AccountMedia* media, ConstSlice<u8> encoded, u64 identity) noexcept {
    PickerLottieDocuments& set = media->picker_documents;
    PickerLottieDocument* vacant = nullptr;
    for (PickerLottieDocument& slot : set.slots) {
        if (slot.identity == identity) {
            slot.used = ++set.clock;
            return &slot.document;
        }
        if (!slot.identity && !vacant) vacant = &slot;
    }
    LottieDocument document{};
    if (!lottie_document_read(encoded, &document)) return nullptr;
    // A document indexes at most kLottieMaximumBytes, so the set always makes room.
    const usize bytes = lottie_document_bytes(document);
    while (set.count && (!vacant || set.bytes + bytes > kPickerLottieDocumentBytes)) {
        PickerLottieDocument* oldest = nullptr;
        for (PickerLottieDocument& slot : set.slots)
            if (slot.identity && (!oldest || slot.used < oldest->used)) oldest = &slot;
        forget_picker_document(&set, oldest);
        if (!vacant) vacant = oldest;
    }
    *vacant = {document, identity, ++set.clock};
    set.bytes += bytes;
    ++set.count;
    const usize total = __atomic_add_fetch(&g_picker_document_bytes, bytes, __ATOMIC_RELAXED);
    usize peak = __atomic_load_n(&g_picker_document_peak, __ATOMIC_RELAXED);
    while (total > peak &&
           !__atomic_compare_exchange_n(&g_picker_document_peak, &peak, total, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
    return &vacant->document;
}
}

void account_media_release_picker_documents(AccountMedia* media) noexcept {
    for (PickerLottieDocument& slot : media->picker_documents.slots)
        if (slot.identity) forget_picker_document(&media->picker_documents, &slot);
}

usize account_media_picker_document_bytes(usize* peak) noexcept {
    *peak = __atomic_load_n(&g_picker_document_peak, __ATOMIC_RELAXED);
    return __atomic_load_n(&g_picker_document_bytes, __ATOMIC_RELAXED);
}
#endif

namespace account_media_detail {

// Lottie stickers and regional flags publish one worker-compiled paint
// program from a single lazily reserved workspace; the encoded bytes stay
// with the caller (response body or cache lease).
bool publish_vector(AccountMedia* media, MediaAssetKey key, ConstSlice<u8> encoded, u64 request_id, u32 frame_index,
                    u64 content_identity) noexcept {
    const bool lottie = lottie_asset(key);
    if (!supported_key(key) || (!lottie && (!kRegionalFlagArt || key.kind != MediaAssetKind::regional_flag)) ||
        !encoded.data ||
        encoded.count > (lottie ? kLottieMaximumBytes : kRegionalFlagMaximumRecordBytes))
        return false;
    const auto workspace = [media]() noexcept {
        if (!media->lottie_workspace) media->lottie_workspace = commit_pages(sizeof(ColrPaintProgram));
        return static_cast<ColrPaintProgram*>(media->lottie_workspace);
    };
    LottieTiming timing{};
    const u32 pixels = lottie ? lottie_raster_pixels(key) : 0;
    if (lottie) {
#if defined(__ANDROID__)
        // The later frames of a picker sticker share the documents of the picker's stickers on their lane. Its first
        // frame comes with the request that fetched it, on any lane.
        const LottieDocument* const picker = media_asset_picker_lottie(key) && content_identity && frame_index
                                                 ? picker_document(media, encoded, content_identity)
                                                 : nullptr;
#else
        constexpr const LottieDocument* picker = nullptr;
#endif
        LottieDocument& document = media->lottie_document;
        if (!picker && (!content_identity || content_identity != media->lottie_identity)) {
            account_media_release_lottie(media);
            if (!lottie_document_read(encoded, &document)) return false;
        }
        const LottieDocument& read = picker ? *picker : document;
        timing = read.timing;
#if defined(__ANDROID__)
        // Discord's Android client plays every second frame of a document of 60 frames a second or more, each for two
        // frame durations (lottie_touch_frame_step): the timeline counts the frames played.
        const u32 step = lottie_touch_frame_step(timing);
        timing.frames = (timing.frames + step - 1) / step;
        timing.duration_us *= step;
#else
        constexpr u32 step = 1;
#endif
        ColrPaintProgram* program = nullptr;
        const bool compiled = frame_index < timing.frames && (program = workspace()) &&
                              lottie_program_compile_frame(read, encoded, frame_index * step,
                                                           static_cast<float>(pixels), program);
        if (!picker) {
            media->lottie_identity = compiled ? content_identity : 0;
            if (!media->lottie_identity) lottie_document_release(&document);
        }
        if (!compiled) return false;
    } else {
        RegionalFlagArt art;
        regional_flag_record_parse(encoded, &art);
        ColrPaintProgram* const program = workspace();
        if (!program || !regional_flag_compile(art, program)) return false;
    }
    stage_frame(media, key, static_cast<u32>(sizeof(ColrPaintProgram)), request_id, 0, 0);
    media->frame_duration_us = timing.duration_us;
    media->frame_index = frame_index;
    media->frame_count = lottie ? timing.frames : 0;
    media->frame_play_count = 0;
    media->frame_cache_generation = 0;
    media->frame_canvas_width = static_cast<u16>(pixels);
    media->frame_canvas_height = static_cast<u16>(pixels);
    reset_value(&media->frame_webp_image);
    media->frame_webp_image.width = media->frame_webp_image.height = lottie ? pixels : 64;
    media->frame_kind =
        lottie ? AccountMediaFrameKind::lottie_paint : AccountMediaFrameKind::regional_flag_paint;
    mark_frame_ready(media, key);
    return true;
}

bool publish_bundled_flag(AccountMedia* media, MediaAssetKey key) noexcept {
    return publish_vector(media, key, regional_flag_bundled_record(static_cast<u16>(key.id)), 0);
}

bool consume_response(void* opaque, const CdnClientResponse& response,
                      ConstSlice<u8> body) noexcept {
    auto* context = static_cast<ConsumeContext*>(opaque);
    AccountMedia* media = context->media;
    if (!media->active || response.request_id != media->active_request_id) return true;
    const auto fail = [&](const AccountMediaRequestResult& failure) noexcept {
        remember_failure(media, media->active_key, context->now_ms, failure);
        return true;
    };
    bool refused = !response.transport_ok();
    if (media->progressive_active) {
        const auto policy = cdn_client_response_policy(response);
        const auto accepted = account_media_accept_progressive(media, response, body);
        if (accepted == ProgressiveVideoAccept::progress && policy.range_first == 0 &&
            policy.disposition == CdnResponseDisposition::accept_partial) {
            const auto body_failure = account_media_video_body_failure(body);
            if (body_failure != AccountMediaVideoFailure::none) {
                auto failure = result(AccountMediaRequestState::unsupported, AccountMediaError::decode);
                failure.video_failure = body_failure;
                return fail(failure);
            }
        }
        if (accepted == ProgressiveVideoAccept::progress || accepted == ProgressiveVideoAccept::ignored ||
            accepted == ProgressiveVideoAccept::refresh_required) {
            media->progressive_continue = true;
            return true;
        }
        // Else a failed range, or the server ignored Range and sent the whole bounded entity.
        refused = refused || accepted == ProgressiveVideoAccept::failed;
    }
    if (refused) {
        auto failure = result(AccountMediaRequestState::failed,
                              response.transport_ok() ? AccountMediaError::http : AccountMediaError::client);
        failure.client_error = response.error;
        failure.client_native_error = static_cast<u16>(response.native_error);
        failure.http_error = response.http_error;
        return fail(failure);
    }
    const CdnResponseResult policy = cdn_client_response_policy(response);
    const ConstSlice<u8> conditional_etag{response.conditional_etag, response.conditional_etag_bytes};
    const MediaAssetKind kind = media->active_key.kind;
    const bool url_key =
        kind == MediaAssetKind::attachment || kind == MediaAssetKind::embed || kind == MediaAssetKind::profile_image;
    if (lottie_asset(media->active_key)) {
        bool published = false;
        if (policy.status_code == 200 && policy.body_bytes == body.count &&
            body.count <= cdn_encoded_body_limit(media->active_image_type)) {
            published = publish_vector(media, media->active_key, body, response.request_id);
            if (published) {
                const auto stored = encoded_media_cache_store(
                    media->pipeline.cache, media->active_key, body,
                    {policy.etag, policy.expires_at_seconds, policy.store_allowed, policy.must_revalidate});
                if (stored.stored()) media->frame_cache_generation = stored.generation;
            }
        } else if (policy.status_code == 304 && !body.count && conditional_etag.count) {
            auto lease = encoded_media_cache_acquire(media->pipeline.cache, media->active_key, 0);
            const bool matches = lease.acquired && lease.lookup.etag.count == conditional_etag.count &&
                                 bytes_equal(lease.lookup.etag.data, conditional_etag.data, conditional_etag.count);
            if (matches)
                published = publish_vector(media, media->active_key, lease.lookup.bytes, response.request_id, 0,
                                           lease.lookup.content_identity);
            if (published && policy.store_allowed) media->frame_cache_generation = lease.lookup.generation;
            if (lease.acquired) encoded_media_cache_release(media->pipeline.cache, &lease);
            if (published) {
                if (policy.store_allowed)
                    encoded_media_cache_refresh(media->pipeline.cache, media->active_key,
                                                policy.expires_at_seconds, policy.must_revalidate,
                                                policy.etag);
                else encoded_media_cache_erase(media->pipeline.cache, media->active_key);
            }
        }
        if (!published) fail(result(AccountMediaRequestState::failed, AccountMediaError::decode));
    } else if (audio_image_type(media->active_image_type)) {
        CdnEncodedAudioResult decoded;
        cdn_media_pipeline_admit_audio(&decoded, &media->pipeline, media->active_key, policy, body,
                                       conditional_etag, media->audio_cancelled,
                                       media->audio_cancel_context);
        if (!decoded.ready() ||
            !publish_audio_source(media, media->active_key, &decoded, response.request_id)) {
            auto failure =
                result(AccountMediaRequestState::failed, !policy.ok()      ? AccountMediaError::http
                                                         : decoded.ready() ? AccountMediaError::memory
                                                                           : AccountMediaError::decode);
            failure.http_error = policy.error;
            fail(failure);
        }
    } else if (video_asset(media->active_key) && media->active_image_type == CdnImageType::mp4) {
        const bool catalog = media->active_key.kind == MediaAssetKind::catalog_preview;
        const auto body_failure = account_media_video_body_failure(body);
        // A picker tile decodes at most an image-sized source.
        if (policy.ok() &&
            (body_failure != AccountMediaVideoFailure::none ||
             (catalog && body.count > kAccountMediaCatalogVideoMaximumBytes))) {
            auto failure = result(AccountMediaRequestState::unsupported, AccountMediaError::decode);
            failure.video_failure = body_failure;
            return fail(failure);
        }
        account_media_release_video(media);
        if (!policy.ok() ||
            !mp4_decoder_initialize(ensure_mp4_decoder(media), body, media->active_proxy_width,
                                    media->active_proxy_height, media->video_device)) {
            AccountMediaRequestResult failure =
                policy.ok() ? video_failure(*media->mp4_decoder)
                            : result(AccountMediaRequestState::failed, AccountMediaError::http);
            failure.http_error = policy.error;
            return fail(failure);
        }
        adopt_mp4_source(media);
        const Mp4DecodedFrame decoded = mp4_decoder_read(media->mp4_decoder);
        if (!decoded.ok()) return fail(video_failure(*media->mp4_decoder));
        if (catalog && policy.store_allowed && body.count <= kAccountMediaProgressiveCacheMaximumBytes)
            encoded_media_cache_store(
                media->pipeline.cache, media->active_key, body,
                {policy.etag, policy.expires_at_seconds, policy.store_allowed, policy.must_revalidate});
        publish_mp4_frame(media, media->active_key, decoded, response.request_id,
                          media->active_source_message_id, media->active_source_message_revision, 0);
    } else if (url_key && media->active_image_type == CdnImageType::jpeg) {
        CdnStaticJpegResult decoded;
        cdn_media_pipeline_admit_static_jpeg(&decoded, &media->pipeline, media->active_key, policy, body,
                                             conditional_etag);
        if (decoded.state == CdnStaticJpegState::jpeg_workspace_required && ensure_jpeg_workspace(media)) {
            cdn_media_pipeline_admit_static_jpeg(&decoded, &media->pipeline, media->active_key, policy,
                                                 body, conditional_etag);
        }
        if (!decoded.decoded()) {
            auto failure =
                admit_failure(policy, decoded.state, decoded.state == CdnStaticJpegState::jpeg_workspace_required);
            failure.jpeg_error = decoded.decode.error;
            return fail(failure);
        }
        publish_jpeg_frame(media, media->active_key, decoded, response.request_id,
                           media->active_source_message_id, media->active_source_message_revision);
    } else if (webp_asset(media->active_key) && animated_asset(media->active_key)) {
        CdnAnimatedWebpResult decoded;
        cdn_media_pipeline_admit_animated_webp(&decoded, &media->pipeline, media->active_key, policy, body,
                                               conditional_etag);
        if (decoded.state == CdnAnimatedWebpState::lossy_workspace_required &&
            ensure_lossy_webp_workspace(media)) {
            cdn_media_pipeline_admit_animated_webp(&decoded, &media->pipeline, media->active_key, policy,
                                                   body, conditional_etag);
        }
        if (!decoded.decoded()) {
            auto failure =
                admit_failure(policy, decoded.state, decoded.state == CdnAnimatedWebpState::lossy_workspace_required);
            failure.webp_error = decoded.decode.frame_decode.error;
            failure.animated_webp_error = decoded.decode.error;
            failure.lossy_webp_error = decoded.decode.lossy_decode.error;
            return fail(failure);
        }
        publish_animated_webp_frame(media, media->active_key, decoded, response.request_id);
    } else if (webp_asset(media->active_key) || (url_key && media->active_image_type == CdnImageType::webp)) {
        CdnStaticWebpResult decoded;
        cdn_media_pipeline_admit_static_webp(&decoded, &media->pipeline, media->active_key, policy, body,
                                             conditional_etag);
        if (decoded.state == CdnStaticWebpState::lossy_workspace_required &&
            ensure_lossy_webp_workspace(media)) {
            cdn_media_pipeline_admit_static_webp(&decoded, &media->pipeline, media->active_key, policy,
                                                 body, conditional_etag);
        }
        if (!decoded.decoded()) {
            auto failure =
                admit_failure(policy, decoded.state, decoded.state == CdnStaticWebpState::lossy_workspace_required);
            failure.webp_error = decoded.decode.error;
            failure.lossy_webp_error = decoded.lossy_decode.error;
            return fail(failure);
        }
        publish_webp_frame(media, media->active_key, decoded, response.request_id,
                           media->active_source_message_id, media->active_source_message_revision);
    } else if (apng_asset(media->active_key) ||
               (catalog_png_key(media->active_key) &&
                (png_animation_body(body) ||
                 (response.status_code == 304 &&
                  catalog_png_cached_animation(media, media->active_key, 0))))) {
        if (!ensure_apng_workspace(media))
            return fail(result(AccountMediaRequestState::failed, AccountMediaError::memory));
        CdnApngResult decoded;
        cdn_media_pipeline_admit_apng(&decoded, &media->pipeline, media->active_key, policy, body,
                                      conditional_etag);
        if (!decoded.decoded()) {
            auto failure = admit_failure(policy, decoded.state);
            failure.apng_error = decoded.decode.error;
            return fail(failure);
        }
        publish_apng_frame(media, media->active_key, decoded, response.request_id);
    } else if (gif_asset(media->active_key)) {
        CdnGifResult decoded;
        cdn_media_pipeline_admit_gif(&decoded, &media->pipeline, media->active_key, policy, body,
                                     conditional_etag);
        if (!decoded.decoded()) {
            auto failure = admit_failure(policy, decoded.state);
            failure.gif_error = decoded.decode.error;
            return fail(failure);
        }
        publish_gif_frame(media, media->active_key, decoded, response.request_id);
    } else {
        CdnStaticPngResult decoded;
        cdn_media_pipeline_admit_static_png(&decoded, &media->pipeline, media->active_key, policy, body,
                                            conditional_etag);
        if (!decoded.decoded()) {
            auto failure = admit_failure(policy, decoded.state);
            failure.png_error = decoded.decode.error;
            return fail(failure);
        }
        publish_png_frame(media, media->active_key, decoded, response.request_id,
                          media->active_source_message_id, media->active_source_message_revision);
    }
    return true;
}

}
}
