#include "maicord/ui/shell/touch_stack.hpp"
#include "maicord/ui/voice/panel.hpp"

namespace maicord {
namespace {

// At rest the front pane space holds the top page and the back one the page under it, or over Home the chat that a
// push brings in. A chat (or its details) at rest is a chat that Home's leftward swipe can bring back.
void rest(UiTouchStack* stack) noexcept {
    stack->front = stack->top;
    stack->back = stack->top == UiTouchPage::root ? UiTouchPage::chat : touch_stack_below(*stack, stack->top);
    stack->moving = stack->dragging = stack->finger = false;
    stack->chat_shown = stack->chat_shown || stack->top == UiTouchPage::chat || stack->top == UiTouchPage::details;
}

// A transition between the top and `page` pushed over it or under it, or a moving one that holds `page`, from where
// it is. A channel opened from Notifications pushes the chat over them, and Settings push over any shell page, which
// they then stand over (back returns to it). Beside Home (the medium class) a page goes back to the chat for Home, and
// the You Bar's pages (You, Notifications) push over the chat from any page beside it, which gives way at once.
bool begin(UiTouchStack* stack, UiTouchPage page) noexcept {
    const bool home = ui_touch_home(stack->width) > 0;
    page = page == UiTouchPage::root && home ? UiTouchPage::chat : page;
    if (stack->moving) return page == stack->lower || page == stack->upper;
    if (home && (page == UiTouchPage::you || page == UiTouchPage::notifications) && stack->top != page &&
        stack->top > UiTouchPage::chat && stack->top < UiTouchPage::settings) {
        stack->top = UiTouchPage::chat;
        rest(stack);
    }
    const bool settings = page == UiTouchPage::settings && stack->top < UiTouchPage::settings;
    const bool push = page != UiTouchPage::root &&
                      (settings || touch_stack_below(*stack, page) == stack->top ||
                       (page == UiTouchPage::chat && stack->top == UiTouchPage::notifications && !home));
    if (!push && (stack->top == UiTouchPage::root || touch_stack_below(*stack, stack->top) != page))
        return false;
    if (settings) stack->under = stack->top;
    stack->lower = push ? stack->top : page;
    stack->upper = push ? page : stack->top;
    stack->back = page;
    ui_tween_set(&stack->progress, push ? 0.f : 1.f);
    stack->moving = true;
    ++stack->transitions;
    return true;
}

// Ends the transition at once on its upper or lower page.
void settle_now(UiTouchStack* stack, bool upper) noexcept {
    stack->top = upper ? stack->upper : stack->lower;
    rest(stack);
}

// Home and the chat are Discord's panels (the chat alone moves); every other pair is a stack push.
bool panels(const UiTouchStack& stack) noexcept {
    return stack.lower == UiTouchPage::root && stack.upper == UiTouchPage::chat;
}

// Settings or search over a shell page: the lower page is the frozen shell (the renderer's settings backdrop).
bool backdrop(const UiTouchStack& stack) noexcept {
    return stack.lower < UiTouchPage::settings &&
           (stack.upper == UiTouchPage::settings || stack.upper == UiTouchPage::search);
}

// The width the pages move across: the screen less Home beside them, but all of it over the frozen shell.
float travel(const UiTouchStack& stack) noexcept {
    return stack.width - (backdrop(stack) ? 0.f : ui_touch_home(stack.width));
}

// The page back from which leaves the app: Home, or beside it the chat.
bool bottom(const UiTouchStack& stack) noexcept {
    return stack.top == UiTouchPage::root || (stack.top == UiTouchPage::chat && ui_touch_home(stack.width) > 0);
}

// Home's rows bring their chat in: over Home, or beside it (the medium class) for the shell page shown.
bool chat_opens(const UiTouchStack& stack) noexcept {
    return !stack.moving && (stack.top == UiTouchPage::root ||
                             (ui_touch_home(stack.width) > 0 && stack.top < UiTouchPage::settings));
}

} // namespace

UiTouchPage touch_stack_below(const UiTouchStack& stack, UiTouchPage page) noexcept {
    return page == UiTouchPage::details    ? UiTouchPage::chat
           : page == UiTouchPage::settings ? stack.under
           : page == UiTouchPage::section  ? UiTouchPage::settings
           : page == UiTouchPage::search   ? stack.search_below
           : page != UiTouchPage::chat && ui_touch_home(stack.width) > 0 ? UiTouchPage::chat
                                           : UiTouchPage::root;
}

void touch_stack_reset(UiTouchStack* stack, float width) noexcept {
    // The transitions' count carries on: a new slide's copy must never pass for an old one's.
    const u32 transitions = stack->transitions;
    *stack = {};
    stack->width = width;
    stack->under = UiTouchPage::you;
    stack->transitions = transitions;
    rest(stack);
    touch_stack_resize(stack, width);
}

void touch_stack_open(UiTouchStack* stack, UiTouchPage page) noexcept {
    stack->top = page == UiTouchPage::root && ui_touch_home(stack->width) > 0 ? UiTouchPage::chat : page;
    rest(stack);
}

void touch_stack_resize(UiTouchStack* stack, float width) noexcept {
    stack->width = width;
    // The section lies beside the list: back from it goes where the list's back goes.
    if (ui_touch_width_class(width) != UiTouchWidthClass::compact &&
        (stack->top == UiTouchPage::section || (stack->moving && stack->upper == UiTouchPage::section))) {
        stack->top = UiTouchPage::settings;
        rest(stack);
    }
    // Home lies beside the pages: a stack on it (or leaving it) rests on the chat (or the page that left it), and the
    // pages over Home stand over the chat.
    if (ui_touch_home(width) > 0) {
        if (stack->under == UiTouchPage::root) stack->under = UiTouchPage::chat;
        if (stack->search_below == UiTouchPage::root) stack->search_below = UiTouchPage::chat;
        if ((stack->moving ? stack->lower : stack->top) == UiTouchPage::root) {
            stack->top = stack->moving ? stack->upper : UiTouchPage::chat;
            rest(stack);
        }
    }
}

namespace {
// The shell's page of a stack page: the settings pages stand over the page they were opened from and search over
// the page it was pushed over, which stay laid out under them.
UiTouchPage shell_page(const UiTouchStack& stack, UiTouchPage page) noexcept {
    return page == UiTouchPage::search ? stack.search_below : page >= UiTouchPage::settings ? stack.under : page;
}
} // namespace

UiTouchShellLayout touch_stack_layout(const UiTouchStack& stack, const UiInsets& insets) noexcept {
    const UiTouchPage front = shell_page(stack, stack.front), back = shell_page(stack, stack.back);
    return {insets.top,
            insets.bottom,
            front,
            back != front                ? back
            : front == UiTouchPage::root ? UiTouchPage::chat
                                         : touch_stack_below(stack, front),
            insets.left,
            insets.right,
            ui_touch_home(stack.width)};
}

float touch_stack_pane_left(const UiTouchStack& stack, UiTouchPage page) noexcept {
    return page == stack.front ? 0.f : page == stack.back ? stack.width : 2 * stack.width;
}

UiTouchStackKind touch_stack_kind(const UiTouchStack& stack) noexcept {
    if (!stack.moving) return UiTouchStackKind::push;
    if (panels(stack)) return UiTouchStackKind::panels;
    // Settings and You rise over the page under them (the owner's choice for You, as Settings do).
    if ((stack.upper == UiTouchPage::settings || stack.upper == UiTouchPage::you) && stack.lower < stack.upper)
        return UiTouchStackKind::modal;
    if (stack.upper == UiTouchPage::section && stack.lower == UiTouchPage::settings)
        return UiTouchStackKind::slide;
    return UiTouchStackKind::push;
}

UiTouchStackPose touch_stack_pose(const UiTouchStack& stack) noexcept {
    if (!stack.moving) return {};
    // Beside Home (the medium class) the pages move right of it, which stays.
    const float width = travel(stack), home = stack.width - width, p = clamp_unit(stack.progress.value);
    const auto shift = [&](UiTouchPage page, float x) noexcept { return page == stack.front ? x : x - width; };
    // The modal and the slide run their progress in time (touch_stack_settle): their curves shape the pose here.
    switch (touch_stack_kind(stack)) {
    case UiTouchStackKind::modal: {
        // The list rises from the bottom over the frozen shell, which stays at the origin with no scrim; You rises
        // over the live shell page under it (beside Home, right of it), which lies one pane space right of You while
        // You lowers (You at rest when it began is the front page). Back (the page at rest when it began) drops it
        // on Material's decelerate curve of the way back's own progress, so it moves from the gesture's first progress
        // and an invoke goes on at the same pace. From the medium class on the settings scene lies in the window, not
        // in the stack's pane spaces (application_touch_shell_settings): the list rises with no sideways shift.
        const bool you = stack.upper == UiTouchPage::you;
        const bool panes = you || ui_touch_width_class(stack.width) == UiTouchWidthClass::compact;
        UiTouchStackPose pose{you ? shift(stack.lower, 0) : 0, panes ? shift(stack.upper, 0) : 0, home, 0, true, !you};
        pose.rise = stack.front == stack.upper ? ui_tween_sample(UiTweenCurve::decelerate, 1 - p)
                                               : 1 - ui_tween_sample(UiTweenCurve::accelerate_decelerate, p);
        pose.overlap = true;
        pose.fixed = home;
        return pose;
    }
    case UiTouchStackKind::slide: {
        // The section comes from 10 % of the width and the list leaves to −10 %, the section fading in as the list
        // fades out; the page at rest when it began (the front one) draws as the renderer's copy of it. Back (the
        // section at rest when it began) runs the same curves on the way back's own progress, so the section moves
        // and fades from the gesture's first progress and an invoke shows its end at once.
        const bool back = stack.front == stack.upper;
        const float t = back ? 1 - p : p, move = ui_tween_sample(UiTweenCurve::emphasized_decelerate, t);
        const float faded = clamp_unit(
            (t * static_cast<float>(kUiTouchSlideUs) - static_cast<float>(kUiTouchSlideFadeDelayUs)) /
            static_cast<float>(kUiTouchSlideFadeUs));
        const float shown = back ? 1 - move : move, over = kUiTouchSlideShift * width * (1 - shown),
                    under = -kUiTouchSlideShift * width * shown;
        UiTouchStackPose pose{shift(stack.lower, under), shift(stack.upper, over), over, 0, true, false};
        pose.under_alpha = back ? faded : 1 - faded;
        pose.over_alpha = back ? 1 - faded : faded;
        pose.overlap = true;
        pose.ghost = back ? u8{2} : u8{1};
        pose.serial = stack.transitions;
        return pose;
    }
    default: break;
    }
    // The frozen shell (backdrop) lies at the screen's origin. Search lies full-window there: its whole width shows
    // right of the split.
    const float over = stack.upper == UiTouchPage::search ? (1 - p) * width : shift(stack.upper, (1 - p) * width);
    // A push moves the covered page and darkens it; the panels leave Home where it is.
    const float under = panels(stack) ? 0.f : -kUiTouchStackShift * width * p;
    const bool frozen = backdrop(stack);
    UiTouchStackPose pose{frozen ? under : shift(stack.lower, under), over, home + (1 - p) * width,
                          panels(stack) ? 0.f : kUiTouchStackOverlay * p, true, frozen};
    pose.fixed = home;
    return pose;
}

bool touch_stack_go(UiTouchStack* stack, UiTouchPage page, u64 now_us) noexcept {
    if (!begin(stack, page)) return false;
    touch_stack_settle(stack, page == stack->upper, 0, now_us);
    return true;
}

bool touch_stack_drag(UiTouchStack* stack, UiTouchPage page, u64 now_us) noexcept {
    if (!begin(stack, page)) return false;
    stack->dragging = true;
    touch_stack_hold(stack, stack->progress.value, now_us);
    return true;
}

void touch_stack_hold(UiTouchStack* stack, float progress, u64) noexcept {
    if (stack->dragging) ui_tween_set(&stack->progress, clamp_unit(progress));
}

void touch_stack_release(UiTouchStack* stack, float velocity, u64 now_us) noexcept {
    touch_stack_settle(stack,
                       velocity < -kUiTouchStackFlingVelocity ||
                           (velocity <= kUiTouchStackFlingVelocity && stack->progress.value >= .5f),
                       velocity, now_us);
}

void touch_stack_settle(UiTouchStack* stack, bool upper, float, u64) noexcept {
    if (!stack->moving) return;
    const bool held = stack->dragging;
    stack->dragging = stack->finger = false;
    const float p = clamp_unit(stack->progress.value);
    // The panels take their fixed times, on the release curve after a finger and the standard one from code; a push
    // and its way back are shortened by the distance already covered.
    if (panels(*stack))
        ui_tween_start(&stack->progress, upper ? 1.f : 0.f, upper ? kUiTouchPanelOpenUs : kUiTouchPanelCloseUs,
                       held ? UiTweenCurve::decelerate : UiTweenCurve::fast_out_slow_in);
    else if (const UiTouchStackKind kind = touch_stack_kind(*stack);
             kind == UiTouchStackKind::modal || kind == UiTouchStackKind::slide) {
        // Discord's modal and slide take the same time each way, shortened by the distance covered; their curves
        // shape the pose (touch_stack_pose).
        const float full = static_cast<float>(kind == UiTouchStackKind::modal ? kUiTouchModalUs : kUiTouchSlideUs);
        ui_tween_start(&stack->progress, upper ? 1.f : 0.f, static_cast<u32>(full * (upper ? 1 - p : p)),
                       UiTweenCurve::linear);
    } else
        ui_tween_start(&stack->progress, upper ? 1.f : 0.f,
                       static_cast<u32>(upper ? kUiTouchStackPushUs * (1 - p) : kUiTouchStackBackUs * p),
                       upper ? UiTweenCurve::quint_out : UiTweenCurve::linear);
}

bool touch_stack_frame(UiTouchStack* stack, u64 now_us) noexcept {
    if (!stack->moving) return false;
    // A reset stack has no frame period until two frames measure it.
    if (!stack->dragging && !ui_tween_step(&stack->progress, now_us, stack->frame_us ? stack->frame_us : 16'667))
        settle_now(stack, stack->progress.value >= .5f);
    return true;
}

bool touch_stack_open_channel(UiTouchStack* stack, u64 tapped, u64 before, u64 after, u64 now_us) noexcept {
    return chat_opens(*stack) && after && (after != before || tapped == after) &&
           touch_stack_go(stack, UiTouchPage::chat, now_us);
}

bool touch_stack_open_page(UiTouchStack* stack, bool opened, u64 now_us) noexcept {
    return chat_opens(*stack) && opened && touch_stack_go(stack, UiTouchPage::chat, now_us);
}

bool touch_stack_left_chat(const UiTouchStack& stack, UiTouchPage rested) noexcept {
    return rested == UiTouchPage::chat && stack.top == UiTouchPage::root && !stack.moving;
}

bool touch_stack_open_settings(UiTouchStack* stack, u64 now_us) noexcept {
    if (stack->top >= UiTouchPage::settings || (stack->moving && stack->upper >= UiTouchPage::settings))
        return false;
    if (stack->moving) settle_now(stack, stack->progress.to >= .5f);
    return touch_stack_go(stack, UiTouchPage::settings, now_us);
}

UiTouchPage touch_stack_dialog_pane(const UiTouchStack& stack, u32 copied) noexcept {
    if (!stack.moving || stack.upper != UiTouchPage::section || stack.lower != UiTouchPage::settings)
        return stack.top == UiTouchPage::section ? UiTouchPage::section : UiTouchPage::settings;
    // The slide began with the settings page in front (a push) or the section (back); its copy is of that page.
    const bool push = stack.front == UiTouchPage::settings;
    return push == (copied == stack.transitions) ? UiTouchPage::section : UiTouchPage::settings;
}

bool touch_stack_open_section(UiTouchStack* stack, u64 now_us) noexcept {
    if (ui_touch_width_class(stack->width) != UiTouchWidthClass::compact)
        return touch_stack_open_settings(stack, now_us);
    if (stack->top == UiTouchPage::section || stack->top == UiTouchPage::search ||
        (stack->moving && (stack->upper == UiTouchPage::section || stack->upper == UiTouchPage::search)))
        return false;
    // A moving stack ends where it was going; from a shell page the list rests over it at once.
    if (stack->moving) settle_now(stack, stack->progress.to >= .5f);
    if (stack->top < UiTouchPage::settings) {
        stack->under = stack->top;
        stack->top = UiTouchPage::settings;
        rest(stack);
    }
    return touch_stack_go(stack, UiTouchPage::section, now_us);
}

bool touch_stack_settings_front(const UiTouchStack& stack, bool surface) noexcept {
    return surface && (touch_page_settings(stack.top) || (stack.moving && touch_page_settings(stack.upper)));
}

bool touch_stack_open_search(UiTouchStack* stack, u64 now_us) noexcept {
    if (stack->moving || stack->top >= UiTouchPage::settings) return false;
    stack->search_below = stack->top;
    return touch_stack_go(stack, UiTouchPage::search, now_us);
}

bool touch_stack_tap_settle(UiTouchStack* stack, float x) noexcept {
    // The settings pages lie in the settings scene's own pane spaces, which follow the stack on its next update only.
    if (!stack->moving || stack->dragging || !stack->progress.active || stack->upper >= UiTouchPage::settings ||
        touch_stack_kind(*stack) == UiTouchStackKind::modal)
        return false;
    // The page the transition settles on: under the finger (the upper page lies right of the split, the lower one
    // left of it) and shifted from its place by at most kUiTouchStackInPlace.
    const bool upper = stack->progress.to >= .5f;
    const float width = travel(*stack), home = stack->width - width;
    const float p = clamp_unit(stack->progress.value), split = home + (1 - p) * width;
    const float shift = upper ? split - home : panels(*stack) ? 0.f : kUiTouchStackShift * width * p;
    if (shift > kUiTouchStackInPlace || x < home || (upper ? x < split : x >= split)) return false;
    settle_now(stack, upper);
    return true;
}

UiTouchBack touch_stack_back(UiTouchStack* stack, bool sheet, u64 now_us) noexcept {
    if (sheet) return UiTouchBack::sheet;
    if (stack->moving) touch_stack_settle(stack, false, 0, now_us);
    else if (bottom(*stack)) return UiTouchBack::system;
    else touch_stack_go(stack, touch_stack_below(*stack, stack->top), now_us);
    return UiTouchBack::page;
}

bool touch_stack_can_go_back(const UiTouchStack& stack, bool overlay) noexcept {
    return overlay || stack.moving || !bottom(stack);
}

bool touch_stack_shows(const UiTouchStack& stack, UiTouchPage page) noexcept {
    return stack.moving ? page == stack.lower || page == stack.upper : page == stack.top;
}

UiTouchPage touch_stack_focus_page(const UiTouchStack& stack) noexcept {
    if (!stack.moving || stack.dragging) return stack.top;
    return stack.progress.to >= .5f ? stack.upper : stack.lower;
}

bool touch_text_focus_leaves(UiTouchTextFocus* focus, const UiTouchStack& stack, bool held) noexcept {
    const UiTouchPage page = touch_stack_focus_page(stack);
    // A finger's drag of the pages (the swipe to Home) takes it at its start, as Discord's app puts the keyboard away.
    const bool leaves = focus->held && (!held || page != focus->page || stack.dragging);
    focus->page = page;
    focus->held = held && !leaves;
    return leaves;
}

bool touch_chat_scope_leaves(UiTouchChatScope* scope, const UiTouchStack& stack, u64 channel) noexcept {
    const bool shown = touch_stack_focus_page(stack) == UiTouchPage::chat;
    const bool leaves = scope->shown && (!shown || channel != scope->channel);
    scope->shown = shown;
    scope->channel = channel;
    return leaves;
}

UiTouchTapView touch_stack_tap_view(const UiTouchStack& stack, bool overlay) noexcept {
    return {stack.top, stack.moving, overlay};
}

bool touch_stack_tap_view_kept(UiTouchTapView before, UiTouchTapView after) noexcept {
    return !before.moving && !after.moving && before.page == after.page && before.overlay == after.overlay;
}

UiTouchShellAction touch_stack_gesture(UiTouchStack* stack, const UiScene& scene, const UiGestureEvent& event,
                                       u64 now_us) noexcept {
    // The covering page's: its fields lie over the shell's hidden widgets (the You Bar above the keyboard).
    if (stack->covered)
        return {event.kind == UiGestureKind::tap          ? UiTouchShellActionKind::click
                : event.kind == UiGestureKind::long_press ? UiTouchShellActionKind::context_menu
                                                          : UiTouchShellActionKind::none,
                event.x, event.y};
    if (stack->moving && event.kind != UiGestureKind::pan_start && !stack->dragging) return {};
    // Over the settings pages the shell's widgets lie hidden under the settings scene: taps and long presses are its.
    const bool settings = stack->top >= UiTouchPage::settings;
    const UiWidgetHandle hit = settings ? UiWidgetHandle{} : ui_widget_manager_hit_test(scene.widgets, event.x, event.y);
    const auto is = [&](UiSemantic semantic) noexcept {
        return hit.generation && ui_widget_handle_equal(hit, ui_scene_widget(scene, semantic));
    };
    switch (event.kind) {
    case UiGestureKind::tap:
        // Back, the chat's name (the details), the bell (Notifications), the You Bar (You) and the gear (Settings) push
        // and pop pages; the chat's search, the server header's search pill and the conversations' search field are
        // the host's (the touch search page).
        if ((is(UiSemantic::back_button) || is(UiSemantic::page_back)) &&
            touch_stack_go(stack, touch_stack_below(*stack, stack->top), now_us))
            return {};
        // The chat's name is the desktop's member pane toggle: a tap that cannot push the details (the stack held by a
        // drag elsewhere) is still no click, which would turn the saved member pane, and so the details' members, off.
        if (is(UiSemantic::member_toggle) ||
            (is(UiSemantic::title_label) && ui_scene_node(scene, UiSemantic::member_toggle))) {
            touch_stack_go(stack, UiTouchPage::details, now_us);
            return {};
        }
        if ((is(UiSemantic::inbox_toggle) && touch_stack_go(stack, UiTouchPage::notifications, now_us)) ||
            (is(UiSemantic::channel_footer) && touch_stack_go(stack, UiTouchPage::you, now_us)) ||
            (is(UiSemantic::settings) && touch_stack_go(stack, UiTouchPage::settings, now_us)))
            return {};
        return {is(UiSemantic::chat_search) || is(UiSemantic::private_search)
                    ? UiTouchShellActionKind::search
                    : UiTouchShellActionKind::click,
                event.x, event.y};
    case UiGestureKind::long_press:
        // On the You Bar: Settings from the avatar, else the account menu.
        if (is(UiSemantic::channel_footer)) {
            const UiRect avatar = ui_account_avatar_rectangle(ui_scene_node(scene, UiSemantic::channel_footer)->rectangle);
            return {avatar.left <= event.x && event.x < avatar.right ? UiTouchShellActionKind::settings
                                                                     : UiTouchShellActionKind::accounts,
                    event.x, event.y};
        }
        return {UiTouchShellActionKind::context_menu, event.x, event.y};
    case UiGestureKind::pan_start:
        if (event.axis != UiGestureAxis::horizontal) return {};
        // A swipe across the You Bar switches between the conversations and the current server.
        if (!stack->moving && is(UiSemantic::channel_footer))
            return {UiTouchShellActionKind::home_switch, event.x, event.y};
        // Beside Home (the medium class) a swipe that starts on it leaves the pages.
        if (!stack->moving && event.x - event.dx < ui_touch_home(stack->width)) return {};
        // A finger catches a moving transition; at rest a rightward swipe on a pushed page goes back, a leftward one
        // on the chat peeks the members, and a leftward one on Home brings back the chat last shown. Settings and You
        // rise as modals: as in Discord, only back (the system's, with its progress) or their close lowers them, and a
        // horizontal finger neither dismisses them nor catches their rise or fall. Nor does a finger catch what
        // predictive back holds.
        if (stack->top == UiTouchPage::settings || stack->top == UiTouchPage::you ||
            (stack->dragging && !stack->finger) ||
            (stack->moving && touch_stack_kind(*stack) == UiTouchStackKind::modal) ||
            !(stack->moving ? touch_stack_drag(stack, stack->lower, now_us)
              : event.dx > 0 ? stack->top != UiTouchPage::root &&
                                   touch_stack_drag(stack, touch_stack_below(*stack, stack->top), now_us)
              : stack->top == UiTouchPage::root
                  ? stack->chat_shown && touch_stack_drag(stack, UiTouchPage::chat, now_us)
                  : stack->top == UiTouchPage::chat && ui_scene_node(scene, UiSemantic::member_toggle) &&
                        touch_stack_drag(stack, UiTouchPage::details, now_us)))
            return {};
        stack->finger = true;
        [[fallthrough]];
    case UiGestureKind::pan:
        if (stack->finger)
            touch_stack_hold(stack, stack->progress.value - event.dx / travel(*stack), now_us);
        return {};
    case UiGestureKind::pan_end:
        if (stack->finger) touch_stack_release(stack, event.vx, now_us);
        return {};
    case UiGestureKind::cancel:
        if (stack->finger) touch_stack_settle(stack, stack->progress.value >= .5f, 0, now_us);
        return {};
    default: return {};
    }
}

namespace {

// Puts the list at `target` (binding units) within its range; what lies past an end goes to the stretch there, as
// `pull` DIPs or, with `speed`, as a fling's impact, unless the list loads what lies before its start (load_before).
// False when the list is gone or refuses the offset.
bool scroll_to(UiTouchScroll* scroll, const UiScrollRange& range, double target, float speed, u64 now_us) noexcept {
    const double clamped = clamp_value(target, 0.0, range.maximum);
    if (target != clamped && !(target < clamped && scroll->load_before && scroll->load_before(scroll->list))) {
        scroll->end = target > clamped;
        const float extent = ui_rect_height(range.viewport);
        const float past = static_cast<float>(absolute_value(target - clamped) / range.units_per_dip);
        if (speed > 0) ui_stretch_absorb(&scroll->stretch, speed, extent, now_us);
        else ui_stretch_pull(&scroll->stretch, past, extent);
    }
    bool changed = false;
    return clamped == range.offset || scroll->list.write(scroll->list.context, scroll->list.key, clamped, &changed);
}

// Moves the held list with the finger by dy DIPs (downward positive): a stretched end takes the movement first, so a
// pull back releases the stretch before the list moves. While it stays stretched it takes all of it: a remainder of
// its pull's rounding would move a list that cannot scroll or stretch its other end, flipping the stretch between ends.
bool scroll_by(UiTouchScroll* scroll, float dy, u64 now_us) noexcept {
    UiScrollRange range;
    if (!scroll->list.read(scroll->list.context, scroll->list.key, &range)) return false;
    if (scroll->stretch.distance > 0) {
        const float away = scroll->end ? -1.f : 1.f;
        dy -= away * ui_stretch_pull(&scroll->stretch, away * dy, ui_rect_height(range.viewport));
        if (scroll->stretch.distance > 0) return true;
    }
    return scroll_to(scroll, range, range.offset - dy * range.units_per_dip, 0, now_us);
}

} // namespace

bool touch_scroll_gesture(UiTouchScroll* scroll, UiScrollBinding list, const UiGestureEvent& event,
                          u64 now_us) noexcept {
    UiScrollRange range;
    switch (event.kind) {
    case UiGestureKind::pan_start:
        // A finger that moves before its press (a quick pan, of either axis) catches a running fling all the same: a
        // row swiped to reply must not scroll away under the finger.
        scroll->flinging = false;
        if (event.axis != UiGestureAxis::vertical || !list.read) return false;
        // Another list's stretch (still receding) is not this one's: its end would take the finger's first moves.
        if (list.read != scroll->list.read || list.key != scroll->list.key || list.context != scroll->list.context)
            scroll->stretch = {};
        scroll->list = list;
        scroll->held = true;
        scroll->flinging = scroll->caught = false;
        [[fallthrough]];
    case UiGestureKind::pan:
        if (scroll->held && !scroll_by(scroll, event.dy, now_us)) scroll->held = false;
        return scroll->held;
    case UiGestureKind::pan_end:
    case UiGestureKind::cancel:
        if (!scroll->held) return false;
        scroll->held = false;
        ui_stretch_release(&scroll->stretch, now_us);
        // A release flings the list unless an end is stretched (the stretch recedes instead).
        if (event.kind == UiGestureKind::pan_end && event.vy != 0 && scroll->stretch.distance == 0 &&
            scroll->list.read(scroll->list.context, scroll->list.key, &range)) {
            ui_fling_start(&scroll->fling, event.vy, now_us);
            scroll->start = range.offset - range.origin;
            scroll->flinging = true;
        }
        return true;
    // A finger on a running fling stops it where it is, and that touch (its press, its tap or long press, its
    // release) reaches no row under it: Android's lists catch a fling so.
    case UiGestureKind::press:
    case UiGestureKind::tap:
    case UiGestureKind::long_press:
    case UiGestureKind::release:
        if (scroll->flinging) {
            scroll->flinging = false;
            scroll->caught = event.kind == UiGestureKind::press;
            return true;
        }
        if (!scroll->caught) return false;
        scroll->caught = event.kind == UiGestureKind::press;
        return true;
    default: return false;
    }
}

bool touch_scroll_holds(const UiTouchScroll& scroll, const UiGestureEvent& event) noexcept {
    return scroll.held && (event.kind == UiGestureKind::pan || event.kind == UiGestureKind::pan_end ||
                           event.kind == UiGestureKind::cancel);
}

bool touch_scroll_step(UiTouchScroll* scroll, u64 now_us) noexcept {
    UiScrollRange range;
    if (scroll->flinging && scroll->list.read(scroll->list.context, scroll->list.key, &range)) {
        // The fling travels from where it started, wherever the list's origin has moved since (older history).
        float offset, velocity;
        scroll->flinging = ui_fling_sample(scroll->fling, now_us, &offset, &velocity);
        const double target = scroll->start + range.origin - offset * range.units_per_dip;
        if (!scroll_to(scroll, range, target, maximum(absolute_value(velocity), 1.f), now_us) ||
            target != clamp_value(target, 0.0, range.maximum))
            scroll->flinging = false;
    } else {
        scroll->flinging = false;
    }
    return ui_stretch_step(&scroll->stretch, now_us) || scroll->flinging;
}

bool touch_scroll_stretch(const UiTouchScroll& scroll, UiRect* viewport, float* edge, float* scale) noexcept {
    UiScrollRange range;
    if (scroll.stretch.distance <= 0 || !scroll.list.read(scroll.list.context, scroll.list.key, &range))
        return false;
    *viewport = range.viewport;
    *edge = scroll.end ? range.viewport.bottom : range.viewport.top;
    *scale = ui_stretch_scale(scroll.stretch);
    return true;
}

bool touch_popout_step(UiTouchPopout* popout, u32 opens, u64 now_us, u32 frame_us) noexcept {
    if (opens != popout->opens) {
        popout->opens = opens;
        ui_spring_set(&popout->progress, 0, 0, now_us - frame_us);
        if (opens) ui_spring_animate(&popout->progress, kUiTouchPopoutSpring, 1, .002f, now_us - frame_us);
    }
    return ui_spring_step(&popout->progress, now_us);
}

void touch_popout_close(UiTouchPopout* popout, u64 now_us) noexcept {
    ui_spring_animate(&popout->progress, kUiTouchPopoutSpring, 0, .002f, now_us);
}

} // namespace maicord
