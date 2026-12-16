#pragma once
#include "../media/gif_favorites.hpp"
#include "surface_motion.hpp"
#include "maicord/app/shell/quick_switcher_controller.hpp"

#include "maicord/ui/widgets/button_keyboard.hpp"

#include "../chat/messages/delete.hpp"
#include "../media/image_viewer.hpp"
#include "../media/image_zoom.hpp"
#include "../chat/messages/reaction.hpp"
#include "../chat/messages/mutation_notice.hpp"

#include "maicord/app/account/account_host.hpp"
#include "maicord/app/settings/client_preferences.hpp"
#include "maicord/app/settings/client_preferences_writer.hpp"
#include "maicord/app/media/animation_visual_runtime.hpp"
#include "maicord/app/shell/frame_rate.hpp"
#include "maicord/app/guild/member_list_channel_binding.hpp"
#include "maicord/app/chat/messages/edit_runtime.hpp"
#include "maicord/app/chat/messages/event_pump.hpp"
#include "maicord/app/chat/messages/history_sync.hpp"
#include "maicord/app/media/message_media_controller.hpp"
#include "maicord/app/media/media_asset_failures.hpp"
#include "maicord/app/media/url_resolver.hpp"
#include "maicord/app/chat/messages/view_runtime.hpp"
#include "maicord/app/chat/messages/reaction_viewer_storage.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/auth/user_auth.hpp"
#include "maicord/ui/chat/composer/autocomplete.hpp"
#include "maicord/ui/chat/composer/spellcheck.hpp"
#include "maicord/ui/account/login_scene.hpp"
#include "maicord/ui/account/login_view.hpp"
#include "maicord/ui/chat/messages/action_bar.hpp"
#include "maicord/ui/chat/messages/text_selection.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "maicord/ui/chat/messages/context_controller.hpp"
#include "maicord/ui/widgets/qr_code.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/widgets/toast.hpp"
#include "maicord/ui/shell/navigation_scene.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"
#include "maicord/ui/guild/rail_scene.hpp"
#include "maicord/ui/layout/scrollbar.hpp"
#include "maicord/ui/text/secure_edit.hpp"
#include "maicord/ui/text/secure_text_store.hpp"
#include "maicord/ui/text/pointer_selection.hpp"
#include "maicord/ui/layout/scroll_host.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/chat/threads/header.hpp"
#include "maicord/app/chat/messages/reaction_viewer_controller.hpp"

namespace maicord {
struct D3D11Renderer;
}

namespace maicord::app_detail {

struct AccountUiRuntime;
struct ApplicationVideo;
struct ApplicationTooltip;
struct ApplicationAccountMenu;
struct ApplicationAccountLogout;
struct ApplicationSearch;
struct ApplicationPinnedMessages;
struct ApplicationMediaPicker;
struct ApplicationQuickSwitcher;
struct ApplicationMessageForward;
struct ApplicationDownloads;
struct ApplicationAttachments;
struct ApplicationProfile;
struct ApplicationTextForm;
struct ApplicationComposerTextInput;
struct ApplicationSettings;
struct ApplicationThemeEditor;
struct ApplicationFriends;
struct ApplicationReadState;
struct ApplicationScopedRead;
struct ApplicationNotifications;

inline constexpr u32 kAccountStopTimeoutMs = 5'000;
inline constexpr u32 kDefaultCaretBlinkMilliseconds = 530;
inline constexpr float kMinimumAccountMessageWidthDips = kUiShellMinimumMessageWidthDips;
inline constexpr float kMinimumLoginClientWidthDips = 560.0f;
inline constexpr float kMinimumClientHeightDips = 480.0f;
inline constexpr u32 kUiRebuildRetryMinimumMilliseconds = 100;
inline constexpr u32 kUiRebuildRetryMaximumMilliseconds = 1'600;
// A new layout builds its text at once until the build failed this many times in a row. After that it waits for
// the retry time like every other build.
inline constexpr u32 kUiRebuildLayoutAttempts = 4;
// A failure that repeats writes its log lines at the 1st, 2nd, 4th, 8th... time: the log file has a size limit.
constexpr bool failure_log_due(u32 count) noexcept { return (count & (count - 1u)) == 0; }
inline constexpr u32 kRemoteAuthRetryMinimumMs = 1'500;
inline constexpr u32 kRemoteAuthRetryMaximumMs = 30'000;
inline constexpr u32 kWebAuthnStructuralCapacity = 4 * 1024;
inline constexpr u32 kGuildRailRowCapacity = 192;
inline constexpr u32 kInitialVirtualRowCapacity = 32;
// Root, top spacer, rows, the trailing "Add a server" button and the plugin tiles at both ends.
inline constexpr u32 kGuildRailWidgetCapacity = kGuildRailRowCapacity + 3 + 2 * kGuildRailPluginTiles;
inline constexpr u32 kGuildRailInitialWidgetCapacity = 32;
inline constexpr u32 kShellNavigationRowCapacity = 192;
inline constexpr u32 kShellNavigationWidgetCapacity = kShellNavigationRowCapacity * 4 + 2;
inline constexpr u32 kShellNavigationInitialWidgetCapacity = 128;
inline constexpr u32 kMessageSceneRowCapacity = 192;
inline constexpr u32 kMessageSceneWidgetCapacity =
    kMessageSceneRowCapacity * kMessageSceneWidgetsPerRow + 1;
// A tall window's worth of rows; the storage grows to kMessageSceneWidgetCapacity on demand.
inline constexpr u32 kMessageSceneInitialWidgetCapacity = 48 * kMessageSceneBaseWidgetsPerRow + 1;
inline constexpr u32 kMemberListRowCapacity = 128;
inline constexpr u32 kMemberListWidgetCapacity = 1 + kMemberListRowCapacity * kMemberListWidgetsPerRow;
inline constexpr u32 kMemberListInitialWidgetCapacity = 128;
// Menus, autocomplete and pickers share one bounded popup bank. It holds the longest lists the owners build (Server
// Settings' channel and member pickers and a trait's emoji picker, up to 512 rows); a longer list does not open.
inline constexpr u32 kPopupItemCapacity = 512;
inline constexpr u32 kPopupWidgetCapacity = 2 + kPopupItemCapacity * kPopupWidgetsPerItem;
inline constexpr u32 kPopupInitialWidgetCapacity = 32;

static_assert(kMessageSceneWidgetCapacity <= kInvalidUiWidgetSlot);
static_assert(static_cast<u8>(user_auth_mfa_capability_totp) == static_cast<u8>(login_mfa_capability_totp));
static_assert(static_cast<u8>(user_auth_mfa_capability_sms) == static_cast<u8>(login_mfa_capability_sms));
static_assert(static_cast<u8>(user_auth_mfa_capability_backup) ==
              static_cast<u8>(login_mfa_capability_backup));
static_assert(static_cast<u8>(user_auth_mfa_capability_webauthn) ==
              static_cast<u8>(login_mfa_capability_webauthn));

enum class MessageHistoryRequestOwner : u8 {
    none,
    private_conversation,
    attachment_upload,
    typing,
    message_send,
    message_delete,
    message_edit,
    message_reaction,
    reaction_users,
    user_profile,
    commands,
    catchup,
    message_jump,
    attachment_refresh,
    media_url_refresh,
    older,
    friends,
    read_state_ack,
    message_search,
    media_catalog,
    frecency_settings,
    channel_overview,
    reply_refresh,
    pinned_messages,
    search_navigation,
    thread_actions,
    thread_browser,
    thread_creation,
    forum_post,
    scoped_read,
    poll,
    member_moderation,
    guild_invite,
    channel_prefetch,
    user_settings,
    account_settings,
    private_channel,
    guild_notification_settings,
    inbox_mentions,
    stream_preview,
    stage,
    message_components,
    invite_cards,
    soundboard,
    reaction_tooltip,
    dm_profile,
    startup_history,
    expression_card,
    interaction_data,
    game_lookup,
    test_mode,
    channel_follow,
#if defined(MAICORD_TOUCH_SHELL)
    private_preview,
    saved_messages,
#endif
    count,
};

enum class PopupOwnerKind : u8 {
    none,
    private_channel,
    private_notice,
    message,
    member,
    autocomplete,
    commands,
    attachments,
    composer_edit,
    friends,
    channel,
    guild,
    settings_choice,
    account_menu,
    notification_settings,
    stream,
    guild_folder, // Guild rail folder header (owner_id is the folder's own id).
    message_components, // An open message select menu (owner_id is the message).
    soundboard,         // The call bar's soundboard picker (owner_id is the channel).
    profile,
    hidden_channel,     // The read-only explanation of a locked channel (owner_id is the channel).
    tab,                // A title bar tab's menu (owner_id is its channel) or the list of every tab (zero).
    channel_follow,     // An announcement channel's Follow picker (owner_id is the channel).
#if defined(MAICORD_TOUCH_SHELL)
    for_later,
    forum_sheet, // A forum's Sort & View and tag filter sheets (chat/threads/browser.hpp; owner_id is the forum).
#endif
#if defined(__ANDROID__)
    call_route, // The call page's route sheet (android/call.cpp; owner_id is the call's channel).
    call_panel, // The voice panel's sheets: its controls' and its channel's (voice/call.cpp; owner_id is the channel).
#endif
};

enum class PaneResizeKind : u8 { none, channels, members };

enum class ScrollbarDragKind : u8 { none, messages, channels, members, popup };

enum PopupAction : u32 {
    popup_action_copy_member_name = 101,
    popup_action_copy_member_id,
    popup_action_close_dm,
    popup_action_private_notice_close,
    popup_action_private_notice_retry,
    popup_action_mark_channel_read,
    popup_action_copy_guild_id,
    popup_action_edit_channel,
    popup_action_mark_channel_unread,
    popup_action_retry_channel_unread,
    popup_action_browse_threads,
    popup_action_mark_scope_read,
    popup_action_retry_scope_read,
    popup_action_create_text_channel,
    popup_action_create_voice_channel,
    popup_action_private_add_people,
    popup_action_private_rename,
    popup_action_private_leave,
    popup_action_private_remove_member,
    popup_action_private_notice_dismiss,
    popup_action_private_call_join,
    popup_action_private_call_decline,
    popup_action_invite_people,
    popup_action_leave_guild,
    popup_action_folder_settings,
    popup_action_open_voice_chat,
    popup_action_guild_onboarding,
    popup_action_create_event,
    popup_action_private_accept_request,
    popup_action_private_ignore_request,
    popup_action_tab_close,
    popup_action_tab_close_others,
    popup_action_tab_close_right,
    popup_action_tab_open,
    // A conversation menu's Pin to top, Unpin, Move up and Move down, in this order.
    popup_action_conversation_pin,
    popup_action_conversation_unpin,
    popup_action_conversation_move_up,
    popup_action_conversation_move_down,
    popup_action_autocomplete_first = 1'000,
    popup_action_game_first = 1'100,
    // The list of every tab: one row per tab, in strip order.
    popup_action_tab_first = 1'200,
#if defined(__ANDROID__)
    // The call's route sheet: one row per route the system offers (android/call.cpp).
    popup_action_call_route_first = 1'300,
    // The voice panel's sheets (voice/call.cpp CallPanelRow): one action per row kind; participants' rows from
    // popup_action_call_member_first on, in tile order.
    popup_action_call_panel_first = 1'400,
    popup_action_call_member_first = 1'500,
#endif
};

struct LoginRuntime {
    SecureEdit login;
    SecureEdit password;
    SecureEdit mfa;
    SecureTextStore text_store;
    QrCode qr_code;
    char remote_user[kRemoteAuthMaximumUserPayloadBytes];
    LoginControl focus;
    LoginControl pointer_selection;
    LoginStatus status;
    LoginRemoteStatus remote_status;
    UserAuthMfaType mfa_type;
    u8 mfa_capabilities;
    bool initialized;
    bool visible;
    bool sms_requested;
    bool sms_sending;
    bool sms_failed;
    bool webauthn_attempted;
    bool mfa_list; // the phone's multi-factor step lists its methods (LoginView::mfa_list)
#if defined(__ANDROID__)
    // That list's radio choice (the step's method when the list opens), the capability its radio leaves while the
    // choice moves (0: at rest) and the move (kUiTouchSelectionMotion).
    UserAuthMfaType mfa_choice;
    u8 mfa_choice_from;
    UiMotionTransition mfa_choice_motion;
#endif
    bool backup_acknowledged;
    bool remote_active;
    bool qr_ready;
    u32 remote_user_bytes;
    u32 caret_blink_ms;
    u8 backup_acknowledgement_seconds;
    u8 remote_retry_attempt;
    u64 backup_acknowledgement_at_ms;
    u64 remote_restart_at_ms;
    // Server admission belongs to the login actor, not its replaceable worker.
    u64 auth_retry_at_ms;
    bool auth_retry_time_unknown;
    // Why the last answer failed, beyond its status (LoginView::notice).
    LoginNotice notice;
    u64 caret_blink_at_ms;
    bool caret_visible;
    bool reset_mode;
    bool reset_retry;
    u64 application_auth_epoch;
    u64 browser_launch_epoch;
    bool browser_return_to_qr;
    u64 webauthn_post_epoch;
    // Browser CAPTCHA bridge: generation is the explicit-click epoch.
    u64 captcha_generation;
    u64 captcha_launch_epoch;
    u64 captcha_deadline_ms;
    LoginCaptchaStatus captcha_status;
    bool captcha_submitted;
    bool password_revealed;
#if !defined(_WIN32)
    // The security-key ceremony the app itself drives on Linux (platform/desktop/webauthn.hpp): what the screen says
    // about it, and whether the key is waiting for a PIN typed into the code field (the ceremony answers it then).
    LoginSecurityKey security_key;
    bool security_key_pin;
#endif
};

struct Application {
    struct LoadTrace {
        i64 channel_started;
        u64 channel_epoch;
        bool shell_presented, history_ready, history_presented, members_presented, media_uploaded;
    } load_trace;
    ApplicationProfile* profile;
    ApplicationSettings* settings;
    ApplicationThemeEditor* theme_editor;
    u64 theme_editor_lifetime_serial;
    // Process-lifetime owner identity; a freed Settings address can be reused.
    u64 settings_lifetime_serial;
    // Process-lifetime menu scope; settings/model allocations may be recycled.
    u64 plugin_account_scope_serial;
    struct LocalPosterPresentation {
        void* instance;
        u64 profile, account_scope;
        bool pending;
    } local_poster_presentation;
    ApplicationFriends* friends;
    ApplicationReadState* read_state;
    ApplicationScopedRead* scoped_read;
    ApplicationNotifications* notifications;
    ApplicationVideo* video;
    ApplicationTooltip* tooltip;
    // The toast queue (toast.hpp); zero is empty.
    UiToastScene toasts;
    ApplicationAccountMenu* account_menu;
    ApplicationAccountLogout* account_logout;
    u64 account_logout_lifetime_serial;
    ApplicationSearch* search;
    ApplicationPinnedMessages* pinned_messages;
    ApplicationMediaPicker* media_picker;
    ApplicationQuickSwitcher* quick_switcher;
    ApplicationMessageForward* message_forward;
    ApplicationDownloads* downloads;
    u64 downloads_lifetime_serial;
    u32 downloads_held_key;
    bool downloads_pointer_tail;
    u64 message_forward_lifetime_serial;
    u32 message_forward_held_key;
    bool message_forward_pointer_tail;
    QuickSwitcherScope quick_switcher_recent_scope;
    u64 quick_switcher_recent_channels[kQuickSwitcherRecentMaximum];
    u64 quick_switcher_lifetime_serial;
    u32 quick_switcher_held_key;
    u8 quick_switcher_recent_count;
    ApplicationGifFavorites* gif_favorites;
    ApplicationSurfaceMotionOwner surface_motion;
    u64 media_picker_scope_serial, media_picker_item_serial;
    u64 video_lifetime_serial;
    u64 read_last_activity_ms;
    ClientPreferences preferences;
    ClientPreferencesWriter* preferences_writer;
    u64 preferences_request_revision;
    bool preferences_save_failed, preferences_save_pending;
    u32 settings_held_key;
    Window window;
    MessageViewRuntime message_view;
    MessageMediaController message_media;
    MediaAssetFailures media_failures;
#if defined(MAICORD_TOUCH_SHELL)
    // The custom emoji and flags of the rows the expression keyboard's latest fling lands on: the media pump fetches
    // them before they show (application_media_picker_fling).
    MediaAssetKey picker_landing_media[96];
    u32 picker_landing_media_count;
    // The custom emoji and flags a scroll of the expression keyboard showed before they loaded (it passed them first):
    // the media pump fetches them while the grid rests, so a scroll back finds them. `seen` holds a bit for each key
    // hash it took since the trail last emptied.
    MediaAssetKey picker_trail_media[256];
    u32 picker_trail_media_count;
    u64 picker_trail_seen[64];
    // The keyboard's grid moved at the last frame (a drag or a fling): its pictures load only where it shows.
    bool picker_grid_moving;
#endif
    // The renderer is a global of its own (state.cpp), so that state.hpp does not need renderer.hpp. A unit that
    // uses it includes that header. g_app.renderer has a fixed address.
    static D3D11Renderer renderer;
    MessageEventPump message_pump;
    MessageHistoryCatchup message_catchup;
    MessageHistoryOlder message_older;
    Clock clock;
    FrameRateCounter frame_rate;
    i64 process_start;
    u64 motion_clock_offset_ms;
    u64 frame_clock_watchdog_at_us;
    UiScrollHost scroll_host;
    // Active content surface; its logical row focus survives virtual rebuilds.
    // Managers live in Application. Popups temporarily retain this owner.
    UiWidgetManager* context_focus;
    UiButtonKeyboard button_keyboard;
    UiWidgetManager* button_pointer_owner;
    MemberListIdentityCache member_list_identity;
    MemberListSubscriptionRetry member_list_subscription;
    MemberListChannelMemory member_list_channels;
    ThreadMemberListSubscriptionRetry thread_member_list_subscription;
    u64 message_composer_caret_blink_at_ms;
    AccountHost account;
    LoginRuntime login;
    LoginScene login_scene;
    UiScene shell_scene;
    UiThreadHeader thread_header;
    GuildRailScene guild_rail_scene;
    UiVirtualRowStorageOwner guild_rail_rows;
    UiWidgetStorageOwner guild_rail_storage;
    ShellNavigationScene shell_navigation_scene;
    UiVirtualRowStorageOwner shell_navigation_rows;
    UiWidgetStorageOwner shell_navigation_storage;
    MessageScene message_scene;
    MessageActionBar message_action_bar;
    ReactionViewer reaction_viewer;
    ApplicationImageViewer image_viewer;
    ApplicationImageZoom image_zoom;
    ReactionViewerController reaction_viewer_controller;
    ReactionViewerStorage reaction_viewer_storage;
    UiWidgetStorageOwner message_scene_storage;
    MessageComposer message_composer;
    ApiRejection message_rejection;
    u64 message_rejection_channel_id;
    ApplicationMessageMutationNotice message_mutation_notice;
    MessageComposerScene message_composer_scene;
    MemberListScene member_list_scene;
    UiVirtualRowStorageOwner member_list_rows;
    UiWidgetStorageOwner member_list_storage;
    PopupScene popup_scene;
    MessageContextController message_context;
    ComposerAutocomplete composer_autocomplete;
    UiWidgetStorageOwner popup_storage;
    PopupOwnerKind popup_owner_kind;
    u32 composer_menu_revision;
    ComposerSpellcheck composer_spellcheck;
    u32 composer_menu_held_key;
    PaneResizeKind pane_resize;
    ScrollbarDragKind scrollbar_drag;
    float scrollbar_thumb_grab_offset;
    UiScrollbarPointer scrollbar_pointer;
    AccountUiRuntime* account_ui;
    ApplicationAttachments* attachments;
    ApplicationTextForm* text_form;
    ApplicationComposerTextInput* composer_text_input;
    u32 text_form_held_key;
    AnimationVisualRuntime animations;
    MessageHistoryRequestOwner message_history_request_owner;
    MessageHistoryRequestOwner details_request_owner;
    u64 primary_request_id;
    u64 details_request_id;
    // When the DM profile panel's fetch may next be admitted, and its shown
    // activity timers next tick (a visual deadline); zero: none.
    u64 dm_profile_wake_ms, dm_profile_clock_ms;
    AttachmentRefresh attachment_refresh;
    ReplyReferenceRefresh reply_refresh;
    MediaUrlResolver media_urls;
    MessageDeleteRequest message_delete;
    MessageEditRuntime message_edit;
    u64 pending_message_jump_channel_id;
    u64 pending_message_jump_message_id;
    // The timeline's text selection, the text it keeps for the copy, its channel and where the held drag last was
    // (client pixels) for the edge autoscroll.
    MessageTextSelectionRange message_text_selection;
    MessageTextSelectionText message_text_selection_text;
    u64 message_text_selection_channel;
    u64 message_text_selection_tick_ms;
    i32 message_text_selection_x;
    i32 message_text_selection_y;
    bool renderer_ready;
    bool frame_loop_active;
    bool frame_pending;
    bool pane_layout_pending;
    bool keyboard_focus_visible;
    bool first_present_recorded;
    bool frame_clock_timer_fallback;
    bool message_composer_pointer_selection;
    bool message_text_pointer_selection;
    bool member_pane_visible;
    // The previous session's shell is on screen and READY has not replaced it
    // yet (application_startup_shell.hpp): no sends, read acknowledgements or
    // member requests.
    bool startup_shell_provisional;
    float channel_pane_width;
    float member_pane_width;
    // Width when the active splitter drag began (Escape restores it).
    float pane_resize_origin_width;
    // A finished splitter drag changed a width; Settings persists it once.
    bool pane_widths_persist_pending;
    // Multi-click state shared by every text surface; the per-surface unit
    // keeps word/line drags anchored to the originally selected unit.
    UiClickTracker click_tracker;
    UiTextPointerSelection composer_pointer_unit;
    UiTextPointerSelection message_text_pointer_unit;
    u32 frame_clock_timeouts;
    u32 presentation_failures;
    // The time of the next attempt after a rejected frame (application_frame_retry_schedule). Zero: no wait.
    u64 presentation_retry_at_ms;
};

extern Application g_app;

// Microseconds since process start on the application clock.
inline u64 application_now_us() noexcept {
    return clock_microseconds(g_app.clock, g_app.process_start, clock_now());
}
// The clock transitions sample: application_now_us in milliseconds, moved into the epoch of
// clock_monotonic_milliseconds (which steps every 16 ms on Windows) and never behind it, so it mixes with its deadlines.
// One copy: each call site is a direct call.
__declspec(noinline) inline u64 application_motion_now_ms() noexcept {
    const u64 now = application_now_us() / 1000, tick = clock_monotonic_milliseconds();
    if (tick > now + g_app.motion_clock_offset_ms) g_app.motion_clock_offset_ms = tick - now;
    return now + g_app.motion_clock_offset_ms;
}

// Resident timeline record of a message, or null.
inline const MessageRecord* application_message_record(u64 id) noexcept {
    const auto found = message_store_find(g_app.message_view.store, id);
    return found.ok() ? message_store_resolve(g_app.message_view.store, found.handle) : nullptr;
}

// Scope key of the active account: the plugin scope serial, else the profile id.
inline u64 application_account_scope() noexcept {
    return g_app.plugin_account_scope_serial ? g_app.plugin_account_scope_serial
                                             : g_app.account.status.profile_id;
}

// The signed-in account UI can issue requests.
inline bool application_account_available() noexcept {
    return g_app.account_ui && !g_app.login.visible && g_app.account.status.running;
}
// The account module runs a ready Gateway session.
inline bool application_account_connected() noexcept {
    return g_app.account.instance && g_app.account.status.running;
}

// The caret's blink interval as the system sets it (INFINITE when it does not blink).
__declspec(noinline) inline u32 application_caret_blink_ms() noexcept {
    return platform_settings_read().caret_blink_ms;
}
// The next blink of a caret that blinks now (zero when it does not blink).
__declspec(noinline) inline u64 application_caret_blink_deadline(u64 now) noexcept {
    const u32 interval = application_caret_blink_ms();
    return interval && interval != kInfiniteWaitMilliseconds ? deadline_after(now, interval) : 0;
}

// The computer's reduced-motion setting (Windows' client-area animation) as the surface-motion owner cached it,
// refreshed on WM_SETTINGCHANGE.
inline bool application_system_reduced_motion() noexcept {
    const auto& motion = g_app.surface_motion;
    return motion.system_preference_cached && !motion.client_area_animation;
}
// Reduced motion (Settings > Accessibility): the user's switch, or the computer's setting while "Sync with computer
// setting" is on. Read this instead of querying the system per frame.
bool application_reduced_motion() noexcept;
// The saturation (0..1) user colours (role colours, profile and server colours) are drawn at: Accessibility's
// Saturation when "Apply saturation setting to custom colors" is on, else 1.
inline float application_user_color_saturation() noexcept {
    const auto& preferences = g_app.preferences;
    return preferences.desaturate_user_colors ? static_cast<float>(100 - preferences.desaturation) / 100.f : 1.f;
}
// Appearance > Server list: the server rail runs along the top of the window (the desktop's choice; a touch screen
// keeps its rail).
inline bool application_server_list_top() noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return false;
#else
    return g_app.preferences.server_list_top;
#endif
}
// The DPI the interface lays out and draws at: the window's, scaled by Accessibility's Zoom level.
inline u32 application_zoomed_dpi(u32 window_dpi) noexcept {
    const u32 zoom = g_app.preferences.zoom ? g_app.preferences.zoom : 100;
    return (window_dpi ? window_dpi : 96) * zoom / 100;
}

const Theme& application_theme() noexcept;
// Publishes the built-in theme again if the preferences' theme or gradient changed; each writer of them calls it.
void application_theme_follow_preferences() noexcept;
bool application_refresh_theme_consumers(bool typography_changed, bool geometry_changed) noexcept;
bool application_synchronize_theme_consumers() noexcept;

// UI-thread only. Worker completions reach this through the main event pump.
bool application_request_frame() noexcept;
// Drops the retained presentation and schedules a frame.
void application_repaint() noexcept;

}
