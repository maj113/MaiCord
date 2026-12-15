// Issue #8: a decoded image the renderer refuses (there, a 1048x2048 effect layer no atlas page held; this renderer
// has no device and refuses every upload) fails its asset alone. The pump goes on, the account keeps its instance and
// phase (the shell schedules no reconnect: the pump never failed), the refusal is recorded once, and the image is not
// fetched, decoded or refused again until its backoff ends. profile_media_fit.cpp guards the fit of that layer.
#include "../../../src/app/media/pump.hpp"
#include "../../../src/app/chat/threads/forum_form.hpp"
#include "../../../src/app/account/profile.hpp"
#include "../../../src/app/chat/search/search.hpp"
#include "../../../src/app/account/account_ui_runtime.hpp"
#include "../../../src/app/shell/window_state.hpp"
#include "maicord/app/media/account_media.hpp"
#include "../../support/account_module_fake.hpp"
#include "../../support/message_media_controller_fixture.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "../../support/presence_activities.hpp"
#include "../../support/test_check.hpp"

// The media pump's surface hooks, as the shell defines them: no forum, composer, search, viewer, page or picker owns
// media here.
namespace maicord::app_detail {
ForumPostScene* application_forum_form_scene() noexcept { return nullptr; }
ApplicationForumPostView application_forum_post_view() noexcept { return {}; }
bool application_forum_post_current(const ApplicationForumPostTicket&) noexcept { return false; }
bool application_forum_preview_request(u64, u64) noexcept { return true; }
bool application_forum_preview_frame_current(const AccountMediaFrame&) noexcept { return false; }
void application_forum_preview_frame_uploaded(const AccountMediaFrame&) noexcept {}
bool application_forum_preview_key_current(MediaAssetKey) noexcept { return false; }
void application_forum_preview_rejected(MediaAssetKey) noexcept {}
bool application_composer_preview_request(u64, u64) noexcept { return true; }
bool application_local_preview_key_current(const MediaAssetKey&) noexcept { return false; }
ProfileScene* application_profile_editor_preview() noexcept { return nullptr; }
bool application_profile_editor_frame_current(const MediaAssetKey&) noexcept { return false; }
const UiProfileDialogScene* application_profile_editor_dialog() noexcept { return nullptr; }
bool application_local_preview_frame_current(const AccountMediaFrame&) noexcept { return false; }
void application_local_preview_frame_uploaded(const AccountMediaFrame&) noexcept {}
void application_local_preview_rejected(MediaAssetKey) noexcept {}
bool application_search_source_ticket(u32, ApplicationSearchSourceTicket*) noexcept { return false; }
bool application_search_source_resolve(const ApplicationSearchSourceTicket&, bool, ApplicationSearchSourceView*) noexcept {
    return false;
}
bool application_search_source_resolve(u64, u32, bool, ApplicationSearchSourceView*) noexcept { return false; }
void application_search_media_dimensions_changed() noexcept {}
bool application_image_viewer_source(ApplicationSearchSourceView*) noexcept { return false; }
u32 application_image_viewer_request_keys(MediaAssetKey*, u32) noexcept { return 0; }
bool application_image_viewer_key_current(const MediaAssetKey&) noexcept { return false; }
void application_image_viewer_request_failed(const MediaAssetKey&) noexcept {}
bool application_media_page_pump(ApplicationMediaPump&, bool* stop) noexcept {
    *stop = false;
    return true;
}
bool application_media_page_key_current(const MediaAssetKey&) noexcept { return false; }
bool application_video_ordinary(const MediaAssetKey&) noexcept { return false; }
bool application_media_picker_preview_current(const MediaAssetKey&, u64, u32) noexcept { return false; }
bool application_media_picker_preview_request(u32, AccountMediaCatalogPreviewRequest*) noexcept { return false; }
bool application_media_picker_preview_visible(MediaAssetKey) noexcept { return false; }
bool application_media_picker_preview_owner_current(MediaAssetKey, u64, u32) noexcept { return false; }
bool application_media_picker_preview_rejected(MediaAssetKey, u64, u32) noexcept { return false; }
} // namespace maicord::app_detail

namespace maicord {
namespace {
using namespace app_detail;
u32 attachment_requests;
MediaAssetKey watched_profile_key{}, last_profile_key{};
char last_profile_url[512];
u32 last_profile_url_bytes;
bool watched_profile_ready, watched_profile_failed;
AccountMediaFrame fixture_mailbox[1]{};
u32 fixture_mailbox_count, fixture_mailbox_taken;

AccountMediaRequestResult busy_result() noexcept {
    AccountMediaRequestResult result{};
    result.state = AccountMediaRequestState::busy;
    return result;
}
AccountMediaRequestResult WINAPI request_static(void*, MediaAssetKey, u64, u64) noexcept { return busy_result(); }
AccountMediaRequestResult WINAPI request_avatar(void*, const AccountMediaGuildIconRequest*, u64, u64) noexcept {
    return busy_result();
}
// The watched profile image answers ready (its frame waits in the mailbox) or failed once; every other request is busy.
AccountMediaRequestResult WINAPI request_attachment(void*, const AccountMediaAttachmentRequest* request, u64,
                                                    u64) noexcept {
    ++attachment_requests;
    if (media_asset_key_equal(request->key, watched_profile_key) &&
        request->signed_url.bytes <= sizeof(last_profile_url)) {
        last_profile_key = request->key;
        last_profile_url_bytes = static_cast<u32>(request->signed_url.bytes);
        copy_bytes(last_profile_url, request->signed_url.data, last_profile_url_bytes);
        if (watched_profile_ready || watched_profile_failed) {
            AccountMediaRequestResult result{};
            result.state = watched_profile_ready ? AccountMediaRequestState::ready : AccountMediaRequestState::failed;
            watched_profile_ready = false;
            return result;
        }
    }
    return busy_result();
}
AccountMediaRequestResult WINAPI advance_animation(void*, MediaAssetKey, u16, u32, u64) noexcept {
    return busy_result();
}
bool WINAPI take_frame(void*, AccountMediaFrame* frame) noexcept {
    if (fixture_mailbox_taken >= fixture_mailbox_count) return false;
    *frame = fixture_mailbox[fixture_mailbox_taken++];
    return true;
}

struct Fixture {
    MediaAtlasEntry atlas_entries[8]{};
    u32 atlas_buckets[16]{};
    GlyphAtlasEntry allocations[8]{};
    GlyphAtlasRow atlas_rows[4]{};
    MediaAtlas atlas{};
    MessageMediaVisibleRow visible_rows[3]{};
    MessageMediaAssetMark marks[16]{};
    AnimationTimelineEntry animations[4]{};
    u32 animation_buckets[8]{};
};

// A profile card's album art is the refused image: the card asks for it through the profile image request.
void upload_refusal(ApplicationMediaPump& pump) noexcept {
    static UserStore users{};
    auto* profile = static_cast<ApplicationProfile*>(
        VirtualAlloc(nullptr, sizeof(ApplicationProfile), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!profile) {
        check(false, "upload refusal: profile allocation");
        return;
    }
    const auto presence = utf8_literal(R"({"activities":[{"type":2,"name":"Spotify","details":"Synthetic Song",)"
                                       R"("state":"Synthetic Artist","party":{"id":"spotify:4343"},)"
                                       R"("assets":{"large_image":"spotify:ab67616d0000b2730123456789abcdef01234567",)"
                                       R"("large_text":"Synthetic Album"}}]})");
    UserActivitySet set{};
    bool valid = presence_activities(presence, 4343, &set) && user_activity_upsert(&users.activities, set);
    profile->data.user_id = 4343;
    profile->data.username.bytes = 4;
    copy_bytes(profile->data.username.data, "art4", 4);
    valid = valid && profile_scene_open(&profile->scene, &profile->data, nullptr, &users, 1, {900, 100, 940, 140},
                                        {0, 0, 1280, 800});
    MediaAssetKey art{};
    for (u32 i = 0; valid && i < profile->scene.part_count; ++i) {
        ProfileMedia media{};
        if (profile->scene.parts[i].media == ProfileMediaKind::activity_large &&
            profile_media_resolve(profile->scene, i, &media))
            art = media.key;
    }
    auto* const previous = g_app.profile;
    g_app.profile = profile;
    pump.uploads = 0;
    bool repaint = false;
    watched_profile_key = art;
    valid = valid && media_asset_key_valid(art) &&
            pump.pass(clock_monotonic_milliseconds(), clock_unix_milliseconds() / 1000, 0, &repaint)
                .scan_visible_media(0);
    check(valid && media_asset_key_equal(last_profile_key, art) && last_profile_url_bytes,
          "upload refusal: the visible card asks for its album art");
    static PngImage oversized{};
    static u8 scanlines[64];
    png_image_configure(&oversized, 1048, 2048, 8, 6);
    fixture_mailbox[0] = {};
    fixture_mailbox[0].key = art;
    fixture_mailbox[0].kind = AccountMediaFrameKind::png_scanlines;
    fixture_mailbox[0].image = &oversized;
    fixture_mailbox[0].bytes = {scanlines, sizeof(scanlines)};
    fixture_mailbox[0].width = 1048;
    fixture_mailbox[0].height = 2048;
    fixture_mailbox[0].row_pitch = oversized.row_stride;
    fixture_mailbox_count = 1;
    fixture_mailbox_taken = 0;
    reset_value(&g_app.media_failures);
    ProfileMedia media{};
    media.key = art;
    media.url.bytes = static_cast<u16>(last_profile_url_bytes);
    copy_bytes(media.url.data, last_profile_url, last_profile_url_bytes);
    watched_profile_ready = true;
    const void* instance = g_app.account.instance;
    const u8 phase = g_app.account.status.coordinator_phase;
    const bool running = g_app.account.status.running;
    const u32 requests = attachment_requests;
    bool stop = false;
    u64 blocked_until = 0;
    const u64 now = clock_monotonic_milliseconds();
    const bool refused =
        pump.pass(now, clock_unix_milliseconds() / 1000, 0, &repaint).request_profile_media(media, &stop, false);
    check(refused && fixture_mailbox_taken == 1 && attachment_requests == requests + 1 &&
              g_app.media_failures.count == 1 && g_app.media_failures.recorded == 1 &&
              media_asset_failure_blocked(g_app.media_failures, art, &blocked_until) &&
              g_app.account.instance == instance && g_app.account.status.coordinator_phase == phase &&
              g_app.account.status.running == running,
          "upload refusal: a refused asset fails alone; the pump and the account session go on");
    g_app.message_media.retry_at_ms = 0;
    const bool skipped = pump.request_profile_media(media, &stop, false);
    check(skipped && attachment_requests == requests + 1 && g_app.media_failures.recorded == 1,
          "upload refusal: the refused asset is not fetched or decoded again during its backoff");
    // A pump that reuses its last scan skips nothing by itself: the end of the backoff must wake it.
    check(blocked_until != 0 && g_app.message_media.retry_at_ms == blocked_until,
          "upload refusal: a scan that skips a backed-off asset records the end of the backoff for the next one");
    g_app.media_failures.entries[0].retry_at_ms = 0;
    check(pump.request_profile_media(media, &stop, false) && attachment_requests == requests + 2,
          "upload refusal: the asset is asked for again once its backoff ends");
    reset_value(&g_app.media_failures);
    // A profile image the worker fails to fetch or decode is recorded (and logged) once and backs off too.
    watched_profile_failed = true;
    const u32 failing = attachment_requests;
    const bool failed_once =
        pump.request_profile_media(media, &stop, false) && pump.request_profile_media(media, &stop, false);
    check(failed_once && attachment_requests == failing + 1 && g_app.media_failures.count == 1 &&
              g_app.media_failures.recorded == 1,
          "request failure: a failed profile image is recorded once and not asked for again during its backoff");
    watched_profile_failed = false;
    reset_value(&g_app.media_failures);
    fixture_mailbox_count = fixture_mailbox_taken = 0;
    watched_profile_key = {};
    g_app.profile = previous;
    profile_scene_release(&profile->scene);
    user_activity_release(&users.activities);
    VirtualFree(profile, 0, MEM_RELEASE);
}
} // namespace
} // namespace maicord

extern "C" void maicord_upload_refusal_entry() noexcept {
    using namespace maicord;
    using namespace maicord::app_detail;
    auto* ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    static Fixture fixture{};
    check(ui != nullptr, "upload refusal: bounded fixture UI allocation");
    if (ui) {
        g_app.account_ui = ui;
        g_app.account.instance = &fixture;
        g_account_fake.media_request = request_static;
        g_account_fake.media_guild_icon_request = request_avatar;
        g_account_fake.media_attachment_request = request_attachment;
        g_account_fake.media_advance = advance_animation;
        g_account_fake.media_take = take_frame;
        g_app.renderer.dpi = 96;
        app_detail::g_window_state.visible = true;
        g_app.renderer.media_atlas = g_app.renderer.preview_media_atlas = &fixture.atlas;
        g_app.clock = clock_initialize();
        g_app.process_start = clock_now();
        animation_timeline_initialize(&g_app.animations.timeline, {fixture.animations, 4},
                                      {fixture.animation_buckets, 8});
        const bool valid = media_atlas_initialize(&fixture.atlas, 256, 256, 0, {fixture.atlas_entries, 8},
                                                  {fixture.atlas_buckets, 16}, {fixture.allocations, 8},
                                                  {fixture.atlas_rows, 4}) &&
                           message_media_controller_initialize(&g_app.message_media, {fixture.visible_rows, 3},
                                                               {fixture.marks, 16});
        check(valid, "upload refusal: the media fixture initializes");
        if (valid) {
            ApplicationMediaPump pump{g_app};
            upload_refusal(pump);
        }
    }
    test_process_exit(g_failures ? 1 : 0);
}
