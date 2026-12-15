#include "../../support/window_fixture.hpp"
#include "../../support/test_check.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "shell/caption.hpp"
#include "shell/state.hpp"
#include "shell/tabs.hpp"
#include "shell/window_state.hpp"
#include "shell/frame_presentation.hpp"
#include "shell/tooltip.hpp"
#include "update/updates.hpp"
#include "chat/application_channel_memory.hpp"
#include "chat/messages/interaction.hpp"
#include "maicord/app/settings/client_preferences.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "../../../src/app/account/account_ui_runtime.hpp"
#include "media/image_viewer.hpp"
#include "media/media_page.hpp"
#include "media/video.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "account/application_account_reconnect.hpp"
#include "maicord/ui/shell/connection_status.hpp"
#include "maicord/media/core/asset.hpp"

// The caption bar's hit test and its window state on the headless window: issue #29.
namespace maicord::caption_tabs_test {
using namespace app_detail;
using window_test::pointer_move;

ChannelMemory memory;
u64 memory_profile;
AccountUiRuntime* ui;
GuildRecord guilds[2];
u16 guild_order[2];
ChannelRecord channels[24];
u16 channel_order[24];
RoleRecord roles[2];
PermissionOverwriteRecord overwrites[2];
u8 names[1024];
UiConnectionIndicator indicator;
constexpr u64 rights = kPermissionViewChannel | kPermissionReadMessageHistory | kPermissionSendMessages;

bool fixture(u32 width) noexcept {
    clear_bytes(&g_app, sizeof(g_app));
    g_app.preferences = client_preferences_defaults();
    g_app.preferences.tabs_enabled = true;
    application_tabs_reset();
    clear_bytes(&memory, sizeof(memory));
    memory_profile = 9;
    clear_bytes(&g_window_state, sizeof(g_window_state));
    g_window_state.dpi = 96;
    g_window_state.client_width = static_cast<i32>(width);
    g_window_state.client_height = 600;
    g_app.window = window_test::open();
    g_app.account_ui = ui;
    g_app.account.instance = ui;
    g_app.account.status.running = true;
    g_app.account.status.profile_id = 9;
    clear_bytes(guilds, sizeof(guilds));
    clear_bytes(channels, sizeof(channels));
    auto& state = ui->chat_state;
    if (!chat_state_store_initialize(&state, {guilds, 2}, {guild_order, 2}, {channels, 24}, {channel_order, 24},
                                     {names, sizeof(names)}) ||
        !chat_state_store_bind_permissions(&state, {roles, 2}, {overwrites, 2}) ||
        !chat_state_store_upsert_guild(&state, {10, utf8_literal("Guild"), GuildMutationKind::create, 99}).ok() ||
        !chat_state_store_upsert_role(&state, {10, 10, rights, {}}) ||
        !chat_state_store_set_self_roles(&state, 10, 99, 5, {}))
        return false;
    static const Utf8View first_names[]{utf8_literal("one"),  utf8_literal("two"), utf8_literal("three"),
                                        utf8_literal("four"), utf8_literal("five"), utf8_literal("six")};
    for (u64 id = 100; id < 120; ++id)
        if (!chat_state_store_upsert_channel(
                 &state, {id, 10, 0, id < 106 ? first_names[id - 100] : utf8_literal("General"), 0, 0, 0})
                 .ok())
            return false;
    chat_state_store_recompute_guild_permissions(&state, 10);
    state.self_user_id = 99;
    if (!chat_state_store_select_channel(&state, 100).ok()) return false;
    application_caption_enable();
    g_app.renderer.dpi = 96;
    g_app.renderer.width = width;
    g_app.renderer.caption_height = application_caption_pixels(96);
    return g_app.window != nullptr && g_app.renderer.caption_height != 0;
}

UiCaptionBarLayout bar() noexcept { return application_caption_layout(); }
float centre_x(const UiRect& r) noexcept { return (r.left + r.right) / 2; }
bool send(const WindowEvent& event) noexcept {
    // A frame ran since the last input: it advanced the strip, whose view the hit tests read.
    application_caption_state();
    return application_caption_event(event);
}

// Issue #29: the window buttons keep their whole rectangle. Over a restored window's top resize band the hit test
// answers the button the pointer hovers there and the corner resizes beside Close; a maximized or full-screen window
// answers no resize code on the bar.
void frame_hits() noexcept {
    check(fixture(1000), "caption frame: fixture");
    const UiCaptionBarLayout layout = bar();
    static constexpr UiCaptionPart kParts[]{UiCaptionPart::minimize, UiCaptionPart::maximize, UiCaptionPart::close};
    // The headless window has snap layouts: Maximize is frame, Minimize and Close are the bar's own.
    static constexpr FrameHit kHits[]{FrameHit::client, FrameHit::maximize, FrameHit::client};
    const auto report = [](u32 bits) noexcept {
        WindowEvent event = window_test::plain(EventType::state_changed);
        event.window_state.state = bits;
        event.window_state.changed = state_maximized | state_fullscreen;
        send(event);
    };
    const auto resizes = [](FrameHit hit) noexcept { return hit >= FrameHit::left && hit <= FrameHit::bottom_right; };
    const float title = centre_x(layout.title);
    bool buttons = true;
    for (u32 i = 0; i < kUiCaptionButtonCount; ++i) {
        const float x = centre_x(layout.buttons[i]);
        send(pointer_move(x, 0));
        buttons = buttons && application_caption_hit(x, 0) == kHits[i] &&
                  (kHits[i] != FrameHit::client || application_caption_state().hovered == kParts[i]);
    }
    check(buttons, "caption frame: a restored window's buttons win over the top resize band, where they hover");
    check(application_caption_hit(1000, 0) == FrameHit::top_right && application_caption_hit(title, 0) == FrameHit::top,
          "caption frame: the corner beside Close and the band over the caption resize a restored window");
    static constexpr u32 kFixed[]{state_maximized, state_fullscreen};
    for (const u32 bits : kFixed) {
        report(bits);
        bool still = !resizes(application_caption_hit(title, 0)) && application_caption_hit(1000, 0) == FrameHit::nowhere;
        for (u32 i = 0; i < kUiCaptionButtonCount; ++i)
            still = still && application_caption_hit(centre_x(layout.buttons[i]), 0) == kHits[i];
        check(still && application_caption_state().maximized == (bits == state_maximized),
              "caption frame: a maximized or full-screen window answers no resize code on the bar");
    }
    report(0);
    check(application_caption_hit(title, 0) == FrameHit::top && !application_caption_state().maximized,
          "caption frame: a restored window resizes from the band again");
}
} // namespace maicord::caption_tabs_test

namespace maicord {
namespace app_detail {
bool application_navigate_known_message(u64 channel_id, u64) noexcept {
    using namespace caption_tabs_test;
    const bool selected = chat_state_store_select_channel(&ui->chat_state, channel_id).ok();
    if (selected) application_tabs_note_navigation();
    return selected;
}
bool application_channel_navigable(u64 channel_id) noexcept {
    using namespace caption_tabs_test;
    const auto* channel = chat_state_store_find_channel(ui->chat_state, channel_id);
    return channel && channel->permissions_resolved && (channel->actions & channel_action_view);
}
bool application_friends_active() noexcept { return false; }
u64 application_channel_memory_profile() noexcept { return caption_tabs_test::memory_profile; }
ConstSlice<ChannelMemoryTab> application_channel_memory_tabs() noexcept {
    return {caption_tabs_test::memory.tabs, caption_tabs_test::memory.tab_count};
}
void application_channel_memory_set_tabs(ConstSlice<ChannelMemoryTab> tabs) noexcept {
    channel_memory_set_tabs(&caption_tabs_test::memory, tabs);
}
void application_resize_client() noexcept {
}
// Motion settles at once; the hover groups run the shared transitions.
float application_motion_tick(UiMotionTransition*, const UiMotionScope&, float target, u64, const UiMotionStyle&) noexcept {
    return target;
}
bool application_motion_hover_tick(UiMotionHover* hover, u64 id, u64 now, const UiMotionStyle& style) noexcept {
    return ui_motion_hover_tick(hover, id, now, style, false);
}
void application_tooltip_clear() noexcept {
}
bool dismiss_popup() noexcept { return true; }
bool application_tab_menu_open(u32, const UiRect&) noexcept { return true; }
bool application_tab_list_open(const UiRect&) noexcept { return true; }
bool application_input_blocked() noexcept { return false; }
bool application_settings_open() noexcept { return true; }
bool application_settings_open_page(UiPageKey) noexcept { return true; }
const ApplicationUpdatesView& application_updates_view() noexcept {
    static constexpr ApplicationUpdatesView view{};
    return view;
}
bool application_updates_restart() noexcept { return false; }
u8 application_loading_spinner_phase() noexcept { return 0; }
const UiConnectionIndicator& application_connection_indicator(u64) noexcept {
    return caption_tabs_test::indicator;
}
// No media page opens here.
u8 application_media_page_open(const MediaPageSource&) noexcept { return 0; }
bool application_media_page_show(u8) noexcept { return false; }
void application_media_page_hide() noexcept {}
void application_media_page_close(u8) noexcept {}
void application_media_page_reset() noexcept {}
u8 application_media_page_shown() noexcept { return 0; }
MediaPageKind application_media_page_kind(u8) noexcept { return {}; }
Utf8View application_media_page_title(u8) noexcept { return {}; }
Utf8View application_media_page_source(u8) noexcept { return {}; }
bool application_media_page_missing(u8) noexcept { return false; }
bool application_image_viewer_page_source(MediaPageSource*) noexcept { return false; }
VideoPagePlayback application_video_page_playback(u8) noexcept { return {}; }
bool application_video_page_toggle(u8) noexcept { return false; }
} // namespace app_detail
bool renderer_set_caption(D3D11Renderer*, const UiCaptionBarState&, const UiCaptionTitle&) noexcept { return false; }
void renderer_set_caption_height(D3D11Renderer* renderer, u32 height) noexcept {
    renderer->caption_height = height;
}
bool app_icon_decode(u32, u32*) noexcept { return false; }
bool renderer_set_caption_icon(D3D11Renderer*, const u32*, u32) noexcept { return false; }
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_application_caption_tabs_entry() noexcept {
    using namespace maicord;
    caption_tabs_test::ui = static_cast<app_detail::AccountUiRuntime*>(
        VirtualAlloc(nullptr, sizeof(app_detail::AccountUiRuntime), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!caption_tabs_test::ui) maicord::test_process_exit(1);
    caption_tabs_test::frame_hits();
    window_test::close();
    VirtualFree(caption_tabs_test::ui, 0, MEM_RELEASE);
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
