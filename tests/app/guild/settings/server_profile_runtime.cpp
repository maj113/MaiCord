// Server Settings > Server Profile through the shipping settings layer, pages and popup size: the game search takes
// typed text, and a trait's emoji button opens its picker, whose choice the save sends. The account fake admits the
// requests; no live account, network or GPU.
#include "../../../support/window_fixture.hpp"
#include "../../../support/account_module_fake.hpp"
#include "../../../support/test_output.hpp"
#include "../../../../src/app/guild/settings/internal.hpp"
#include "../../../../src/app/account/account_ui_runtime.hpp"
#include "../../../../src/app/shell/state.hpp"
#include "../../../../src/app/chat/composer/text_form.hpp"
#include "../../../../src/app/chat/composer/composer.hpp"
#include "../../../../src/app/chat/application_link_trust.hpp"
#include "../../../../src/app/chat/channel_session.hpp"
#include "../../../../src/app/chat/game_lookup.hpp"
#include "../../../../src/app/guild/member_moderation.hpp"
#include "../../../../src/app/voice/soundboard.hpp"
#include "../../../../src/app/shell/content_input.hpp"
#include "../../../../src/app/account/account_presentation.hpp"
#include "../../../../src/app/account/application_account_module.hpp"
#include "../../../../src/app/settings/settings.hpp"
#include "../../../../src/app/plugins/pipeline_host.hpp"
#include "../../../../src/app/shell/surface_motion.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/text/edit_layout.hpp"

namespace maicord::server_profile_runtime_test {
using namespace app_detail;
using namespace app_detail::server_settings;
u32 failures, profile_updates;
char sent_emoji[kGuildAdminProfileEmojiNameBytes];
u32 sent_emoji_bytes;
GuildRecord guilds[1];
u16 guild_order[1];
ChannelRecord channels[1];
u16 channel_order[1];
u8 names[256];
// The last query the page asked the game lookup to search.
char searched_text[64];
Utf8View searched;

void check(bool value, const char* label) noexcept {
    test_check(&failures, value, label);
}
// A null request cancels one in flight (application_cancel_request).
RestClientSubmitResult WINAPI guild_admin(void*, const GuildAdminRequest* request, u64) noexcept {
    if (request && request->operation == GuildAdminOperation::profile_update && request->guild &&
        request->guild->profile) {
        ++profile_updates;
        const auto& traits = request->guild->profile->traits;
        sent_emoji_bytes = 0;
        for (u32 i = 0; i < traits.count; ++i)
            if (traits[i].position == 2 && utf8_equal(traits[i].label, utf8_literal("Gaming"))) {
                sent_emoji_bytes = minimum<u32>(traits[i].emoji_name.bytes, sizeof(sent_emoji));
                copy_bytes(sent_emoji, traits[i].emoji_name.data, sent_emoji_bytes);
            }
    }
    return {};
}
UiSettingsTarget control(u64 id) noexcept {
    return {UiSettingsTargetKind::control, page_key(Page::profile), id};
}
void type(const char* text) noexcept {
    for (const char* c = text; *c; ++c)
        settings_layer_input(&owner->layer, UiInputKind::character, static_cast<u8>(*c), false);
}
// The trait's emoji button: an edit cell's leading button, reported as choice 1 by a pointer.
void press_emoji(u32 slot) noexcept {
    SettingsLayerActivation activation{};
    activation.value.target = control(control_trait + slot);
    activation.value.kind = UiSettingsControlKind::edit;
    activation.value.selected_choice = 1;
    activation.pointer = activation.button = true;
    activation.anchor = {100, 100, 132, 132};
    owner->layer.hooks->activate(&owner->layer, activation);
}
// The popup row whose label names `name`; ~0u when none.
u32 row_named(Utf8View name) noexcept {
    const auto& popup = g_app.popup_scene;
    for (u32 i = 0; i < popup.item_count; ++i) {
        const Utf8View label = popup.items.data[i].label;
        for (u32 at = 0; at + name.bytes <= label.bytes; ++at)
            if (bytes_equal(label.data + at, name.data, name.bytes))
                return i;
    }
    return ~0u;
}

void run() noexcept {
    g_app.window = window_test::open();
    g_app.account_ui = static_cast<AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    check(g_app.window && g_app.account_ui, "server profile: native host and account owner initialize");
    if (!g_app.window || !g_app.account_ui)
        return;
    auto& state = g_app.account_ui->chat_state;
    check(chat_state_store_initialize(&state, {guilds, 1}, {guild_order, 1}, {channels, 1}, {channel_order, 1},
                                      {names, sizeof(names)}) &&
              chat_state_store_upsert_guild(&state, {10, utf8_literal("Guild"), GuildMutationKind::create, 99}).ok(),
          "server profile: the owned server is in the store");
    state.self_user_id = 99;
    guilds[0].permissions_resolved = true; // the owner holds every permission
    g_app.plugin_account_scope_serial = 7;
    g_app.account.status.profile_id = 4;
    g_app.account.status.running = g_app.account.status.gateway_ready = true;
    g_app.account.instance = guilds;
    g_account_fake.guild_admin = guild_admin;
    g_app.renderer_ready = true;
    g_app.renderer.width = 1200;
    g_app.renderer.height = 900;
    g_app.renderer.dpi = 96;
    // The shared popup, sized as the client sizes it (app/shell/ui_runtime.cpp).
    check(ui_widget_storage_initialize(&g_app.popup_storage, kPopupWidgetCapacity, kPopupInitialWidgetCapacity) &&
              popup_scene_initialize_owned(&g_app.popup_scene, kPopupItemCapacity,
                                           ui_widget_storage_widgets(g_app.popup_storage),
                                           ui_widget_storage_layout_nodes(g_app.popup_storage)) &&
              ui_widget_manager_bind_growable_storage(&g_app.popup_scene.widgets, ui_widget_storage_grow,
                                                      &g_app.popup_storage),
          "server profile: the shared popup initializes");
    check(application_guild_settings_available(10), "server profile: the owner may open Server Settings");
    check(application_guild_settings_open(10, static_cast<u8>(Page::profile)) && owner && owner->page == Page::profile,
          "server profile: Server Settings opens on Server Profile");
    if (!owner)
        return;
    GuildAdminProfile profile{};
    profile.name_bytes = 5;
    copy_bytes(profile.name, "Guild", 5);
    profile.name_known = true;
    auto& chilling = profile.traits[0];
    chilling.label_bytes = 8;
    copy_bytes(chilling.label, "Chilling", 8);
    chilling.emoji_name_bytes = 16;
    copy_bytes(chilling.emoji_name, "clinking_glasses", 16);
    server_profile_loaded(&profile);
    check(owner->profile_loaded && owner->layer.hooks->repaint(&owner->layer),
          "server profile: the read profile loads into the page");

    // (a) The game search takes what is typed.
    settings_layer_focus(&owner->layer, control(control_games_search));
    type("mine");
    check(utf8_equal(editor_text(editor_game_search), utf8_literal("mine")) &&
              utf8_equal(searched, utf8_literal("mine")),
          "server profile: typing into Search for a game... enters the text and searches for it");

    // (b) The emoji button opens the emoji picker, on an empty chip too.
    press_emoji(2);
    check(g_app.popup_scene.active && owner->layer.choice && g_app.popup_scene.item_count > 72,
          "server profile: an empty trait's emoji button opens the emoji picker with every category");
    settings_layer_input(&owner->layer, UiInputKind::key_down, key::escape, false);
    // A trait saves with a label (the API takes no label-less trait).
    settings_layer_focus(&owner->layer, control(control_trait + 2));
    type("Gaming");
    press_emoji(2);
    check(g_app.popup_scene.active && owner->layer.choice && g_app.popup_scene.item_count > 72,
          "server profile: a trait's emoji button opens the emoji picker with every category");
    const u32 grinning = g_app.popup_scene.active ? row_named(utf8_literal("  grinning")) : ~0u;
    bool selected = false;
    check(grinning != ~0u && popup_scene_select_index(&g_app.popup_scene, grinning, &selected),
          "server profile: the picker lists the emoji of each category");
    // Enter picks the selected row, as a click does.
    settings_layer_input(&owner->layer, UiInputKind::key_down, key::enter, false);
    const auto& trait = owner->profile_draft.profile.traits[2];
    check(!g_app.popup_scene.active && !trait.emoji_id &&
              utf8_equal({trait.emoji_name, trait.emoji_name_bytes}, utf8_literal("grinning")),
          "server profile: the chosen emoji becomes the trait's emoji");

    // The reads the page queued get failed answers (the loaded profile stays), then Save sends the emoji.
    for (u32 i = 0; i < 4 && busy(); ++i) {
        application_guild_settings_submit(clock_monotonic_milliseconds());
        RestClientResponse response{};
        response.request_id = owner->request_id;
        response.status_code = 500;
        application_guild_settings_response(response, {});
        if (g_app.details_request_id == response.request_id) {
            g_app.details_request_owner = MessageHistoryRequestOwner::none;
            g_app.details_request_id = 0;
        }
    }
    settings_layer_activate_target(&owner->layer, {UiSettingsTargetKind::save, page_key(Page::profile), 0});
    application_guild_settings_submit(clock_monotonic_milliseconds());
    check(profile_updates == 1 && utf8_equal({sent_emoji, sent_emoji_bytes}, utf8_literal("grinning")),
          "server profile: Save sends the trait's emoji");
    application_guild_settings_release();
    popup_scene_release(&g_app.popup_scene);
    window_test::close();
    VirtualFree(g_app.account_ui, 0, MEM_RELEASE);
}
} // namespace maicord::server_profile_runtime_test

// The rest of the host is never shown in this fixture: inert boundaries, and the game lookup records what it is asked.
namespace maicord {
bool renderer_rebuild_content_text(D3D11Renderer*, const Theme&) noexcept { return true; }
void renderer_bind_settings_scene(D3D11Renderer* renderer, const UiSettingsScene* scene) noexcept {
    renderer->settings_scene = scene;
}
bool renderer_set_settings_modal_progress(D3D11Renderer* renderer, float progress) noexcept {
    renderer->settings_modal_progress = progress;
    return true;
}
bool renderer_media_dominant_color(D3D11Renderer*, MediaAssetKey, u32*) noexcept { return false; }
bool text_edit_layout_hit_test(const TextEditLayoutOwner&, float, float, u32* position) noexcept {
    *position = 0;
    return true;
}
namespace app_detail {
bool application_color_picker_open(const ApplicationColorPickerRequest&) noexcept { return false; }
bool application_link_open(Utf8View, bool) noexcept { return false; }
bool application_member_moderation_bulk_ban(u64, ConstSlice<u64>) noexcept { return false; }
bool application_member_moderation_start(u64, u64, u8, u32) noexcept { return false; }
bool application_profile_close() noexcept { return true; }
bool application_soundboard_create(u64, Utf8View, Utf8View, u16, ConstSlice<u8>) noexcept { return false; }
bool application_soundboard_preview(u64, u16) noexcept { return false; }
bool application_soundboard_probe(ConstSlice<u8>, SoundboardFileInfo*, Utf8View*) noexcept { return false; }
bool application_soundboard_remove(u64, u64) noexcept { return false; }
bool application_soundboard_update(u64, u64, Utf8View, Utf8View, u64, u16) noexcept { return false; }
const SoundboardSound* application_soundboard_find(u64) noexcept { return nullptr; }
SoundboardGuildView application_soundboard_guild(u64) noexcept { return {}; }
u32 application_soundboard_revision() noexcept { return 0; }
void application_soundboard_request_guild(u64) noexcept {}
bool application_text_form_open(const ApplicationTextFormRequest&) noexcept { return false; }
bool application_text_form_synchronize() noexcept { return true; }
void application_text_form_close(bool, bool) noexcept {}
void application_text_form_cancel_owner(TextFormOwnerValid) noexcept {}
bool dismiss_popup() noexcept {
    popup_scene_close(&g_app.popup_scene);
    return true;
}
bool refresh_account_text(bool) noexcept { return true; }
bool select_content_guild(u64) noexcept { return false; }
bool synchronize_member_subscription(u64) noexcept { return true; }
bool synchronize_navigation_view() noexcept { return true; }
bool synchronize_selected_channel() noexcept { return true; }
float application_motion_tick(UiMotionTransition* transition, const UiMotionScope& scope, float target, u64 now_ms,
                              const UiMotionStyle& style) noexcept {
    if (!transition->scope.owner)
        ui_motion_transition_reset(transition, scope, target);
    ui_motion_transition_tick(transition, scope, target, now_ms, style, application_reduced_motion());
    return transition->value;
}
UiRect application_viewport_dips() noexcept {
    return {0, 0, static_cast<float>(g_app.renderer.width), static_cast<float>(g_app.renderer.height)};
}
UiSettingsAvatarMedia application_guild_icon_media(u64) noexcept { return {}; }
UiSettingsAvatarMedia application_listed_user_avatar_media(u64, const Utf8View&, u16) noexcept { return {}; }
UiSettingsAvatarMedia application_user_avatar_media(u64) noexcept { return {}; }
void application_composer_text_input_suspend() noexcept {}
void application_media_picker_close() noexcept {}
void application_member_query_note(u64, u64, Utf8View) noexcept {}
void application_plugins_own_removal(PluginOwnRemoval, u64) noexcept {}
void application_settings_close(bool) noexcept {}
void application_sync_attachment_drop_target() noexcept {}
const GameRecord* game_lookup_find(u64) noexcept { return nullptr; }
GameSearchResults game_lookup_results(Utf8View) noexcept { return {}; }
u32 game_lookup_revision() noexcept { return 0; }
void game_lookup_search(Utf8View typed) noexcept {
    auto& searched = server_profile_runtime_test::searched;
    searched.bytes = minimum<u32>(typed.bytes, sizeof(server_profile_runtime_test::searched_text));
    copy_bytes(server_profile_runtime_test::searched_text, typed.data, searched.bytes);
    searched.data = server_profile_runtime_test::searched_text;
}
void game_lookup_want(u64) noexcept {}
} // namespace app_detail
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_server_profile_runtime_entry() noexcept {
    using namespace maicord::server_profile_runtime_test;
    run();
    maicord::test_exit(failures, "server profile");
}
