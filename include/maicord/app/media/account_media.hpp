#pragma once

#include "maicord/app/media/cdn_media_pipeline.hpp"
#include "maicord/platform/decode/mp4_decoder.hpp"
#include "maicord/app/net/cdn_client.hpp"
#include "maicord/media/video/gpu_video_frame.hpp"
#include "maicord/media/containers/track_info.hpp"
#include "maicord/app/media/local_draft_preview.hpp"
#include "maicord/app/media/attachment_media_probe.hpp"
#include "maicord/render/effects/lottie_program.hpp"

namespace maicord {

struct Mp4Decoder;
struct ProgressiveVideoFetch;
struct EmbedResolver;
struct AccountMediaCollection;

inline constexpr u32 kAccountMediaCacheEntryCapacity = 2'048;
inline constexpr u32 kAccountMediaCachePageCapacity = 4'096;
inline constexpr u32 kAccountMediaCacheIndexCapacity = 4'096;
// Negative media results are cached in small four-way hash tables (AccountMediaFailureTable): one per media lane, and
// the worker's admission table. A visible channel can contain far more than sixteen unsupported external embed URLs,
// so a linear cache would retry and log every bad URL on each paint pump.
inline constexpr u32 kAccountMediaFailureCapacity = 128;
inline constexpr u32 kAccountMediaFailureWays = 4;
inline constexpr u64 kAccountMediaFailureRetryMs = 60 * 1000;

enum class AccountMediaRequestState : u8 {
    invalid,
    ready,
    queued,
    pending,
    busy,
    retry_wait,
    refresh_required,
    unsupported,
    failed,
};

enum class AccountMediaError : u8 { none, invalid_input, memory, client, target, cache, http, decode };

enum class AccountMediaVideoFailure : u8 {
    none,
    invalid_input,
    truncated_stream,
    malformed_stream,
    unsupported_stream,
    memory,
    unsupported_backend,
    device_removed,
    native_failure,
    demux_malformed,
    demux_unsupported,
    demux_no_video,
    unexpected_gif,
    unexpected_png,
    unexpected_webp,
    unexpected_jpeg,
    unexpected_avif,
    // This computer has no decoder for the codec (kVideoDecoderMissing): the result stays for the session.
    missing_h264_decoder,
    missing_hevc_decoder,
};

struct AccountMediaRequestResult {
    u64 retry_at_ms;
    CdnClientError client_error;
    CdnHttpError http_error;
    PngError png_error;
    WebpError webp_error;
    ApngError apng_error;
    GifError gif_error;
    JpegError jpeg_error;
    AnimatedWebpError animated_webp_error;
    LossyWebpError lossy_webp_error;
    AttachmentUrlError attachment_url_error;
    MediaUrlError media_url_error;
    CdnTargetError target_error;
    AccountMediaRequestState state;
    AccountMediaError error;
    AttachmentQueryError attachment_query_error;
    AccountMediaVideoFailure video_failure;
    // Metadata is available even if the selected collection track fails.
    u16 collection_count, collection_track;
    bool collection_more;
    // The codec admission's state (a Cdn...State) when the response failed there: 1 (invalid) is a key that
    // admission refuses before decoding. For a movie that the container demuxer refused (video_failure
    // demux_unsupported), the Mp4DemuxRefusal of the check that refused it. Diagnostics only.
    u8 admit_state;
    // The CDN client's system error (CdnClientResponse::native_error): a Win32 or Winsock code (Linux maps errno to
    // these), all below 65536. Diagnostics only.
    u16 client_native_error;

    constexpr bool ok() const noexcept { return error == AccountMediaError::none; }
};

enum class AccountMediaFrameKind : u8 {
    none,
    png_scanlines,
    straight_rgba8,
    apng_scanlines,
    gif_indices,
    animated_webp_rgba8,
    vp8_keyframe,
    animated_webp_vp8,
    jpeg_coefficients,
    video_nv12_gpu = 10, // Values 9 and 12 are reserved.
    // Worker-compiled ColrPaintProgram bytes (64 px flags, 128 px Lottie).
    regional_flag_paint = 11,
    lottie_paint = 13,
    audio_source = 14, // Metadata only; its encoded source stays with the worker.
};
constexpr bool animated_webp_frame_kind(AccountMediaFrameKind kind) noexcept {
    return kind == AccountMediaFrameKind::animated_webp_rgba8 || kind == AccountMediaFrameKind::animated_webp_vp8;
}
constexpr bool video_frame_kind(AccountMediaFrameKind kind) noexcept {
    return kind == AccountMediaFrameKind::video_nv12_gpu;
}

enum class AccountMediaSourceKind : u8 { none, message, catalog_preview, local_draft_preview };

struct AccountMediaFrame {
    u64 content_identity;
    const GpuVideoFrame* gpu_video;
    const PngImage* image;
    const GifPalette* gif_palette;
    const Vp8Keyframe* vp8_frame;
    const Vp8ControlHeader* vp8_header;
    const Vp8ModeWorkspace* vp8_modes;
    const Vp8CoefficientWorkspace* vp8_coefficients;
    const JpegImage* jpeg_image;
    const JpegCoefficientWorkspace* jpeg_coefficients;
    ConstSlice<u8> bytes;
    MediaAssetKey key;
    u64 request_id;
    u64 source_message_id;
    u64 duration_us;
    u32 width;
    u32 height;
    u32 row_pitch;
    u32 frame_index;
    u32 frame_count;
    u32 play_count;
    u32 source_message_revision;
    union {
        ApngFrame apng_frame;
        GifFrame gif_frame;
        AnimatedWebpFrame animated_webp_frame;
    };
    // Animated WebP canvas colour, always transparent black: ANIM's background
    // colour is a hint that browsers and libwebp's WebPAnimDecoder ignore (the
    // canvas starts and disposes transparent, like GIF and APNG), so
    // transparent pixels show the chat behind them.
    u32 background_rgba;
    u16 cache_generation;
    // Video: natural square-pixel display extent. width/height and gpu_video
    // hold decoded pixel extents. Other animations: composition canvas.
    u16 canvas_width;
    u16 canvas_height;
    AccountMediaFrameKind kind;
    u64 source_catalog_scope;
    u32 source_catalog_generation;
    AccountMediaSourceKind source_kind;
    // Nonzero only for a worker-owned local GPU poster. Not a content hash.
    u64 lease_serial;
};

inline bool local_draft_preview_frame_matches(const AccountMediaFrame& frame,
                                              const AccountMediaLocalPreviewRequest& request) noexcept {
    return frame.source_kind == AccountMediaSourceKind::local_draft_preview &&
           media_asset_key_equal(frame.key, request.key) &&
           frame.source_catalog_scope == request.owner_scope &&
           frame.source_catalog_generation == request.owner_generation &&
           frame.source_message_id == request.key.id &&
           frame.source_message_revision == request.key.variant;
}

struct AccountMediaCatalogPreviewRequest {
    Utf8View url;
    MediaAssetKey key;
    u64 catalog_scope;
    u32 catalog_generation;
    u16 width;
    u16 height;
    MediaAttachmentFormat format;
    // Borrowed host device for an MP4 (VIDEO favourite) tile's hardware
    // decoder; it must outlive account stop. Other formats ignore it.
    GpuDevice* video_device;
};

struct AccountMediaRequestOptions {
    // Opt-in bounded range fetching for a non-looping inline MP4 embed.
    // Attachments already stream; GIFV/catalog animation retains whole files.
    u8 progressive;
    // The media worker also logs every format the provider offers, one line each (Developer Mode).
    u8 list_formats;
    // Zero uses the widget's starting track; otherwise a one-based collection index.
    u16 collection_track;
};
struct AccountMediaAttachmentRequest {
    Utf8View signed_url;
    MediaAssetKey key;
    u64 source_message_id;
    u32 source_message_revision;
    u16 proxy_width;
    u16 proxy_height;
    CdnImageType image_type;
    AccountMediaRequestOptions options;
    // Borrowed from the host. It must outlive account stop; the decoder's
    // device manager takes its own COM reference while playback is active.
    GpuDevice* video_device;
};

struct AccountMediaGuildIconRequest {
    Utf8View icon_hash;
    MediaAssetKey key;
    u32 size; // the CDN size: a power of two from 16 through 4096, zero selects 128
};

struct AccountMediaFailure {
    MediaAssetKey key;
    u64 retry_at_ms; // 0: an empty entry; ~0: never retried
    // A request that waits out the failure reports it again, so the pump can show a missing decoder.
    AccountMediaVideoFailure video_failure;
    // A failure that no request saw: another request took its lane first (the worker's queue). The next request for
    // the key answers with it, once, so the pump reports it. lost_state and the two errors say which.
    bool lost;
    AccountMediaRequestState lost_state;
    AccountMediaError lost_error;
    CdnHttpError lost_http_error;
};
struct AccountMediaFailureTable {
    AccountMediaFailure entries[kAccountMediaFailureCapacity];
};
// The key's entry, or null.
AccountMediaFailure* account_media_failure_find(AccountMediaFailureTable* table, const MediaAssetKey& key) noexcept;
// Into the key's entry, else the bucket's first empty way, else its first way eligible soonest.
void account_media_failure_remember(AccountMediaFailureTable* table, const MediaAssetKey& key, u64 retry_at_ms,
                                    AccountMediaVideoFailure video_failure) noexcept;

struct AccountMediaEncodedAudioSource {
    MediaAssetKey key;
    EncodedMediaCacheLease lease;
    ConstSlice<u8> bytes;
    EncodedAudioMetadata metadata;
    void* transient_allocation;
    u64 content_identity;
    u64 source_message_id;
    u64 duration_us;
    u32 source_message_revision;
    u16 cache_generation;
};
#if defined(__ANDROID__)
// The read Lottie documents of the picker's stickers on their shared lane (account_media_worker_lanes.cpp, queue), as
// Discord's Android client keeps one parse a sticker cell: at most kPickerLottieDocuments and kPickerLottieDocumentBytes
// of indexes; the one shown least recently goes first. They go when no picker frame came for kPickerLottieIdleMs.
inline constexpr u32 kPickerLottieDocuments = 24;
inline constexpr usize kPickerLottieDocumentBytes = usize{12} << 20;
inline constexpr u32 kPickerLottieIdleMs = 3'000;
struct PickerLottieDocument {
    LottieDocument document;
    u64 identity; // the cache content read; 0: a free slot
    u64 used;     // when last used, by the set's own count
};
struct PickerLottieDocuments {
    PickerLottieDocument slots[kPickerLottieDocuments];
    u64 clock;
    usize bytes;
    u32 count;
};
#endif

struct AccountMedia {
    CdnClient client;
    EncodedMediaCache cache;
    CdnMediaPipeline pipeline;
    PngImage frame_image;
    WebpImage frame_webp_image;
    JpegImage frame_jpeg_image;
    Vp8Keyframe frame_vp8;
    Vp8ControlHeader frame_vp8_header;
    union {
        ApngFrame frame_apng;
        GifFrame frame_gif;
        AnimatedWebpFrame frame_animated_webp;
    };
    GifPalette frame_gif_palette;
    Vp8lWorkspace* webp_workspace;
    // JPEG and lossy WebP share one reservation. Each decode starts the required
    // trivial object lifetime. Pipeline pointers name the active frame storage.
    // VP8L alpha stays separate because lossless and lossy decode can overlap.
    LossyWebpWorkspace* lossy_webp_workspace;
    AnimatedWebpWorkspace* animated_webp_workspace;
    ApngWorkspace* apng_workspace;
    GifWorkspace* gif_workspace;
    JpegWorkspace* jpeg_workspace;
    Mp4Decoder owned_mp4_decoder;
    Mp4Decoder* mp4_decoder;
    GpuDevice* video_device;
    MediaAssetKey active_key;
    MediaAssetKey frame_key;
    MediaAssetKey mp4_key;
    void* allocation;
    void* expanded_scanlines;
    void* lottie_workspace;
    // The Lottie document whose frames this media compiles, read once from the cache content `lottie_identity`
    // (0: none kept). See publish_vector.
    LottieDocument lottie_document;
    u64 lottie_identity;
#if defined(__ANDROID__)
    PickerLottieDocuments picker_documents;
#endif
    u64 request_id;
    u64 active_request_id;
    u64 frame_request_id;
    u64 active_source_message_id;
    u64 frame_source_message_id;
    u64 active_catalog_scope;
    u64 frame_catalog_scope;
    u64 frame_duration_us;
    u64 mp4_source_message_id;
    u64 mp4_content_identity;
    // Monotonic time the resident decoder last published a frame. Worker
    // admission keeps actively playing decoders off new video sources.
    u64 mp4_used_ms;
    u32 frame_bytes;
    u32 frame_index;
    u32 frame_count;
    u32 frame_play_count;
    u32 mp4_source_message_revision;
    u32 active_source_message_revision;
    u32 frame_source_message_revision;
    u32 active_catalog_generation;
    u32 frame_catalog_generation;
    AccountMediaRequestResult last_failure;
    AccountMediaFailureTable failed;
    bool active;
    bool frame_ready;
    bool client_started;
    bool started;
    bool owns_cache;
    u16 frame_cache_generation;
    u16 frame_canvas_width;
    u16 frame_canvas_height;
    u16 mp4_generation;
    u16 active_proxy_width;
    u16 active_proxy_height;
    AccountMediaFrameKind frame_kind;
    CdnImageType active_image_type;
    AccountMediaEncodedAudioSource audio_source;
    AccountMediaCollection* collection;
    u16 audio_generation;
    OggOpusCancelled audio_cancelled;
    void* audio_cancel_context;
    // Attachment MP4s stream through HTTP Range into this lane-owned sparse
    // source, which the decoder borrows; released only after the decoder.
    ProgressiveVideoFetch* progressive;
    ProgressiveVideoFetch* progressive_audio;
    EmbedResolver* provider_resolver; // Published once; released only after the lane joins.
    bool progressive_active;
    bool progressive_continue;
    // The last YouTube pick of this lane and the asset it plays (requests.cpp). The status of the session reports it.
    MediaPlaybackQuality quality;
    MediaAssetKey quality_key;
};

// Complete progressive sources at most this large enter the encoded cache.
inline constexpr u32 kAccountMediaProgressiveCacheMaximumBytes = 2u * 1024u * 1024u;
// A VIDEO GIF favourite's picker tile source (Klipy's MP4s are well under 1 MiB).
inline constexpr u32 kAccountMediaCatalogVideoMaximumBytes = 16u * 1024u * 1024u;

// A null shared_cache gives the media its own encoded cache.
AccountMediaRequestResult account_media_initialize(AccountMedia* media,
                                                   EncodedMediaCache* shared_cache = nullptr) noexcept;
// Strong image signatures distinguish a proxy poster from malformed MP4
// without exposing bytes or weakening the decoder's format validation.
AccountMediaVideoFailure account_media_video_body_failure(const ConstSlice<u8>& body) noexcept;
// A guild_icon_hash names a hash-addressed guild icon, user avatar or group DM icon, fetched at identity_size (zero:
// 128). The asset key stays size-free so every surface shares one decode.
AccountMediaRequestResult account_media_request_static_asset(AccountMedia* media, const MediaAssetKey& key,
                                                             u64 monotonic_now_ms, u64 unix_now_seconds,
                                                             const Utf8View& guild_icon_hash = {},
                                                             u32 identity_size = 0) noexcept;
AccountMediaRequestResult account_media_request_attachment(AccountMedia* media,
                                                           const AccountMediaAttachmentRequest& request,
                                                           u64 monotonic_now_ms,
                                                           u64 unix_now_seconds) noexcept;
AccountMediaRequestResult account_media_request_catalog_preview(
    AccountMedia* media, const AccountMediaCatalogPreviewRequest& request, u64 monotonic_now_ms,
    u64 unix_now_seconds) noexcept;
// Worker-only: local bytes are decoded through the worker's codec workspaces
// and shared encoded cache. This never submits CDN traffic.
AccountMediaRequestResult account_media_decode_local_preview(AccountMedia*,
                                                             const AccountMediaLocalPreviewRequest&,
                                                             const ConstSlice<u8>& encoded) noexcept;
// Worker-only composer MP4/MOV poster. The file is read through `read` (exact
// reads; false cancels) into a sparse lane-owned source: the movie header and
// the first samples only. The first frame is published as a GPU NV12 frame;
// the decoder and source stay on the lane until account_media_release_video
// (the next lane command, preview retirement or account stop). Missing
// devices, unsupported codecs and malformed files fail without a retry.
AccountMediaRequestResult account_media_decode_local_video_preview(AccountMedia*,
                                                                   const AccountMediaLocalPreviewRequest&,
                                                                   AttachmentProbeRead read,
                                                                   void* context) noexcept;
// True while the lane's decoder holds a local draft preview poster.
bool account_media_local_video_resident(const AccountMedia*) noexcept;
AccountMediaRequestResult account_media_advance_animation(AccountMedia* media, const MediaAssetKey& key,
                                                          u16 cache_generation, u32 frame_index,
                                                          u64 unix_now_seconds) noexcept;
bool account_media_pump(AccountMedia* media, u64 monotonic_now_ms, u64 unix_now_seconds) noexcept;
bool account_media_take_frame(AccountMedia* media, AccountMediaFrame* frame) noexcept;
// Returns scanline storage a large decode grew past the lane's own, once its
// frame is taken; the next decode grows again if it needs to.
bool account_media_trim_scanlines(AccountMedia* media) noexcept;
// Frees the kept Lottie document: its animation's frames stopped coming to this media.
void account_media_release_lottie(AccountMedia* media) noexcept;
#if defined(__ANDROID__)
void account_media_release_picker_documents(AccountMedia* media) noexcept;
// The bytes the read documents of the picker's stickers hold in all lanes now, and the most they held (`peak`).
usize account_media_picker_document_bytes(usize* peak) noexcept;
#endif
bool account_media_video_matches(const AccountMedia* media, const MediaAssetKey& key,
                                 u16 cache_generation = 0) noexcept;
// Only a ready collection source publishes a count / one-based selected track.
struct AccountMediaCollectionState { u16 count{}, track{}; bool more{}; };
struct AccountMediaCollectionTitleRequest {
    MediaAssetKey key;
    u32 source_revision;
    u16 track;
    bool fetch;
};
// UI thread, only while the owning lane is idle, published or selected. The
// queue and IDs are immutable in these phases; cache updates stay on UI.
// The loading worker may seed its cache before publishing the queue.
bool account_media_collection_title(AccountMedia*, const AccountMediaCollectionTitleRequest&, MediaTrackTitle*, MediaTrackId*, u64* retry_at_ms) noexcept;
bool account_media_collection_title_batch(AccountMedia*, const AccountMediaCollectionTitleRequest&, SoundcloudTitleBatch*) noexcept;
bool account_media_collection_title_store(AccountMedia*, const AccountMediaCollectionTitleRequest&, const MediaTrackId& track_id,
    const MediaTrackTitle&, u64 retry_at_ms) noexcept;
AccountMediaCollectionState account_media_collection_state(const AccountMedia*, const MediaAssetKey&, bool ready = true) noexcept;
bool account_media_audio_matches(const AccountMedia*, const MediaAssetKey&, u16 cache_generation = 0) noexcept;
// Worker only, after joined playback releases its borrowed demux/source.
void account_media_release_audio_source(AccountMedia*) noexcept;
// Worker only: releases the MP4 decoder, then the progressive source it borrows.
void account_media_release_video(AccountMedia*) noexcept;
// Worker only: stores a complete, small progressive source once.
void account_media_cache_progressive(AccountMedia*, const MediaAssetKey&) noexcept;
// Worker only: submits one range of the lane's progressive source.
bool account_media_submit_progressive(AccountMedia*, CdnByteRange, bool audio = false) noexcept;
struct ProgressiveVideoNext;
enum class ProgressiveVideoAccept : u8;
ProgressiveVideoNext account_media_progressive_next(AccountMedia*, bool read_ahead, u64 now_seconds,
                                                    ProgressiveVideoFetch** selected) noexcept;
ProgressiveVideoAccept account_media_accept_progressive(AccountMedia*, const CdnClientResponse&, const ConstSlice<u8>&) noexcept;
void account_media_cancel_provider(AccountMedia*) noexcept;
HANDLE account_media_notification_handle(const AccountMedia* media) noexcept;
bool account_media_stop(AccountMedia* media, u32 timeout_ms) noexcept;

static_assert(sizeof(AccountMediaRequestResult) == 32);
static_assert(offsetof(AccountMediaRequestResult, state) == 20);
static_assert(offsetof(AccountMediaRequestResult, error) == 21);
static_assert(offsetof(AccountMediaRequestResult, attachment_query_error) == 22);
static_assert(offsetof(AccountMediaRequestResult, video_failure) == 23);
static_assert(sizeof(AccountMediaAttachmentRequest) == 64);
static_assert(sizeof(AccountMediaGuildIconRequest) == 40);
static_assert(sizeof(AccountMediaCatalogPreviewRequest) == 64);
static_assert(sizeof(AccountMediaFrame) == 232);

}
