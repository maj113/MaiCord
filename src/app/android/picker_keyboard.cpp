// The expression keyboard on Android (media/picker.hpp): the composer's picker in the soft keyboard's place, as
// Discord's (DiscordMobileRef.md §2.4). Opened while the soft keyboard is up, it takes the keyboard's height at once
// and hides it, so the composer stays where it was; else it slides up with the composer riding on it. A drag or a
// fling takes it up to the window less the top inset and 56 DIP (dimming the page above) and back; below its rest it
// closes. The composer's field and the chat bar's keyboard button bring the soft keyboard back (a sent GIF or sticker
// closes the panel and leaves the keyboard down, as Discord's); the composer keeps its lift until the keyboard reaches
// it. Its motion is ui/media/touch_keyboard.hpp; the picker
// lays the panel out in the rectangle placed here (application_media_picker_synchronize) and the renderer draws it
// shifted. The reaction picker opens the same panel at its full height, its search field and the keyboard up. Beside
// Home (two panes) the panel spans the chat page alone and rests at most 37.5 % of the window high.
#include "../chat/composer/composer.hpp"
#include "../media/picker.hpp"
#include "../media/picker_internal.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_messages.hpp"
#include "../shell/touch_shell.hpp"
#include "android.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/media/touch_keyboard.hpp"
#include "maicord/ui/shell/touch_stack.hpp"
#include "maicord/ui/theme/touch_table.hpp"

namespace maicord::app_detail {
namespace {

// How long the composer keeps its lift for a soft keyboard that is coming back.
constexpr u64 kYieldUs = 500'000;

struct State {
    UiTouchKeyboard motion;
    bool shown;          // placed for the open picker
    bool started;        // its motion runs (from the frame after it was placed)
    bool instant;        // it opened over the soft keyboard
    bool bar;            // a sideways pan holds the category bar
    bool measured;       // the system's bottom inset is known
    float bottom;        // the system's last bottom inset: the soft keyboard or the navigation bar
    float navigation;    // the navigation bar: the least bottom inset seen
    float lift;          // the composer's lift last laid out
    float yield;         // the lift kept for a soft keyboard on its way up, until yield_until_us
    u64 yield_until_us;
    bool riding;         // the panel moves: the pages keep the layout at its height `ride` and draw the rest higher
    float ride;
} g;

float window_dips(u32 pixels) noexcept {
    return static_cast<float>(pixels) * 96.f / static_cast<float>(maximum(g_app.renderer.dpi, 1u));
}

ApplicationMediaPicker* open_picker() noexcept {
    auto* p = g_app.media_picker;
    return p && p->active && !p->inline_mode && p->scene.sheet ? p : nullptr;
}

// The motion with its height on the device's pixel grid: the composer's lift (a layout) and the panel's shift (a draw)
// land on the same pixel, so a resting finger's sub-pixel moves neither part them nor make one jitter against the
// other.
UiTouchKeyboard snapped() noexcept {
    UiTouchKeyboard motion = g.motion;
    const float scale = static_cast<float>(maximum(g_app.renderer.dpi, 1u)) / 96.f;
    motion.height.value = ui_snap_to_pixel(motion.height.value, scale);
    return motion;
}

// The bottom inset to lay the pages out with at the panel's `height`: the system's, raised to the panel's visible part
// (at most its rest), or to the lift a returning soft keyboard has not reached yet.
float lift_at(float bottom, float height) noexcept {
    UiTouchKeyboard motion = snapped();
    motion.height.value = height;
    float lift = g.shown ? (g.started ? touch_keyboard_pose(motion).inset : g.instant ? g.motion.rest : 0.f) : 0.f;
    if (g.yield_until_us && bottom < g.yield - 1 && application_now_us() < g.yield_until_us)
        lift = maximum(lift, g.yield);
    return maximum(bottom, lift);
}

float lift_for(float bottom) noexcept { return lift_at(bottom, g.riding ? g.ride : snapped().height.value); }

void relayout() noexcept {
    if (lift_for(g.bottom) != g.lift) application_touch_shell_relayout();
}

// While a search field holds the soft keyboard the category bar rides over it.
float bar_lift(const ApplicationMediaPicker& p) noexcept {
    return p.focused ? maximum(g.navigation, g.bottom) : g.navigation;
}

// The panel's pose: the media sheet follows its height above its rest (its floating bar stays at the window's bottom
// through a drag; its light grid lays out each frame), the expression keyboard keeps one full-height layout.
UiTouchKeyboardPose pose_now() noexcept {
    const auto* p = g_app.media_picker;
    return touch_keyboard_pose(snapped(), p && p->gallery);
}

// The panel's sides: the window's on a phone; beside Home (two panes) the chat page's, so that Home and its You Bar
// stay uncovered and in place (Discord's).
void sides(float width, float* left, float* right) noexcept {
    const float home = ui_touch_home(width);
    const UiInsets safe = application_touch_shell_safe_area();
    *left = home > 0 ? safe.left + home : 0.f;
    *right = home > 0 ? width - safe.right : width;
}

// While the panel moves the pages keep one layout, at the lowest height of the move (where it goes when it goes down),
// and what lies under the message list (the composer), with a list that keeps its bottom, draws higher by the rest of
// the lift: a frame redraws the chat page's column (under its header, beside Home on two panes) alone and lays out
// nothing. A finger that drags the panel below that layout lays out again; at rest the layout is the panel's height.
void ride(bool moving) noexcept {
    const float scale = static_cast<float>(maximum(g_app.renderer.dpi, 1u)) / 96.f;
    const float height = snapped().height.value;
    const float low = g.motion.held ? height : minimum(height, ui_snap_to_pixel(g.motion.height.target, scale));
    const bool riding = moving && g.started && ui_rect_height(g_app.message_scene.viewport) > 0;
    if (riding && (!g.riding || height < g.ride)) g.ride = low;
    g.riding = riding;
    relayout();
    float left = 0, right = 0;
    sides(window_dips(g_app.renderer.width), &left, &right);
    renderer_set_lift_pose(&g_app.renderer,
                           {left, g_app.message_scene.viewport.top, right, window_dips(g_app.renderer.height)},
                           g_app.message_scene.viewport.bottom, lift_at(g.bottom, height) - g.lift,
                           g_app.message_view.timeline.follow_bottom);
}

void finish() noexcept {
    // The soft keyboard stays down; the next tap on the composer's field brings it back.
    if (g.shown) application_android_soft_input_release();
    g.shown = g.started = g.bar = false;
    g_app.message_composer_scene.expression_keyboard = false;
    if (!application_touch_messages_sheet())
        renderer_set_sheet_pose(&g_app.renderer, RendererLayerSurface::gallery, 0, 0);
    refresh_message_composer_ui();
    ride(false);
}

// A new height shows at once, the panel's shift and the composer's lift together: a drag between frames, or the
// frame's step. One frame never draws the panel at a new height over the composer at the old one.
void apply(bool moving) noexcept {
    const auto pose = pose_now();
    if (!application_touch_messages_sheet())
        renderer_set_sheet_pose(&g_app.renderer, RendererLayerSurface::gallery, pose.shift, pose.scrim);
    ride(moving);
}

} // namespace

void application_media_picker_keyboard_place(UiRect* panel, float* bar_inset) noexcept {
    const auto* p = g_app.media_picker;
    const float width = window_dips(g_app.renderer.width), height = window_dips(g_app.renderer.height);
    if (!g.shown) {
        // The reaction picker opens at its full height; the composer's at the soft keyboard's, beside Home at most at
        // the height it takes before the keyboard first shows (a tablet's keyboard can take most of a landscape
        // window, which would leave one line of the chat).
        const bool popout = p->reaction_message_id || p->field_mode;
        const float full = height - application_touch_shell_safe_area().top - kUiTouchSheetHeader;
        const float at_most = height * .375f, keyboard = application_android_keyboard_height();
        const float soft = keyboard > 0 ? keyboard : at_most;
        const float rest = popout ? full : minimum(full, ui_touch_home(width) > 0 ? minimum(soft, at_most) : soft);
        g.instant = !popout && g.bottom >= rest - 1;
        g.motion = {{}, rest, full, false, false, -1};
        g.motion.height.value = g.instant ? rest : 0.f;
        g.shown = true;
        g.started = false;
        // The panel holds the soft keyboard over the composer, whether it opened over it or slid up: a tap on the
        // panel (a tab, a cell, the category bar) must not bring the keyboard back.
        if (!popout) application_android_soft_input(false);
        // A panel that slides up draws below the window from its first frame, whatever draws before the motion starts
        // (Discord's sheets start hidden: no frame at rest before they rise).
        if (!application_touch_messages_sheet())
            renderer_set_sheet_pose(&g_app.renderer, RendererLayerSurface::gallery, pose_now().shift, 0);
    }
    float left = 0, right = 0;
    sides(width, &left, &right);
    *panel = {left, height - pose_now().layout, right, height};
    *bar_inset = bar_lift(*p);
}

void application_media_picker_keyboard_return() noexcept {
    g.yield = g.motion.rest;
    g.yield_until_us = application_now_us() + kYieldUs;
    application_media_picker_close();
    finish();
    application_android_soft_input(true);
}

void application_media_picker_keyboard_dismiss() noexcept {
    application_media_picker_close();
    finish();
    // The panel's search field, or the composer under it, lets the focus go: the keyboard stays down until a tap on the
    // composer's field.
    application_android_text_leave();
}

bool application_media_picker_keyboard_gesture(UiGestureEvent* event, u64 now_us) noexcept {
    auto* p = open_picker();
    if (!p || !g.started || g.motion.closing) return false;
    if (g.motion.held) {
        if (event->kind == UiGestureKind::pan) touch_keyboard_drag(&g.motion, event->dy, now_us);
        else if (event->kind == UiGestureKind::pan_end || event->kind == UiGestureKind::cancel)
            touch_keyboard_release(&g.motion, event->kind == UiGestureKind::pan_end ? event->vy : 0, now_us);
        apply(true);
        application_request_frame();
        return true;
    }
    if (g.bar) {
        if (event->kind == UiGestureKind::pan && ui_media_picker_scene_scroll(&p->scene, -event->dx, true))
            application_request_frame();
        g.bar = event->kind == UiGestureKind::pan;
        return true;
    }
    const auto pose = pose_now();
    float left = 0, right = 0;
    sides(window_dips(g_app.renderer.width), &left, &right);
    // Above the panel, or beside it (Home, beside the chat page): the page's.
    if (event->y < window_dips(g_app.renderer.height) - g.motion.height.value || event->x < left || event->x >= right) {
        if (event->kind != UiGestureKind::tap) return pose.scrim > 0 && event->kind != UiGestureKind::none;
        // Above an expanded panel a tap lowers it to its rest. Else on the composer's field it brings the soft
        // keyboard back (the tap goes on and focuses the field), elsewhere on the composer it leaves the panel, and
        // on the page above it slides the panel away; the tap goes on.
        if (pose.scrim > 0) {
            touch_keyboard_settle(&g.motion, g.motion.rest, now_us);
            application_request_frame();
            return true;
        }
        const auto& composer = g_app.message_composer_scene;
        const UiLayoutNode* field = message_composer_scene_layout_node(composer, MessageComposerControl::edit);
        const UiLayoutNode* bar = ui_widget_manager_layout_node(composer.widgets, composer.surface);
        if (field && ui_rect_contains(field->rectangle, event->x, event->y) && application_media_picker_docked()) {
            application_media_picker_keyboard_return();
        } else if (!bar || !ui_rect_contains(bar->rectangle, event->x, event->y)) {
            touch_keyboard_settle(&g.motion, 0, now_us);
            application_request_frame();
        }
        return false;
    }
    event->y -= pose.shift;
    if (event->kind == UiGestureKind::pan_start && event->axis == UiGestureAxis::vertical &&
        (event->y < p->scene.body.top || (event->dy > 0 && p->scene.scroll_dips <= 0) ||
         (event->dy < 0 && g.motion.height.value < g.motion.full - .5f))) {
        touch_keyboard_drag(&g.motion, event->dy, now_us);
        apply(true);
        application_request_frame();
        return true;
    }
    // A sideways pan scrolls the category bar and never moves the page under the panel; a long press opens nothing.
    if (event->kind == UiGestureKind::pan_start && event->axis != UiGestureAxis::vertical) {
        g.bar = ui_rect_contains(p->scene.rail, event->x, event->y);
        if (g.bar && ui_media_picker_scene_scroll(&p->scene, -event->dx, true)) application_request_frame();
        return true;
    }
    return event->kind == UiGestureKind::long_press;
}

bool application_media_picker_keyboard_frame(u64 present_us) noexcept {
    auto* p = open_picker();
    if (!p) {
        if (g.shown) finish();
        relayout();
        return false;
    }
    if (!g.shown) return false;
    if (!g.started) {
        touch_keyboard_open(&g.motion, g.motion.rest, g.motion.full, g.instant, present_us);
        g.started = true;
        // The media sheet leaves the emoji button its emoji (a tap opens the emoji keyboard in its place).
        g_app.message_composer_scene.expression_keyboard = application_media_picker_docked() && !p->gallery;
        refresh_message_composer_ui();
        // The reaction picker opens with its search field and the soft keyboard up (Discord's).
        if (p->reaction_message_id) {
            picker_detail::focus(*p, true);
            application_android_soft_input(true);
        }
    }
    // The search field takes the soft keyboard: the panel opens all the way, as Discord's.
    if (p->focused && !g.motion.held && !g.motion.closing && g.motion.height.target != g.motion.full)
        touch_keyboard_settle(&g.motion, g.motion.full, present_us);
    // The soft keyboard came or went under a focused search field (system back hides it and the field keeps the focus):
    // the panel is laid out again for the new inset, else its grid stays above an empty band where the keyboard was.
    if (p->scene.bar_inset != bar_lift(*p)) {
        application_media_picker_synchronize();
        application_request_frame();
    }
    const bool moving = touch_keyboard_step(&g.motion, present_us);
    if (g.motion.closing && !moving) {
        application_media_picker_close();
        finish();
        return false;
    }
    // The media sheet lays out again at each new height above its rest (before this frame draws).
    const float laid = ui_rect_height(p->scene.panel), layout = pose_now().layout;
    if (p->gallery && maximum(laid - layout, layout - laid) > .25f) application_media_picker_synchronize();
    // The renderer holds one sheet pose: a menu sheet over the panel keeps its own.
    apply(moving);
    return moving;
}

bool application_media_picker_keyboard_back(u64 now_us) noexcept {
    if (!g.shown || !g.started) return false;
    touch_keyboard_settle(&g.motion, 0, now_us);
    application_request_frame();
    return true;
}

bool application_media_picker_keyboard_covers(float x, float y) noexcept {
    if (!open_picker() || !g.started) return false;
    float left = 0, right = 0;
    sides(window_dips(g_app.renderer.width), &left, &right);
    return y >= window_dips(g_app.renderer.height) - g.motion.height.value && x >= left && x < right;
}

bool application_media_picker_keyboard_shown() noexcept { return g.shown; }

float application_media_picker_keyboard_inset(float bottom) noexcept {
    if (!g.measured || bottom < g.navigation) g.navigation = bottom, g.measured = true;
    g.bottom = bottom;
    if (g.yield_until_us && (bottom >= g.yield - 1 || application_now_us() >= g.yield_until_us))
        g.yield_until_us = 0;
    return g.lift = lift_for(bottom);
}

} // namespace maicord::app_detail
