#if defined(MAICORD_TOUCH_SHELL)
#include "channel_details.hpp"
#include "channel_topic.hpp"
#include "messages/interaction.hpp"
#include "messages/pinned_messages.hpp"
#include "search/touch_search.hpp"
#include "threads/browser.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../guild/channel_overview.hpp"
#include "../guild/lifecycle.hpp"
#include "../shell/state.hpp"
#include "maicord/ui/chat/channel_details_scene.hpp"
#include "../account/account_presentation.hpp"
#include "maicord/ui/guild/context_policy.hpp"
#include "maicord/core/log.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/motion/motion.hpp"

namespace maicord::app_detail {
namespace {
UiChannelDetails g_details;
// The selected tab of the channel it was chosen in; the page starts on Members.
UiChannelDetailsTab g_tab;
u64 g_tab_channel;
// The members' list while another tab shows: no rows (the scene keeps its root, which owns the page's text), current
// with the stores the scene checks.
MemberListRow g_no_row;
MemberListView g_no_members;
// The tabs' row under a finger (from the row's scroll at the pan's start, g_tabs_drag_origin) or flinging from it.
bool g_tabs_drag, g_tabs_flinging;
float g_tabs_drag_origin;
UiFling g_tabs_fling;

// The search tab that shows `tab`'s results; messages for Members.
MessageSearchTab search_tab(UiChannelDetailsTab tab) noexcept {
    return tab == UiChannelDetailsTab::media   ? MessageSearchTab::media
           : tab == UiChannelDetailsTab::links ? MessageSearchTab::links
           : tab == UiChannelDetailsTab::files ? MessageSearchTab::files
                                               : MessageSearchTab::messages;
}

void want() noexcept {
    application_touch_search_details_want(g_tab_channel, search_tab(g_tab), g_details.list);
}
}

UiRect application_channel_details_update(UiRect members) noexcept {
    g_app.member_list_scene.details = nullptr;
    const UiLayoutNode* header = ui_scene_node(g_app.shell_scene, UiSemantic::page_header);
    if (!g_app.account_ui || !header || ui_scene_touch_page(g_app.shell_scene) != UiTouchPage::details ||
        !ui_rect_has_area(members)) {
        g_tab = UiChannelDetailsTab::members;
        g_details.channel_id = 0;
        g_tabs_flinging = g_tabs_drag = false;
        application_touch_search_details_want(0, MessageSearchTab::messages, {});
        return members;
    }
    const ChatStateStore& state = g_app.account_ui->chat_state;
    const u64 id = state.selected_channel_id;
    if (id != g_tab_channel) {
        g_tab = UiChannelDetailsTab::members;
        g_tab_channel = id;
    }
    const ChannelRecord* channel = chat_state_store_find_channel(state, id);
    const UiChannelDetailsInput in{
        header->rectangle,
        members,
        id,
        channel && channel_is_message_capable(channel->type),
        channel && channel->guild_id && (channel->actions & channel_action_manage_channel),
        application_pinned_messages_available(),
        application_thread_browser_available(id),
        channel && channel->guild_id && guild_context_invite_channel(state, channel->guild_id, id),
        g_tab,
        g_app.account_ui->navigation_view.channel_topic};
    if (!channel || !ui_channel_details_update(&g_details, in, state, &g_app.account_ui->user_store,
                                               &g_app.account_ui->text_measure_cache)) {
        g_tab = UiChannelDetailsTab::members;
        application_touch_search_details_want(0, MessageSearchTab::messages, {});
        return members;
    }
    g_tab = g_details.selected;
    want();
    g_app.member_list_scene.details = &g_details;
    return g_details.list;
}

const MemberListView* application_channel_details_members(const MemberListView* members) noexcept {
    if (g_app.member_list_scene.details != &g_details || g_details.selected == UiChannelDetailsTab::members ||
        !g_app.account_ui)
        return members;
    g_no_members.rows = {&g_no_row, 1};
    g_no_members.revision = 1;
    g_no_members.source_user_revision = g_app.account_ui->user_store.revision;
    g_no_members.source_permission_mutations = g_app.account_ui->chat_state.permission_mutations;
    return &g_no_members;
}

bool application_channel_details_tap(float x, float y, bool* chat) noexcept {
    *chat = false;
    if (g_app.member_list_scene.details != &g_details || !g_app.account_ui) return false;
    const u64 id = g_app.account_ui->chat_state.selected_channel_id;
    const ChannelRecord* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, id);
    const UiChannelDetailsTarget target = ui_channel_details_hit_test(g_details, g_app.member_list_scene.scroll_dips, x, y);
    switch (target) {
    case UiChannelDetailsTarget::search:
        return application_touch_search_open_channel(id, clock_now_microseconds()) || true;
    case UiChannelDetailsTarget::notifications:
        return application_channel_menu_open(id, g_details.notifications) || true;
    case UiChannelDetailsTarget::settings: return application_channel_overview_open(id) || true;
    case UiChannelDetailsTarget::pins:
        *chat = application_pinned_messages_active() || application_pinned_messages_toggle();
        return true;
    case UiChannelDetailsTarget::threads:
        *chat = application_thread_browser_active() || application_thread_browser_open(id);
        return true;
    case UiChannelDetailsTarget::invite:
        return !channel || application_guild_lifecycle_open_invite(channel->guild_id, id) || true;
    // Members, Media, Links and Files show under the tabs; the selected one again loads its results anew.
    case UiChannelDetailsTarget::members:
    case UiChannelDetailsTarget::media:
    case UiChannelDetailsTarget::links:
    case UiChannelDetailsTarget::files: {
        const auto tab = static_cast<UiChannelDetailsTab>(static_cast<u32>(target) -
                                                          static_cast<u32>(UiChannelDetailsTarget::members));
        if (tab == g_tab) application_touch_search_details_reload();
        g_tab = tab;
        want();
        return (synchronize_shell_layout() && refresh_account_frame()) || true;
    }
    default:
        // The topic's links and mentions act as in the header; the rest of it is text.
        if (ui_rect_contains(g_details.topic, x, y)) return application_channel_topic_tap(x, y) || true;
        return application_touch_search_details_tap(x, y);
    }
}

namespace {
// Scrolls the tabs' row and draws it there; true when it reached `offset` (a fling ends at either end of the row).
bool tabs_scroll_to(float offset) noexcept {
    if (ui_channel_details_scroll_tabs(&g_details, offset)) {
        g_app.renderer.retained_presentation.valid = false;
        if (!refresh_account_text(true))
            log_write(LogLevel::error, "ui", "touch_details_tabs_refresh_failed");
    }
    return g_details.tabs_scroll == offset;
}
}

bool application_channel_details_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    const bool inside = g_app.member_list_scene.details == &g_details && g_details.tabs_scroll_maximum > 0 &&
                        ui_rect_contains(g_details.tab_row, event.x - event.dx, event.y - event.dy);
    if (g_tabs_flinging && inside &&
        (event.kind == UiGestureKind::press || event.kind == UiGestureKind::tap ||
         event.kind == UiGestureKind::pan_start)) {
        g_tabs_flinging = false;
        if (event.kind != UiGestureKind::pan_start) return true;
    }
    if (event.kind == UiGestureKind::pan_start) {
        g_tabs_drag = inside && event.axis == UiGestureAxis::horizontal;
        g_tabs_drag_origin = g_details.tabs_scroll;
    }
    if (!g_tabs_drag) return false;
    if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel) {
        g_tabs_drag = false;
        if (event.kind == UiGestureKind::pan_end &&
            (event.vx >= kUiMinimumFlingVelocity || event.vx <= -kUiMinimumFlingVelocity)) {
            ui_fling_start(&g_tabs_fling, -event.vx, now_us);
            g_tabs_drag_origin = g_details.tabs_scroll;
            g_tabs_flinging = true;
        }
        return true;
    }
    if (event.kind == UiGestureKind::pan || event.kind == UiGestureKind::pan_start)
        tabs_scroll_to(g_tabs_drag_origin - event.dx);
    return true;
}

bool application_channel_details_frame(u64 now_us) noexcept {
    if (!g_tabs_flinging) return false;
    float offset = 0, velocity = 0;
    g_tabs_flinging = g_app.member_list_scene.details == &g_details &&
                      ui_fling_sample(g_tabs_fling, now_us, &offset, &velocity) &&
                      tabs_scroll_to(g_tabs_drag_origin + offset);
    return g_tabs_flinging;
}

}
#endif
