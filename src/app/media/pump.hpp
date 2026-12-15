#pragma once

#include "media.hpp"
#include "maicord/ui/account/profile_media.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "../shell/state.hpp"
#if defined(__ANDROID__)
#include "../shell/touch_shell.hpp"
#endif
#include "../../render/d3d11/renderer_interaction_state.hpp"

namespace maicord {
enum class CdnImageType : u8;
}

namespace maicord::app_detail {

struct ApplicationMediaPump {
    // On a phone the touch stack decides which page the chat's and the members' media belong to: the pump reads it once
    // (the chat page and the channel details page on screen). Elsewhere the chat is the page shown.
    explicit ApplicationMediaPump(Application& source) noexcept
        : application(source)
#if defined(__ANDROID__)
        , chat_page_shown(application_touch_shell_chat_shown()),
          details_page_shown(application_touch_shell_details_shown())
#endif
    {
    }

    // A refused frame is deferred: its asset backs off (media_asset_failures.hpp); nothing fails the pump.
    enum class MediaFrameUploadResult : u8 { uploaded, deferred };

    // The state of one pump pass, read by every request below: the clocks, the uploads taken so
    // far against kMessageMediaUploadBudget and the caller's repaint flag (null when it has none).
    u64 now_ms{}, now_seconds{}, now_us{};
    u32 uploads{};
    bool* repaint{};
    ApplicationMediaPump& pass(u64 ms, u64 seconds, u64 us, bool* repaint_flag) noexcept {
        now_ms = ms;
        now_seconds = seconds;
        now_us = us;
        repaint = repaint_flag;
        surface_mask = 0;
        return *this;
    }

    bool request_profile_media(const ProfileMedia& media, bool* stop, bool play = true,
                               AccountMediaRequestResult* failure = nullptr) noexcept {
        return request_url_picture(media.key, media.url.view(), stop, play, failure, &media.rectangle,
                                   media.playback_epoch);
    }
    // The request behind request_profile_media, for a picture whose URL the caller holds: no ProfileMedia to fill.
    // `drawn` is where the picture shows (the failure log names its size). A URL longer than a ProfileMedia holds
    // asks for nothing.
    bool request_url_picture(const MediaAssetKey& key, const Utf8View& url, bool* stop, bool play = true,
                             AccountMediaRequestResult* failure = nullptr, const UiRect* drawn = nullptr,
                             u64 playback_epoch = 0) noexcept;
    // A profile card's avatar colours (banner fill, avatar theme): read when resident, else requested.
    bool read_avatar_colors(ProfileScene& scene, bool* stop) noexcept;
    bool request_stream_previews(bool* stop) noexcept;
    // A refused asset waiting out its backoff (media_asset_failures.hpp): no request fetches or decodes it.
    __declspec(noinline) bool asset_backed_off(const MediaAssetKey& key) const noexcept;
    Application& application;
    bool chat_page_shown = true, details_page_shown = false;
    // The renderer's surface mask as the pass began: read once, at the pass's first use, and every request below
    // tests that answer instead of asking again. A pass with nothing to ask never reads it. `surface_mask` is 0
    // until then, the mask with the top bit set after (no surface has it).
    u32 surfaces() const noexcept {
        const u32 value = surface_mask;
        return value ? value : read_surfaces();
    }
    __declspec(noinline) u32 read_surfaces() const noexcept {
        return surface_mask = d3d11_renderer_surfaces(application.renderer) | 0x80000000u;
    }
    mutable u32 surface_mask{};
    ApplicationMediaPumpResult result{};
    bool prefetch_only = false;
    bool visibility_only = false;
    // Set by scan_visible_media: the scan ran to its end, no request or budget stopped it.
    bool scan_finished = false;
    bool content_media_visible() const noexcept;
    // A media layer of a conversation row, as the navigation scene shows it; false for a row with none.
    bool private_row_media(u32 index, UiPrivateRowMedia layer, ProfileMedia* media) const noexcept;
    // True for the tag badge or nameplate of a visible conversation row, whatever covers the chat.
    bool private_row_media_is_current(const MediaAssetKey& key) const noexcept;
    // The DM profile panel's media show with the chat's: a page in the chat's place hides both. The touch shell's
    // You page shows over any such page (d3d11_renderer_you_page), the Friends page under Home included.
    bool dm_profile_media_visible() const noexcept {
        return content_media_visible() || d3d11_renderer_you_page(application.renderer);
    }
    bool pump_covered_animations(bool* repaint) noexcept;
    bool catalog_media_visible() const noexcept;
    bool search_media_visible() const noexcept;
    bool request_picker_emoji() noexcept;
    bool request_inline_flags() noexcept;
    bool request_catalog_previews() noexcept;
    bool media_key_is_current(const MediaAssetKey& key) noexcept;
    // The atlas that holds `key`: the preview atlas for large downscaled previews.
    MediaAtlas* upload_atlas(const MediaAssetKey& key) noexcept;
    // True when an animated key is resident and its timeline is observed (play) or merely present (held
    // frame). Otherwise force_request says whether the request must bypass its residency check.
    bool animation_resident(const MediaAssetKey& key, bool* force_request, bool play = true) noexcept;
    bool avatar_key_is_current(const MediaAssetKey& key) noexcept;
    bool channel_icon_key_is_current(const MediaAssetKey& key) noexcept;
    bool request_pinned_messages_avatars(bool* stop) noexcept;
    bool request_forum_avatars(bool* stop) noexcept;
    bool request_forum_thumbnails(bool* stop) noexcept;
    bool request_friends_avatars(bool* stop) noexcept;
    // An identity tile's picture: a server icon through the rail's request, any other by its avatar request.
    bool request_identity_media(const MediaAssetKey& key, const Utf8View& hash, bool* stop) noexcept;
    bool request_forward_identities(bool* stop) noexcept;
    // Opaque Settings: avatar rows (My account card) share the user-avatar cache. A content page's pictures
    // (UiSettingsAvatarMedia by preview slot) take the same requests.
    bool settings_avatar_is_current(const MediaAssetKey& key) const noexcept;
    bool request_settings_avatars() noexcept;
    bool request_settings_media(const UiSettingsAvatarMedia& media, bool* stop) noexcept;
    bool request_content_page_media(bool* stop) noexcept;

    bool animation_frame_cache_descriptor(
        const AccountMediaFrame& frame, AnimationFrameCacheDescriptor* descriptor) noexcept;
    void capture_animation_frame(const AccountMediaFrame& frame) noexcept;
    __declspec(noinline) MediaFrameUploadResult
    upload_account_media_frame(const AccountMediaFrame& frame) noexcept;
    __declspec(noinline) AnimationVisualState* find_animation_visual(const MediaAssetKey& key,
                                                                     u32 generation) noexcept;
    __declspec(noinline) void release_animation_visual(MediaAssetKey key, u32 generation) noexcept;
    __declspec(noinline) void apply_animation_frame(const AnimationFrameAdvance& advance,
                                                    const AccountMediaFrame& frame, bool* repaint) noexcept;
    bool animation_frame_is_current(const AnimationFrameAdvance& advance, const AccountMediaFrame& frame,
                                    const AnimationVisualState& visual) noexcept;
    bool animation_advance_is_current(const AnimationFrameAdvance& advance,
                                      const AnimationVisualState& visual) noexcept;
    // Releases the animation of `key` unless its visual belongs to this source and the source is current.
    // source_current: the caller knows that the source is current (a shown picker cell), so no check runs.
    void retire_stale_message_animation(const MediaAssetKey& key, u64 source_message_id,
                                        u32 source_message_revision, bool source_current = false) noexcept;
    bool restore_cached_animation_frame(const AnimationFrameAdvance& advance, AnimationVisualState* visual,
                                        bool* repaint) noexcept;
    u32 find_pending_animation(const AnimationFrameAdvance& advance) noexcept;
    __declspec(noinline) AnimationFrameAdvance remove_pending_animation(u32 index) noexcept;
    // True when a pending advance took the frame (applied, deferred or dropped).
    bool consume_pending_animation_frame(const AccountMediaFrame& frame, bool* repaint) noexcept;
    bool pump_due_animations(bool* repaint) noexcept;

    __declspec(noinline) bool request_visible_static_media(const MediaAssetKey& key, bool* stop_scan,
                                                           bool force_request = false,
                                                           bool continue_on_busy = false) noexcept;
    // animate false requests the still rendition even for an a_ hash (a
    // non-animated icon URL); true the animation an a_ hash has.
    __declspec(noinline) bool request_visible_guild_icon(const GuildRecord& guild,
                                                         bool* stop_scan,
                                                         bool force_request = false,
                                                         bool animate = true) noexcept;
    __declspec(noinline) bool request_visible_user_avatar_value(u64 user_id, const Utf8View& avatar_hash, bool* stop_scan,
                                                                bool force_request = false) noexcept;
    // A default avatar fetched by its CDN URL, under the key every avatar list shares.
    bool request_visible_default_avatar(const MediaAssetKey& key, bool* stop_scan) noexcept;
    // A visible avatar by its key: a default avatar by URL, a custom one by its hash.
    __declspec(noinline) bool request_visible_avatar_media(const MediaAssetKey& key, const Utf8View& hash,
                                                           bool* stop_scan, bool force_request = false) noexcept;
    __declspec(noinline) bool request_visible_hashed_identity(const MediaAssetKey& key, const Utf8View& hash, bool* stop_scan,
                                                              bool force_request = false) noexcept;
    __declspec(noinline) bool request_visible_user_avatar(const UserRecord& user,
                                                          bool* stop_scan,
                                                          bool force_request = false) noexcept;
    // Finishes a request for one image: uploads a ready frame (the scan stops on a deferred upload or
    // the upload budget) and records the retry time of anything else. A busy lane stops the scan if
    // stop_on_busy.
    __declspec(noinline) bool settle_media_request(const AccountMediaRequestResult& requested,
                                                   const MediaAssetKey& key,
                                                   bool* stop_scan, bool stop_on_busy) noexcept;
    // The same for message attachments and embeds, whose frames must belong to the shown message.
    bool settle_message_media(const AccountMediaRequestResult& requested, const MediaAssetKey& key, u64 message_id,
                              bool* stop_scan) noexcept;
    __declspec(noinline) void log_message_media_failure(const char* item,
                                                        const AccountMediaRequestResult& failure,
                                                        const MediaAssetKey& key) noexcept;
    // A timeline video that this computer has no decoder for: its box shows why (message_scene_mark_unplayable).
    void mark_unplayable(const AccountMediaRequestResult& requested, u64 reveal_key) noexcept;
    __declspec(noinline) void trace_first_media_upload() noexcept;
    __declspec(noinline) CdnImageType cdn_image_type(MediaAttachmentFormat format) noexcept;
    __declspec(noinline) bool message_image_frame_is_current(const AccountMediaFrame& frame) noexcept;
    bool message_image_source_is_current(const MediaAssetKey& key, u64 source_message_id,
                                         u32 source_message_revision) noexcept;
    bool update_media_display_dimensions(const AccountMediaFrame& frame, bool* changed) noexcept;
    __declspec(noinline) bool request_visible_attachment(const MessageRecord& message,
                                                         const MessageRichAttachment& attachment,
                                                         float preview_width, float preview_height, bool* stop_scan,
                                                         const MessageRichStore* search_store = nullptr,
                                                         bool search_snapshot = false) noexcept;
    __declspec(noinline) bool request_visible_embed_media(const MessageRecord& message,
                                                          const MessageRichRecord& rich, u32 embed_index,
                                                          float preview_width, float preview_height, bool* stop_scan,
                                                          bool thumbnail = false,
                                                          const MessageRichStore* search_store = nullptr) noexcept;
    bool request_search_previews(bool* stop_scan) noexcept;
    bool request_search_decorations(bool* stop_scan) noexcept;
    bool request_chip_guild_icons(bool search,
                                  bool* stop_scan) noexcept;

    static bool request_controller_attachment(void* context, const MessageRecord& message,
                                              const MessageRichAttachment& attachment, float preview_width,
                                              float preview_height, bool* stop_scan) noexcept;
    static bool request_controller_embed(void* context, const MessageRecord& message,
                                         const MessageRichRecord& rich, u32 embed_index,
                                         float preview_width, float preview_height,
                                         bool* stop_scan) noexcept;
    static bool request_controller_avatar(void* context, const UserRecord& user, bool force_request,
                                          bool* stop_scan) noexcept;
    static bool request_controller_asset(void* context, MediaAssetKey key, bool force_request,
                                         bool* stop_scan) noexcept;
    static bool controller_media_drawn(void* context, MediaAssetKey key) noexcept;

    // Visibility traverses every existing scene without fetch/upload admission.
    // The normal request pass may then stop at a budget without pausing peers.
    __declspec(noinline) bool scan_visible_media(u64 now_us) noexcept;
    // The visibility epoch of a pump: every scene's visible media observed, then the rest paused.
    bool observe_visibility(bool shell_shown) noexcept;
    // What a scan reads that no request changes: the painted scenes, the chat's channel, scroll and rebuilds.
    u64 scan_inputs() const noexcept;
    // may_reuse_scan: the turn has no scroll, video wake, effect or pending scan. A pump whose inputs equal those
    // of the last complete scan, and which takes no completion but animation frames, then skips the epoch and the
    // scans.
    bool pump_visible_static_media(bool* repaint, bool may_reuse_scan) noexcept;
};

}
