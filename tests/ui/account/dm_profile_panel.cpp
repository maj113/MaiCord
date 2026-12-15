// The DM profile panel's requests and one shipped bug: one GET /users/{id}/profile, deduped while in flight and
// cached for a minute; a busy REST lane retries after 100 ms; a 429 keeps the panel failed without retrying; and a
// spoiler in the panel's bio reveals on a click (GitHub issue #28). Synthetic fixtures only.
#include "account/dm_profile.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "../../support/account_module_fake.hpp"
#include "chat/composer/commands.hpp"
#include "account/profile.hpp"
#include "shell/state.hpp"
#include "account/friends.hpp"
#include "guild/card.hpp"
#include "chat/search/search.hpp"
#include "account/user_actions.hpp"
#include "voice/voice.hpp"
#include "shell/content_input.hpp"
#include "../../support/presence_activities.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#include "maicord/model/user/relationship_store.hpp"
#include "maicord/protocol/gateway/client_status.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/account/dm_profile_panel.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "chat/private_header.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/chat/messages/typing_indicator.hpp"
#include "../../../src/app/account/account_ui_runtime.hpp"
#include "../../support/fake_text_measure.hpp"
#include "../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/renderer_text_storage.hpp"
#include "maicord/ui/chat/messages/text_presentation.hpp"
#include "../../support/test_user_bank.hpp"
#include "../../support/profile_parts.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "account/account_menu.hpp"
#include "account/custom_status.hpp"
#include "settings/settings.hpp"
#endif

namespace maicord::dm_profile_test {
using namespace app_detail;
u32 reads;
// Shell text rebuilds and the panel text runs the last one emitted.
u32 text_builds, text_runs;
u64 read_user, read_guild, request_id;
u8 read_operation;
RestClientSubmitError admission;

bool near(float a, float b) noexcept { return a - b < .01f && b - a < .01f; }
RestClientSubmitResult WINAPI read_profile(void*, u64 user, u64 guild, u64 id, u8 operation, Utf8View) noexcept {
    if (admission == RestClientSubmitError::none) {
        ++reads;
        read_user = user;
        read_guild = guild;
        read_operation = operation;
        request_id = id;
    }
    return {admission};
}

UiShellLayoutMetrics shell_metrics(const UiSidePanelInput& in, float window) noexcept {
    UiShellLayoutMetrics metrics = ui_guild_channel_shell_layout_metrics(kUiThemeMetricsDefault);
    metrics.flags = static_cast<u16>(metrics.flags | ui_shell_layout_private);
    const auto plan = ui_side_panel_plan(in);
    metrics.member_sidebar_width = plan.width;
    if (plan.panel == UiSidePanel::none)
        metrics.flags = static_cast<u16>(metrics.flags & ~static_cast<u16>(ui_shell_layout_members));
    metrics.revision = 1000 + static_cast<u32>(plan.width) + static_cast<u32>(window) * 7 + metrics.flags;
    return metrics;
}

void fetch_policy_cases() noexcept {
    check(ui_profile_fetch_due(0, 0, 5) && !ui_profile_fetch_due(1'000, 0, 60'999) &&
              ui_profile_fetch_due(1'000, 0, 61'000) && !ui_profile_fetch_due(0, 2'000, 30'000) &&
              ui_profile_fetch_due(0, 2'000, 62'000) && !ui_profile_fetch_due(1'000, 50'000, 70'000),
          "profile fetch: due when never fetched or a minute after the last load or failure");
}

// Fixture: Home with DM 9998 to user 123, an online friend listening to Spotify.
struct Fixture {
    GuildRecord guilds[2];
    u16 guild_order[2];
    ChannelRecord channels[8];
    u16 channel_order[8];
    u8 names[1024];
    TestUserBank<8, 1024> users_bank;
    PrivateChannelRecord private_records[4];
    u64 private_ids[8];
    RelationshipRecord relation_records[4];
    UiTextMeasureRecord measure_records[128];
};
Fixture* g_fixture;
const RelationshipStore* g_relations;

// The user's presence (activities JSON) replaces their activities.
bool set_activities(u64 user, Utf8View presence) noexcept {
    UserActivitySet set{};
    return presence_activities(presence, user, &set) &&
           user_activity_upsert(&g_app.account_ui->user_store.activities, set);
}
bool fixture_setup() noexcept {
    g_fixture = static_cast<Fixture*>(VirtualAlloc(nullptr, sizeof(Fixture), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    g_app.account_ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!g_fixture || !g_app.account_ui) return false;
    auto& f = *g_fixture;
    auto& ui = *g_app.account_ui;
    auto& state = ui.chat_state;
    static PrivateChannelStore private_store{};
    static RelationshipStore relations{};
    const u64 peer[] = {123}, other[] = {124};
    if (!chat_state_store_initialize(&state, {f.guilds, 2}, {f.guild_order, 2}, {f.channels, 8},
                                     {f.channel_order, 8}, {f.names, sizeof(f.names)}) ||
        !f.users_bank.init(&ui.user_store) ||
        !private_channel_store_initialize(&private_store, {f.private_records, 4}, {f.private_ids, 8}) ||
        !private_channel_store_replace(&private_store, {9998, 0, {peer, 1}, {}, true, false, false}) ||
        !private_channel_store_replace(&private_store, {9996, 0, {other, 1}, {}, true, false, false}) ||
        !relationship_store_initialize(&relations, {f.relation_records, 4}) ||
        !ui_text_measure_cache_initialize(&ui.text_measure_cache, {f.measure_records, 128}, fake_text_measure<>, nullptr))
        return false;
    RelationshipRecord friend_record{};
    friend_record.user_id = 123;
    friend_record.type = RelationshipType::friend_;
    friend_record.presence = RelationshipPresence::online;
    state.private_channels = &private_store;
    state.self_user_id = 99;
    if (!relationship_store_upsert(&relations, friend_record).ok() ||
        !user_store_upsert(&ui.user_store, 123, utf8_literal("Mai"), utf8_literal("mai")).ok() ||
        !chat_state_store_upsert_channel(&state, {9998, 0, 0, {}, 0, 0, 1}).ok() ||
        !chat_state_store_upsert_channel(&state, {9996, 0, 0, {}, 0, 0, 1}).ok() ||
        !user_store_upsert(&ui.user_store, 124, utf8_literal("Ren"), utf8_literal("ren")).ok() ||
        !chat_state_store_upsert_channel(&state, {9997, 0, 0, utf8_literal("Crew"), 0, 0, 3}).ok() ||
        !chat_state_store_select_home(&state).ok() || !chat_state_store_select_channel(&state, 9998).ok())
        return false;
    state.home_selected = true;
    ui.active_channel_id = 9998;
    if (!set_activities(123, utf8_literal(R"({"activities":[{"type":2,"name":"Spotify","details":"Stop Making Sense",)"
                                          R"("state":"Panchiko","party":{"id":"spotify:1"}}]})")))
        return false;
    g_relations = &relations;
    g_app.preferences.dm_profile_visible = true;
    g_app.renderer.width = 1280;
    g_app.renderer.dpi = 96;
    g_account_fake.profile_get = read_profile;
    return ui_scene_initialize_bootstrap(&g_app.shell_scene);
}

bool layout_shell() noexcept {
    const auto in = application_side_panel_input();
    g_app.shell_scene.side_panel_profile = in.home && in.channel_type == 1;
    auto metrics = shell_metrics(in, 1280);
    // The one-to-one DM header's identity button, as the shell builds it (account_presentation).
    auto& ui = *g_app.account_ui;
    const UiPrivateRowSource source{&ui.chat_state, &ui.user_store, g_relations, nullptr, &ui.text_measure_cache};
    metrics.private_identity_width = ui_private_header_identity_width(source, 9998);
    metrics.revision += 1 + static_cast<u32>(metrics.private_identity_width);
    return ui_scene_layout_with_metrics(&g_app.shell_scene, UiShellView::private_channels, metrics, 1280, 800);
}

void response(u16 status, Utf8View json = {}) noexcept {
    RestClientResponse reply{};
    reply.request_id = request_id;
    reply.status_code = status;
    check(application_dm_profile_response(reply, json), "DM panel: the controller takes its response");
}
bool click(ProfileAction action) noexcept {
    const auto* s = application_dm_profile_scene();
    const auto* part = s ? find_part(*s, action) : nullptr;
    const auto* node = part ? ui_widget_manager_layout_node(s->widgets, part->widget) : nullptr;
    // Text actions hit their ink, which the renderer publishes as it draws.
    if (node)
        profile_scene_publish_text_hit(*s, {&s->widgets, part->widget}, node->rectangle, node->rectangle,
                                       node->clip_rectangle);
    return node && application_dm_profile_pointer(UiButtonPointerEvent::press,
                                                  {(node->rectangle.left + node->rectangle.right) * .5f,
                                                   (node->rectangle.top + node->rectangle.bottom) * .5f});
}

void panel_cases() noexcept {
    auto& state = g_app.account_ui->chat_state;
    check(layout_shell(), "DM panel: shell with the profile slot");
    text_runs = 0;
    application_dm_profile_synchronize();
    auto* s = application_dm_profile_scene();
    check(s && g_app.renderer.dm_profile_panel == s && s->presentation == ProfilePresentation::panel &&
              near(ui_rect_width(s->rectangle), kUiDmProfilePanelWidth - 16) && s->phase == ProfilePhase::loading &&
              g_app.dm_profile_wake_ms == 1 && application_dm_profile_pending(10),
          "DM panel: showing a stale profile queues one fetch and wakes the scheduler");
    check(text_runs > 0, "DM panel text: the frame that shows the panel draws its text runs");
    const u32 shown_builds = text_builds;
    check(application_dm_profile_submit(500, 10) && reads == 1 && read_user == 123 && !read_guild &&
              !read_operation && !application_dm_profile_pending(20) && !g_app.dm_profile_wake_ms,
          "DM panel: one GET /users/123/profile, deduped while in flight");
    application_dm_profile_synchronize();
    check(!application_dm_profile_pending(30) && reads == 1 && text_builds == shown_builds,
          "DM panel: the next frame neither fetches again nor rebuilds the shell text");
    response(200, utf8_literal(R"({"user":{"id":"123","username":"mai","global_name":"Mai","bio":"hello"},)"
                               R"("user_profile":{"bio":"hello","pronouns":"she/her"},)"
                               R"("mutual_guilds":[{"id":"7"},{"id":"8"}],"mutual_friends":[],)"
                               R"("mutual_friends_count":0})"));
    s = application_dm_profile_scene();
    check(s && s->phase == ProfilePhase::ready && s->profile->mutual_guild_count == 2 &&
              find_part(*s, ProfileAction::expand) && find_part(*s, ProfileAction::servers) &&
              !find_part(*s, ProfileAction::open_server) && !find_part(*s, ProfileAction::command),
          "DM panel: the loaded profile lays out with View Full Profile and the mutuals row");
    // Leaving for a server and coming back within the minute reuses the cache.
    state.home_selected = false;
    layout_shell();
    application_dm_profile_synchronize();
    check(!application_dm_profile_scene() && !g_app.renderer.dm_profile_panel,
          "DM panel: a server channel hides it");
    check(text_runs == 0, "DM panel text: the frame that hides the panel drops its text runs");
    state.home_selected = true;
    layout_shell();
    application_dm_profile_synchronize();
    check(application_dm_profile_scene() && !application_dm_profile_pending(40) && reads == 1 &&
              application_dm_profile_scene()->phase == ProfilePhase::ready,
          "DM panel: a fresh cached profile shows again without a fetch");
    check(text_runs > 0, "DM panel text: showing it again brings its runs back in the same frame");
    application_dm_profile_release();
    // Rate limited: the failure waits the minute; a busy lane retries shortly.
    layout_shell();
    application_dm_profile_synchronize();
    admission = RestClientSubmitError::busy;
    check(!application_dm_profile_submit(501, 100) && reads == 1 && g_app.dm_profile_wake_ms == 200,
          "DM panel: a busy REST lane retries after 100 ms");
    admission = RestClientSubmitError::none;
    check(application_dm_profile_submit(502, 200) && reads == 2, "DM panel: the retry is admitted");
    response(429);
    s = application_dm_profile_scene();
    check(s && s->phase == ProfilePhase::failed, "DM panel: a 429 keeps the panel and shows the failure");
    check(!application_dm_profile_pending(300), "DM panel: a 429 does not retry");
    application_dm_profile_release();
    layout_shell();
    application_dm_profile_synchronize();
    check(application_dm_profile_pending(400), "DM panel: a released cache fetches again");
    application_dm_profile_release();
}

// Shows the DM in channel and loads its profile from body.
ProfileScene* show_loaded(u64 channel, Utf8View body) noexcept {
    chat_state_store_select_channel(&g_app.account_ui->chat_state, channel);
    g_app.account_ui->chat_state.home_selected = true;
    layout_shell();
    application_dm_profile_synchronize();
    if (application_dm_profile_pending(1000) && application_dm_profile_submit(600, 1000) && !read_operation)
        response(200, body);
    application_dm_profile_synchronize();
    return application_dm_profile_scene();
}

bool bio_spoiler_hidden(const ProfileScene& s) noexcept {
    for (u32 i = 0; i < s.bio_style_count; ++i)
        if (s.bio_styles[i].flags & text_style_spoiler) return true;
    return false;
}
// A spoiler in the panel's bio: the renderer publishes it (message id zero) over its text; a press and a release over
// it reveal it and lay the bio out again, as the popout's do. A release elsewhere or a lost capture reveals nothing.
// GitHub issue #28.
void bio_spoiler_cases() noexcept {
    application_dm_profile_release();
    auto* s = show_loaded(9998, utf8_literal(R"({"user":{"id":"123","username":"mai","global_name":"Mai"},)"
                                             R"("user_profile":{"bio":"Hi ||secret|| there"},"mutual_guilds":[]})"));
    const auto* bio = s ? ui_widget_manager_layout_node(s->widgets, s->bio_widget) : nullptr;
    const MessageMarkdownSemantic* spoiler = nullptr;
    for (u32 i = 0; s && i < s->bio_semantic_count; ++i)
        if (s->bio_semantics[i].kind == MessageMarkdownSemanticKind::spoiler)
            spoiler = &s->bio_semantics[i];
    check(bio && spoiler && bio_spoiler_hidden(*s), "DM panel bio: the spoiler starts hidden");
    if (!bio || !spoiler) return;
    static MessageTextSemantic semantics[1];
    static TextHitRegion regions[1];
    static RendererTextStorage text;
    semantics[0] = {0, 0, 0, spoiler->source_offset, spoiler->source_bytes, MessageMarkdownSemanticKind::spoiler, 0};
    const UiRect& r = bio->rectangle;
    regions[0] = {r.left + 20, r.top, r.left + 60, r.top + 16, 0, 0};
    text.content_semantics = semantics;
    text.content_semantic_count = 1;
    text.content_hit_regions = regions;
    text.content_hit_region_count = 1;
    g_app.renderer.content_text = &text;
    const UiPoint over{r.left + 40, r.top + 8}, beside{r.left + 100, r.top + 8};
    check(application_dm_profile_pointer(UiButtonPointerEvent::press, over) && s->bio_pressed &&
              application_dm_profile_pointer(UiButtonPointerEvent::release, beside) && !s->bio_pressed &&
              bio_spoiler_hidden(*s),
          "DM panel bio: a release away from the pressed spoiler reveals nothing");
    check(application_dm_profile_pointer(UiButtonPointerEvent::press, over) &&
              !application_dm_profile_pointer(UiButtonPointerEvent::cancel, {}) && !s->bio_pressed &&
              !application_dm_profile_pointer(UiButtonPointerEvent::release, over) && bio_spoiler_hidden(*s),
          "DM panel bio: a lost capture disarms the spoiler");
    const u32 revision = s->revision, source = spoiler->source_offset;
    check(application_dm_profile_pointer(UiButtonPointerEvent::press, over) &&
              application_dm_profile_pointer(UiButtonPointerEvent::release, over) && s->bio_revealed_count == 1 &&
              s->bio_revealed[0] == source && !bio_spoiler_hidden(*s) && s->revision != revision,
          "DM panel bio: a click on the spoiler reveals it and lays the bio out again");
    g_app.renderer.content_text = nullptr;
    application_dm_profile_release();
}

void run() noexcept {
    fetch_policy_cases();
    if (!fixture_setup()) {
        check(false, "DM fixture: stores");
        return;
    }
    panel_cases();
    bio_spoiler_cases();
}
} // namespace maicord::dm_profile_test

namespace maicord::app_detail {
using namespace dm_profile_test;
UiRect application_viewport_dips() noexcept { return {0, 0, 1280, 800}; }
bool refresh_account_text(bool) noexcept { return true; }
bool application_friends_user_relation(u64, u8* relation) noexcept {
    *relation = 1;
    return true;
}
bool application_friends_user_action(u64, ApplicationFriendsUserAction) noexcept { return true; }
bool application_friends_active() noexcept { return false; }
const GameStore* application_games() noexcept { return nullptr; }
void game_lookup_want(u64) noexcept {}
u32 game_lookup_revision() noexcept { return 0; }
bool application_search_active() noexcept { return false; }
bool application_profile_open(u64, const UiRect&, ProfileAnchor) noexcept { return true; }
bool application_profile_expand(u64, ProfileTab) noexcept { return true; }
bool application_profile_view_full(u64, const UiRect&) noexcept { return true; }
bool application_settings_active() noexcept { return false; }
const UiPrivateRowSource* application_private_channel_rows() noexcept {
    static UiPrivateRowSource source{};
    source = {&g_app.account_ui->chat_state, &g_app.account_ui->user_store, g_relations, nullptr,
             &g_app.account_ui->text_measure_cache};
    return &source;
}
u32 application_commands_for_application(u64, u64, Slice<ApplicationRootCommand>, bool* loading) noexcept {
    *loading = false;
    return 0;
}
u32 application_commands_catalog_revision() noexcept { return 1; }
bool application_commands_insert(u64, u64, Utf8View) noexcept { return true; }
bool application_guild_card_open(u64, UiRect) noexcept { return true; }
bool application_open_content_url(const Utf8View&) noexcept { return true; }
bool application_link_open(Utf8View, bool) noexcept { return true; }
const GatewayClientVoiceSnapshot* application_voice_call() noexcept { return nullptr; }
bool application_voice_join(u64, u64) noexcept { return true; }
bool select_content_guild(u64) noexcept { return true; }
bool application_user_menu_open(u64, UiRect, u64, UserMenuSource, ConstSlice<PopupItem>,
                                const UiPopupFeedback*) noexcept {
    return true;
}
#if defined(MAICORD_TOUCH_SHELL)
const RelationshipStore* application_friends_relationships() noexcept { return g_relations; }
bool application_friends_show() noexcept { return true; }
Utf8View application_user_note(u64, bool* loading) noexcept {
    *loading = false;
    return utf8_literal("Ask about the fixture.");
}
bool application_user_note_open(u64) noexcept { return true; }
bool application_account_status_open(UiWidgetHandle, UiRect) noexcept { return true; }
bool application_account_menu_open(UiWidgetHandle, UiRect) noexcept { return true; }
bool application_custom_status_open() noexcept { return true; }
bool application_settings_open_page(UiPageKey) noexcept { return true; }
bool application_profile_open_edit(u64) noexcept { return true; }
#endif
// The settings store of src/app/account/self_status.cpp: this fixture has no synced status group.
bool application_user_settings_group(u32, ConstSlice<u8>*, bool*) noexcept { return false; }
bool application_user_settings_replace_group(u32, ConstSlice<u8>) noexcept { return false; }
} // namespace maicord::app_detail
namespace maicord {
// The shell text rebuild projects what the renderer would: the bound, active
// panel's text runs (render/d3d11/renderer_text_overlay.cpp project_shell_member_text).
bool renderer_rebuild_content_text(D3D11Renderer* renderer, const Theme& theme) noexcept {
    using namespace dm_profile_test;
    ++text_builds;
    text_runs = 0;
    const auto* panel = renderer->dm_profile_panel;
    static UiTextCommand commands[256];
    UiTextCommandStream stream{};
    UiTextOutput output{&stream, nullptr};
    if (panel && panel->active && ui_text_command_stream_initialize(&stream, {commands, 256}) &&
        profile_scene_text_output(*panel, theme, &output, nullptr))
        text_runs = stream.count;
    return true;
}
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_dm_profile_tests_entry() noexcept {
    maicord::dm_profile_test::run();
    maicord::test_exit(maicord::g_failures, "DM profile panel");
}
