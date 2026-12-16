#include "support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
// One list serves the prototypes and the table, in execution order.
#define MAICORD_NATIVE_EXTENSION_FIXTURES(X) \
    X(test_update_manifest) \
    X(test_update_artifact) \
    X(test_update_acceptance) \
    X(test_update_package) \
    X(test_desktop_integration) \
    X(test_gateway_message_poll) \
    X(test_message_poll_actions) \
    X(test_tsf_end_edit) \
    X(test_read_state_wire) \
    X(test_message_ack) \
    X(test_bulk_message_ack) \
    X(test_bulk_read_ack_controller) \
    X(test_read_ack_controller) \
    X(test_read_ack_visibility) \
    X(test_gateway_ready_projection) \
    X(test_thread_subscriptions) \
    X(test_password_recovery) \
    X(test_phone_recovery) \
    X(test_relationship_sync) \
    X(test_client_preferences) \
    X(test_visible_author_hydration) \
    X(test_client_theme_storage) \
    X(test_client_theme_document) \
    X(test_theme_files) \
    X(test_login_continuations) \
    X(test_client_preferences_writer) \
    X(test_ogg_opus) \
    X(test_opus_decoder) \
    X(test_wave_pcm) \
    X(test_mp3_stream) \
    X(test_message_search) \
    X(test_message_pins) \
    X(test_forwarded_message_snapshots) \
    X(test_forwarded_message_pages) \
    X(test_http_response_stream) \
    X(test_attachment_download) \
    X(test_https_file_download) \
    X(test_staged_file) \
    X(test_channel_overview) \
    X(test_channel_content_policy) \
    X(test_channel_topics) \
    X(test_gif_favorites) \
    X(test_emoji_preferences) \
    X(test_thread_starter) \
    X(test_media_catalog) \
    X(test_message_create_stickers) \
    X(test_poll_draft) \
    X(test_message_composer_stickers) \
    X(test_search_query) \
    X(test_search_recent) \
    X(test_link_trust) \
    X(test_hevc) \
    X(test_video_frame_bounds) \
    X(test_media_audio) \
    X(test_browser_sign_in) \
    X(test_browser_sign_in_receiver) \
    X(test_gateway_self_status)
#define MAICORD_DECLARE_FIXTURE(name) void name(void (*check)(bool, const char*) noexcept) noexcept;
MAICORD_NATIVE_EXTENSION_FIXTURES(MAICORD_DECLARE_FIXTURE)
#undef MAICORD_DECLARE_FIXTURE
namespace {
using ExtensionFixture = void (*)(void (*)(bool, const char*) noexcept) noexcept;
constexpr ExtensionFixture extension_fixtures[]{
#define MAICORD_FIXTURE_ENTRY(name) name,
    MAICORD_NATIVE_EXTENSION_FIXTURES(MAICORD_FIXTURE_ENTRY)
#undef MAICORD_FIXTURE_ENTRY
};
} // namespace
} // namespace maicord
extern "C" __declspec(noreturn) void WINAPI maicord_native_extensions_entry() noexcept {
    using namespace maicord;
    for (const ExtensionFixture fixture : extension_fixtures) fixture(check);
    test_exit(g_failures, "native extensions");
}
