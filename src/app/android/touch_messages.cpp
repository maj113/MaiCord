#include "../shell/touch_messages.hpp"
#include "../chat/messages/interaction_internal.hpp"
#include "../chat/messages/reaction.hpp"
#include "../guild/card.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "../shell/window_runtime.hpp"
#include "android.hpp"
#include "maicord/core/android/jni.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/ui/chat/messages/context_menu.hpp"
#include "maicord/ui/chat/messages/touch.hpp"
#include "../settings/user_settings.hpp"
#include "../media/picker.hpp"
#include "../chat/for_later.hpp"
#include "../chat/composer/reply_draft.hpp"

namespace maicord {
using namespace app_detail;
namespace {

// android.view.HapticFeedbackConstants: LONG_PRESS, CONTEXT_CLICK (API 23), CONFIRM (API 30) and
// GESTURE_THRESHOLD_ACTIVATE / _DEACTIVATE (API 34; Android 13 plays a context click instead).
enum : jint { kLongPress = 0, kContextClick = 6, kConfirm = 16, kThresholdOn = 23, kThresholdOff = 24 };

// The Copy row of the Select text sheet.
constexpr u32 kCopySelection = static_cast<u32>(MessageContextAction::create_reminder) + 1;

struct State {
    UiTouchSheet sheet;
    UiSwipeReply swipe;
    u32 key; // the sheet shown: the popup's open count * 2 + 1, 2 for a popout, 4 for the reactions, 0 for none
    bool posed; // the last frame posed a sheet on the renderer (the expression picker poses its own: picker_keyboard)
    UiTouchPopoutSheet popout;           // a popout's sheet: its container and the card's offset into it
    RendererLayerSurface popout_surface;
    float press_x, press_y; // the last long press (Select text starts at its word)
    u64 selecting;          // the message of the Select text mode
    bool long_pressed;      // a long press since the last frame: the sheet it opens plays its haptic
    UiTouchPanelGuard panel; // the media sheet's or the expression keyboard's taps never reach the messages
    bool dragging;          // a long press in the Select text mode holds the selection's focus
    UiTouchSheet ghost;     // a tapped sheet's picture sliding out (renderer_capture_sheet_ghost) from ghost_from
    float ghost_from;
    bool ghosting;
    bool tapping;           // a tapped row waits for the frame that takes its sheet's picture, then acts
    float tap_x, tap_y;
    bool tabs;              // a sideways pan scrolls the reactions sheet's tabs from tabs_scroll
    float tabs_scroll;
} g;

void haptic(jint feedback) noexcept {
    JniScope jni;
    const jobject window = jni.call<jobject>(jni_activity(), "android/app/Activity", "getWindow",
                                             "()Landroid/view/Window;");
    const jobject view = jni.call<jobject>(window, "android/view/Window", "getDecorView", "()Landroid/view/View;");
    if (!jni.call<jboolean>(view, "android/view/View", "performHapticFeedback", "(I)Z", feedback) &&
        feedback >= kThresholdOn)
        jni.call<jboolean>(view, "android/view/View", "performHapticFeedback", "(I)Z", jint{kContextClick});
}

UiRect sheet_rectangle() noexcept {
    return g.key == 2 ? g.popout.container : g.key == 4 ? g_app.reaction_viewer.panel : g_app.popup_scene.rectangle;
}

void close_sheet() noexcept {
    if (g.key == 2)
        application_android_press(key::escape); // the front-most popout, as Escape on the desktop
    else if (g.key == 4) handle_reaction_viewer_key(key::escape);
    else dismiss_popup();
}

// A pointer event at a DIP point, in the window's pixels.
WindowEvent pointer(EventType type, float x, float y, bool held) noexcept {
    const float scale = static_cast<float>(g_app.renderer.dpi) / 96.f;
    WindowEvent event{};
    event.type = type;
    event.button = static_cast<u8>(PointerButton::left);
    event.pointer = {x * scale, y * scale, held ? pointer_button_bit(PointerButton::left) : u8{0}};
    return event;
}

// Selects the word of the text at a DIP point and offers the Copy sheet; false off the text.
bool select_word(float x, float y) noexcept {
    if (!begin_message_text_selection(pointer(EventType::pointer_down, x, y, true), true)) return false;
    g.dragging = true;
    haptic(kLongPress);
    return true;
}

void offer_copy(u64 message_id) noexcept {
    g.dragging = false;
    handle_message_text_selection_drag(pointer(EventType::pointer_up, 0, 0, false));
    PopupItem copy{};
    popup_item_set(&copy, utf8_literal("Copy"), kCopySelection, popup_item_enabled);
    copy.presentation = ui_menu_row_presentation(UiIcon::copy);
    const UiRect anchor{g.press_x, g.press_y, g.press_x + 1, g.press_y + 1};
    if (popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, message_id, {&copy, 1}, anchor,
                         application_viewport_dips(), 220)
            .ok())
        set_popup_owner(PopupOwnerKind::none);
    refresh_popup_text();
}

bool selection_gesture(const UiGestureEvent& event) noexcept {
    switch (event.kind) {
    case UiGestureKind::long_press:
        g.press_x = event.x, g.press_y = event.y;
        return select_word(event.x, event.y);
    case UiGestureKind::pan_start:
    case UiGestureKind::pan:
        if (g.dragging)
            handle_message_text_selection_drag(pointer(EventType::pointer_move, event.x, event.y, true));
        return g.dragging;
    case UiGestureKind::pan_end:
    case UiGestureKind::release:
    case UiGestureKind::cancel:
        if (!g.dragging) return false;
        offer_copy(g.selecting);
        return true;
    case UiGestureKind::tap:
        // A tap off the Copy sheet ends the mode; the tap goes on.
        clear_message_text_selection(true);
        g.selecting = 0;
        return false;
    default: return false;
    }
}

// A tap on the open popup sheet's own rows: Select text starts the mode, Copy copies the selection, the nudge's Edit
// opens the emoji picker that chooses the double tap's reaction (Discord's "Choose double tap emoji"), and For Later's
// rows bookmark the message or open Remind Me.
bool sheet_row(float x, float y) noexcept {
    const PopupHit hit = popup_scene_hit_test(g_app.popup_scene, x, y);
    const u64 message = g_app.popup_scene.owner_id;
    if (hit.action == static_cast<u32>(MessageContextAction::select_text) &&
        g_app.popup_owner_kind == PopupOwnerKind::message) {
        dismiss_popup();
        g.selecting = message;
        if (!select_word(g.press_x, g.press_y)) g.selecting = 0;
        else offer_copy(message);
        return true;
    }
    if (hit.action == static_cast<u32>(MessageContextAction::double_tap_reaction) &&
        g_app.popup_owner_kind == PopupOwnerKind::message) {
        dismiss_popup();
        application_media_picker_open_double_tap({x, y, x + 1, y + 1});
        return true;
    }
    if ((hit.action == static_cast<u32>(MessageContextAction::bookmark_message) ||
         hit.action == static_cast<u32>(MessageContextAction::create_reminder)) &&
        g_app.popup_owner_kind == PopupOwnerKind::message && g_app.account_ui) {
        const u64 channel = g_app.account_ui->active_channel_id;
        dismiss_popup();
        if (hit.action == static_cast<u32>(MessageContextAction::bookmark_message))
            application_for_later_bookmark(channel, message);
        else application_for_later_remind(channel, message, {x, y, x + 1, y + 1});
        return true;
    }
    if (hit.action != kCopySelection || !g.selecting) return false;
    copy_message_text_selection();
    dismiss_popup();
    clear_message_text_selection(true);
    g.selecting = 0;
    return true;
}

// A vertical pan the sheet takes: from its handle band (the reactions sheet's: down to its users), or downward while
// its list is at its top (a card has none; the profile sheet's body and the server sheet's content are lists), or
// upward while it is below its open detent.
bool sheet_pans(float y, float dy) noexcept {
    const UiRect r = sheet_rectangle();
    const ReactionViewer& reactions = g_app.reaction_viewer;
    const float band = g.key == 4 ? reactions.body.top : r.top + kUiTouchSheetContentTop;
    const ProfileScene* profile = g_app.renderer.profile_scene;
    const bool top = g.key == 4 ? reactions.user_scroll <= 0
                     : g.key != 2 ? g_app.popup_scene.scroll_offset <= 0
                     : g.popout_surface == RendererLayerSurface::profile
                         ? profile && profile->scroll <= 0 && profile->secondary_scroll <= 0
                         : !application_guild_card_sheet_scrolled();
    return y < band || (dy > 0 && top) || (dy < 0 && g.sheet.offset.value > .5f);
}

// A sideways pan that began on the reactions sheet's tabs scrolls them along their strip, from where they stood when it
// began, until it ends.
bool tabs_gesture(const UiGestureEvent& event) noexcept {
    ReactionViewer& viewer = g_app.reaction_viewer;
    if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel || !viewer.active) g.tabs = false;
    else if (event.kind == UiGestureKind::pan || event.kind == UiGestureKind::pan_start) {
        bool changed = false;
        if (reaction_viewer_set_scroll(&viewer, false, g.tabs_scroll - event.dx, &changed) && changed &&
            !refresh_account_frame())
            log_write(LogLevel::error, "ui", "touch_reaction_tabs_refresh_failed");
    }
    application_request_frame();
    return true;
}

// The reactions sheet takes every touch on it: a tap on a tab shows who reacted with that emoji, a sideways pan on the
// strip scrolls the tabs where they overrun it (as Discord's horizontal tab list), and a vertical pan on the users
// scrolls them (the shell's list scroll: scroll_host's reaction_users).
bool reactions_gesture(const UiGestureEvent& event) noexcept {
    const ReactionViewer& viewer = g_app.reaction_viewer;
    if (event.kind == UiGestureKind::tap) handle_reaction_viewer_click(event.x, event.y);
    if (event.kind != UiGestureKind::pan_start) return event.kind != UiGestureKind::none;
    const float x = event.x - event.dx, y = event.y - event.dy;
    if (event.axis == UiGestureAxis::vertical) return !ui_rect_contains(viewer.body, x, y);
    g.tabs = ui_rect_contains(viewer.header, x, y) && reaction_viewer_scroll_maximum(viewer, false) > 0;
    g.tabs_scroll = viewer.aggregate_scroll;
    return !g.tabs || tabs_gesture(event);
}

bool sheet_gesture(UiGestureEvent* event, u64 now_us) noexcept {
    if (g.tapping) return event->kind != UiGestureKind::none;
    if (g.tabs) return tabs_gesture(*event);
    if (g.sheet.held) {
        if (event->kind == UiGestureKind::pan) touch_sheet_drag(&g.sheet, event->dy, now_us);
        else if (event->kind == UiGestureKind::pan_end || event->kind == UiGestureKind::cancel)
            touch_sheet_release(&g.sheet, event->kind == UiGestureKind::pan_end ? event->vy : 0, now_us);
        application_request_frame();
        return true;
    }
    const UiRect r = sheet_rectangle();
    const float shift = g.sheet.offset.value;
    if (event->y < r.top + shift || (g.key == 4 && (event->x < r.left || event->x >= r.right))) {
        // A tap above the sheet (or beside the reactions sheet on a tablet) slides it out; anything else there is the
        // sheet's too.
        if (event->kind == UiGestureKind::tap)
            touch_sheet_close(&g.sheet, now_us), application_request_frame();
        return event->kind != UiGestureKind::none;
    }
    event->y -= shift;
    if (event->kind == UiGestureKind::pan_start && event->axis == UiGestureAxis::vertical &&
        sheet_pans(event->y, event->dy)) {
        touch_sheet_drag(&g.sheet, event->dy, now_us);
        application_request_frame();
        return true;
    }
    if (g.key == 4) return reactions_gesture(*event);
    if (g.key == 2) {
        // The card's own place, where its widgets lie.
        event->x -= g.popout.dx;
        event->y -= g.popout.dy;
    }
    // A sideways pan must not move the page under the sheet, nor a long press on a menu sheet open another menu, nor one
    // on the server sheet (or its tag sheet) open the menu of the row under that place on the page.
    if ((event->kind == UiGestureKind::pan_start && event->axis != UiGestureAxis::vertical) ||
        (event->kind == UiGestureKind::long_press &&
         ((g.key & 1) || application_guild_card_scroll_list(event->x, event->y).context)))
        return true;
    if (event->kind != UiGestureKind::tap || !(g.key & 1)) return false;
    // A tap on a row or a reaction tile acts at once, as Discord's: the frame being drawn takes the sheet's picture,
    // the row acts at the next one, and the picture slides out under what the row opened (application_touch_messages_
    // frame). Nothing on the sheet takes a touch meanwhile.
    const PopupScene& popup = g_app.popup_scene;
    const PopupHit hit = popup_scene_hit_test(popup, event->x, event->y);
    if (!hit.enabled) return false;
    // A switch flips in place and the sheet stays, as Discord's (its owner sets it: popup_scene_set_item_switch).
    if (hit.source_index < popup.item_count && (popup.items[hit.source_index].media_flags & kPopupItemSheetSwitch)) {
        application_touch_shell_click(event->x, event->y);
        application_request_frame();
        return true;
    }
    g.tapping = true;
    g.ghosting = false; // the capture drops an older picture
    g.tap_x = event->x;
    g.tap_y = event->y;
    // The row slides out in its pressed fill, as Discord's row under a tap (popup_presentation).
    if (hit.source_index < popup.item_count &&
        ui_widget_manager_hover(&g_app.popup_scene.widgets, popup.rows[hit.source_index].widget) &&
        !refresh_popup_text())
        log_write(LogLevel::warning, "ui", "touch_sheet_row_fill_failed");
    renderer_capture_sheet_ghost(&g_app.renderer, {r.left, r.top + shift, r.right, r.bottom + shift});
    application_request_frame();
    return true;
}

bool message_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    if (!g_app.account_ui || !g_app.message_scene.active || application_touch_shell_page() != UiTouchPage::chat)
        return false;
    const MessageSceneHit hit = message_scene_hit_test(g_app.message_scene, event.x, event.y);
    const u32 reaction =
        hit.message_id ? message_scene_reaction_index(g_app.message_scene, hit) : kMessageSceneNoReaction;
    switch (touch_message_action(event, hit.message_id, reaction != kMessageSceneNoReaction,
                                 application_user_settings_swipe_reply(), application_user_settings_double_tap())) {
    case UiTouchMessageAction::swipe_reply:
        touch_swipe_start(&g.swipe, hit.message_id, event.dx, now_us);
        application_request_frame();
        return true;
    case UiTouchMessageAction::react: {
        // Discord's double tap reaction (the synced default_reaction_emoji, else the heart).
        const UiTouchReactionEmoji emoji = application_user_settings_double_tap_emoji();
        if (queue_message_reaction_emoji(hit.message_id, emoji.id, emoji.name, emoji.animated))
            haptic(kConfirm);
        return true;
    }
    case UiTouchMessageAction::reactions:
        if (interaction_detail::open_reaction_viewer(hit.message_id) &&
            reaction_viewer_controller_select(&g_app.reaction_viewer_controller, reaction).changed) {
            refresh_account_frame();
            pump_message_history();
        }
        return true;
    default: return false;
    }
}

}

bool application_touch_messages_gesture(UiGestureEvent* event, u64 now_us) noexcept {
    if (g.swipe.held) {
        if (event->kind == UiGestureKind::pan && touch_swipe_move(&g.swipe, event->dx, now_us))
            haptic(touch_swipe_armed(g.swipe) ? kThresholdOn : kThresholdOff);
        if (event->kind == UiGestureKind::pan_end || event->kind == UiGestureKind::cancel) {
            const u64 reply =
                touch_swipe_release(&g.swipe, event->kind == UiGestureKind::pan_end ? event->vx : 0, now_us);
            if (reply && begin_message_reply(reply)) refresh_message_composer_ui();
        }
        application_request_frame();
        return true;
    }
    // A form over the sheet (the profile's Note) takes its own touches where it shows: none moves onto the sheet's or
    // the card's place (sheet_gesture), which put a centred card's Cancel on the form's field.
    if (g_app.text_form) return false;
    if (g.key && !g.sheet.closing) return sheet_gesture(event, now_us);
    // The media sheet over the messages takes every touch inside it (its taps attach photos): a message under it
    // never reacts to them, nor to a tap that pairs with one into a double tap.
    if (!touch_panel_guard(&g.panel, event, application_media_picker_keyboard_covers(event->x, event->y)))
        return false;
    if (event->kind == UiGestureKind::long_press) {
        g.long_pressed = true;
        if (!g.selecting) g.press_x = event->x, g.press_y = event->y;
    }
    return (g.selecting && selection_gesture(*event)) || message_gesture(*event, now_us);
}

bool application_touch_messages_frame(u64 present_us) noexcept {
    if (g.tapping && !g_app.renderer.sheet_ghost_capture) {
        // The last frame took the tapped sheet's picture (or could not): it slides out from where the sheet showed
        // while the row acts as the desktop's click on it does. A menu its row leaves open closes.
        g.tapping = false;
        g.ghosting = renderer_sheet_ghost_ready(g_app.renderer);
        g.ghost = touch_sheet_ghost(g.sheet, present_us);
        g.ghost_from = g.sheet.offset.value;
        const u32 opens = g_app.popup_scene.opens;
        if (!sheet_row(g.tap_x, g.tap_y)) {
            application_touch_shell_click(g.tap_x, g.tap_y);
            if (g_app.popup_scene.active && g_app.popup_scene.opens == opens) dismiss_popup();
        }
    }
    const PopupScene& popup = g_app.popup_scene;
    const bool menu = popup.active && popup_scene_sheet(popup, popup.kind);
    UiRect card{};
    RendererLayerSurface surface = g.popout_surface;
    const bool popout = !menu && renderer_sheet_popout(g_app.renderer, &surface, &card);
    // Another surface in the popout's place (a server tag's sheet where the profile sheet was) is a new sheet.
    const bool replaced = popout && g.key == 2 && surface != g.popout_surface;
    if (popout) {
        g.popout_surface = surface;
        g.popout = touch_popout_sheet(card, application_viewport_dips());
    }
    const bool reactions = g_app.reaction_viewer.active && g_app.reaction_viewer.touch;
    const u32 key = menu ? popup.opens * 2 + 1 : popout ? 2 : reactions ? 4 : 0;
    if (key != g.key || replaced) {
        g.key = key;
        g.sheet = {};
        g.tabs = false;
        if (key) {
            const UiRect r = sheet_rectangle();
            // A menu or the reactions sheet taller than Discord's start detent opens with 60% of the screen showing,
            // the rest a drag up; a popout (the server and profile sheets) opens expanded, as Discord's startExpanded
            // sheets do.
            touch_sheet_open(&g.sheet, r.bottom - r.top, key != 2 ? ui_rect_height(application_viewport_dips()) : 0,
                             present_us, kUiTouchSheetStart);
            if (application_reduced_motion()) touch_sheet_reduce(&g.sheet, present_us);
            if (g.long_pressed) haptic(kLongPress);
        }
    }
    g.long_pressed = false;
    // A popout that loaded after it opened (a server tag's sheet) has another height, and so has the reactions sheet in
    // a turned window: the sheet hides by it.
    if (key == 2 || key == 4) touch_sheet_resize(&g.sheet, ui_rect_height(sheet_rectangle()), present_us);
    bool moving = key && touch_sheet_step(&g.sheet, present_us);
    if (key && g.sheet.closing && !moving && !g.sheet.held) {
        close_sheet();
        g.key = 0;
        g.sheet = {};
    }
    // Only while a sheet shows here, and once as it goes: the expression picker poses the gallery itself.
    if (g.key || g.posed) {
        renderer_set_sheet_pose(&g_app.renderer, g.key == 2 ? g.popout_surface : RendererLayerSurface::popup,
                                g.key ? g.sheet.offset.value : 0, g.key ? touch_sheet_scrim(g.sheet) : 0);
        renderer_set_sheet_card(&g_app.renderer, g.key == 2 ? g.popout.container : UiRect{}, g.popout.dx,
                                g.popout.dy);
        const float scale = g.key ? touch_sheet_scale(g.sheet, ui_rect_width(sheet_rectangle())) : 1;
        renderer_set_sheet_scale(&g_app.renderer, scale);
    }
    g.posed = g.key != 0;
    moving = touch_swipe_step(&g.swipe, present_us) || moving;
    if (g.ghosting) {
        const bool sliding = touch_sheet_step(&g.ghost, present_us);
        renderer_set_sheet_ghost(&g_app.renderer, g.ghost.offset.value - g.ghost_from, touch_sheet_scrim(g.ghost));
        if (!sliding) {
            renderer_release_sheet_ghost(&g_app.renderer);
            g.ghosting = false;
        }
        moving = moving || sliding;
    }
    // The swiped row's band follows its row through the list's scrolling and reflow; at rest nothing is posed.
    renderer_set_row_shift(&g_app.renderer,
                           g.swipe.offset.value != 0 ? message_scene_swipe_band(g_app.message_scene, g.swipe.message_id)
                                                     : UiRect{},
                           g.swipe.offset.value);
    if (message_scene_set_reply_target(&g_app.message_scene, application_reply_draft().message_id))
        application_request_frame();
    return moving || g.tapping;
}

bool application_touch_messages_sheet() noexcept { return g.key != 0; }

void application_touch_messages_long_press_haptic() noexcept { haptic(kLongPress); }

bool application_touch_messages_back(u64 now_us) noexcept {
    if (!g.key) return false;
    touch_sheet_close(&g.sheet, now_us);
    application_request_frame();
    return true;
}

bool application_touch_messages_back_progress(float progress, u64 now_us) noexcept {
    if (!g.key) return false;
    touch_sheet_back_progress(&g.sheet, progress, now_us);
    application_request_frame();
    return true;
}

bool application_touch_messages_back_cancel(u64 now_us) noexcept {
    if (!g.key) return false;
    touch_sheet_back_cancel(&g.sheet, now_us);
    application_request_frame();
    return true;
}

}
