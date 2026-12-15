#pragma once

#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/input/gesture.hpp"
#include "maicord/ui/layout/scroll_host.hpp"
#include "maicord/ui/motion/motion.hpp"

namespace maicord {

// The touch shell's navigation stack (MobileUI.md §1.2, Discord's current phone layout): Home, with the chat,
// Notifications and You pushed over it, the channel details pushed over the chat, Settings (the list of its sections,
// then one section) over the shell page it was opened from, and the host's search over a shell page. A transition
// moves the progress between a lower and an upper page with Discord's navigator timing (PhoenixRE.md §6.1): at
// progress 0 the lower page shows; towards 1 the upper page slides in from the right edge. Home and the chat are its
// "panels": only the chat moves, 250 ms in and 200 ms out. Every other pair is a "stack" push, 350 ms quintic ease-out
// in and 150 ms linear out (both shortened by the distance already covered), while the lower page moves left by
// kUiTouchStackShift of the width under a black overlay. The buttons, predictive back and the horizontal swipes drive
// the same progress. The clock starts on the first frame after a transition began (both pages laid out by then),
// back-dated by one frame period, so that frame already moves. The scene's two pane spaces (ui_scene_layout_touch,
// front at x = 0, back one width right) change only when a transition starts on a page they lack and when it
// settles: nothing is laid out while a page slides. The settings scene's pane spaces follow the same rule
// (touch_stack_pane_left). The stack lives outside the scenes, so a resize that changes the layout keeps it.
struct UiTouchStack {
    UiTween progress;
    float width;     // the screen's width, DIPs
    u32 frame_us;    // host-set: the display's frame period (a transition's first frame is back-dated by it)
    UiTouchPage top;
    UiTouchPage lower, upper; // the pair a transition moves between
    UiTouchPage front, back;  // the scene's pane spaces
    // The shell page the settings pages stand over (You from its settings button; the details page, the chat or
    // Notifications under a channel's settings opened there), which the shell keeps laid out under them.
    UiTouchPage under;
    bool moving, dragging;
    // A finger's pan holds the transition (touch_stack_gesture), not predictive back: only that pan moves and lets it
    // go. The system's back swipe still sends its finger's moves to the window; from the right edge they head left,
    // against the gesture's progress, and held the page where it was.
    bool finger;
    bool chat_shown; // the chat has been the top page: a leftward swipe on Home brings it back
    // Host-set: a page outside the stack covers the shell (the login page), which stays laid out beneath it.
    bool covered;
    UiTouchPage search_below; // the page search was pushed over (touch_stack_open_search)
    u32 transitions;          // counts the transitions begun: a slide's copy of its page at rest is the newest one's
};

// The page a pushed page goes back to: the chat under its details, the page Settings were opened over (`under`) under
// Settings, Settings under a section, the page search was pushed over (`search_below`) under search, Home under the
// others.
UiTouchPage touch_stack_below(const UiTouchStack&, UiTouchPage page) noexcept;
// The settings scene's pages (the list of sections and a section).
constexpr bool touch_page_settings(UiTouchPage page) noexcept {
    return page == UiTouchPage::settings || page == UiTouchPage::section;
}

// The renderer's stack pose (renderer_set_stack_pose): the lower page's batches shift by under_shift and draw left of
// split, then the scrim (black at that opacity) covers them, then the upper page's batches shift by over_shift and
// draw right of split. Inactive at rest: the front page draws as laid out. With backdrop, the upper page is the
// settings list and the lower one the shell as it stood (the renderer's frozen settings backdrop), shifted from the
// screen's origin. With overlap (the modal and slide kinds, renderer_set_stack_layers) the lower page spans the whole
// screen under the upper one: the upper page stands `rise` of the screen's height below its place, and the pages draw
// at under_alpha and over_alpha; `ghost` names the page that was at rest when the transition began (1 the lower, 2
// the upper), which draws as the renderer's copy of it, taken when `serial` is new.
struct UiTouchStackPose {
    float under_shift, over_shift, split, scrim;
    bool active, backdrop;
    float rise{}, under_alpha{1}, over_alpha{1};
    bool overlap{};
    u8 ghost{};
    u32 serial{};
    float fixed{}; // the screen's left that stays as laid out: Home beside the pages (the medium class)
};

// The transition kinds (PhoenixRE.md §6.1, the owner's recordings discord-ref/50): a stack push, the chat panels,
// Discord's modal (the settings list rising from the bottom over a shell page that stays still, no scrim) and its slide
// (a section over the list: the section from 10 % of the width to its place and the list to −10 %, cross-faded).
enum class UiTouchStackKind : u8 { push, panels, modal, slide };
UiTouchStackKind touch_stack_kind(const UiTouchStack&) noexcept;
// The modal: 400 ms accelerate-decelerate each way. The slide: 450 ms on Material's emphasized decelerate each way; the
// recording's cross-fade brings the incoming page in from 20 ms over 120 ms (its 30 fps frames: .04, .24, .45, .9 at
// 33, 67, 100 and 133 ms) as the outgoing one leaves.
inline constexpr u32 kUiTouchModalUs = 400'000, kUiTouchSlideUs = 450'000;
inline constexpr u32 kUiTouchSlideFadeDelayUs = 20'000, kUiTouchSlideFadeUs = 120'000;
inline constexpr float kUiTouchSlideShift = .1f;

// Discord's navigator (PhoenixRE.md §6): a stack push and its way back, the chat panel opening and closing (in
// microseconds); the covered page's shift (of the width) and black overlay at progress 1; the release speed (DIP/s)
// that settles a dragged transition by its direction, else past half way; and the scrim of the touch overlays that
// cover a page (the expression keyboard, the gallery).
inline constexpr u32 kUiTouchStackPushUs = 350'000, kUiTouchStackBackUs = 150'000, kUiTouchPanelOpenUs = 250'000,
                     kUiTouchPanelCloseUs = 200'000;
inline constexpr float kUiTouchStackShift = .3f, kUiTouchStackOverlay = .07f, kUiTouchStackFlingVelocity = 240;
inline constexpr float kUiTouchStackScrim = .3f;

// Home at rest (beside Home, the chat), `width` DIPs wide.
void touch_stack_reset(UiTouchStack*, float width) noexcept;
// At rest on `page` with no transition: a start on the screen the user left (account_image.hpp); Home beside the
// pages opens the chat.
void touch_stack_open(UiTouchStack*, UiTouchPage page) noexcept;
UiTouchShellLayout touch_stack_layout(const UiTouchStack&, const UiInsets& insets) noexcept;
// Where `page`'s pane space starts in a scene laid out for the stack: 0 for the front page, one width for the back
// one, two widths for any other (the settings scene places its list and its section so).
float touch_stack_pane_left(const UiTouchStack&, UiTouchPage page) noexcept;
UiTouchStackPose touch_stack_pose(const UiTouchStack&) noexcept;
// Pushes `page` over the top (the page it goes back to) or pops the top to it; false for any other. Beside Home the
// chat stands for Home, and You and Notifications push over the chat from any page beside Home.
bool touch_stack_go(UiTouchStack*, UiTouchPage page, u64 now_us) noexcept;
// A finger or predictive back takes the transition between the top and `page` (pushed over it or under it): it stops
// the transition where it is and touch_stack_hold moves it. False for any other page.
bool touch_stack_drag(UiTouchStack*, UiTouchPage page, u64 now_us) noexcept;
// Holds a dragged transition at `progress` in [0, 1] (1 shows the upper page).
void touch_stack_hold(UiTouchStack*, float progress, u64 now_us) noexcept;
// Lets a dragged transition go at velocity DIP/s (rightward positive, towards the lower page): faster than
// kUiTouchStackFlingVelocity it settles by its direction, else on the page past half way.
void touch_stack_release(UiTouchStack*, float velocity, u64 now_us) noexcept;
// Settles on the upper or the lower page from where the transition is (predictive back's cancel and invoke); a held
// transition settles on the panels' release curve, any other on the code's.
void touch_stack_settle(UiTouchStack*, bool upper, float velocity, u64 now_us) noexcept;
// The host's frame clock: advances the transition to the frame's presentation time (at rest the settled page becomes
// the top) and returns whether the host draws another frame, while it moves and once more on the step that brings it
// to rest. That frame lays out the pages that follow the stack in their rest pane spaces (the settings scene, which
// takes them in a drawn frame only), so a first tap hits them.
bool touch_stack_frame(UiTouchStack*, u64 now_us) noexcept;
// A tap on Home's channel list: `tapped` is the channel row under the finger (0 for none) and the selection went from
// `before` to `after`. Pushes the chat when the tap selected a channel or tapped the selected one again (its chat is
// one tap away even when it stays selected); false otherwise. Beside Home it brings the chat back from the shell page
// there.
bool touch_stack_open_channel(UiTouchStack*, u64 tapped, u64 before, u64 after, u64 now_us) noexcept;
// A tap on a content row of Home's list (the Server Guide, Channels & Roles) that `opened` its page, which the desktop
// shows in the chat's column: pushes the chat page, which holds that column on touch, with the chat's spring (back
// pops it, and the host closes the page then: touch_stack_left_chat). False otherwise.
bool touch_stack_open_page(UiTouchStack*, bool opened, u64 now_us) noexcept;
// Whether the stack, which last rested on `rested`, now rests on Home after the chat: a back or a swipe popped the
// chat. A swipe from Home that falls back rested on Home before. The host closes a page that a content row opened in
// the chat's place then, as Discord's pushed pages leave with their back.
bool touch_stack_left_chat(const UiTouchStack&, UiTouchPage rested) noexcept;
// Settings, or a settings surface (a dialog, a channel's or a server's settings), opened away from the stack (a sheet,
// a shortcut, a details page's gear): pushes the settings page over the page on top, which back returns to (`under`).
// A moving stack first ends where it was going. The host calls this before the surface's first layout and frame, so the
// push is its one entrance and no frame shows it at rest before the slide. False while the stack shows or brings the
// settings pages or search.
bool touch_stack_open_settings(UiTouchStack*, u64 now_us) noexcept;
// A settings section opened as such (the profile editor, Settings › Profiles, from Edit Profile too): pushes the
// section over the settings list, which comes to rest at once over the page on top when the stack stood on a shell
// page. False while the stack shows or brings a section, and over search. From the medium width class on, the section
// lies beside the list: this pushes the settings page only (touch_stack_open_settings).
bool touch_stack_open_section(UiTouchStack*, u64 now_us) noexcept;
// The pane a dialog with pages of its own (Notification Settings' channel pages, pushed as a section over its first
// page) lays its page out in now. At rest the top's. While the section slides in, the settings page holds the first
// page until the renderer holds the slide's copy of it (`copied`, the transition its copy holds:
// D3D11Renderer::stack_ghost_drawn), then the section holds the page pushed; while it slides out, the other way.
UiTouchPage touch_stack_dialog_pane(const UiTouchStack&, u32 copied) noexcept;
// Whether the settings scene in front takes the gestures (taps, a list's drags and flings, a slider's drag) and back,
// with a settings `surface` open: while the stack shows its settings pages.
bool touch_stack_settings_front(const UiTouchStack&, bool surface) noexcept;
// The host's search page: a full-window surface pushed over the settled top (Home, the chat, its details, ...) over the
// frozen shell (the renderer's backdrop); back pops it to that page. False while a page moves, over the settings pages
// and over search.
bool touch_stack_open_search(UiTouchStack*, u64 now_us) noexcept;
// A tap while a transition between shell pages settles (no finger holds it): when the page it settles on is under the
// finger and stands within kUiTouchStackInPlace DIPs of its place, the transition ends there at once, so the host lays
// that page out at rest and the tap reaches it (as Discord takes a tap on a page that is visibly in place). False
// otherwise, and over the settings pages: the stack drops taps while a page moves.
inline constexpr float kUiTouchStackInPlace = 8;
bool touch_stack_tap_settle(UiTouchStack*, float x) noexcept;

// What back does (MobileUI.md §1.2.2): close the sheet (the host does), else pop the top page (or settle a moving
// transition on its lower page), and at Home (beside Home, at the chat) leave it to the system (the app unregisters its
// back callback).
enum class UiTouchBack : u8 { sheet, page, system };
UiTouchBack touch_stack_back(UiTouchStack*, bool sheet, u64 now_us) noexcept;
// Whether back has something to do, so the app registers its back callback: an overlay shows (a sheet, a menu, the
// media viewer), or a page of the stack is pushed or moving.
bool touch_stack_can_go_back(const UiTouchStack&, bool overlay) noexcept;

// Whether `page` is on screen: the settled top at rest, and both pages a transition moves between (the chat's media
// plays only then).
bool touch_stack_shows(const UiTouchStack&, UiTouchPage page) noexcept;
// The text focus on a touch screen follows the page in front (as Discord's app does). The page in front is the settled
// top at rest and while a finger holds a transition (it may spring back), else the page that a settling transition
// goes to: a pop or a push moves it at its start.
UiTouchPage touch_stack_focus_page(const UiTouchStack&) noexcept;
struct UiTouchTextFocus {
    UiTouchPage page; // the page in front when a field last held the text input
    bool held;        // a text field held the text input
};
// Follows the text focus once a turn: `held` tells whether a text field holds the text input now. True when the field
// must let the focus go: its page left the front (a pop, or a push over it), a finger started to drag the pages (the
// swipe to Home, at the drag's start, as Discord's app), or the field lost the text input while its page stayed (a
// sheet without a field covers it). The host then clears the focus and hides the keyboard. When the page comes back,
// or a drag springs back, the keyboard comes back only after the user taps a field.
bool touch_text_focus_leaves(UiTouchTextFocus*, const UiTouchStack&, bool held) noexcept;
// The chat page owns its composer's state: the media sheet and the expression keyboard, the composer's popups (the
// autocomplete, the commands, the '+' menus, the edit menu), an edit in place and a recording (as Discord's chat screen
// owns them, it takes them along when it goes). The page in front is the focus page (touch_stack_focus_page), so a
// back, a swipe or a push away from the chat takes them at its start, a predictive back that was cancelled keeps them,
// and a channel picked beside the chat (the medium width class) takes them too.
struct UiTouchChatScope {
    bool shown;  // the chat was the page in front at the last look
    u64 channel;
};
// Follows the chat once a turn with the selected `channel`. True when the chat's state must go now: the chat left the
// front, or it stayed with another channel. The host closes it (follow_pages).
bool touch_chat_scope_leaves(UiTouchChatScope*, const UiTouchStack&, u64 channel) noexcept;
// What a tap lands on for a text field's own handling (the caret handle after a tap in the text): the view at the tap,
// before its click (the page at rest, or a moving stack, and whether an overlay shows). The click may open another
// view (a push of the search page, a sheet); then the click took the tap, and a field that now lies under the finger
// did not get it. Android shows a caret handle only after a tap in text.
struct UiTouchTapView {
    UiTouchPage page;
    bool moving, overlay;
};
UiTouchTapView touch_stack_tap_view(const UiTouchStack&, bool overlay) noexcept;
// The tap's click kept the view: the same page at rest and the same overlay. Only then does a field under the finger
// take the tap after the click.
bool touch_stack_tap_view_kept(UiTouchTapView before, UiTouchTapView after) noexcept;

// A gesture on the shell (MobileUI.md §2.3): back, the chat's name (the channel details), the bell (Notifications), a
// tap on the You Bar (You), the gear (Settings) and the horizontal swipes on a pushed page move the stack here, as does
// a leftward swipe on Home once a chat was shown (it brings that chat back, as Discord's mobile app does). The rest is
// the host's, at the point: a tap is a click and a long press a context menu (opened as a bottom sheet) on the
// ordinary routes, and the chat's search opens the search; on the You Bar a long press opens the account sheet
// (Settings from the avatar) and a horizontal swipe switches Home between the conversations and the current server.
// Over the settings pages taps and long presses are always clicks and context menus. A covered shell takes no gesture:
// a tap is the covering page's click and a long press its context menu, and nothing moves the stack.
enum class UiTouchShellActionKind : u8 { none, click, context_menu, search, accounts, settings, home_switch };
struct UiTouchShellAction {
    UiTouchShellActionKind kind;
    float x, y;
};
UiTouchShellAction touch_stack_gesture(UiTouchStack*, const UiScene&, const UiGestureEvent&, u64 now_us) noexcept;

// Window width classes (Material 3, MobileFeatures.md §4.2): compact below 600 DIP (the stack), medium to 839,
// expanded to 1199 and large from 1200 (Home beside the stack, with Settings as its list beside the section, as
// Discord's tablets show its mobile layout at every width).
enum class UiTouchWidthClass : u8 { compact, medium, expanded, large };
constexpr UiTouchWidthClass ui_touch_width_class(float width) noexcept {
    return width < 600    ? UiTouchWidthClass::compact
           : width < 840  ? UiTouchWidthClass::medium
           : width < 1200 ? UiTouchWidthClass::expanded
                          : UiTouchWidthClass::large;
}
// From medium on Home (the rail and its channel list) lies kUiTouchHome wide beside the stack's pages, which then move
// in the rest of the screen: the chat is their bottom page (back from it leaves the app).
inline constexpr float kUiTouchHome = 304;
constexpr float ui_touch_home(float width) noexcept {
    return ui_touch_width_class(width) != UiTouchWidthClass::compact ? kUiTouchHome : 0.f;
}
// The You page's card in the page `page` of a `width` DIP screen: beside Home (from medium on) a card centred in the
// page, at most 0.6 of the screen's width (Discord's YouScreen on tablets); on a phone the whole page.
constexpr UiRect ui_touch_you_card(UiRect page, float width) noexcept {
    const float inset = ui_touch_home(width) > 0 ? maximum(0.f, (page.right - page.left - width * .6f) * .5f) : 0.f;
    return {page.left + inset, page.top, page.right - inset, page.bottom};
}
// A new screen width. From medium on a section lies beside its list: the section page (at rest or brought in) becomes
// the list's; and Home lies beside the pages: a stack on Home (or leaving it) rests on the chat (or the page it brought
// in), and Settings and search over Home stand over the chat.
void touch_stack_resize(UiTouchStack*, float width) noexcept;

// A finger's vertical scroll of one list (the scroll host's bindings): the list follows the finger, a release flings
// it on Android's curve (UiFling), and a pull past either end stretches the list at that end (UiStretch) instead of
// moving it; a fling that reaches an end hands its speed to the stretch. A list with more content before its start
// (load_before: a message timeline with older history) loads it at the start instead of stretching.
struct UiTouchScroll {
    UiScrollBinding list; // the list a finger holds or a fling moves
    UiFling fling;
    UiStretch stretch;
    double start; // the fling's start, binding units past the list's origin
    bool held, flinging, end; // end: the list's end is stretched, else its start
    bool caught;              // a finger stopped the fling: its touch reaches no row
    // Asks `list` for the content before its start; true while it loads some (the host shows that it loads).
    bool (*load_before)(UiScrollBinding list) noexcept;
};
// A pan of either axis: pan_start stops a running fling where it is and, on a vertical pan, takes `list` (the list under
// the finger), pan moves it, pan_end flings it and cancel lets it go. A finger on a running fling stops it, and its
// touch's press, tap, long press or release is taken. False when the event is neither.
bool touch_scroll_gesture(UiTouchScroll*, UiScrollBinding list, const UiGestureEvent&, u64 now_us) noexcept;
// Whether a finger holds the list and `event` is its pan's move, end or cancel: the pan is the list's until it ends,
// wherever the finger goes. A surface over the list (a sheet takes what lies above it) that took the end of the pan
// left the list held and its stretch pulled for good.
bool touch_scroll_holds(const UiTouchScroll&, const UiGestureEvent&) noexcept;
// Advances the fling and the stretch's recede to now_us; false once both rest.
bool touch_scroll_step(UiTouchScroll*, u64 now_us) noexcept;
// A stretched list: its viewport, the stretched edge's y and the scale along y about it (DIPs); false at rest.
bool touch_scroll_stretch(const UiTouchScroll&, UiRect* viewport, float* edge, float* scale) noexcept;

// Discord's server rail popout (capture 54): one critically damped spring brings the card in and takes it out, its
// scrim (Discord's black 80%) at the spring's value, the card fading with it and growing from kUiTouchPopoutScaleFrom
// about its top-left corner.
inline constexpr UiSpringSpec kUiTouchPopoutSpring{1, 650};
inline constexpr float kUiTouchPopoutScaleFrom = .4f;
struct UiTouchPopout {
    UiSpring progress; // 0 out, 1 shown
    u32 opens;         // the popup scene's open of the card it moves (0: none)
};
// Steps to now the card of popup open `opens` (0: none); a new card comes in from one display frame (frame_us) ago.
// True while it moves.
bool touch_popout_step(UiTouchPopout*, u32 opens, u64 now_us, u32 frame_us) noexcept;
// Takes the card out (a tap outside it or on a row, back).
void touch_popout_close(UiTouchPopout*, u64 now_us) noexcept;
// Whether the card is out at rest: the host closes it.
inline bool touch_popout_out(const UiTouchPopout& popout) noexcept {
    return popout.progress.target == 0 && !popout.progress.active;
}

} // namespace maicord
