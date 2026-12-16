#include "../shell/touch_shell.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_messages.hpp"
#include "../shell/touch_viewer.hpp"
#include "../shell/qr_scanner.hpp"
#include "../shell/window_runtime.hpp"
#include "../account/account_menu.hpp"
#include "../account/application_account_switch.hpp"
#include "../account/login/auth.hpp"
#include "../account/login/ui.hpp"
#include "../account/dm_profile.hpp"
#include "../account/account_presentation.hpp"
#include "../account/friends.hpp"
#include "../account/profile.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../account/profile_editor.hpp"
#include "../chat/inbox.hpp"
#include "../chat/channel_details.hpp"
#include "../chat/messages/interaction.hpp"
#include "../chat/composer/input.hpp"
#include "../chat/composer/composer.hpp"
#include "../chat/composer/text_form.hpp"
#include "../chat/messages/edit.hpp"
#include "../voice/application_voice_message.hpp"
#include "../chat/threads/browser.hpp"
#include "android.hpp"
#include "chat_header.hpp"
#include "../chat/search/touch_search.hpp"
#include "../guild/card.hpp"
#include "../guild/channels_roles.hpp"
#include "../guild/hub.hpp"
#include "../guild/channel_overview.hpp"
#include "../guild/lifecycle.hpp"
#include "../guild/menu.hpp"
#include "../guild/settings/settings.hpp"
#include "../media/picker.hpp"
#include "../settings/settings.hpp"
#include "../settings/layer.hpp"
#include "../shell/content_input.hpp"
#include "../shell/content_page.hpp"
#include "../shell/quick_switcher.hpp"
#include "../shell/scrolling.hpp"
#include "../../render/d3d11/renderer_interaction_state.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/android/system_trace.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/inbox_scene.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "../voice/call.hpp"
#include "../voice/channels.hpp"
#include "maicord/model/voice/channel_info_store.hpp"

namespace maicord {
using namespace app_detail;
namespace {

// A settings page alone on a tablet's width (a dialog) is at most this wide, in the window's middle.
constexpr float kSettingsPageMaximum = 600;
// At rest on Home (touch_stack_reset): the front pane space holds Home, the back one the chat.
UiTouchStack g_touch_stack{.width = 1, .frame_us = 16'667, .back = UiTouchPage::chat, .under = UiTouchPage::you};
u64 g_last_present_us; // the previous frame's vsync: back-to-back frames measure the display period
// The server rail's card (application_guild_menu_card_open): its spring, and whether its pose is on the renderer.
UiTouchPopout g_popout;
bool g_popout_posed;
// A pressed element's feedback through the renderer's press pose (renderer_set_press_scale; layout and hits stay), as
// Discord's: the You Bar shrinks to .98 while a finger holds it (YouBarConstants: a clamped spring of mass 1.5,
// damping 20, stiffness 300), a server sheet's tile with its label to .91 (measured), a filled
// button by 8 DIPs across (PressableScale's scaleAmountInPx); each comes back when the finger leaves it.
constexpr UiSpringSpec kPressSpring{.471f, 200};
constexpr float kYouBarPressed = .98f, kSheetTilePressed = .91f, kButtonPressShrink = 8, kPressPrecision = 1.f / 4096;
UiSpring g_press{.value = 1, .target = 1};
UiRect g_pressed;
float g_press_floor = 1; // the held element's scale: the spring stays between it and 1
void press_toward(float target, u64 now_us) noexcept {
    if (g_press.target == target) return;
    ui_spring_animate(&g_press, kPressSpring, target, kPressPrecision, now_us);
    application_request_frame();
}
void press_hold(const UiRect& element, float scale, u64 now_us) noexcept {
    g_pressed = element;
    g_press_floor = scale;
    press_toward(scale, now_us);
}
// A held row's fill, as Discord's pressed table and channel rows: the row of a sheet or a card
// under the press shows it through its hover (popup_presentation), a channel row on Home through the hover a pointer
// gives it on the desktop; a sheet's filled button shrinks 8 DIPs across instead (Discord's Button, PressableScale).
// Null ends both.
void press_row(const UiGestureEvent* press, u64 now_us) noexcept {
    PopupScene& popup = g_app.popup_scene;
    ShellNavigationScene& channels = g_app.shell_navigation_scene;
    UiWidgetHandle sheet_row = ui_widget_invalid_handle(), channel_row = ui_widget_invalid_handle();
    if (press && popup.active && application_touch_messages_sheet()) {
        const PopupHit hit = popup_scene_hit_test(popup, press->x, press->y);
        const PopupItem* item = hit.enabled && hit.source_index < popup.item_count ? &popup.items[hit.source_index]
                                                                                    : nullptr;
        PopupItemLayout button{};
        if (item && !popup_item_sheet_button(*item)) sheet_row = popup.rows[hit.source_index].widget;
        else if (item && !application_reduced_motion() &&
                 popup_scene_resolve_item_layout(popup, hit.source_index, &button))
            press_hold(button.row->rectangle, 1 - kButtonPressShrink / ui_rect_width(button.row->rectangle), now_us);
    } else if (press && channels.active && !popup.active && g_touch_stack.top == UiTouchPage::root &&
               !g_touch_stack.moving) {
        const ShellNavigationHit hit = shell_navigation_scene_hit_test(channels, press->x, press->y);
        const ShellNavigationRowWidget* row = hit.id ? shell_navigation_scene_resolve(channels, hit.widget) : nullptr;
        if (row && row->view.type != 4) channel_row = hit.widget;
    }
    const bool changed =
        (popup.active && !ui_widget_handle_equal(popup.widgets.hovered, sheet_row) &&
         ui_widget_manager_hover(&popup.widgets, sheet_row)) |
        (channels.active && !ui_widget_handle_equal(channels.widgets.hovered, channel_row) &&
         ui_widget_manager_hover(&channels.widgets, channel_row));
    if (changed && !refresh_popup_text()) log_write(LogLevel::warning, "ui", "touch_press_row_failed");
}
bool card_shown() noexcept { return g_app.popup_scene.active && popup_scene_card(g_app.popup_scene); }
// The media viewer is in front unless a form opened over it (the link warning of Open in Browser): the form then takes
// the gestures and back, as it does over the pages.
bool viewer_front() noexcept { return g_app.image_viewer.scene.active && !d3d11_renderer_form_active(g_app.renderer); }
// As laid out (the safe area: the bars', the bottom raised to the keyboard and the expression keyboard), and the bars'
// as the system gives them.
UiInsets g_insets, g_system_insets;
float g_keyboard;     // the soft keyboard's bottom inset (DIPs), 0 while it is hidden
float g_pages_bottom; // the pages' bottom inset: the bars', raised to the keyboard only for a field on them
// The timeline's start loads older messages instead of stretching while there are some.
UiTouchScroll g_scroll{.load_before = application_touch_scroll_load_before};
// Whether the thread list in the chat's place came from Home (application_touch_shell_open_threads): back returns there.
bool g_threads_from_home;
// Whether predictive back is under way (its progress came, no cancel or invoke yet). The window still gets the back
// swipe's finger: from the right edge it pans left, which moved what the progress moves the other way (the stack's
// pop, a message's swipe to reply, the viewer's picture). The shell takes none of its gestures then.
bool g_back_held;
// Whether the stack showed the settings pages when follow_pages last looked.
bool g_settings_shown;
// The page that a field with the text input lies on (touch_text_focus_leaves).
UiTouchTextFocus g_text_focus;
// The page the stack last rested on (touch_stack_left_chat).
UiTouchPage g_rested;
// Whether the chat page is in front, and the channel it shows (touch_chat_scope_leaves).
UiTouchChatScope g_chat_scope;

// The settings scene shows the stack's pages: the top, or the upper page of a transition, is a settings page.
bool settings_shown() noexcept {
    return touch_page_settings(g_touch_stack.top) ||
           (g_touch_stack.moving && touch_page_settings(g_touch_stack.upper));
}

// The settings surface the settings pages show (the scene the renderer draws): Settings, a dialog, a channel's or a
// server's settings.
const UiSettingsScene* surface() noexcept {
    const UiSettingsScene* scene = g_app.renderer.settings_scene;
    return scene && scene->active ? scene : nullptr;
}

// Whether a settings surface is open (Server Settings and the profile editor are not application_settings_active's),
// and closing them all (the profile editor stands in for Settings, which stays open under it).
bool surface_active() noexcept {
    return application_settings_active() || application_guild_settings_active() || application_profile_editor_active();
}
void surface_close() noexcept {
    application_profile_editor_close();
    if (application_guild_settings_active()) application_guild_settings_close();
    if (application_settings_active()) application_settings_close();
}

// Whether `scene` is a dialog (one page) shown over another settings surface that stays open under it.
bool over_surface(const UiSettingsScene* scene) noexcept {
    if (!scene || !scene->stack_width || ui_settings_scene_stack_paged(*scene)) return false;
    const SettingsLayer* overview = application_channel_overview_settings_layer();
    const SettingsLayer* server = application_guild_settings_settings_layer();
    const SettingsLayer* profile = application_profile_editor_settings_layer();
    return (application_settings_scene() && application_settings_scene() != scene) ||
           (overview && overview->scene != scene && overview->scene->active) ||
           (server && server->scene != scene && server->scene->active) ||
           (profile && profile->scene != scene && profile->scene->active);
}

// The sign-in form scrolls in its own scene, which lays its text out again with it, and has no stretch to pose.
bool follow_login_scroll(bool moved) noexcept {
    if (!g_app.login.visible || g_scroll.list.context != &g_app.login_scene) return false;
    if (moved && !application_refresh_login_view())
        log_write(LogLevel::error, "ui", "login_scroll_refresh_failed");
    return true;
}

// A fling step that moved the messages while the fling went on let the renderer move their glyphs by whole pixels:
// the next refresh at rest rasters them where they are.
bool g_text_shifted;

// Refreshes what the finger or a fling moved (`units`: the timeline's offset before) and poses the stretch.
void follow_scroll(u64 units, bool moved) noexcept {
    // The New Message page scrolls in its own scene (its binding's write lays it out), without a stretch.
    if (follow_login_scroll(moved) || (g_app.quick_switcher && g_scroll.list.context == g_app.quick_switcher))
        return;
    // The expression keyboard's grid publishes its own scroll (a pose, and a new band the frame's text build draws
    // as the band runs out): a fling frame there rebuilds no account text, which cost a phone 5-26 ms a frame.
    const bool picker = g_app.media_picker && g_scroll.list.context == g_app.media_picker;
    if (moved && !picker) {
        const bool moving = g_scroll.flinging;
        if (!application_touch_scroll_refresh(units, moving, g_text_shifted && !moving))
            log_write(LogLevel::error, "ui", "touch_scroll_refresh_failed");
        g_text_shifted = moving && (g_text_shifted || g_app.message_view.timeline.scroll_units != units);
    }
    // A fling of the grid that just started: the picker loads the rows it lands on first.
    static u64 fling_started = 0;
    if (picker && g_scroll.flinging && g_scroll.fling.start_us != fling_started) {
        fling_started = g_scroll.fling.start_us;
        application_media_picker_fling(g_scroll.start + g_scroll.fling.distance);
    }
    UiRect viewport{};
    float edge = 0, scale = 1;
    touch_scroll_stretch(g_scroll, &viewport, &edge, &scale);
    renderer_set_stretch(&g_app.renderer, viewport, edge, scale);
}

// The list a finger holds at a DIP point: the server sheet's content (over everything), over the settings scene in
// front (touch_stack_settings_front) Settings' own lists (application_settings_touch_scroll_list) or another surface's
// list of sections or its section, else the search's results (the search page's, the details page's Media, Links or
// Files), a picker sheet's grid or rail, else the shell's lists (application_touch_scroll_list).
UiScrollBinding scroll_list(float x, float y) noexcept {
    if (const UiScrollBinding sheet = application_guild_card_scroll_list(x, y); sheet.read) return sheet;
    const UiSettingsScene* settings = surface();
    if (!touch_stack_settings_front(g_touch_stack, settings != nullptr)) {
        if (const UiScrollBinding search = application_touch_search_scroll_list(x, y); search.read)
            return search;
        const UiScrollBinding picker = application_media_picker_scroll_list(x, y);
        return picker.read ? picker : application_touch_scroll_list(x, y);
    }
    if (settings == application_settings_scene()) return application_settings_touch_scroll_list(x, y);
    SettingsLayer* layer = application_settings_surface_layer();
    for (u32 sidebar = 0; layer && sidebar < 2; ++sidebar) {
        UiRect viewport{};
        if (ui_settings_scene_scroll_viewport(*settings, sidebar == 0, &viewport) && ui_rect_contains(viewport, x, y))
            return settings_layer_scroll_binding(layer, sidebar == 0);
    }
    return {};
}

// Lays the shell out again when the stack's pane spaces are not the scene's (UiScene::layout_variant), and its text
// with it: the pages' panes moved, so text built for the old ones (the chat's messages after a pop) would stay where
// it was, over the page now in front.
bool follow_stack() noexcept {
    return g_app.shell_scene.layout_variant == ui_touch_shell_variant(touch_stack_layout(g_touch_stack, g_insets)) ||
           (synchronize_shell_layout() && refresh_account_text(true));
}

// A page a content row opened in the chat's place (Channels & Roles, the Server Hub, the Servers page) leaves with
// the chat's back, as Discord's pushed pages do: the server, chosen again, shows its channel, not the page.
void close_content_page() noexcept {
    if (const auto* ui = g_app.account_ui; ui && !ui->chat_state.home_selected) {
        application_guild_hub_forget(ui->chat_state.selected_guild_id);
        application_guild_channels_roles_forget(ui->chat_state.selected_guild_id);
    }
    application_content_page_close();
}

// Beside Home the chat is the bottom page: a page in its place takes the chat's back instead.
bool chat_page() noexcept {
    return ui_touch_home(g_touch_stack.width) > 0 && g_touch_stack.top == UiTouchPage::chat &&
           !g_touch_stack.moving && application_content_page_active();
}

// The selected channel, which a click that opens one changes.
u64 selected_channel() noexcept {
    return g_app.account_ui ? g_app.account_ui->chat_state.selected_channel_id : 0;
}

// The composer's state goes with the chat page (touch_chat_scope_leaves): the media sheet and the expression keyboard
// (the soft keyboard they hold is let go with them), the composer's popups (autocomplete, commands, the '+' menus,
// the edit menu), an edit in place, a recording or preview, and the composer's text focus (the keyboard and the
// selection handles and toolbar follow it). The draft, its reply and its attachments stay with their channel.
void close_composer() noexcept {
    application_media_picker_close();
    if (g_app.popup_scene.active) {
        switch (g_app.popup_owner_kind) {
        case PopupOwnerKind::autocomplete:
        case PopupOwnerKind::commands:
        case PopupOwnerKind::attachments:
        case PopupOwnerKind::composer_edit:
            dismiss_popup();
            break;
        default: break;
        }
    }
    if (g_app.message_edit.editor_active && !cancel_message_edit_editor())
        log_write(LogLevel::error, "message", "message_edit_leave_cancel_failed");
    application_voice_message_leave();
    if (g_app.message_composer.focused) {
        release_message_composer_focus();
        refresh_message_composer_ui();
    }
}

// Opens and closes what the pages show: the inbox while Notifications is laid out, Settings while a settings page is.
// Settings opened from elsewhere (Edit Profile, a shortcut) take the stack to their list, from Home when the stack
// stood on another page; Settings closed from within (Log Out) leave the stack at Home.
void follow_pages(u64 now_us) noexcept {
    if (!follow_stack()) return;
    const bool notifications = ui_scene_touch_page(g_app.shell_scene) == UiTouchPage::notifications;
    if (notifications != application_inbox_active()) {
        if (notifications) application_inbox_toggle();
        else application_inbox_close();
    }
    // The search page ends its search once the stack has left it (back, a swipe, predictive back), and leaves when its
    // search could not open.
    const bool searching = g_touch_stack.top == UiTouchPage::search ||
                           (g_touch_stack.moving && g_touch_stack.upper == UiTouchPage::search);
    if (!searching && application_touch_search_active()) application_touch_search_close();
    else if (searching && !g_touch_stack.moving && !application_touch_search_active())
        touch_stack_go(&g_touch_stack, touch_stack_below(g_touch_stack, UiTouchPage::search), now_us);
    // The chat's place shows Home's list again: a page or a thread list in it leaves with the chat (Discord pops it).
    if (touch_stack_left_chat(g_touch_stack, g_rested)) {
        if (application_content_page_active()) close_content_page();
        if (application_thread_browser_active()) application_thread_browser_close();
    }
    // The composer's state ends with the chat page, whatever took the page away (touch_chat_scope_leaves).
    if (touch_chat_scope_leaves(&g_chat_scope, g_touch_stack, selected_channel())) close_composer();
    if (!application_thread_browser_active()) g_threads_from_home = false;
    if (!g_touch_stack.moving) g_rested = g_touch_stack.top;
    const bool settings = settings_shown(), active = surface_active();
    if (settings != g_settings_shown) {
        g_settings_shown = settings;
        if (settings && !active && !application_settings_open())
            touch_stack_reset(&g_touch_stack, g_touch_stack.width);
        else if (!settings && active) surface_close();
    } else if (settings != active && !g_touch_stack.moving) {
        // Settings closed from within rest on Home; a surface that opened without the hook pushes the page now.
        if (settings) touch_stack_reset(&g_touch_stack, g_touch_stack.width);
        else touch_stack_open_settings(&g_touch_stack, now_us);
        g_settings_shown = settings_shown();
    }
    if (follow_stack() && g_touch_stack.moving) application_request_frame();
}

void click(float x, float y) noexcept {
    application_android_pointer(EventType::pointer_down, x, y);
    application_android_pointer(EventType::pointer_up, x, y);
    // A finger leaves nothing under a pointer: the composer's tapped button (the '+' turned X) keeps no hover fill.
    UiWidgetManager& composer = g_app.message_composer_scene.widgets;
    if (g_app.message_composer_scene.active && !ui_widget_handle_equal(composer.hovered, ui_widget_invalid_handle()) &&
        ui_widget_manager_hover(&composer, ui_widget_invalid_handle()) && !refresh_message_composer_ui())
        log_write(LogLevel::warning, "ui", "touch_composer_hover_failed");
}

// Back on Settings' section when its page opens from another one (Customize Theme from Appearance): that page shows
// again in place (application_settings_touch_back). The list's cross and back close Settings as before.
bool settings_back(bool go) noexcept {
    return g_touch_stack.top == UiTouchPage::section && application_settings_touch_back(go);
}

// A rightward swipe on such a section is that back, not the stack's pop to the list. Let go as the stack settles on the
// page below (flung rightward, or past half the width), it goes back in place; else nothing changes. The x where the
// swipe started is g_settings_swipe_x.
bool g_settings_swipe;
float g_settings_swipe_x;
bool settings_swipe(const UiGestureEvent& event) noexcept {
    switch (event.kind) {
    case UiGestureKind::pan_start:
        g_settings_swipe = event.axis == UiGestureAxis::horizontal && event.dx > 0 && !g_touch_stack.moving &&
                           settings_back(false);
        g_settings_swipe_x = event.x - event.dx;
        return g_settings_swipe;
    case UiGestureKind::pan: return g_settings_swipe;
    case UiGestureKind::pan_end:
        if (!g_settings_swipe) return false;
        g_settings_swipe = false;
        if (event.vx > kUiTouchStackFlingVelocity ||
            (event.vx >= -kUiTouchStackFlingVelocity && event.x - g_settings_swipe_x >= g_touch_stack.width * .5f))
            settings_back(true);
        return true;
    case UiGestureKind::cancel: {
        const bool held = g_settings_swipe;
        g_settings_swipe = false;
        return held;
    }
    default: return false;
    }
}

// A form over the pages (a colour picker, a name, a confirmation) or the profile editor's dialog (the image editor, a
// picker) takes every gesture, and none reaches the pages, the stack or the lists under it: a tap is its click, a pan
// from what it drags (a colour square or hue bar, the picture or its zoom slider) drags as the mouse does (pointer
// down, moves, up), and any other pan scrolls it. A form's sheet (the image description's) closes at a downward
// swipe from it, off its field, while it shows its top: let go kUiTouchFormSwipe lower or faster than the sheets'
// fling. False while neither shows.
constexpr float kUiTouchFormSwipe = 64;
bool g_form_drag, g_form_swipe;
float g_form_swipe_y;
bool form_gesture(const UiGestureEvent& event) noexcept {
    const bool form = g_app.text_form != nullptr;
    if (!form && !application_profile_editor_dialog()) return g_form_drag = g_form_swipe = false;
    switch (event.kind) {
    case UiGestureKind::tap: click(event.x, event.y); break;
    case UiGestureKind::pan_start: {
        const float x = event.x - event.dx, y = event.y - event.dy;
        g_form_drag = form ? application_text_form_touch_drag(x, y) : application_profile_editor_touch_drag(x, y);
        g_form_swipe = form && !g_form_drag && event.axis == UiGestureAxis::vertical && event.dy > 0 &&
                       application_text_form_touch_swipe(x, y);
        g_form_swipe_y = y;
        if (g_form_drag) application_android_pointer(EventType::pointer_down, x, y);
    }
        [[fallthrough]];
    case UiGestureKind::pan:
        if (g_form_drag) application_android_pointer(EventType::pointer_move, event.x, event.y);
        else if (g_form_swipe) break;
        else if (form) application_text_form_touch_scroll(-event.dy);
        else application_profile_editor_touch_scroll(-event.dy);
        break;
    case UiGestureKind::pan_end:
    case UiGestureKind::cancel:
        if (g_form_drag) application_android_pointer(EventType::pointer_up, event.x, event.y);
        if (g_form_swipe && event.kind == UiGestureKind::pan_end &&
            (event.y - g_form_swipe_y >= kUiTouchFormSwipe || event.vy >= kUiTouchSheetFling))
            application_text_form_touch_dismiss();
        g_form_drag = g_form_swipe = false;
        break;
    default: break;
    }
    application_request_frame();
    return true;
}

// A finger holds a settings slider: its horizontal drag is the mouse's (pointer down, moves, up).
bool g_slider_drag;
// A finger scrolls Home's Active Now strip sideways: the scroll when it began. Let go faster than
// kUiMinimumFlingVelocity, the strip flings on from where it was let go (Android's scroll fling, as the lists).
bool g_strip_drag, g_strip_flinging;
float g_strip_scroll, g_strip_fling_origin;
UiFling g_strip_fling;

// Moves the strip to `scroll` within its cards' extent; false at an end.
bool strip_scroll_to(const UiRect& strip, const NavigationActiveNow& now, float scroll) noexcept {
    const float limit = shell_touch_active_scroll_limit(strip, now);
    g_strip_scroll = clamp_value(scroll, 0.f, limit);
    application_friends_touch_active_scroll(g_strip_scroll);
    g_app.renderer.retained_presentation.valid = false;
    if (!refresh_account_text(true)) log_write(LogLevel::error, "ui", "touch_strip_refresh_failed");
    return g_strip_scroll == scroll;
}

// A horizontal drag that starts on Home's Active Now strip scrolls it (within its cards' extent) rather than bringing
// the chat back; a touch on a flinging strip stops it. True when the strip took the event.
bool strip_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    const UiLayoutNode* strip = ui_scene_node(g_app.shell_scene, UiSemantic::active_now);
    const NavigationActiveNow* now = g_app.account_ui ? g_app.account_ui->navigation_view.touch_active_now : nullptr;
    const bool inside = strip && ui_rect_contains(strip->rectangle, event.x - event.dx, event.y - event.dy);
    if (g_strip_flinging && inside &&
        (event.kind == UiGestureKind::press || event.kind == UiGestureKind::tap ||
         event.kind == UiGestureKind::pan_start)) {
        g_strip_flinging = false;
        if (event.kind != UiGestureKind::pan_start) return true;
    }
    if (event.kind == UiGestureKind::pan_start) {
        // Home shows the strip only in the shell's pages: under Settings and search it lies hidden.
        g_strip_drag = inside && now && !g_touch_stack.moving && g_touch_stack.top < UiTouchPage::settings &&
                       event.axis == UiGestureAxis::horizontal;
        if (!g_strip_drag) return false;
        g_strip_scroll = now->scroll;
    }
    if (!g_strip_drag || !strip || !now) return g_strip_drag = false;
    if (event.kind == UiGestureKind::pan_end) {
        g_strip_drag = false;
        if (event.vx >= kUiMinimumFlingVelocity || event.vx <= -kUiMinimumFlingVelocity) {
            ui_fling_start(&g_strip_fling, -event.vx, now_us);
            g_strip_fling_origin = g_strip_scroll;
            g_strip_flinging = true;
        }
        return true;
    }
    if (event.kind == UiGestureKind::cancel) {
        g_strip_drag = false;
        return true;
    }
    if (event.kind != UiGestureKind::pan && event.kind != UiGestureKind::pan_start) return true;
    strip_scroll_to(strip->rectangle, *now, g_strip_scroll - event.dx);
    return true;
}

// Advances a strip fling to now_us; true while it runs. It stops at either end of the cards (the strip does not
// stretch) and when the strip leaves the screen.
bool strip_fling_step(u64 now_us) noexcept {
    if (!g_strip_flinging) return false;
    const UiLayoutNode* strip = ui_scene_node(g_app.shell_scene, UiSemantic::active_now);
    const NavigationActiveNow* now = g_app.account_ui ? g_app.account_ui->navigation_view.touch_active_now : nullptr;
    float offset = 0, velocity = 0;
    const bool running = strip && now && ui_fling_sample(g_strip_fling, now_us, &offset, &velocity);
    g_strip_flinging = running && strip_scroll_to(strip->rectangle, *now, g_strip_fling_origin + offset);
    return g_strip_flinging;
}

// The composer's attachment strip opens with its first tile and closes after its last (g_ui_composer_touch_strip),
// the shell laid out at each step as the media sheet's slide lays it out; another conversation's strip (or reduced
// motion) shows at once. True while it moves.
u64 g_attachment_strip_channel;
bool attachment_strip_step(u64 now_us) noexcept {
    const u64 channel = g_app.account_ui ? g_app.account_ui->active_channel_id : 0;
    const bool tiles = message_composer_scene_attachment_tiles(g_app.message_composer_scene).count != 0;
    const bool jump = channel != g_attachment_strip_channel || application_reduced_motion();
    g_attachment_strip_channel = channel;
    UiComposerTouchStripMotion& motion = g_ui_composer_touch_strip;
    const float shown = motion.shown;
    const bool moving = ui_composer_touch_strip_step(&motion, tiles, jump, now_us);
    if (motion.shown != shown) application_touch_shell_relayout();
    return moving;
}

// A horizontal drag that starts on the composer's attachment strip scrolls it along its tiles where they overrun it.
// True when the strip took the event.
bool g_attachment_strip_drag;
bool attachment_strip_gesture(const UiGestureEvent& event) noexcept {
    MessageComposerScene& composer = g_app.message_composer_scene;
    if (event.kind == UiGestureKind::pan_start) {
        const auto view = message_composer_scene_attachment_view(composer, false);
        g_attachment_strip_drag = view.tiles.count && event.axis == UiGestureAxis::horizontal &&
                                  ui_rect_contains(view.strip, event.x - event.dx, event.y - event.dy);
    }
    if (!g_attachment_strip_drag) return false;
    if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel || !composer.active)
        g_attachment_strip_drag = false;
    else if ((event.kind == UiGestureKind::pan || event.kind == UiGestureKind::pan_start) &&
             message_composer_scene_attachment_scroll(&composer, -event.dx) && !refresh_account_frame())
        log_write(LogLevel::error, "ui", "touch_attachment_strip_refresh_failed");
    return true;
}

// A horizontal drag that starts on a settings slider's track moves the slider as a mouse drag does; every other drag
// stays the page's vertical scroll or the stack's swipe. True when the slider took the event.
bool slider_gesture(const UiGestureEvent& event) noexcept {
    if (event.kind == UiGestureKind::pan_start) {
        const UiSettingsScene* settings = surface();
        const float x = event.x - event.dx, y = event.y - event.dy;
        g_slider_drag = false;
        if (event.axis != UiGestureAxis::horizontal || g_touch_stack.moving ||
            !touch_stack_settings_front(g_touch_stack, settings != nullptr))
            return false;
        const UiSettingsTarget target = ui_settings_scene_hit_test(*settings, x, y);
        const UiSettingsControl* control = ui_settings_scene_control(*settings, target);
        if (!control || control->kind != UiSettingsControlKind::slider ||
            !ui_settings_scene_slider_hit(*settings, target, x, y))
            return false;
        g_slider_drag = true;
        application_android_pointer(EventType::pointer_down, x, y);
        application_android_pointer(EventType::pointer_move, event.x, event.y);
        return true;
    }
    if (!g_slider_drag) return false;
    if (event.kind == UiGestureKind::pan)
        application_android_pointer(EventType::pointer_move, event.x, event.y);
    else if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel) {
        application_android_pointer(EventType::pointer_up, event.x, event.y);
        g_slider_drag = false;
    }
    return true;
}

// A long press on the chat header's name of a thread opens the thread's sheet (Join, Leave, Unarchive with its other
// rows), as a long press on a thread does in Discord's app: the thread page has no bar of its own. False elsewhere.
bool thread_sheet(float x, float y) noexcept {
    const UiLayoutNode* title = ui_scene_node(g_app.shell_scene, UiSemantic::title_label);
    const u64 channel = selected_channel();
    const ChannelRecord* record =
        channel && g_app.account_ui ? chat_state_store_find_channel(g_app.account_ui->chat_state, channel) : nullptr;
    return title && record && (record->type == 10 || record->type == 11 || record->type == 12) &&
           ui_rect_contains(title->rectangle, x, y) && application_channel_menu_open(channel, title->rectangle);
}

// The touch search page for what was tapped: the chat header's search searches its channel, the server header's pill
// the server, the conversations' search field every DM.
void search(float x, float y, u64 now_us) noexcept {
    if (!g_app.account_ui) return;
    const ChatStateStore& state = g_app.account_ui->chat_state;
    const UiLayoutNode* chat = ui_scene_node(g_app.shell_scene, UiSemantic::chat_search);
    if (chat && ui_rect_contains(chat->rectangle, x, y))
        application_touch_search_open_channel(state.selected_channel_id, now_us);
    else if (g_app.shell_scene.view == UiShellView::guild_channel && state.selected_guild_id)
        application_touch_search_open(MessageSearchScope::guild, state.selected_guild_id, now_us);
    else application_touch_search_open(MessageSearchScope::private_channels, 0, now_us);
}

// A tap on a page: the pages' own routes move the stack, the rest is a click. On Home a click that opens a channel
// from the list, or taps the channel already selected, pushes the chat, and so does a content row (the Server Guide,
// Channels & Roles) whose page opens in the chat's place; on Notifications the inbox's close pops the
// page and a mention or an unread channel opens the chat over it; on the settings list a section (a link of the
// search results too) pushes it, and the list's and the section's back buttons pop them.
void tap(float x, float y, u64 now_us) noexcept {
    // Beside Home a tap on it is Home's, whatever shell page stands beside it.
    const UiTouchPage top = g_touch_stack.top < UiTouchPage::settings &&
                                    x < ui_touch_home(g_touch_stack.width) + g_insets.left
                                ? UiTouchPage::root
                                : g_touch_stack.top;
    // The voice panel (its preview over Home, the call page) takes its own taps.
    if (application_call_touch_contains(x, y)) {
        click(x, y);
        return;
    }
    // The search page is the message search's own surface: a tap is its click.
    if (top == UiTouchPage::search) {
        click(x, y);
        return;
    }
    // Beside Home a page in the chat's place leaves through its back.
    if (const UiLayoutNode* back = ui_scene_node(g_app.shell_scene, UiSemantic::back_button);
        back && chat_page() && ui_rect_contains(back->rectangle, x, y)) {
        close_content_page();
        return;
    }
    const bool compact = ui_touch_width_class(g_touch_stack.width) == UiTouchWidthClass::compact;
    if (touch_page_settings(top)) {
        const UiSettingsScene* before = surface();
        const UiSettingsTarget target = before ? ui_settings_scene_hit_test(*before, x, y) : UiSettingsTarget{};
        // A channel's permissions go back to its Channel Settings page, the invite page's Link Settings to the
        // invite page, and Customize Theme to Appearance; a dialog over another settings surface (Settings, a server's
        // or a channel's) closes alone through its cross; else the close (the section's back, or the list's cross,
        // beside the section too) pops the page, and its surface closes with it (follow_pages).
        if (target.kind == UiSettingsTargetKind::close &&
            (application_channel_overview_touch_back(true) || application_guild_lifecycle_touch_back(true) ||
             settings_back(true)))
            return;
        if (target.kind == UiSettingsTargetKind::close && !over_surface(before)) {
            touch_stack_go(&g_touch_stack, touch_stack_below(g_touch_stack, top), now_us);
            return;
        }
        const UiPageKey page = before ? before->selected_page : UiPageKey{};
        click(x, y);
        // A paged surface (Settings, or the profile editor that stands in for its Profiles section; not a dialog the
        // click opened, nor a page that changes in place) on another section. A row pushes only the page it selected:
        // a page that did not open must not show the section selected before.
        const UiSettingsScene* settings = surface();
        if (top == UiTouchPage::settings && compact && settings && ui_settings_scene_stack_paged(*settings) &&
            !settings->search.view.text.bytes &&
            (target.kind == UiSettingsTargetKind::page ? ui_page_key_equal(target.page, settings->selected_page)
                                                        : !ui_page_key_equal(page, settings->selected_page)))
            touch_stack_go(&g_touch_stack, UiTouchPage::section, now_us);
        return;
    }
    if (top == UiTouchPage::notifications && g_app.renderer.inbox_scene) {
        // Its header's Bookmarks and Reminders show their For Later lists in the page (Discord's ForLaterModal).
        static constexpr UiSemantic kForLater[]{UiSemantic::page_bookmarks, UiSemantic::page_reminders};
        for (const UiSemantic button : kForLater)
            if (const UiLayoutNode* node = ui_scene_node(g_app.shell_scene, button);
                node && ui_rect_contains(node->rectangle, x, y)) {
                application_inbox_for_later(button == UiSemantic::page_bookmarks);
                return;
            }
        const UiInboxAction action = ui_inbox_scene_hit_test(*g_app.renderer.inbox_scene, x, y).action;
        if (action == UiInboxAction::close) {
            touch_stack_go(&g_touch_stack, UiTouchPage::root, now_us);
            return;
        }
        const u64 channel = selected_channel();
        click(x, y);
        if ((action == UiInboxAction::jump || action == UiInboxAction::open_channel) && selected_channel() &&
            (selected_channel() != channel || action == UiInboxAction::jump))
            touch_stack_go(&g_touch_stack, UiTouchPage::chat, now_us);
        return;
    }
    // The details page's own controls (channel_details.hpp); Pins and Threads open their panels over the chat.
    if (top == UiTouchPage::details) {
        bool chat = false;
        if (application_channel_details_tap(x, y, &chat)) {
            if (chat) touch_stack_go(&g_touch_stack, UiTouchPage::chat, now_us);
            return;
        }
    }
    // On You the page's close, its dock's Settings and its Friends row move the stack; the rest is the page's.
    if (top == UiTouchPage::you) {
        if (const UiTouchPage to = application_you_page_route(x, y); to != UiTouchPage::you)
            touch_stack_go(&g_touch_stack, to, now_us);
        else click(x, y);
        return;
    }
    // A tap on an Active Now card opens that friend's profile sheet, as Discord's does.
    const UiLayoutNode* strip = ui_scene_node(g_app.shell_scene, UiSemantic::active_now);
    const NavigationActiveNow* now = g_app.account_ui ? g_app.account_ui->navigation_view.touch_active_now : nullptr;
    if (strip && now && ui_rect_contains(strip->rectangle, x, y)) {
        ShellTouchActiveGeometry card{};
        for (u32 i = 0; shell_touch_active_card(strip->rectangle, *now, i, &card); ++i)
            if (ui_rect_contains(card.card, x, y)) {
                application_profile_open(now->cards[i].user_id, card.card);
                break;
            }
        return;
    }
    // Home's Add Friends shows the friends page on its Add Friend tab (Discord's) in the chat's place: the stack pushes
    // it, and back pops it to Home.
    const UiLayoutNode* add_friends = ui_scene_node(g_app.shell_scene, UiSemantic::friends_button);
    if (add_friends && ui_rect_contains(add_friends->rectangle, x, y)) {
        if (application_friends_show_add()) touch_stack_go(&g_touch_stack, UiTouchPage::chat, now_us);
        return;
    }
    const UiLayoutNode* list = ui_scene_node(g_app.shell_scene, UiSemantic::channel_navigation);
    const bool in_list = list && ui_rect_contains(list->rectangle, x, y);
    const float scale = static_cast<float>(g_app.renderer.dpi) / 96.f;
    const RendererNavigationHit row =
        in_list ? renderer_navigation_hit_test(g_app.renderer, static_cast<i32>(x * scale), static_cast<i32>(y * scale))
                : RendererNavigationHit{};
    const u64 channel = selected_channel();
    click(x, y);
    if (in_list) {
        // A content row (the Server Guide, Channels & Roles) opens its page in the chat's place, and a forum or media
        // channel its post list (the thread browser): either pushes the chat as a channel does.
        const bool content = row.kind == RendererNavigationHitKind::channel && navigation_page_row(row.id);
        ApplicationThreadBrowserSearchScope browser{};
        const bool posts = row.kind == RendererNavigationHitKind::channel &&
                           application_thread_browser_search_scope(&browser) && browser.parent_id == row.id;
        if (!touch_stack_open_channel(&g_touch_stack, row.kind == RendererNavigationHitKind::channel ? row.id : 0,
                                      channel, selected_channel(), now_us))
            touch_stack_open_page(&g_touch_stack, (content && application_content_page_active()) || posts, now_us);
    }
}

// The You Bar (the account panel), as the account menu's source and anchor.
bool you_bar(UiWidgetHandle* source, UiRect* anchor) noexcept {
    const UiLayoutNode* bar = ui_scene_node(g_app.shell_scene, UiSemantic::channel_footer);
    *source = ui_scene_widget(g_app.shell_scene, UiSemantic::channel_footer);
    *anchor = bar ? bar->rectangle : UiRect{};
    return bar != nullptr;
}

} // namespace

void application_touch_shell_layout(float width, UiTouchShellLayout* layout) noexcept {
    touch_stack_resize(&g_touch_stack, width);
    UiInsets pages = g_insets;
    pages.bottom = g_pages_bottom;
    *layout = touch_stack_layout(g_touch_stack, pages);
    // Home beside the pages holds no field: the keyboard lifts only the pages (Discord's two panes).
    if (layout->home > 0) layout->lift = g_pages_bottom - g_system_insets.bottom;
}

UiRect application_touch_shell_settings(UiSettingsScene* scene, const UiRect& viewport) noexcept {
    const float width = g_touch_stack.width, page = width - g_insets.left - g_insets.right;
    scene->touch = true;
    if (ui_touch_width_class(width) != UiTouchWidthClass::compact || !settings_shown() || !(page > 0)) {
        // A tablet's width: the list and the section side by side, each half of the window clear of its insets.
        const float half = maximum(1.f, ui_rect_width(viewport) - g_insets.left - g_insets.right) * .5f;
        ui_settings_scene_set_stack(scene, half, g_insets.left, g_insets.left + half, g_insets.top, g_insets.bottom,
                                    true);
        return viewport;
    }
    ui_settings_scene_set_stack(scene, page,
                                touch_stack_pane_left(g_touch_stack, UiTouchPage::settings) + g_insets.left,
                                touch_stack_pane_left(g_touch_stack, UiTouchPage::section) + g_insets.left,
                                g_insets.top, g_insets.bottom, false);
    return {0, viewport.top, 3 * width, viewport.bottom};
}

UiRect application_touch_shell_settings_page(UiSettingsScene* scene, const UiRect& viewport, UiTouchPage pane) noexcept {
    const float width = g_touch_stack.width, page = width - g_insets.left - g_insets.right;
    scene->touch = true;
    if (ui_touch_width_class(width) != UiTouchWidthClass::compact || !settings_shown() || !(page > 0)) {
        // A tablet's width: the one page in the window's middle, as wide as a phone's at most; no list.
        const float window = ui_rect_width(viewport), one = minimum(kSettingsPageMaximum, maximum(1.f, window));
        ui_settings_scene_set_stack(scene, one, 3 * window, (window - one) * .5f, g_insets.top, g_insets.bottom,
                                    false);
        return viewport;
    }
    // One page, in the pane space of the settings page in front (a section's, over a section); no list (it lies past
    // the strip).
    const UiTouchPage front = pane != UiTouchPage::root                 ? pane
                              : g_touch_stack.top == UiTouchPage::section ? UiTouchPage::section
                                                                          : UiTouchPage::settings;
    ui_settings_scene_set_stack(scene, page, 3 * width, touch_stack_pane_left(g_touch_stack, front) + g_insets.left,
                                g_insets.top, g_insets.bottom, false);
    return {0, viewport.top, 3 * width, viewport.bottom};
}

UiTouchPage application_touch_shell_dialog_pane() noexcept {
    return touch_stack_dialog_pane(g_touch_stack, g_app.renderer.stack_ghost_drawn);
}

bool application_touch_shell_settings_opening() noexcept {
    if (!touch_stack_open_settings(&g_touch_stack, static_cast<u64>(clock_now()) / 1000)) return false;
    application_request_frame();
    return true;
}

bool application_touch_shell_section_opening() noexcept {
    if (!touch_stack_open_section(&g_touch_stack, static_cast<u64>(clock_now()) / 1000)) return false;
    application_request_frame();
    return true;
}

bool application_touch_shell_settings_hidden() noexcept { return !settings_shown(); }

void application_touch_shell_gesture(const UiGestureEvent& raw, u64 now_us) noexcept {
    // Under predictive back the back swipe's finger only lets go of what it held before the system took it: its lift
    // is a cancel, and nothing else of it reaches the shell.
    UiGestureEvent input = raw;
    if (g_back_held) {
        if (raw.kind != UiGestureKind::cancel && raw.kind != UiGestureKind::pan_end &&
            raw.kind != UiGestureKind::release)
            return;
        input.kind = UiGestureKind::cancel;
    }
    // A held element comes back once the finger lifts, moves off into a pan or the system takes the contacts; a held
    // row's fill ends with it.
    if (input.kind == UiGestureKind::tap || input.kind == UiGestureKind::release ||
        input.kind == UiGestureKind::pan_start || input.kind == UiGestureKind::pinch_start ||
        input.kind == UiGestureKind::cancel) {
        press_toward(1, now_us);
        press_row(nullptr, now_us);
    }
    // Scan QR Code's page and a shown media viewer take every gesture; then the sheets and the messages' own gestures
    // come first (a tap on a sheet held lower moves onto its place).
    if (application_touch_qr_scanner_gesture(input, now_us) ||
        (viewer_front() && application_touch_viewer_gesture(input, now_us)) || form_gesture(input))
        return;
    // The login page covers the shell, which stays laid out beneath it (Settings opened from the login page stand over
    // both): its gestures are the page's clicks and context menus alone, so a tap on its lower controls never reaches
    // the hidden You Bar above the keyboard. The voice panel (the channel's preview, the call page, the floating tile)
    // covers the pages the same way for a gesture that starts on it: the preview's Join Voice lies over the You Bar. A
    // sheet, a card or a menu over the panel is in front of it: a touch on it is theirs, not the floating tile's.
    static bool on_call;
    if (input.kind == UiGestureKind::press || input.kind == UiGestureKind::tap ||
        input.kind == UiGestureKind::long_press || input.kind == UiGestureKind::pan_start ||
        input.kind == UiGestureKind::pinch_start)
        on_call = !application_touch_messages_sheet() && !card_shown() &&
                  !d3d11_renderer_escape_open(g_app.renderer) &&
                  application_call_touch_contains(input.x - input.dx, input.y - input.dy);
    // Discord's New Message page covers the pages too: its taps are its clicks and a pan scrolls its friends.
    const bool new_message = application_quick_switcher_page_shown();
    g_touch_stack.covered = (g_app.login.visible && !settings_shown()) || on_call || new_message;
    if (g_touch_stack.covered) {
        // The sign-in form scrolls under a finger (its rows past the window, as the keyboard leaves it).
        const UiScrollBinding list = input.kind != UiGestureKind::pan_start ? UiScrollBinding{}
                                     : new_message ? application_quick_switcher_scroll_list()
                                                   : application_login_scroll_list();
        if (!on_call && touch_scroll_gesture(&g_scroll, list, input, now_us)) {
            follow_scroll(0, true);
            application_request_frame();
            return;
        }
        // The panel's own pans first: the preview's drag, the drawer, the tiles' scroll, the floating tile.
        if (on_call && application_call_touch_gesture(input, now_us)) {
            application_request_frame();
            return;
        }
        const UiTouchShellAction action = touch_stack_gesture(&g_touch_stack, g_app.shell_scene, input, now_us);
        if (action.kind == UiTouchShellActionKind::click) click(action.x, action.y);
        else if (action.kind == UiTouchShellActionKind::context_menu)
            application_android_pointer(EventType::context_menu, action.x, action.y);
        return;
    }
    // A pan a list holds is the list's until it ends, wherever the finger goes (a sheet takes every touch above it): the
    // end of a pan pulled up past the sheet's top must reach the list, or its stretch stays pulled.
    if (touch_scroll_holds(g_scroll, input)) {
        const u64 units = g_app.message_view.timeline.scroll_units;
        touch_scroll_gesture(&g_scroll, {}, input, now_us);
        follow_scroll(units, true);
        application_request_frame();
        return;
    }
    // The server rail's card takes every touch while it shows: a tap runs its row or, outside it, takes it out.
    if (card_shown()) {
        if (input.kind == UiGestureKind::tap && application_guild_menu_card_tap(input.x, input.y))
            touch_popout_close(&g_popout, now_us);
        application_request_frame();
        return;
    }
    // A pan that starts on a running fling stops it, whichever surface takes the pan (a row's swipe to reply, a page's
    // back swipe): the list must not scroll on under the finger.
    if (input.kind == UiGestureKind::pan_start) touch_scroll_gesture(&g_scroll, {}, input, now_us);
    UiGestureEvent event = input;
    if (application_touch_messages_gesture(&event, now_us) ||
        application_media_picker_keyboard_gesture(&event, now_us))
        return;
    // The voice channel's preview moves with a vertical pan; the call page raises its drawer or scrolls its tiles.
    if (application_call_touch_gesture(event, now_us)) {
        application_request_frame();
        return;
    }
    // The details page's tabs' row scrolls under a horizontal pan where its labels overrun it, before the back swipe.
    if (slider_gesture(event) || strip_gesture(event, now_us) || attachment_strip_gesture(event) ||
        (g_touch_stack.top == UiTouchPage::details && !g_touch_stack.moving &&
         application_channel_details_gesture(event, now_us))) {
        application_request_frame();
        return;
    }
    // A vertical pan scrolls the list under the finger, which flings and stretches as Android's lists do.
    const u64 units = g_app.message_view.timeline.scroll_units;
    const bool held = event.kind == UiGestureKind::pan_start && !g_touch_stack.moving;
    if (touch_scroll_gesture(&g_scroll, held ? scroll_list(event.x, event.y) : UiScrollBinding{}, event, now_us)) {
        follow_scroll(units, true);
        application_request_frame();
        return;
    }
    // A tap on the page a transition settles on, once it is visibly in place, ends the transition there: the page is
    // laid out and drawn at rest before the tap reaches it.
    if (event.kind == UiGestureKind::tap && touch_stack_tap_settle(&g_touch_stack, event.x)) {
        renderer_set_stack_pose(&g_app.renderer, 0, 0, 0, 0, false);
        renderer_set_stack_layers(&g_app.renderer, false, 0, 1, 1, 0, 0);
        follow_pages(now_us);
    }
    // On Notifications a For Later list's back returns to Recent Activity, not Home.
    if (event.kind == UiGestureKind::tap && g_touch_stack.top == UiTouchPage::notifications &&
        !g_touch_stack.moving && application_inbox_for_later_shown())
        if (const UiLayoutNode* back = ui_scene_node(g_app.shell_scene, UiSemantic::page_back);
            back && ui_rect_contains(back->rectangle, event.x, event.y)) {
            application_inbox_recent_activity();
            return;
        }
    // A held row takes its fill (press_row); the You Bar held on Home and a server sheet's tile shrink (press_hold). The
    // sheet gave the event its card's place (application_touch_messages_gesture).
    if (event.kind == UiGestureKind::press) press_row(&event, now_us);
    if (event.kind == UiGestureKind::press && !application_reduced_motion() && g_touch_stack.top == UiTouchPage::root &&
        !g_touch_stack.moving) {
        const UiLayoutNode* bar = ui_scene_node(g_app.shell_scene, UiSemantic::channel_footer);
        if (const UiRect tile = application_guild_card_sheet_tile(event.x, event.y); ui_rect_has_area(tile))
            press_hold(tile, kSheetTilePressed, now_us);
        else if (bar && !application_touch_messages_sheet() && ui_rect_contains(bar->rectangle, event.x, event.y))
            press_hold(bar->rectangle, kYouBarPressed, now_us);
    }
    if (settings_swipe(event)) {
        application_request_frame();
        return;
    }
    const UiTouchShellAction action = touch_stack_gesture(&g_touch_stack, g_app.shell_scene, event, now_us);
    const ChatStateStore* state = g_app.account_ui ? &g_app.account_ui->chat_state : nullptr;
    const UiLayoutNode* home = ui_scene_node(g_app.shell_scene, UiSemantic::home_button);
    UiWidgetHandle source{};
    UiRect anchor{};
    switch (action.kind) {
    case UiTouchShellActionKind::click:
        tap(action.x, action.y, now_us);
        break;
    case UiTouchShellActionKind::context_menu:
        if (!thread_sheet(action.x, action.y))
            application_android_pointer(EventType::context_menu, action.x, action.y);
        break;
    // The chat's search, the server header's pill or the conversations' search field: the search page.
    case UiTouchShellActionKind::search:
        search(action.x, action.y, now_us);
        break;
    // A long press on the You Bar: the account sheet (the status, Switch Accounts).
    case UiTouchShellActionKind::accounts:
        if (you_bar(&source, &anchor)) application_account_menu_open(source, anchor);
        break;
    // A long press on the avatar: Settings over Home.
    case UiTouchShellActionKind::settings:
        touch_stack_go(&g_touch_stack, UiTouchPage::settings, now_us);
        break;
    // The conversations (the rail's Home tile), or back to the server Home left.
    case UiTouchShellActionKind::home_switch:
        if (state && state->home_selected && state->selected_guild_id)
            select_content_guild(state->selected_guild_id);
        else if (home)
            click((home->rectangle.left + home->rectangle.right) * .5f,
                  (home->rectangle.top + home->rectangle.bottom) * .5f);
        break;
    default: break;
    }
    follow_pages(now_us);
}

namespace {
// Whether the channel list shows a server with a voice session, whose row ticks its timer (Discord's
// useTimestampTickedNow).
bool voice_timers_shown() noexcept {
    const auto* ui = g_app.account_ui;
    const auto* info = application_voice_channels_extras().info;
    const u64 guild = ui ? ui->navigation_view.selected_guild_id : 0;
    if (!guild || !info || g_app.shell_scene.view != UiShellView::guild_channel) return false;
    for (u32 i = 0; i < info->count; ++i)
        if (info->records[i].start_s && info->records[i].guild_id == guild) return true;
    return false;
}
} // namespace

u64 application_touch_shell_voice_timer_wake() noexcept {
    if (!voice_timers_shown()) return 0;
    const u64 now = clock_monotonic_milliseconds(), unix_ms = clock_unix_milliseconds();
    // Due now once the second differs from the one shown, else at the next whole second.
    return unix_ms / 1'000 != g_app.account_ui->navigation_view.touch_now_s ? now : now + 1'000 - unix_ms % 1'000;
}

bool application_touch_shell_frame(u64 present_us) noexcept {
    // The display's frame period from back-to-back frames: a transition's first frame is back-dated by it.
    if (present_us > g_last_present_us && present_us - g_last_present_us < 50'000)
        g_touch_stack.frame_us = static_cast<u32>(present_us - g_last_present_us);
    g_last_present_us = present_us;
    const u64 units = g_app.message_view.timeline.scroll_units;
    const bool flinging = g_scroll.flinging;
    SystemTraceSection scroll("mc:scroll");
    const bool scrolling = touch_scroll_step(&g_scroll, present_us);
    follow_scroll(units, flinging || g_text_shifted);
    scroll.end();
    // One more frame at rest: it lays the settings pages out in their rest pane spaces (touch_stack_frame).
    const bool moving = touch_stack_frame(&g_touch_stack, present_us);
    const UiTouchStackPose pose = touch_stack_pose(g_touch_stack);
    renderer_set_stack_pose(&g_app.renderer, pose.under_shift, pose.over_shift, pose.split, pose.scrim, pose.backdrop,
                            pose.fixed);
    renderer_set_stack_layers(&g_app.renderer, pose.overlap, pose.rise, pose.under_alpha, pose.over_alpha, pose.ghost,
                              pose.serial);
    follow_pages(present_us);
    // The headers' counts: the selected server channel's member list (once the Gateway counted it) for the chat's
    // online line and the server's members line (else its count when joined), the lock on a restricted channel's
    // glyph, and the server's badge.
    if (auto* ui = g_app.account_ui) {
        NavigationView& view = ui->navigation_view;
        const ChannelRecord* channel = chat_state_store_find_channel(ui->chat_state, ui->chat_state.selected_channel_id);
        const ChatHeaderList header = chat_header_list(ui->chat_state, ui->guild_member_store,
                                                       &g_app.member_list_identity, channel);
        const MemberListScope* list = header.scope;
        const GuildDetailRecord* details = guild_detail_store_find(ui->guild_details, view.selected_guild_id);
        const u32 online = chat_header_online(header);
        const u32 members = list && list->member_count_known ? list->member_count : details ? details->member_count : 0;
        const u64 features = details ? details->features : 0;
        const u8 traits = (features & guild_feature_discoverable ? navigation_touch_discoverable : 0) |
                          (header.restricted ? navigation_touch_locked : 0);
        if (view.touch_online != online || view.touch_members != members || view.touch_traits != traits) {
            view.touch_online = online, view.touch_members = members, view.touch_traits = traits;
            g_app.renderer.retained_presentation.valid = false;
            if (!refresh_account_text(true))
                log_write(LogLevel::error, "ui", "touch_header_refresh_failed");
        }
        // The You Bar's name, which the chevron to the account sheet follows.
        const UserRecord* self = user_store_find(ui->user_store, ui->chat_state.self_user_id);
        const Utf8View name = self ? user_store_name(ui->user_store, *self) : Utf8View{};
        if (name.data != view.touch_you_name.data || name.bytes != view.touch_you_name.bytes) {
            view.touch_you_name = name;
            g_app.renderer.retained_presentation.valid = false;
        }
        // The voice rows' session timers: the second they show, each whole second while one shows.
        const u32 now_s = voice_timers_shown() ? static_cast<u32>(clock_unix_milliseconds() / 1'000) : 0;
        if (view.touch_now_s != now_s) {
            view.touch_now_s = now_s;
            g_app.renderer.retained_presentation.valid = false;
            if (!refresh_account_text(true))
                log_write(LogLevel::error, "ui", "touch_voice_timer_refresh_failed");
        }
        // The conversation the chat page shows: Home's list highlights it from now on, as Discord's does. A
        // conversation restored at start stays plain until the chat page shows it.
        if (channel && channel_is_private(channel->type) && channel->id != view.touch_opened_private &&
            touch_stack_shows(g_touch_stack, UiTouchPage::chat)) {
            view.touch_opened_private = channel->id;
            ++view.requests_revision;
            g_app.renderer.retained_presentation.valid = false;
            if (!synchronize_navigation_view() || !refresh_account_text(true))
                log_write(LogLevel::error, "ui", "touch_opened_refresh_failed");
        }
    }
    // The server rail's card on its spring: its scrim, its fade and its growth from its top-left corner; out, it goes.
    // It came at a long press.
    const PopupScene& popup = g_app.popup_scene;
    const bool card = card_shown();
    if (card && popup.opens != g_popout.opens) application_touch_messages_long_press_haptic();
    const bool popout = touch_popout_step(&g_popout, card ? popup.opens : 0, present_us, g_touch_stack.frame_us);
    if (card && touch_popout_out(g_popout)) dismiss_popup();
    if (card || g_popout_posed) {
        const float p = card ? g_popout.progress.value : 1;
        renderer_set_layer_opacity(&g_app.renderer, RendererLayerSurface::popup, p);
        renderer_set_layer_transform(&g_app.renderer, RendererLayerSurface::popup,
                                     kUiTouchPopoutScaleFrom + (1 - kUiTouchPopoutScaleFrom) * p, popup.rectangle.left,
                                     popup.rectangle.top, 0, 0);
        renderer_set_sheet_pose(&g_app.renderer, RendererLayerSurface::popup, 0, card ? p : 0);
    }
    g_popout_posed = card;
    const bool sheet = application_touch_messages_frame(present_us);
    const bool keyboard = application_media_picker_keyboard_frame(present_us);
    const bool viewer = application_touch_viewer_frame(present_us);
    const bool strip = strip_fling_step(present_us) | attachment_strip_step(present_us);
    const bool tabs = application_channel_details_frame(present_us);
    const bool call = application_call_touch_frame(present_us);
    const bool scanner = application_touch_qr_scanner_frame(present_us);
    // A sheet row's switch moves to its new side (touch_switch.hpp).
    const bool flip = popup_scene_tick_switch(&g_app.popup_scene, present_us / 1000, application_reduced_motion());
    // The pressed element's pose, clamped as Discord's spring is: no overshoot past either end.
    const bool press = g_press.active && ui_spring_step(&g_press, present_us);
    g_press.value = clamp_value(g_press.value, g_press_floor, 1.f);
    renderer_set_press_scale(&g_app.renderer, g_pressed, g_press.value);
    return moving || scrolling || popout || sheet || keyboard || viewer || strip || tabs || call || scanner || flip ||
           press;
}

namespace {
// What back closes before any page: Scan QR Code's page, a sheet, or what Escape closes on the desktop (the media
// viewer among them).
bool overlay() noexcept {
    return application_touch_qr_scanner_active() || application_touch_messages_sheet() ||
           application_media_picker_keyboard_shown() || application_call_touch_overlay() ||
           d3d11_renderer_escape_open(g_app.renderer) || application_profile_editor_dialog();
}
} // namespace

bool application_touch_shell_can_go_back() noexcept {
    // The login screen's own pages (browser sign-in, captcha, recovery, Add an account) leave with back as with
    // Escape; only its first page lets back leave the app.
    if (g_app.login.visible &&
        (application_login_back_available() || application_account_switch_login_escape_available()))
        return true;
    return touch_stack_can_go_back(g_touch_stack, overlay() || chat_page());
}

UiTouchTapView application_touch_shell_tap_view() noexcept {
    return touch_stack_tap_view(g_touch_stack, overlay());
}

void application_touch_shell_back(u64 now_us) noexcept {
    g_back_held = false;
    if (card_shown()) {
        touch_popout_close(&g_popout, now_us);
        application_request_frame();
        return;
    }
    if (application_touch_qr_scanner_back() || (viewer_front() && application_touch_viewer_back(now_us)) ||
        application_touch_messages_back(now_us) || application_media_picker_keyboard_back(now_us) ||
        application_call_touch_back(now_us))
        return;
    // The thread list that Browse threads brought up from Home goes back to Home with the chat page, as Discord's
    // pushed list does (application_touch_shell_open_threads); follow_pages closes it once the stack rests there.
    if (g_threads_from_home && application_thread_browser_active() && g_touch_stack.top == UiTouchPage::chat &&
        !g_touch_stack.moving && touch_stack_back(&g_touch_stack, false, now_us) != UiTouchBack::system) {
        follow_pages(now_us);
        return;
    }
    if (g_app.login.visible || d3d11_renderer_escape_open(g_app.renderer) || application_profile_editor_dialog()) {
        // Back is the desktop's Escape: it closes the front-most overlay.
        application_android_press(key::escape);
    } else if (settings_shown() &&
               (application_channel_overview_touch_back(true) || application_guild_lifecycle_touch_back(true) ||
                settings_back(true))) {
        // A channel's permissions go back to its Channel Settings page, Link Settings to the invite page, Customize
        // Theme to Appearance, in place.
    } else if (chat_page()) {
        close_content_page();
    } else if (g_touch_stack.top == UiTouchPage::notifications && !g_touch_stack.moving &&
               application_inbox_for_later_shown()) {
        application_inbox_recent_activity();
    } else if (touch_stack_back(&g_touch_stack, false, now_us) != UiTouchBack::system) {
        follow_pages(now_us);
    }
}

void application_touch_shell_back_progress(float progress, u64 now_us) noexcept {
    g_back_held = true;
    // The media viewer follows the progress as a drag to close it, a sheet scales and slides as Material's bottom
    // sheet does. Under another overlay back closes that overlay: the page stays where it is, as it does over a
    // channel's permissions (back returns to its settings in place).
    if (viewer_front()) application_touch_viewer_back_progress(progress, now_us);
    else if (application_touch_messages_back_progress(progress, now_us) || application_call_touch_overlay()) {
    } else if (!overlay() && !application_channel_overview_touch_back(false) &&
               !application_guild_lifecycle_touch_back(false) && !settings_back(false) &&
               !application_inbox_for_later_shown() &&
             (g_touch_stack.dragging ||
              (g_touch_stack.top != UiTouchPage::root &&
               touch_stack_drag(&g_touch_stack, touch_stack_below(g_touch_stack, g_touch_stack.top), now_us)))) {
        // Predictive back takes the pop from a finger that held it.
        g_touch_stack.finger = false;
        touch_stack_hold(&g_touch_stack, 1 - progress, now_us);
        follow_pages(now_us);
    }
    application_request_frame();
}

void application_touch_shell_back_cancel(u64 now_us) noexcept {
    g_back_held = false;
    if (viewer_front()) application_touch_viewer_back_cancel(now_us);
    else if (!application_touch_messages_back_cancel(now_us) && !overlay())
        touch_stack_settle(&g_touch_stack, true, 0, now_us);
    application_request_frame();
}

void application_touch_shell_click(float x, float y) noexcept { click(x, y); }

void application_touch_shell_insets(float left, float top, float right, float bottom, float keyboard) noexcept {
    g_system_insets = {left, top, right, bottom};
    g_keyboard = keyboard;
    // The soft keyboard lifts the pages only for a field on them (a dialog's field leaves them on the bars), and the
    // expression keyboard lifts the composer as the soft keyboard does. The safe area keeps clear of either.
    const float raised = maximum(bottom, keyboard);
    g_pages_bottom = application_media_picker_keyboard_inset(application_android_page_field() ? raised : bottom);
    g_insets = {left, top, right, maximum(raised, g_pages_bottom)};
    g_app.login_scene.insets = g_insets;
    // Sheets expand to the window less the status bar and a header (ui_touch_sheet_cap).
    g_ui_touch_sheet_top_inset = top;
    // The pages' panes move (the keyboard lifts the composer): their text is laid out with them. The login page keeps
    // its fields clear of the keyboard as it rises, not at the first key.
    if (synchronize_shell_layout()) refresh_account_text(true);
    if (g_app.login.visible && !application_refresh_login_view())
        log_write(LogLevel::error, "ui", "login_insets_refresh_failed");
    // The New Message page keeps its field and list clear of the bars and the keyboard.
    application_quick_switcher_relayout();
}

void application_touch_shell_relayout() noexcept {
    const UiInsets& system = g_system_insets;
    application_touch_shell_insets(system.left, system.top, system.right, system.bottom, g_keyboard);
}

UiInsets application_touch_shell_safe_area() noexcept { return g_insets; }

bool application_touch_shell_chat_shown() noexcept {
    return touch_stack_shows(g_touch_stack, UiTouchPage::chat);
}

bool application_touch_shell_details_shown() noexcept {
    return touch_stack_shows(g_touch_stack, UiTouchPage::details);
}

UiTouchPage application_touch_shell_page() noexcept { return g_touch_stack.top; }

UiTouchPage application_touch_shell_focus_page() noexcept { return touch_stack_focus_page(g_touch_stack); }

bool application_touch_shell_covered() noexcept {
    const UiTouchPage top = g_touch_stack.top;
    return !g_touch_stack.moving && (top == UiTouchPage::you || touch_page_settings(top));
}

void application_touch_shell_open(UiTouchPage page) noexcept {
    touch_stack_open(&g_touch_stack, page);
    follow_stack();
}

void application_touch_shell_leave_chat() noexcept {
    application_touch_shell_open(touch_stack_below(g_touch_stack, UiTouchPage::chat));
}

void application_touch_shell_open_chat(u64 now_us) noexcept {
    if (touch_stack_go(&g_touch_stack, UiTouchPage::chat, now_us)) application_request_frame();
}

void application_touch_shell_open_threads(u64 now_us) noexcept {
    g_threads_from_home = g_touch_stack.top == UiTouchPage::root && !g_touch_stack.moving;
    application_touch_shell_open_chat(now_us);
}

bool application_touch_shell_open_search(u64 now_us) noexcept {
    if (!touch_stack_open_search(&g_touch_stack, now_us)) return false;
    // What the page under held lets go first (its popup, such as the composer's autocomplete or a sheet, the expression
    // keyboard and the composer's focus), so the search field that focuses next takes the text input; the field's
    // page is the search page from now on, so the keyboard stays up over it rather than leaving with the chat. The
    // expression keyboard held the soft keyboard down: that hold ends with it, so the soft keyboard shows over the
    // search field at once rather than at the first key.
    dismiss_popup();
    application_media_picker_close();
    application_android_soft_input_release();
    if (g_app.message_composer.focused) release_message_composer_focus();
    g_text_focus.page = UiTouchPage::search;
    follow_pages(now_us);
    application_request_frame();
    return true;
}

void application_touch_shell_close_search(u64 now_us) noexcept {
    // The page's own back pops it at once, whatever it holds open (its suggestions, the keyboard): system back
    // closes those first, as Escape does.
    const bool shown = g_touch_stack.top == UiTouchPage::search ||
                       (g_touch_stack.moving && g_touch_stack.upper == UiTouchPage::search);
    if (shown && touch_stack_back(&g_touch_stack, false, now_us) != UiTouchBack::system)
        follow_pages(now_us);
    application_request_frame();
}

void application_touch_shell_search_open_chat(u64 now_us) noexcept {
    // The page leaves at once (its search ends with it) and the chat comes up over the page it was opened from.
    if (g_touch_stack.top == UiTouchPage::search ||
        (g_touch_stack.moving && g_touch_stack.upper == UiTouchPage::search)) {
        touch_stack_open(&g_touch_stack, touch_stack_below(g_touch_stack, UiTouchPage::search));
        follow_pages(now_us);
    }
    application_touch_shell_open_chat(now_us);
}

bool application_touch_shell_text_leaves(bool held) noexcept {
    return touch_text_focus_leaves(&g_text_focus, g_touch_stack, held);
}

} // namespace maicord
