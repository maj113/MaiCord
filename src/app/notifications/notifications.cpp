#include "taskbar_attention.hpp"
#include "../shell/window_state.hpp"
#include "desktop.hpp"
#include "notifications.hpp"
#include "maicord/core/os_text.hpp"
#include "maicord/core/module.hpp"
#include "../shell/state.hpp"
#include "../settings/streamer_mode.hpp"
#include "../settings/user_settings.hpp"
#include "../account/user_actions.hpp"
#include "../voice/voice.hpp"
#include "../account/friends.hpp"
#include "../media/media.hpp"
#include "../shell/content_input.hpp"
#include "maicord/platform/desktop/notifications.hpp"
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
#include "../android/in_app_notice.hpp"
#endif
#include "maicord/platform/desktop/notification_identity.hpp"
#include "maicord/platform/desktop/system_tray.hpp"
#include "maicord/platform/desktop/clipboard_image.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/os/file.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/model/notifications/desktop_notification_queue.hpp"
#include "maicord/model/notifications/sound_admission.hpp"
#include "maicord/app/notifications/sound_assets.hpp"
#include "maicord/app/voice/connection_sound.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/model/chat/game_store.hpp"
#include "../account/account_ui_runtime.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/app/gateway/client.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#if defined(__ANDROID__) || defined(MAICORD_NOTIFICATIONS_ANDROID)
#include "maicord/app/plugins/pipeline.hpp"
#include "../account/application_account_switch.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/model/chat/asset_hash.hpp"
#include "maicord/protocol/gateway/reaction_events.hpp"
#include "maicord/protocol/user/relationships.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/guild/icon_media.hpp"
#include "maicord/ui/shell/text_presentation.hpp"
#endif

namespace maicord::app_detail {
namespace {
constexpr wchar_t app_id[] = L"MaiCord.Desktop";
constexpr wchar_t identity_nonce[] = L"MaiCordDesktopIdentityV1";
constexpr GUID activator_id{0x92c1a487,0x6a5e,0x4a7c,{0x9c,0xcb,0x72,0xcf,0xee,0xa8,0x26,0x38}};
// A row for each server the account can be in and one for its private channels: READY publishes the settings of its
// servers only (gateway_client_publish_notification_snapshot), not those of the servers the account left.
constexpr u32 guild_capacity = kChatStateGuildCapacity + 1;
constexpr u32 channel_capacity = kChatStateChannelCapacity;
struct Scope { u64 id, guild; u32 flags, known_gates, gates; };
struct Identity {
    wchar_t executable[1024], icon[1024];
    u32 icon_units;
    NotificationIdentityConfig config;
};
struct Display {
    DesktopNotificationQueue queue;
    DesktopNotificationQueueRow rows[kDesktopNotificationQueueRows];
    char bytes[kDesktopNotificationQueueBytes], scratch[kDesktopNotificationQueueItemBytes];
};
constexpr u32 projected_maximum_bytes=256+1024;
bool identity_paths(Identity& i) noexcept {
    const u32 n = application_desktop_registration_executable(i.executable,1024).count;
    if(!n) return false;
#if defined(__ANDROID__)
    // Android's notifications carry the app's own icon (ApplicationInfo.icon): the identity names no picture.
    i.icon_units = 0;
    i.icon[0] = 0;
    constexpr bool icon_present = false;
#else
    // Toast app icon: MaiCord's mark as a PNG beside the profile data. It is
    // named in the registry only while the file exists; setup writes it.
    const DataPathResult icon_path = data_path(i.icon,1024,L"notification-icon.png");
    i.icon_units = icon_path.length;
    if(!icon_path.ok()) i.icon[0] = 0;
    FileKind icon{};
    const bool icon_present = i.icon_units && file_path_kind(i.icon, &icon) && icon != FileKind::directory;
#endif
    i.config={{app_id,sizeof(app_id)/sizeof(wchar_t)-1},activator_id,{i.executable,n},{L"MaiCord",7},
        {i.icon,icon_present?i.icon_units:0},{identity_nonce,sizeof(identity_nonce)/sizeof(wchar_t)-1}};
    return true;
}
// Writes the tray/taskbar mark in the current theme's colours and names it in
// the identity. On failure the identity keeps Windows' generic icon. Android writes none (identity_paths).
inline void prepare_icon(Identity& i) noexcept {
    reset_value(&i.config.icon_path);
#if !defined(__ANDROID__)
    if(!i.icon_units) return;
    constexpr u32 extent = kTrayIconMaximumExtent, pixels_bytes = extent*extent*4;
    const u64 png_bytes = clipboard_image_png_bytes(extent,extent);
    auto* memory = commit_pages<u8>(pixels_bytes*2+static_cast<SIZE_T>(png_bytes));
    if(!memory) return;
    const TrayIconPalette palette = application_tray_palette();
    auto* argb = reinterpret_cast<u32*>(memory);
    u8* rgba = memory+pixels_bytes;
    bool written = tray_icon_render(TrayIconState::normal,0,palette,extent,{argb,extent*extent});
    for(u32 p=0;written && p<extent*extent;++p) {
        rgba[p*4]=static_cast<u8>(argb[p]>>16); rgba[p*4+1]=static_cast<u8>(argb[p]>>8);
        rgba[p*4+2]=static_cast<u8>(argb[p]); rgba[p*4+3]=static_cast<u8>(argb[p]>>24);
    }
    written = written && clipboard_image_encode_png(rgba,extent,extent,extent*4,{rgba+pixels_bytes,static_cast<u32>(png_bytes)})==png_bytes;
    if(written) {
        data_path(i.icon,1024,L"notification-icon.png",true);
        written = file_write_new(i.icon,rgba+pixels_bytes,static_cast<u32>(png_bytes));
        if(!written) file_remove(i.icon);
    }
    pages_release(memory);
    if(written) i.config.icon_path={i.icon,i.icon_units};
#endif
}
// Enrolls or repairs the registry identity. COM is not needed: the identity
// is registry-only.
NotificationIdentityResult enroll(Identity& i) noexcept {
    prepare_icon(i);
    return notification_identity_create(i.config);
}
}
#if defined(__ANDROID__) && !defined(MAICORD_NOTIFICATIONS_ANDROID)
#define MAICORD_NOTIFICATIONS_ANDROID
#endif
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
constexpr bool kDeferShow=true;
#else
constexpr bool kDeferShow=false;
#endif
struct ApplicationNotifications {
    MessageNotificationStore settings;
    MessageNotificationGlobal global;
    StableStorage banks[3], staging, guild_scopes, channel_scopes; // banks: the settings' guilds, overrides, threads
    DesktopNotifications native;
    NotificationAudio audio;
    NotificationSoundAssetBank sound_assets;
    NotificationSoundThrottle sound_throttle;
    DesktopNotificationActivation pending;
    u64 seen[256]; // The last MESSAGE_CREATE IDs (nonzero; a message ID is unique across channels).
    Display* display;
    u64 generation;
    u64 profile, audio_epoch, audio_failures_logged, selected, create_sequence;
    // Toast withdrawals deferred out of sent window messages (WM_ACTIVATE):
    // COM cannot call out during an input-synchronous call.
    u64 deferred_removals[4];
    u32 deferred_removal_count;
    u32 seen_next, guild_scope_count, channel_scope_count, os_setting, global_known_gates, global_gates;
    // The READY snapshot's entries that the store could not take (its capacity), for the snapshot's drop line.
    u32 snapshot_lost;
    // audio_preference: message sounds are on. voice_sounds: voice connection sounds are on. The audio worker is on
    // while either one is. display_deferred: the queue's head waits for the platform's wake (deferred Show).
    // unread_settings: the account's USE_NEW_NOTIFICATIONS (application_notifications_unread_settings).
    bool live, ready, snapshot, snapshot_failed, enrolled, focused, has_create_sequence, snapshot_partial, work_pending,
        backpressured, audio_backpressured, audio_failed, audio_preference, voice_sounds, mention_on_all, display_deferred,
        unread_settings;
#if defined(__ANDROID__)
    // Enable Notifications asked for the permission (application_notifications_ask); the answer's wake reads Android's
    // setting again.
    bool asked;
#endif
    Utf8View status;
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
    // The last notifications admitted, by their message (a reaction's: the message reacted to; a friend request's:
    // the user): who they are from (the in-app notification's avatar) and their kind (Android's channel; a message's
    // mention by the read badge's rule).
    struct Admitted { u64 message, user; DesktopNotificationKind kind; } admitted[kDesktopNotificationQueueRows];
    u32 admitted_next;
    // Another account's tapped notification, opened once the switch to that account is done (follow_switch), and
    // whether that switch began. keep_shown: the account stops for a switch, whose shown notifications stay (as
    // Discord's do): a tap on one switches back.
    DesktopNotificationActivation switch_target;
    bool switch_started, keep_shown;
#endif
#if defined(MAICORD_ACCOUNT_IMAGE)
    // The settings came from the account image (application_notifications_restore_image) for `profile`'s next session,
    // whose RESUMED arms the owner; a READY or the account's stop ends them.
    bool restored;
#endif
};
namespace {
// A channel the user sees: listed, with View Channel.
bool viewable(const ChatStateStore& state,const ChannelRecord* channel) noexcept {
    return channel && chat_state_store_channel_visible(state,*channel) && (channel->actions&channel_action_view);
}
bool local_dnd(const Application& a) noexcept {
    if(!a.account.instance) return false;
    const auto snapshot=account_module_self_status_snapshot(a.account.instance);
    return snapshot.authoritative && snapshot.status==GatewayUserStatus::dnd;
}
bool popup_sink(const Application& a,const ApplicationNotifications& n) noexcept {
    return a.preferences.desktop_enabled && n.enrolled;
}
bool focused() noexcept { return application_window_focused(); }
bool audio_sink(const ApplicationNotifications& n) noexcept {
    return n.audio.initialized && !n.audio_failed;
}
bool audio_capacity(const ApplicationNotifications& n,u32 needed) noexcept {
    if(!audio_sink(n)) return false;
    return notification_audio_can_accept(&n.audio,needed);
}
void audio_error(ApplicationNotifications& n,NotificationAudioResult result) noexcept {
    if(result.ok()) return;
    LogEvent("audio_failed").field("error",static_cast<u64>(result.error)).error("native_error",static_cast<u32>(result.native_error)).write(LogLevel::warning,"notifications");
    // Terminal backend/launch failures disable only audio, never the Gateway.
    n.audio_failed=true;
    notification_sound_throttle_cancel(&n.sound_throttle);
}
void audio_observe(ApplicationNotifications& n) noexcept {
    if(!audio_sink(n)) return;
    // The status read takes the audio thread's lock: ask first, with no lock, if it has news.
    if(!notification_audio_status_pending(&n.audio)) return;
    const auto state=notification_audio_status(&n.audio);
    // A request can fail on the worker after submit accepted it.
    if(state.failed>n.audio_failures_logged) {
        n.audio_failures_logged=state.failed;
        LogEvent("audio_worker_failed").field("error",static_cast<u64>(state.error)).error("native_error",static_cast<u32>(state.native_error)).write(LogLevel::warning,"notifications");
    }
    if(state.worker_exited || state.stopping) audio_error(n,{NotificationAudioError::stopped,state.native_error});
}
void audio_reset(ApplicationNotifications& n,bool enabled) noexcept {
    ++n.audio_epoch;
    notification_sound_throttle_generation(&n.sound_throttle,n.audio_epoch);
    // A failed enqueue must not bypass cancellation of earlier voices.
    // Worker exit/stopping may reject this reset, but PCM stays attached until join.
    if(n.audio.initialized) audio_error(n,notification_audio_reset(&n.audio,n.audio_epoch,enabled && !n.audio_failed));
}
void audio_preferences(Application& a,ApplicationNotifications& n) noexcept {
    notification_sound_assets_volume(&n.sound_assets,a.preferences.output_volume);
    if(n.audio_preference!=a.preferences.message_sounds_enabled) {
        n.audio_preference=a.preferences.message_sounds_enabled;
        audio_reset(n,(n.audio_preference || n.voice_sounds) && n.profile!=0);
    }
}
NotificationAudioResult audio_submit(ApplicationNotifications& n,const NotificationAudioRequest& request) noexcept {
    return notification_audio_submit(&n.audio,request);
}
void sound_submit(ApplicationNotifications& n,u32 id,u64 epoch) noexcept {
    if constexpr(!kNotificationMessageAlerts) return;
    // Streamer Mode's "Disable all sound effects".
    if(!id || epoch!=n.audio_epoch || !n.audio_preference || application_streamer_disable_sounds() || !audio_sink(n)) return;
    if(id!=1 && id!=2) return;
    // The id is the sound bank's clip: 1 the ordinary alert, 2 the alert for the selected channel.
    const NotificationAudioRequest request{epoch,id,.4f,{}};
    const auto result=audio_submit(n,request);
    if(!result.ok()) audio_error(n,result);
}
void sound_throttled(ApplicationNotifications& n,u32 id,u64 epoch) noexcept {
    if(!id || epoch!=n.audio_epoch || !n.audio_preference || !audio_sink(n)) return;
    const auto invocation=notification_sound_throttle_request(&n.sound_throttle,clock_monotonic_milliseconds(),
        {epoch,id==2?NotificationSoundKind::message3:NotificationSoundKind::message1});
    if(invocation.invoke) sound_submit(n,invocation.request.kind==NotificationSoundKind::message3?2:1,invocation.request.generation);
}
Display* ensure_display(ApplicationNotifications& n) noexcept {
    if(n.display) return n.display;
    auto* display=commit_pages<Display>();
    if(!display) return nullptr;
    desktop_notification_queue_initialize(&display->queue,{display->rows,kDesktopNotificationQueueRows},
        {display->bytes,kDesktopNotificationQueueBytes},{display->scratch,kDesktopNotificationQueueItemBytes});
    desktop_notification_queue_reset(&display->queue,n.profile,n.generation);
    n.display=display; return display;
}
void purge_display(ApplicationNotifications& n) noexcept {
    if(n.display) desktop_notification_queue_purge_all(&n.display->queue);
}
void reset_ingress(ApplicationNotifications& n) noexcept {
    n.backpressured=n.audio_backpressured=false;
    n.guild_scope_count=n.channel_scope_count=n.seen_next=0;
    n.create_sequence=0; n.has_create_sequence=false;
    clear_bytes(n.seen,sizeof(n.seen));
}
Waker wake_target(const Application& a) noexcept {
    return a.window?Waker{window_surface_native(a.window),wake_notifications}:Waker{};
}
// entries: malformed entries the Gateway dropped. refused: entries the settings store did not take (its capacity).
void log_lost(u32 entries,u32 refused,u32 overrides,u32 values) noexcept {
    if(!(entries|refused|overrides|values)) return;
    LogEvent line("user_guild_settings_dropped");
    line.field("entries",entries).field("refused",refused).field("overrides",overrides).field("values",values);
    log_write(LogLevel::warning,"notifications",line.text);
}
void post_continuation(Application& a,ApplicationNotifications& n) noexcept {
    n.work_pending=true;
    if(a.window) window_post(wake_target(a),0,0);
}
void release_storage(ApplicationNotifications& n) noexcept {
    for(auto& bank:n.banks) stable_storage_release(&bank);
    stable_storage_release(&n.staging);
    stable_storage_release(&n.guild_scopes); stable_storage_release(&n.channel_scopes);
}
ApplicationNotifications* ensure(Application* a) noexcept {
    if(a->notifications) return a->notifications;
    auto* n = commit_pages<ApplicationNotifications>();
    if(!n) return nullptr;
    if(!stable_storage_initialize(&n->banks[0],guild_capacity,0,sizeof(MessageNotificationGuildSetting)) ||
       !stable_storage_initialize(&n->banks[1],channel_capacity,0,sizeof(MessageNotificationOverride)) ||
       !stable_storage_initialize(&n->banks[2],channel_capacity,0,sizeof(MessageNotificationThreadSetting)) ||
       !stable_storage_initialize(&n->staging,channel_capacity,0,sizeof(MessageNotificationOverride)) ||
       !stable_storage_initialize(&n->guild_scopes,guild_capacity,0,sizeof(Scope)) ||
       !stable_storage_initialize(&n->channel_scopes,channel_capacity,0,sizeof(Scope))) {
        release_storage(*n); pages_release(n); return nullptr;
    }
    message_notifications_initialize(&n->settings,
        {stable_storage_data<MessageNotificationGuildSetting>(n->banks[0]),guild_capacity},
        {stable_storage_data<MessageNotificationOverride>(n->banks[1]),channel_capacity},
        {stable_storage_data<MessageNotificationThreadSetting>(n->banks[2]),channel_capacity},n->banks);
    n->audio_epoch=1; n->audio_preference=a->preferences.message_sounds_enabled;
    n->sound_assets.module=module_image();
    // VirtualAlloc zeroes storage; it does not run default member initializers.
    notification_sound_assets_volume(&n->sound_assets,a->preferences.output_volume);
    const NotificationAudioConfig audio_config{notification_sound_asset_resolve,&n->sound_assets,
        wake_target(*a),1,n->audio_preference,notification_sound_asset_gain};
    if(!notification_audio_initialize(&n->audio,audio_config).ok()) {
        release_storage(*n); pages_release(n); return nullptr;
    }
    notification_sound_throttle_generation(&n->sound_throttle,n->audio_epoch);
    n->status=MAICORD_OS_TEXT3("Desktop notifications aren't set up yet. Select Set up to turn them on.",
                               "Desktop notifications aren't set up yet. Select Set up to turn them on.",
                               "Notifications aren't set up yet. Select Set up to turn them on.");
    a->notifications=n;
    return n;
}
Scope* find_scope(StableStorage& storage,u32 count,u64 id) noexcept {
    auto* rows=stable_storage_data<Scope>(storage);
    for(u32 i=0;i<count;++i) if(rows[i].id==id) return rows+i;
    return nullptr;
}
bool scope_apply(StableStorage& storage,u32& count,u64 id,u64 guild,u32 flags,u32 known,u32 gates) noexcept {
    auto* row=find_scope(storage,count,id);
    if(!row) {
        if(!stable_storage_reserve(&storage,count+1)) return false;
        row=stable_storage_data<Scope>(storage)+count++; *row={id,guild,0,0,0};
    }
    if(flags&gateway_notification_guild_default_known)
        row->flags=(row->flags&~(gateway_notification_guild_default_known|gateway_notification_guild_default_mentions))|flags;
    else row->flags|=flags;
    row->gates=(row->gates&~known)|gates;
    row->known_gates|=known;
    return true;
}
void scope_remove(StableStorage& storage,u32& count,u64 id) noexcept {
    auto* rows=stable_storage_data<Scope>(storage);
    for(u32 i=0;i<count;++i) if(rows[i].id==id) { rows[i]=rows[--count]; return; }
}
inline void scope_remove_guild(StableStorage& storage,u32& count,u64 guild) noexcept {
    auto* rows=stable_storage_data<Scope>(storage);
    u32 kept{};
    for(u32 i=0;i<count;++i) if(rows[i].guild!=guild) rows[kept++]=rows[i];
    count=kept;
}
void forget_age_gate(Scope& scope) noexcept {
    scope.known_gates&=~notification_gate_age_access;
    scope.flags&=~gateway_notification_channel_age_baseline_complete;
}
void scope_admission_failed(ApplicationNotifications& n,u64 guild) noexcept {
    // Direct message metadata lives in its channel scope; the user's DM
    // settings stay known.
    if(!guild) return;
    message_notifications_mark_incomplete(&n.settings,guild);
    if(auto* scope=find_scope(n.guild_scopes,n.guild_scope_count,guild)) forget_age_gate(*scope);
}
void transport_error(ApplicationNotifications& n,DesktopNotificationResult result) noexcept {
    if(result.ok()) return;
    n.status=MAICORD_OS_TEXT3("Windows could not deliver desktop notifications. Check notification settings.",
                              "Your desktop could not deliver notifications. Check notification settings.",
                              "Android could not deliver notifications. Check notification settings.");
    log_u64(LogLevel::warning,"notifications","native_error",result.native_error);
}
} // namespace
Utf8View application_notification_entity(void* context,MessageMarkdownEntityKind kind,u64 id) noexcept {
    const auto& scope=*static_cast<const NotificationEntityScope*>(context);
    auto& a=*scope.app;
    if(!a.account_ui) return {};
    auto& ui=*a.account_ui;
    if(kind==MessageMarkdownEntityKind::user) {
        const auto* user=user_store_find(ui.user_store,id);
        return user?user_store_name(ui.user_store,*user):Utf8View{};
    }
    if(kind==MessageMarkdownEntityKind::channel) {
        const auto* channel=chat_state_store_find_channel(ui.chat_state,id);
        return channel?chat_state_store_channel_name(ui.chat_state,*channel):Utf8View{};
    }
    if(kind==MessageMarkdownEntityKind::game&&a.renderer.game_store) return game_store_name(*a.renderer.game_store,id);
    if(kind==MessageMarkdownEntityKind::role) {
        const auto* role=chat_state_store_find_role(ui.chat_state,scope.guild_id,id);
        return role?chat_state_store_role_name(ui.chat_state,*role):Utf8View{};
    }
    return {};
}
namespace {
bool contains_nul(Utf8View text) noexcept { for(u32 i=0;i<text.bytes;++i) if(!text.data[i]) return true; return false; }
Utf8View preview(Application& a,u64 guild_id,Utf8View source,char* output,u32 capacity) noexcept {
    if(contains_nul(source)) return {};
    if(!source.bytes) return utf8_literal("New message");
    // The initial text is limited to a short message. Oversized or malformed
    // previews use a placeholder label, never a raw or truncated spoiler body.
    if(source.bytes>768) return utf8_literal("New message");
    char text[1024]; u32 styles[1024]; TextStyleSpan spans[64];
    NotificationEntityScope scope{&a,guild_id};
    MessageMarkdownOptions options{}; options.context=&scope; options.resolve_entity=application_notification_entity;
    const auto parsed=message_markdown_parse(source,{text,1024},{styles,1024},{spans,64},options,{});
    if(!parsed.ok()) return utf8_literal("New message");
    u32 used{}; bool hidden=false;
    static constexpr char redacted[]="[Spoiler]";
    for(u32 i=0;i<parsed.text.bytes;++i) {
        if(styles[i]&text_style_spoiler) {
            if(!hidden) { if(used+sizeof(redacted)-1>capacity) return utf8_literal("New message"); copy_bytes(output+used,redacted,sizeof(redacted)-1); used+=sizeof(redacted)-1; }
            hidden=true; continue;
        }
        hidden=false;
        if(used==capacity) return utf8_literal("New message");
        output[used++]=text[i];
    }
    return {output,used};
}
// Discord's text-to-speech messages: a /tts message in the channel being read while "Allow playback and usage of
// /tts command" is on, and with "Speak all messages out loud" others' messages there or everywhere; never while
// deafened, from a blocked or ignored user, or in a muted channel. Reads "{name} said {text}" (a reply:
// "{name} replied to {name} {text}") as the official client does: mentions, channels and emoji as their names, each
// spoiler as the word "Spoiler", a link as its domain, and the line cut to 200 characters at the last space. The
// replied-to author is named by their server nickname, else by their name, and only when the reply carries the
// referenced message.
constexpr u32 kSpeechCharacters = 200;
// A link's spoken form: its host without "www.", empty when it has none.
inline Utf8View link_domain(Utf8View text,u32 at,u32* end) noexcept {
    u32 i=at;
    while(i<text.bytes&&text.data[i]!=' '&&text.data[i]!='\n'&&text.data[i]!='\t') ++i;
    *end=i;
    u32 host=at+(text.data[at+4]=='s'?8u:7u);
    if(host+4<=i&&bytes_equal(text.data+host,"www.",4)) host+=4;
    u32 stop=host;
    while(stop<i&&text.data[stop]!='/'&&text.data[stop]!='?'&&text.data[stop]!='#') ++stop;
    return {text.data+host,stop-host};
}
inline bool link_at(Utf8View text,u32 at) noexcept {
    const u32 left=text.bytes-at;
    return (at==0||text.data[at-1]==' '||text.data[at-1]=='\n')&&
           ((left>7&&bytes_equal(text.data+at,"http://",7))||(left>8&&bytes_equal(text.data+at,"https://",8)));
}
__declspec(noinline) void speak_text(Application& a,const GatewayClientEvent& event,ConstSlice<u8> payload,
                                     const GatewayMessageEvent& message,const ChannelRecord& channel) noexcept {
    // Read aloud by the server nickname, else the name the message carries.
    Utf8View author=message.member_nick;
    if(!author.bytes&&!gateway_client_event_message_author_name(event,payload,&author)) reset_value(&author);
    if(contains_nul(author)||author.bytes>256) reset_value(&author);
    // Markdown reduced to its plain text, entities named; the line is cut to 200 characters anyway, so the source is
    // bounded to its first 768 bytes.
    Utf8View source=message.content;
    if(source.bytes>768) source.bytes=utf8_truncated_length(source,768);
    char text[1024]; u32 styles[1024]; TextStyleSpan spans[64];
    NotificationEntityScope scope{&a,channel.guild_id};
    MessageMarkdownOptions options{}; options.context=&scope; options.resolve_entity=application_notification_entity;
    const auto parsed=message_markdown_parse(source,{text,1024},{styles,1024},{spans,64},options,{});
    const Utf8View body=parsed.ok()?parsed.text:source;
    // The plain message decode has no referenced message: the rich header carries its author.
    Utf8View replied{};
    u64 replied_id=0;
    if(message.type==19&&gateway_client_event_message_reference_author(event,payload,&replied_id,&replied)&&replied_id) {
        const auto* member=guild_member_store_find(a.account_ui->guild_member_store,channel.guild_id,replied_id);
        const Utf8View nickname=member?guild_member_store_nickname(*member):Utf8View{};
        if(nickname.bytes) replied=nickname;
    }
    if(contains_nul(replied)) reset_value(&replied);
    char line[1536];
    TextWriter writer{{line,sizeof(line)}};
    writer.add(author.bytes?author:utf8_literal("Someone"));
    if(replied.bytes) { writer.add(utf8_literal(" replied to ")); writer.add(replied); writer.add(utf8_literal(" ")); }
    else writer.add(utf8_literal(" said "));
    for(u32 i=0;i<body.bytes;) {
        if(parsed.ok()&&(styles[i]&text_style_spoiler)) {
            writer.add(utf8_literal("Spoiler"));
            while(i<body.bytes&&(styles[i]&text_style_spoiler)) ++i;
            continue;
        }
        if(link_at(body,i)) {
            u32 end=i;
            writer.add(link_domain(body,i,&end));
            i=end;
            continue;
        }
        writer.add({body.data+i,1});
        ++i;
    }
    if(!writer.ok) return;
    // Over 200 characters: the first 200, then back to the last space among them.
    u32 bytes=writer.used,characters=0,cut=0;
    for(u32 i=0;i<bytes;++i) {
        if((static_cast<u8>(line[i])&0xC0)==0x80) continue;
        if(characters++==kSpeechCharacters) { cut=i; break; }
    }
    if(cut) {
        u32 space=cut;
        while(space>0&&line[space-1]!=' ') --space;
        bytes=space>1?space-1:cut;
    }
    if(!application_user_actions_speak({line,bytes}))
        log_write(LogLevel::warning,"notifications","speech_unavailable");
}
void speak(Application& a,const ApplicationNotifications& n,const GatewayClientEvent& event,ConstSlice<u8> payload,
           const GatewayMessageEvent& message,const ChannelRecord& channel,u32 relationship_gates) noexcept {
    const auto& state=a.account_ui->chat_state;
    const bool selected=channel.id==state.selected_channel_id;
    const u8 everything=a.preferences.speak_messages;
    const bool command=message.tts&&selected&&application_user_settings_tts_command();
    const bool spoken=message.author_id!=state.self_user_id&&(everything==client_speak_messages_all||
                                                               (everything==client_speak_messages_selected&&selected));
    if((command||spoken)&&!relationship_gates&&message.content.bytes&&!contains_nul(message.content)&&
       !application_voice_view().self_deaf&&
       !message_notifications_override_muted(n.settings,channel.guild_id,channel.id,clock_unix_milliseconds()))
        speak_text(a,event,payload,message,channel);
}
// Whether the user holds a role the message mentions; false when the payload lacks one.
bool self_role_mentioned(const ChatStateStore& state,u64 guild_id,const GatewayClientEvent& event,const ConstSlice<u8>& payload,bool* held) noexcept {
    for(u32 i=0;i<event.message.mention_role_count;++i) {
        u64 role{};
        if(!gateway_client_event_message_mention_role_at(event,payload,i,&role)) return false;
        *held=*held||chat_state_store_self_has_role(state,guild_id,role);
    }
    return true;
}
u64 category_of(const ChannelRecord* parent) noexcept { return parent?(parent->type==4?parent->id:parent->parent_id):0; }
void mention_flags(MessageNotificationPolicyInput& input,const GatewayClientEvent& event) noexcept {
    input.direct_mention=(event.message.mention_flags&gateway_client_message_mention_current_user)!=0;
    input.everyone_mention=(event.message.mention_flags&gateway_client_message_mention_everyone)!=0;
}
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
const ApplicationNotifications::Admitted* admitted(const ApplicationNotifications& n,u64 message) noexcept {
    for(const auto& row:n.admitted) if(row.message==message) return &row;
    return nullptr;
}
void admit(ApplicationNotifications& n,u64 message,u64 user,DesktopNotificationKind kind) noexcept {
    n.admitted[n.admitted_next++%kDesktopNotificationQueueRows]={message,user,kind};
}
struct ConversationText { char name[256], icon[512], initials[32]; };
// Android's conversation of a message, as Discord's notification shows it: "Server #channel" for a server's channel or
// thread, with the server's icon (else its acronym) as its picture; a group's name and its own icon (a group without
// one shows its members); nothing for a direct message, whose picture is its author.
void project_conversation(const Application& a,const ChannelRecord& channel,DesktopNotificationPayload* payload,
                          ConversationText& text) noexcept {
    if(channel.type==1) return;
    const auto& state=a.account_ui->chat_state;
    const auto* guild=channel.guild_id?chat_state_store_find_guild(state,channel.guild_id):nullptr;
    TextWriter writer{{text.name,sizeof(text.name)}};
    if(guild) { writer.add(chat_state_store_guild_name(state,*guild)); writer.add(utf8_literal(" ")); }
    if(channel.guild_id) writer.add(utf8_literal("#"));
    writer.add(chat_state_store_channel_name(state,channel));
    if(writer.ok) payload->conversation={text.name,writer.used};
    MediaAssetKey key{};
    if(guild) {
        if(guild_icon_media_key(state,guild->id,&key,nullptr))
            payload->conversation_icon_uri=application_notification_picture_uri(key,{text.icon,sizeof(text.icon)});
        u32 characters=0;
        if(!payload->conversation_icon_uri.bytes)
            payload->conversation_initials=ui_guild_acronym(chat_state_store_guild_name(state,*guild),
                                                            {text.initials,sizeof(text.initials)},&characters);
    } else if(const Utf8View hash=ui_private_row_custom_icon(state,channel.id); hash.bytes && !asset_hash_animated(hash))
        payload->conversation_icon_uri=application_notification_picture_uri(
            media_asset_channel_icon(channel.id,user_avatar_variant(hash),false),{text.icon,sizeof(text.icon)});
}
// The account-wide silences a reaction or a friend request follows as a message does: this client's own Do Not
// Disturb first, the account's Do Not Disturb and quiet mode, Streamer Mode, a required action, and the notifications'
// own readiness.
bool personal_silenced(const Application& a,const ApplicationNotifications& n) noexcept {
    if(!n.ready || !n.live || n.snapshot || n.snapshot_failed || n.profile!=a.account.status.profile_id ||
       !popup_sink(a,n) || !a.account_ui || a.account.status.required_action!=AccountRequirement::none ||
       application_streamer_disable_notifications() || local_dnd(a))
        return true;
    const auto global=message_notification_effective_global(n.global,clock_unix_milliseconds(),true);
    return ((global.fields&notification_status) && global.status==MessageNotificationStatus::dnd) ||
        ((global.fields&notification_quiet) && global.quiet);
}
// Queues a reaction's or a friend request's notification (`channel` and `message` its queue identity).
void queue_personal(Application& a,ApplicationNotifications& n,u64 channel,u64 message,u64 user,Utf8View title,
                    Utf8View body,Utf8View avatar,DesktopNotificationKind kind) noexcept {
    auto* display=ensure_display(n);
    if(!display) { log_write(LogLevel::warning,"notifications","display_storage_unavailable"); return; }
    const auto admitted_now=desktop_notification_queue_enqueue(&display->queue,
        {n.profile,n.generation,channel,message,title,body,avatar,kNotificationMessageAlerts,channel,0,0});
    if(!admitted_now.ok()) {
        log_u64(LogLevel::warning,"notifications","display_admission_error",static_cast<u64>(admitted_now.error));
        return;
    }
    admit(n,message,user,kind);
    post_continuation(a,n);
}
// A user's name for a notification's title: their name in the user store, else `fallback`, else "Someone".
Utf8View person_name(Application& a,u64 user,Utf8View fallback) noexcept {
    NotificationEntityScope scope{&a,0};
    Utf8View name=application_notification_entity(&scope,MessageMarkdownEntityKind::user,user);
    if(!name.bytes) name=fallback;
    return name.bytes && name.bytes<=256 && !contains_nul(name)?name:utf8_literal("Someone");
}
// Discord's Reaction Notifications: another user's reaction to the user's own message (MESSAGE_REACTION_ADD names the
// message's author), in a direct message, or anywhere with the setting at All Messages; never from a blocked or
// ignored user, in a muted server, channel or category, or in the conversation open in front. A debounced batch
// (MESSAGE_REACTION_ADD_MANY) names no author and notifies nothing.
void reaction_added(Application& a,ApplicationNotifications& n,const GatewayClientEvent& event,
                    ConstSlice<u8> payload) noexcept {
    GatewayMessageReactionEvent reaction{};
    if(personal_silenced(a,n) || !gateway_client_event_as_message_reaction(event,payload,&reaction)) return;
    const auto& state=a.account_ui->chat_state;
    const u64 self=state.self_user_id;
    if(!self || reaction.message_author_id!=self || !reaction.user_id || reaction.user_id==self ||
       reaction.type==MessageReactionType::vote || contains_nul(reaction.name))
        return;
    const auto* channel=chat_state_store_find_channel(state,reaction.channel_id);
    if(!viewable(state,channel) || (focused() && channel->id==state.selected_channel_id)) return;
    const auto setting=n.global.reactions;
    if(setting==MessageNotificationReactions::never ||
       (setting==MessageNotificationReactions::direct_only && !channel_is_private(channel->type)))
        return;
    const u64 now=clock_unix_milliseconds();
    if(message_notifications_guild_muted(n.settings,channel->guild_id,now) ||
       message_notifications_override_muted(n.settings,channel->guild_id,channel->id,now) ||
       (channel->parent_id && message_notifications_override_muted(n.settings,channel->guild_id,channel->parent_id,now)))
        return;
    u32 gates=0;
    if(application_friends_notification_gates(reaction.user_id,&gates) &&
       (gates&(notification_gate_blocked|notification_gate_ignored)))
        return;
    // "Reacted 👍 to your message"; a custom emoji by its :name:.
    char body[160];
    TextWriter writer{{body,sizeof(body)}};
    writer.add(utf8_literal("Reacted "));
    if(reaction.name.bytes) {
        if(reaction.emoji_id) writer.add(utf8_literal(":"));
        writer.add(reaction.name);
        writer.add(reaction.emoji_id?utf8_literal(": "):utf8_literal(" "));
    }
    writer.add(utf8_literal("to your message"));
    if(!writer.ok) return;
    char avatar_uri[512];
    const auto* user=user_store_find(a.account_ui->user_store,reaction.user_id);
    const Utf8View avatar=user?application_notification_avatar_uri(reaction.user_id,user_store_avatar_hash(*user),
                                                                   {avatar_uri,sizeof(avatar_uri)}):Utf8View{};
    queue_personal(a,n,channel->id,reaction.message_id,reaction.user_id,person_name(a,reaction.user_id,{}),
                   {body,writer.used},avatar,DesktopNotificationKind::reaction);
}
// RELATIONSHIP_ADD that Discord asks the client to tell (should_notify): a friend request to the user, or the accept
// of the user's own request; never a spam or ignored request.
void relationship_added(Application& a,ApplicationNotifications& n,ConstSlice<u8> payload) noexcept {
    if(payload.count!=sizeof(RelationshipMutation) || personal_silenced(a,n)) return;
    RelationshipMutation mutation;
    u32 cursor=0;
    gateway_client_relationship_record(payload,&cursor,&mutation);
    const auto& record=mutation.record;
    const bool request=record.type==RelationshipType::incoming;
    if(!mutation.should_notify || (!request && record.type!=RelationshipType::friend_) || record.spam || record.ignored)
        return;
    const auto& user=mutation.user;
    const Utf8View shown{user.display_name,user.display_name_bytes};
    char avatar_uri[512];
    const Utf8View avatar=user.id?application_notification_avatar_uri(user.id,{user.avatar,user.avatar_bytes},
                                                                       {avatar_uri,sizeof(avatar_uri)}):Utf8View{};
    queue_personal(a,n,record.user_id,record.user_id,record.user_id,person_name(a,record.user_id,shown),
                   request?utf8_literal("Sent a friend request."):utf8_literal("Accepted your friend request."),avatar,
                   DesktopNotificationKind::friend_request);
}
#endif
}
bool application_notifications_initialize(Application* a) noexcept {
    if(!notification_identity_set_process({app_id,sizeof(app_id)/sizeof(wchar_t)-1}).ok()) return false;
    auto* identity=commit_pages<Identity>();
    if(!identity) return false;
    const bool paths=identity_paths(*identity);
    auto checked=paths?notification_identity_check(identity->config):NotificationIdentityResult{NotificationIdentityError::invalid_input};
    // The user already enrolled: an owned identity whose executable path or
    // icon drifted is repaired here. Absent or foreign identities wait for setup.
    if(checked.error==NotificationIdentityError::stale) {
        checked=enroll(*identity);
        if(!checked.ok()) log_u64(LogLevel::warning,"notifications","identity_repair_error",checked.native_error);
    }
    pages_release(identity);
    if(!checked.ok()) return true;
    auto* n=ensure(a); if(!n) return false;
    const auto result=desktop_notifications_initialize(&n->native,{{app_id,sizeof(app_id)/sizeof(wchar_t)-1},activator_id,wake_target(*a)});
    n->enrolled=result.ok(); transport_error(*n,result);
    return result.ok();
}
void application_notifications_attach_window(Application* a) noexcept {
    if(!a->notifications) return;
    auto& n=*a->notifications;
    if(n.native.runtime) desktop_notifications_set_wake(&n.native,wake_target(*a));
    // Startup attaches HWND before the first account request launches audio.
    if(!n.audio.runtime) {
        n.audio.config.wake=wake_target(*a);
    }
}
void application_notifications_voice_sounds(Application* a,bool enabled) noexcept {
    auto* n=a->notifications;
    if(!n || n->voice_sounds==enabled) return;
    n->voice_sounds=enabled;
    // The worker turns on or off only while message sounds are off.
    if(!n->audio_preference) audio_reset(*n,enabled && n->profile!=0);
}
void application_notifications_voice_sound(Application* a,VoiceConnectionSound sound,u32 volume_percent) noexcept {
    auto* n=a->notifications;
    // Streamer Mode's "Disable all sound effects". A full worker skips the sound: a refused submit turns audio off.
    if(!n || sound==VoiceConnectionSound::none || !n->voice_sounds || !volume_percent || volume_percent>100 ||
        application_streamer_disable_sounds() || !audio_capacity(*n,1)) return;
    const NotificationAudioRequest request{n->audio_epoch,static_cast<u32>(sound),
        .4f*static_cast<float>(volume_percent)/100.0f,{}};
    const auto result=audio_submit(*n,request);
    if(!result.ok()) audio_error(*n,result);
}
void application_notifications_settings_refresh(Application* a) noexcept {
    auto* n=ensure(a); if(!n) return;
    audio_preferences(*a,*n); audio_observe(*n);
    if(!n->enrolled) return;
#if defined(__ANDROID__)
    // A change of Android's setting (the permission's answer, the system's settings) redraws the Notifications page.
    const u32 seen=n->os_setting;
    const auto result=desktop_notifications_setting(&n->native,&n->os_setting);
    transport_error(*n,result);
    if(!result.ok()) return;
    if(n->os_setting!=seen) application_request_frame();
#else
    const auto result=desktop_notifications_setting(&n->native,&n->os_setting);
    transport_error(*n,result);
    if(!result.ok()) return;
#endif
    // Windows.UI.Notifications.NotificationSetting.
    switch(n->os_setting) {
    case 0: n->status=utf8_literal("Notifications are on."); break;
    case 1: n->status=MAICORD_OS_TEXT3("MaiCord's notifications are turned off in Windows. Turn them on in Windows notification settings.",
                                       "No notification service is running on your desktop. Start one to get notifications.",
                                       "MaiCord's notifications are turned off. Turn them on in Android's app settings."); break;
    case 2: n->status=MAICORD_OS_TEXT3("All notifications are turned off in Windows. Turn them on in Windows notification settings.",
                                       "Notifications are turned off on your desktop.",
                                       "Notifications are turned off on this device."); break;
    case 3: n->status=MAICORD_OS_TEXT3("Your organization has turned off notifications on this PC.",
                                       "Your organization has turned off notifications on this computer.",
                                       "Your organization has turned off notifications on this device."); break;
    default: n->status=MAICORD_OS_TEXT3("Windows is blocking notifications from MaiCord.",
                                        "Your desktop is blocking notifications from MaiCord.",
                                        "Android is blocking notifications from MaiCord."); break;
    }
}
bool application_notifications_setup(Application* a) noexcept {
    auto* n=ensure(a); if(!n) return false;
    // Enrollment runs only from the explicit Notifications setup action. Startup only repairs an identity the
    // user already enrolled. The Set up button doubles as the retry.
    if(n->enrolled) { application_notifications_settings_refresh(a); return true; }
    auto* identity=commit_pages<Identity>();
    if(!identity) { n->status=utf8_literal("Couldn't set up notifications. Try again."); return false; }
    auto checked=identity_paths(*identity)?notification_identity_check(identity->config):
        NotificationIdentityResult{NotificationIdentityError::invalid_input,ERROR_INVALID_PARAMETER};
    // Creates an absent identity and repairs an owned one; never claims a foreign key.
    if(checked.error==NotificationIdentityError::absent || checked.error==NotificationIdentityError::stale ||
       (checked.ok() && !identity->config.icon_path.count)) checked=enroll(*identity);
    pages_release(identity);
    if(!checked.ok()) {
        switch(checked.error) {
        case NotificationIdentityError::invalid_input:
            n->status=utf8_literal("Couldn't set up notifications: MaiCord's install location isn't supported. Move MaiCord to a local folder and try again."); break;
        case NotificationIdentityError::foreign_resource:
            n->status=utf8_literal("Couldn't set up notifications: another program owns MaiCord's notification registration."); break;
        case NotificationIdentityError::rollback:
            n->status=utf8_literal("Notification setup didn't finish. Try again."); break;
        default:
            n->status=MAICORD_OS_TEXT3("Windows didn't accept MaiCord's notification registration. Try again.",
                                       "Your desktop didn't accept MaiCord's notification registration. Try again.",
                                       "Android didn't accept MaiCord's notification registration. Try again."); break;
        }
        LogEvent("identity_failed").field("error",static_cast<u64>(checked.error)).error("native_error",static_cast<u32>(checked.native_error))
            .field("registry_created",static_cast<u64>(checked.registry_created)).write(LogLevel::warning,"notifications");
        return false;
    }
    log_u64(LogLevel::info,"notifications","identity_ready",checked.registry_created);
    const auto result=desktop_notifications_initialize(&n->native,{{app_id,sizeof(app_id)/sizeof(wchar_t)-1},activator_id,wake_target(*a)});
    n->enrolled=result.ok(); transport_error(*n,result);
    if(result.ok()) application_notifications_settings_refresh(a);
    return result.ok();
}
#if defined(__ANDROID__)
bool application_notifications_blocked(const Application* a) noexcept {
    return a->notifications && a->notifications->enrolled && a->notifications->os_setting!=0;
}
bool application_notifications_ask(Application* a) noexcept {
    if(!a->notifications || !a->notifications->enrolled || !desktop_notifications_android_ask()) return false;
    a->notifications->asked=true;
    return true;
}
#endif
Utf8View application_notifications_status(const Application* a) noexcept {
    return a->notifications?a->notifications->status:MAICORD_OS_TEXT3("Desktop notifications aren't set up yet. Select Set up to turn them on.",
        "Desktop notifications aren't set up yet. Select Set up to turn them on.",
        "Notifications aren't set up yet. Select Set up to turn them on.");
}
const MessageNotificationStore* application_notifications_store(const Application* a) noexcept {
    return a->notifications?&a->notifications->settings:nullptr;
}
bool application_notifications_unread_settings(const Application* a) noexcept {
    return a->notifications && a->notifications->unread_settings;
}
bool application_notifications_project(Application* a,u64 guild,u64 channel,const MessageNotificationSetting& value) noexcept {
    auto* n=ensure(a); if(!n || (!guild && !channel)) return false;
    auto& store=n->settings;
    u32 count=0;
    for(u32 i=0;i<store.override_count;++i) count+=store.overrides[i].guild_id==guild;
    if(!stable_storage_reserve(&n->staging,count+1)) return false;
    auto* rows=stable_storage_data<MessageNotificationOverride>(n->staging);
    u32 used=0; bool replaced=false;
    for(u32 i=0;i<store.override_count;++i) {
        if(store.overrides[i].guild_id!=guild) continue;
        rows[used]=store.overrides[i];
        if(channel && rows[used].channel_id==channel) { rows[used].setting=value; replaced=true; }
        ++used;
    }
    if(channel && !replaced) rows[used++]={guild,channel,value};
    const auto* current=message_notifications_guild(store,guild);
    MessageNotificationGuildSetting entry{guild,current?current->setting:MessageNotificationSetting{}};
    if(!channel) entry.setting=value;
    if(message_notifications_apply_settings(&store,{&entry,1},{rows,used},true)!=MessageNotificationApplyError::none)
        return false;
    purge_display(*n);
    return true;
}
namespace {
void acknowledge(Application* a,u64 channel,bool defer_removal) noexcept {
    if(!a->notifications || !channel) return;
    auto& n=*a->notifications;
    if(n.display) {
        desktop_notification_queue_purge_channel(&n.display->queue,n.profile,n.generation,channel);
        if(n.backpressured) post_continuation(*a,n);
    }
    if(!n.enrolled || !n.profile) return;
    if(defer_removal && n.deferred_removal_count<4) {
        for(u32 i=0;i<n.deferred_removal_count;++i) if(n.deferred_removals[i]==channel) return;
        n.deferred_removals[n.deferred_removal_count++]=channel;
        post_continuation(*a,n);
        return;
    }
    transport_error(n,desktop_notifications_remove_channel(&n.native,n.profile,channel));
}
}
void application_notifications_ack(Application* a,u64 channel) noexcept { acknowledge(a,channel,false); }
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
bool application_notifications_answer(Application* a,DesktopNotificationActivation target,bool reply,Utf8View text) noexcept {
    // A notification of an account that is no longer the active one has nothing to answer for.
    if(!a->notifications || !target.channel_id || target.profile_id!=a->account.status.profile_id) return false;
    // The same paths as a plugin's send and mark read: they check the account, the channel and the right to send.
    const mc_status status=reply?plugin_host_send(0,{target.channel_id,0,text,0}):
        plugin_host_mark_read(0,MC_READ_CHANNEL,target.channel_id);
    LogEvent("answer").field("reply",static_cast<u64>(reply)).field("channel_id",target.channel_id)
        .field("status",static_cast<u64>(static_cast<u32>(status))).write(LogLevel::info,"notifications");
    // The conversation's notification goes either way: Android shows its reply field busy until it changes.
    acknowledge(a,target.channel_id,false);
    return status==MC_OK;
}
#endif
bool application_notifications_can_pop(Application* a) noexcept {
    if(!a->notifications) return true;
    auto& n=*a->notifications;
    audio_preferences(*a,n); audio_observe(n);
    if(!n.ready || !n.live || n.snapshot || n.snapshot_failed || n.profile!=a->account.status.profile_id) {
        n.backpressured=n.audio_backpressured=false; return true;
    }
    // Reserve the worst case selected message3 plus ordinary message1 BEFORE
    // consuming Gateway input. Worker completion posts a wake; never poll-full.
    n.audio_backpressured=n.audio_preference && audio_sink(n) && !audio_capacity(n,2);
    if(!popup_sink(*a,n)) {
        purge_display(n); n.backpressured=false; return !n.audio_backpressured;
    }
    auto* display=ensure_display(n);
    if(!display) {
        n.backpressured=false;
        n.status=utf8_literal("Notifications are unavailable right now.");
        log_write(LogLevel::warning,"notifications","display_storage_unavailable");
        return !n.audio_backpressured;
    }
    const bool available=desktop_notification_queue_can_admit(&display->queue,projected_maximum_bytes);
    n.backpressured=!available;
    if(!available && !n.audio_backpressured) post_continuation(*a,n);
    return available && !n.audio_backpressured;
}
bool application_notifications_gateway_pending(const Application* a) noexcept {
    if(!a->notifications) return false;
    const auto& n=*a->notifications;
    if(n.audio_backpressured)
        return !n.audio_preference || !audio_sink(n) || audio_capacity(n,2);
    return n.backpressured;
}
u64 application_notifications_next_wake(const Application* a) noexcept {
    if(!a->notifications) return 0;
    const auto& n=*a->notifications;
    // The timer flag first: audio_capacity takes the audio worker's lock.
    u64 deadline{};
    if(!n.ready || !n.live || n.snapshot || n.snapshot_failed || n.profile!=a->account.status.profile_id ||
        !n.audio_preference || !notification_sound_throttle_deadline(n.sound_throttle,&deadline) || !audio_capacity(n,1)) return 0;
    return deadline;
}
void application_notifications_selection(Application* a) noexcept {
    if(!a->notifications || !a->account_ui) return;
    auto& n=*a->notifications;
    const u64 selected=a->account_ui->chat_state.selected_channel_id;
    const bool window_focused=focused();
    if(selected!=n.selected || (window_focused && !n.focused)) {
        // Runs inside focus messages; the toast withdrawal waits for the drain.
        if(selected) acknowledge(a,selected,true);
        n.selected=selected;
    }
    // Android asks for the notification permission only with the activity in front: a Show deferred in the background
    // waits for the focus, and is shown (or asks) then.
    if(kDeferShow && n.display_deferred && window_focused && !n.focused) {
        application_notifications_wake(a); post_continuation(*a,n);
    }
    n.focused=window_focused;
}
static bool row_audio_ready(const ApplicationNotifications& n,const DesktopNotificationQueueRow& row) noexcept {
    return !row.sound_id || row.sound_epoch!=n.audio_epoch || !n.audio_preference || !audio_sink(n) || audio_capacity(n,1);
}
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
// Another account's tapped notification (switch_target): the switch to its saved account, then, once that account's
// session is up (READY or the image's RESUMED), its message opens as a tap of the active account's does. A switch that
// ends on another account, or an account not saved here, drops it.
static void follow_switch(Application& a,ApplicationNotifications& n) noexcept {
    auto& target=n.switch_target;
    if(!target.message_id) return;
    if(target.profile_id==a.account.status.profile_id && !application_account_switch_busy()) {
        if(n.ready && n.profile==target.profile_id && a.account_ui && !a.login.visible) {
            n.pending=target; reset_value(&target); n.work_pending=true;
        }
        return;
    }
    if(n.switch_started) {
        if(!application_account_switch_busy()) reset_value(&target);
        return;
    }
    const auto entry=application_account_switch_to_user(target.profile_id);
    if(entry==AccountSwitchEntry::started) n.switch_started=true;
    else if(entry==AccountSwitchEntry::unknown) reset_value(&target);
}
#endif
void application_notifications_drain(Application* a) noexcept {
    if(!a->notifications) return;
    auto& n=*a->notifications;
    audio_preferences(*a,n); audio_observe(n);
    const bool audio_can_resume=n.audio_backpressured &&
        (!n.audio_preference || !audio_sink(n) || audio_capacity(n,2));
    if(audio_can_resume) n.work_pending=true;
    const u64 now=clock_monotonic_milliseconds();
    u64 deadline{};
    if(n.ready && n.live && !n.snapshot && !n.snapshot_failed && n.audio_preference &&
        notification_sound_throttle_deadline(n.sound_throttle,&deadline) && now>=deadline && audio_capacity(n,1)) {
        const auto invocation=notification_sound_throttle_timer(&n.sound_throttle,now,n.audio_epoch);
        if(invocation.invoke) sound_submit(n,invocation.request.kind==NotificationSoundKind::message3?2:1,invocation.request.generation);
    }
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
    follow_switch(*a,n);
#endif
    const bool display_pending=n.display && desktop_notification_queue_pending(&n.display->queue);
    if(!n.work_pending && !n.pending.message_id && !display_pending) return;
    DesktopNotificationQueueRow front{};
    const bool has_front=n.display && desktop_notification_queue_front(&n.display->queue,&front);
    const bool display_audio_ready=!has_front || row_audio_ready(n,front);
    n.work_pending=false;
    for(u32 i=0;i<n.deferred_removal_count;++i)
        if(n.enrolled && n.profile) transport_error(n,desktop_notifications_remove_channel(&n.native,n.profile,n.deferred_removals[i]));
    n.deferred_removal_count=0;
    DesktopNotificationActivation request{};
    u32 activations=0;
    while(activations<kDesktopNotificationActivationCapacity && desktop_notifications_take_activation(&n.native,&request)) {
        ++activations;
        if(a->account.status.profile_id && request.profile_id!=a->account.status.profile_id) {
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
            // Another account's notification: Discord's app switches to that account, then opens the message.
            n.switch_target=request; n.switch_started=false; follow_switch(*a,n);
#endif
            continue;
        }
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
        // A friend request's notification names no channel (application_notifications_drain opens the friends list).
        const bool channel_tap=request.channel_id!=0;
#else
        constexpr bool channel_tap=true;
#endif
        if(channel_tap && n.ready && a->account_ui &&
            !viewable(a->account_ui->chat_state,chat_state_store_find_channel(a->account_ui->chat_state,request.channel_id)))
            continue;
        n.pending=request;
    }
    if(activations==kDesktopNotificationActivationCapacity) post_continuation(*a,n);
    if(display_pending && display_audio_ready && !(kDeferShow && n.display_deferred)) {
        DesktopNotificationQueueDispatch dispatch{};
        if(desktop_notification_queue_begin(&n.display->queue,&dispatch).ok()) {
            auto outcome=DesktopNotificationQueueOutcome::failed;
            const auto& id=dispatch.identity;
            const auto* channel=a->account_ui?chat_state_store_find_channel(a->account_ui->chat_state,id.channel_id):nullptr;
            const bool window_focused=focused();
            const auto* policy_channel=a->account_ui?chat_state_store_find_channel(a->account_ui->chat_state,
                id.policy_channel_id?id.policy_channel_id:id.channel_id):nullptr;
            const bool selected=policy_channel && policy_channel->id==a->account_ui->chat_state.selected_channel_id;
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
            // A friend request's identity is its user's, as channel and message: it belongs to no channel.
            const auto* row=admitted(n,id.message_id);
            const bool personal=row && row->kind==DesktopNotificationKind::friend_request;
#else
            constexpr bool personal=false;
#endif
            const bool valid=id.profile_id==n.profile && id.profile_id==a->account.status.profile_id && id.generation==n.generation &&
                popup_sink(*a,n) && n.ready && n.live && !n.snapshot && !n.snapshot_failed && !a->login.visible &&
                a->account.status.required_action==AccountRequirement::none &&
                (personal || (channel && chat_state_store_channel_visible(a->account_ui->chat_state,*channel) &&
                (channel->actions&channel_action_view) && policy_channel &&
                chat_state_store_channel_visible(a->account_ui->chat_state,*policy_channel) &&
                (policy_channel->actions&channel_action_view) && !(window_focused && selected)));
            if(valid) {
                // The official client flashes as it shows the popup; focus stops it.
                if(a->preferences.taskbar_flash) application_taskbar_attention_notify();
                DesktopNotificationPayload projected{{id.profile_id,personal?0:id.channel_id,id.message_id},
                    dispatch.title,dispatch.body,dispatch.avatar_file_uri,id.silent};
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
                ConversationText conversation;
                projected.kind=row?row->kind:channel_is_private(channel->type)?DesktopNotificationKind::direct:
                    DesktopNotificationKind::message;
                if(projected.kind<=DesktopNotificationKind::direct) project_conversation(*a,*channel,&projected,conversation);
                // In front on another conversation: Discord's in-app notification instead of the system's. One held
                // back in the background (for the permission's question, asked only in front) stays the system's, and
                // so does a friend request, which opens no conversation.
                if(window_focused && dispatch.attempt==1 && !personal) {
                    application_in_app_notice_show(projected,row?row->user:0);
                    outcome=DesktopNotificationQueueOutcome::submitted;
                } else {
#endif
                const auto shown=desktop_notifications_show_once(&n.native,projected);
                if(shown.state==DesktopNotificationShowState::submitted) outcome=DesktopNotificationQueueOutcome::submitted;
                else if(kDeferShow && shown.state==DesktopNotificationShowState::deferred) {
                    outcome=DesktopNotificationQueueOutcome::retry; n.display_deferred=true;
                }
                else if(shown.state==DesktopNotificationShowState::retry_required && dispatch.attempt<2)
                    outcome=DesktopNotificationQueueOutcome::retry;
                else transport_error(n,shown.result);
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
                }
#endif
            }
            const auto completed=desktop_notification_queue_complete(&n.display->queue,outcome);
            if(outcome==DesktopNotificationQueueOutcome::submitted && !completed.canceled && n.enrolled &&
                (id.profile_id!=n.profile || id.profile_id!=a->account.status.profile_id || id.generation!=n.generation))
                // Show can pump READY or account events, and the toast's callback has no epoch guard: a toast of an
                // older session goes at once.
                transport_error(n,desktop_notifications_remove_message(&n.native,{id.profile_id,id.channel_id,id.message_id}));
            if(valid && outcome==DesktopNotificationQueueOutcome::failed && !completed.canceled && id.sound_id)
                sound_throttled(n,id.sound_id,id.sound_epoch);
            if(completed.removal_required && n.enrolled)
                // A Show of a canceled intent withdraws the whole channel.
                transport_error(n,desktop_notifications_remove_channel(&n.native,id.profile_id,id.channel_id));
        }
    }
    DesktopNotificationQueueRow next{};
    const bool next_pending=n.display && desktop_notification_queue_pending(&n.display->queue);
    const bool next_front=n.display && desktop_notification_queue_front(&n.display->queue,&next);
    const bool display_can_progress=next_pending && !(kDeferShow && n.display_deferred) &&
        (!next_front || row_audio_ready(n,next));
    if(display_can_progress || audio_can_resume ||
        (n.backpressured && !n.audio_backpressured)) post_continuation(*a,n);
    if(!n.pending.message_id || !n.ready || !a->account_ui || a->login.visible) return;
    request=n.pending; reset_value(&n.pending);
    if(request.profile_id!=a->account.status.profile_id) return;
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
    if(!request.channel_id) {
        if(a->window) desktop_window_reveal(a->window);
        if(!application_friends_show()) log_write(LogLevel::warning,"notifications","activation_friends_failed");
        return;
    }
#endif
    const auto& state=a->account_ui->chat_state;
    if(!viewable(state,chat_state_store_find_channel(state,request.channel_id))) {
        log_write(LogLevel::info,"notifications","activation_channel_unavailable"); return;
    }
    // Reveal restores only a minimized or hidden window, so a maximized one stays maximized.
    if(a->window) desktop_window_reveal(a->window);
    if(!application_navigate_known_message(request.channel_id,request.message_id))
        log_write(LogLevel::warning,"notifications","activation_navigation_failed");
}
void application_notifications_wake(Application* a) noexcept {
    if(a->notifications) a->notifications->work_pending=true;
    if(kDeferShow && a->notifications) a->notifications->display_deferred=false;
#if defined(__ANDROID__)
    if(a->notifications && a->notifications->asked && !desktop_notifications_android_asking()) {
        a->notifications->asked=false;
        application_notifications_settings_refresh(a);
    }
#endif
}
void application_notifications_account_stop(Application* a) noexcept {
    if(!a->notifications) return;
    auto& n=*a->notifications;
    audio_reset(n,false);
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
    // A switch keeps the account's shown notifications; a sign-out removes them.
    const bool keep=n.keep_shown; n.keep_shown=false;
    if(n.enrolled && n.profile && !keep) transport_error(n,desktop_notifications_remove_profile(&n.native,n.profile));
#else
    if(n.enrolled && n.profile) transport_error(n,desktop_notifications_remove_profile(&n.native,n.profile));
#endif
    n.ready=n.live=false; n.snapshot=false; n.profile=0; reset_value(&n.pending); reset_value(&n.global);
    n.mention_on_all=n.unread_settings=false;
#if defined(MAICORD_ACCOUNT_IMAGE)
    n.restored=false;
#endif
    if(n.display) desktop_notification_queue_reset(&n.display->queue,0,0);
    reset_ingress(n);
    n.selected=0; n.focused=false; n.deferred_removal_count=0;
    message_notifications_clear(&n.settings);
    desktop_notifications_discard_activations(&n.native);
}
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
void application_notifications_keep_shown(Application* a) noexcept {
    if(a->notifications) a->notifications->keep_shown=true;
}
#endif
#if defined(MAICORD_ACCOUNT_IMAGE)
namespace {
// The image's bytes: this head, then the settings' guild, override and thread rows, then the guild and channel scopes.
struct NotificationImageHead {
    u64 layout;
    MessageNotificationGlobal global;
    u32 guilds, overrides, threads, guild_scopes, channel_scopes, global_known_gates, global_gates;
    bool complete, mention_on_all, unread_settings;
};
// The record sizes stand for their layout: a change that keeps every size needs a new constant here.
constexpr u64 kNotificationImageLayout=u64{2}<<60 ^ u64{sizeof(NotificationImageHead)}<<48 ^
    u64{sizeof(MessageNotificationGuildSetting)}<<36 ^ u64{sizeof(MessageNotificationOverride)}<<24 ^
    u64{sizeof(MessageNotificationThreadSetting)}<<12 ^ u64{sizeof(Scope)};
struct ImageRows { void* data; u32 bytes; };
void image_rows(ApplicationNotifications& n,const NotificationImageHead& head,ImageRows (&rows)[5]) noexcept {
    rows[0]={n.settings.guilds.data,head.guilds*u32{sizeof(MessageNotificationGuildSetting)}};
    rows[1]={n.settings.overrides.data,head.overrides*u32{sizeof(MessageNotificationOverride)}};
    rows[2]={n.settings.threads.data,head.threads*u32{sizeof(MessageNotificationThreadSetting)}};
    rows[3]={stable_storage_data<Scope>(n.guild_scopes),head.guild_scopes*u32{sizeof(Scope)}};
    rows[4]={stable_storage_data<Scope>(n.channel_scopes),head.channel_scopes*u32{sizeof(Scope)}};
}
// A RESUMED of the image's session arms the owner as its READY did, with a new queue epoch.
void arm_restored(Application& a,ApplicationNotifications& n) noexcept {
    n.restored=false;
    if(n.profile!=a.account.status.profile_id) {
        message_notifications_clear(&n.settings); n.profile=0; return;
    }
    n.ready=true;
    audio_preferences(a,n); audio_reset(n,n.audio_preference || n.voice_sounds);
    if(++n.generation==0) ++n.generation;
    if(n.display) desktop_notification_queue_reset(&n.display->queue,n.profile,n.generation);
    // The session continues: its scopes stay (a READY sends them again, a RESUME does not). The account's stop (or a
    // fresh owner) already started its ingress over.
}
}
u32 application_notifications_image(const Application* a,u8* output) noexcept {
    auto* n=a->notifications;
    if(!n || !n->ready || n->snapshot || !n->profile || n->profile!=a->account.status.profile_id) return 0;
    NotificationImageHead head{kNotificationImageLayout,n->global,n->settings.guild_count,
        n->settings.override_count,n->settings.thread_count,n->guild_scope_count,n->channel_scope_count,
        n->global_known_gates,n->global_gates,n->settings.complete,n->mention_on_all,n->unread_settings};
    ImageRows rows[5];
    image_rows(*n,head,rows);
    u32 bytes=sizeof(head);
    if(output) copy_bytes(output,&head,sizeof(head));
    for(const auto& row:rows) {
        if(output && row.bytes) copy_bytes(output+bytes,row.data,row.bytes);
        bytes+=row.bytes;
    }
    return bytes;
}
bool application_notifications_restore_image(Application* a,u64 profile,ConstSlice<u8> image) noexcept {
    NotificationImageHead head;
    if(!profile || image.count<sizeof(head)) return false;
    copy_bytes(&head,image.data,sizeof(head));
    if(head.layout!=kNotificationImageLayout || head.guilds>guild_capacity || head.guild_scopes>guild_capacity ||
       head.overrides>channel_capacity || head.threads>channel_capacity || head.channel_scopes>channel_capacity)
        return false;
    auto* n=ensure(a);
    if(!n) return false;
    ImageRows rows[5];
    image_rows(*n,head,rows);
    u64 bytes=sizeof(head);
    for(const auto& row:rows) bytes+=row.bytes;
    const u32 counts[5]{head.guilds,head.overrides,head.threads,head.guild_scopes,head.channel_scopes};
    StableStorage* banks[5]{&n->banks[0],&n->banks[1],&n->banks[2],&n->guild_scopes,&n->channel_scopes};
    bool reserved=bytes==image.count;
    for(u32 i=0;reserved && i<5;++i) reserved=!counts[i] || stable_storage_reserve(banks[i],counts[i]);
    if(!reserved) return false;
    u32 at=sizeof(head);
    for(const auto& row:rows) {
        if(row.bytes) copy_bytes(row.data,image.data+at,row.bytes);
        at+=row.bytes;
    }
    auto& s=n->settings;
    s.guild_count=head.guilds; s.override_count=head.overrides; s.thread_count=head.threads;
    s.complete=head.complete; ++s.revision;
    n->guild_scope_count=head.guild_scopes; n->channel_scope_count=head.channel_scopes;
    n->global=head.global; n->global_known_gates=head.global_known_gates; n->global_gates=head.global_gates;
    n->mention_on_all=head.mention_on_all; n->unread_settings=head.unread_settings;
    n->profile=profile; n->ready=n->live=n->snapshot=n->snapshot_failed=false; n->restored=true;
    return true;
}
#endif
void application_notifications_release(Application* a) noexcept {
    if(!a->notifications) return;
    auto& n=*a->notifications;
    const auto joined=notification_audio_release(&n.audio,2000);
    if(!joined.ok()) {
        // Keep the worker's borrowed bank/context alive on a timed-out join.
        // A later release can retry; process termination remains the last bound.
        audio_error(n,joined); log_write(LogLevel::warning,"notifications","audio_join_retains_owner"); return;
    }
    notification_sound_assets_release(&n.sound_assets);
    desktop_notifications_release(&n.native); release_storage(n);
    if(n.display) pages_release(n.display);
    pages_release(a->notifications); a->notifications=nullptr;
}
void application_notifications_prepare_shutdown(Application* a) noexcept {
    // Normal process shutdown retains OS history for later cold activation.
    // Explicit account invalidation still removes that profile's history.
    if(a->notifications) {
        audio_reset(*a->notifications,false);
        a->notifications->backpressured=a->notifications->audio_backpressured=false;
        a->notifications->profile=0;
    }
}
inline static bool invalidates_previews(GatewayClientDispatchKind kind) noexcept {
    switch(kind) {
    case GatewayClientDispatchKind::notification_snapshot_begin:
    case GatewayClientDispatchKind::notification_settings_entry:
    case GatewayClientDispatchKind::notification_snapshot_complete:
    case GatewayClientDispatchKind::notification_global:
    case GatewayClientDispatchKind::notification_incomplete:
    case GatewayClientDispatchKind::relationship_add:
    case GatewayClientDispatchKind::relationship_update:
    case GatewayClientDispatchKind::relationship_remove:
    case GatewayClientDispatchKind::relationship_snapshot_begin:
    case GatewayClientDispatchKind::relationship_state_incomplete:
    case GatewayClientDispatchKind::account_required_action:
    case GatewayClientDispatchKind::guild_role_create:
    case GatewayClientDispatchKind::guild_role_update:
    case GatewayClientDispatchKind::guild_role_delete:
    case GatewayClientDispatchKind::guild_member_update:
    case GatewayClientDispatchKind::private_state_incomplete:
    case GatewayClientDispatchKind::channel_recipient_remove:
    case GatewayClientDispatchKind::guild_update:
    case GatewayClientDispatchKind::guild_delete:
    case GatewayClientDispatchKind::channel_update:
    case GatewayClientDispatchKind::thread_self_update:
    case GatewayClientDispatchKind::thread_list_sync:
    case GatewayClientDispatchKind::thread_members_update: return true;
    default: return false;
    }
}
__declspec(noinline) static void apply_sidecar(ApplicationNotifications* n,const GatewayClientEvent& event,ConstSlice<u8> payload) noexcept {
    const auto kind=event.dispatch_kind;
    GatewayClientEvent normal{}; ConstSlice<u8> normal_payload{};
    if(!gateway_client_notification_trim(event,payload,&normal,&normal_payload)) {
        message_notifications_mark_incomplete(&n->settings,0); return;
    }
    if(normal_payload.count==payload.count) return;
    GatewayClientNotificationSidecar side{}; ConstSlice<u8> rows{};
    if(!gateway_client_notification_sidecar({payload.data+normal_payload.count,payload.count-normal_payload.count},&side,&rows)) return;
    if(side.flags&gateway_notification_incomplete) {
        scope_admission_failed(*n,side.guild_id);
        if(auto* scope=find_scope(n->channel_scopes,n->channel_scope_count,side.channel_id))
            scope->known_gates&=~notification_gate_age_access;
    }
    const bool guild=kind==GatewayClientDispatchKind::guild_create || kind==GatewayClientDispatchKind::guild_update;
    if(kind==GatewayClientDispatchKind::user_snapshot && (side.flags&gateway_notification_incomplete))
        n->global_known_gates&=~notification_gate_restricted_hours;
    if(guild) {
        if((side.flags&gateway_notification_channel_age_baseline_complete) && !(side.flags&gateway_notification_incomplete))
            for(u32 i=0;i<n->channel_scope_count;++i) {
                auto& scope=stable_storage_data<Scope>(n->channel_scopes)[i];
                if(scope.guild==side.guild_id) { scope.known_gates&=~notification_gate_age_access; scope.gates&=~notification_gate_age_access; }
            }
        if(!scope_apply(n->guild_scopes,n->guild_scope_count,side.guild_id,side.guild_id,side.flags,side.known_gates,side.gates))
            message_notifications_mark_incomplete(&n->settings,side.guild_id);
    }
    else if(side.channel_id) {
        if(!scope_apply(n->channel_scopes,n->channel_scope_count,side.channel_id,side.guild_id,side.flags,side.known_gates,side.gates))
            scope_admission_failed(*n,side.guild_id);
    }
    else {
        n->global_gates=(n->global_gates&~side.known_gates)|side.gates;
        n->global_known_gates|=side.known_gates;
    }
    for(u32 i=0;i<side.thread_count;++i) {
        GatewayClientNotificationThreadRecord row{};
        if(!gateway_client_notification_thread_at(rows,i,&row)) { message_notifications_mark_incomplete(&n->settings,side.guild_id); return; }
        if(row.flags&gateway_notification_channel_metadata) {
            if(!scope_apply(n->channel_scopes,n->channel_scope_count,row.thread.thread_id,row.thread.guild_id,0,row.known_gates,row.gates))
                scope_admission_failed(*n,row.thread.guild_id);
        } else if(row.flags&gateway_notification_thread_remove) message_notifications_remove_thread(&n->settings,row.thread.thread_id);
        else if(message_notifications_upsert_thread(&n->settings,row.thread)!=MessageNotificationApplyError::none)
            message_notifications_mark_incomplete(&n->settings,side.guild_id);
    }
}
void application_notifications_gateway(Application* a,const GatewayClientEvent& event,ConstSlice<u8> payload) noexcept {
    if(event.dispatch_payload_bytes!=payload.count) return;
    auto* n=a->notifications;
    if(event.kind==GatewayClientEventKind::ready) {
        n=ensure(a); if(!n) return;
        if(n->profile!=a->account.status.profile_id) message_notifications_clear(&n->settings);
        // READY changes the queue and ingress epochs; shown toasts stay.
        // Same-account partial READY settings retain omitted guild/override
        // rows. A full snapshot clears them at its typed begin boundary.
        n->settings.thread_count=0; ++n->settings.revision;
        reset_value(&n->global); n->global_known_gates=n->global_gates=0; n->mention_on_all=n->unread_settings=false;
        n->profile=a->account.status.profile_id; n->live=true; n->ready=n->snapshot=false;
#if defined(MAICORD_ACCOUNT_IMAGE)
        n->restored=false;
#endif
        audio_preferences(*a,*n); audio_reset(*n,n->audio_preference || n->voice_sounds);
        if(++n->generation==0) ++n->generation;
        if(n->display) desktop_notification_queue_reset(&n->display->queue,n->profile,n->generation);
        reset_ingress(*n); return;
    }
    if(!n && event.kind==GatewayClientEventKind::dispatch &&
        event.dispatch_kind>=GatewayClientDispatchKind::notification_snapshot_begin &&
        event.dispatch_kind<=GatewayClientDispatchKind::notification_incomplete) n=ensure(a);
    if(!n) return;
#if defined(MAICORD_ACCOUNT_IMAGE)
    if(event.kind==GatewayClientEventKind::resumed && n->restored) arm_restored(*a,*n);
#endif
    if(event.kind==GatewayClientEventKind::resumed) { n->live=true; return; }
    if(event.kind==GatewayClientEventKind::reconnecting || event.kind==GatewayClientEventKind::closed ||
        event.kind==GatewayClientEventKind::failed || event.kind==GatewayClientEventKind::stopped) { n->live=false; purge_display(*n); return; }
    if(event.kind!=GatewayClientEventKind::dispatch) return;
    const auto kind=event.dispatch_kind;
    if(n->display && kind==GatewayClientDispatchKind::message_delete) {
        GatewayMessageDeleteEvent removed{};
        if(gateway_client_event_as_message_delete(event,payload,&removed))
            desktop_notification_queue_purge_message(&n->display->queue,n->profile,n->generation,removed.channel_id,removed.id);
    }
    if(n->display && kind==GatewayClientDispatchKind::message_bulk_delete) {
        const auto ids=a->message_pump.bulk_id_scratch; GatewayMessageBulkDeleteEvent removed{};
        if(gateway_client_event_as_message_bulk_delete(event,payload,ids,&removed))
            for(u32 i=0;i<removed.id_count;++i)
                desktop_notification_queue_purge_message(&n->display->queue,n->profile,n->generation,removed.channel_id,ids[i]);
    }
    // Pending previews have already passed the policy at their event boundary.
    // Replacing the server-confirmed state invalidates those intents; never display stale text
    // under a new mute/privacy/relationship state without its original facts.
    if(event.notification_payload_bytes || invalidates_previews(kind)) purge_display(*n);
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
    // After the purge: a new friend request comes with the relationship change that purges the queue.
    if(kind==GatewayClientDispatchKind::message_reaction_add) { reaction_added(*a,*n,event,payload); return; }
    if(kind==GatewayClientDispatchKind::relationship_add) { relationship_added(*a,*n,payload); return; }
#endif
    if(event.notification_payload_bytes==~u32{0} &&
        (kind==GatewayClientDispatchKind::guild_create || kind==GatewayClientDispatchKind::guild_update ||
         kind==GatewayClientDispatchKind::channel_create || kind==GatewayClientDispatchKind::channel_update ||
         kind==GatewayClientDispatchKind::thread_members_update || kind==GatewayClientDispatchKind::user_snapshot || kind==GatewayClientDispatchKind::unknown)) {
        const u64 guild=(kind==GatewayClientDispatchKind::guild_create || kind==GatewayClientDispatchKind::guild_update)?event.state.id:
            kind==GatewayClientDispatchKind::thread_members_update?event.thread_members.guild_id:event.state.guild_id;
        scope_admission_failed(*n,guild);
        if(auto* scope=find_scope(n->channel_scopes,n->channel_scope_count,event.state.id))
            scope->known_gates&=~notification_gate_age_access;
        if(kind==GatewayClientDispatchKind::user_snapshot) n->global_known_gates&=~notification_gate_restricted_hours;
        if(kind==GatewayClientDispatchKind::unknown) {
            n->settings.complete=false; ++n->settings.revision;
            for(u32 i=0;i<n->settings.guild_count;++i) n->settings.guilds[i].incomplete=true;
            for(u32 i=0;i<n->guild_scope_count;++i) forget_age_gate(stable_storage_data<Scope>(n->guild_scopes)[i]);
        }
        return;
    }
    const auto& lost=event.notification;
    if(kind==GatewayClientDispatchKind::notification_snapshot_begin) {
        n->snapshot=true; n->snapshot_partial=(event.notification.flags&gateway_notification_partial)!=0;
        n->snapshot_failed=(event.notification.flags&gateway_notification_incomplete)!=0; n->snapshot_lost=0;
        if(!n->snapshot_partial) message_notifications_clear(&n->settings);
    } else if(kind==GatewayClientDispatchKind::notification_settings_entry) {
        MessageNotificationGuildSetting guild{};
        bool valid=gateway_client_notification_entry(event,payload,&guild) &&
            (!event.notification.override_count || stable_storage_reserve(&n->staging,event.notification.override_count));
        auto* rows=stable_storage_data<MessageNotificationOverride>(n->staging);
        for(u32 i=0;valid && i<event.notification.override_count;++i)
            valid=gateway_client_notification_override_at(payload,i,rows+i);
        const bool rejected=!valid || message_notifications_apply_settings(&n->settings,{&guild,1},
            {rows,event.notification.override_count},true)!=MessageNotificationApplyError::none;
        if(rejected) {
            message_notifications_mark_incomplete(&n->settings,event.notification.guild_id); n->snapshot_failed|=n->snapshot;
        }
        if(n->snapshot) n->snapshot_lost+=rejected; else log_lost(0,rejected,lost.dropped_overrides,lost.ignored_values);
    } else if(kind==GatewayClientDispatchKind::notification_snapshot_complete) {
        if(!n->snapshot) return;
        log_lost(lost.dropped_entries,n->snapshot_lost,lost.dropped_overrides,lost.ignored_values);
        n->snapshot_failed|=(event.notification.flags&gateway_notification_incomplete)!=0;
        if(!n->snapshot_partial) n->settings.complete=!n->snapshot_failed;
        n->snapshot=false;
    } else if(kind==GatewayClientDispatchKind::notification_global) {
        if(event.notification.flags&gateway_notification_account_flags_known) {
            n->mention_on_all=(event.notification.account_flags&32u)!=0;
            // USE_NEW_NOTIFICATIONS: a new revision has the controls project the channels' unread settings again.
            const bool unread_settings=(event.notification.account_flags&16u)!=0;
            if(unread_settings!=n->unread_settings) { n->unread_settings=unread_settings; ++n->settings.revision; }
        }
        MessageNotificationGlobal global{};
        const bool valid=payload.count==sizeof(global) && !(event.notification.flags&gateway_notification_incomplete);
        if(event.notification.flags&gateway_notification_restricted_known) {
            n->global_known_gates|=notification_gate_restricted_hours;
            n->global_gates=(n->global_gates&~notification_gate_restricted_hours)|
                ((event.notification.flags&gateway_notification_restricted)?notification_gate_restricted_hours:0u);
        }
        if(valid) {
            copy_bytes(&global,payload.data,sizeof(global));
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
            if(global.reactions>MessageNotificationReactions::never) { reset_value(&n->global); return; }
#endif
            if(global.fields&~15u || global.status>MessageNotificationStatus::offline) { reset_value(&n->global); return; }
            const bool partial=(event.notification.flags&gateway_notification_partial)!=0;
            // Valid full preloaded settings use the connected client's
            // ONLINE/quiet=false defaults. Missing/malformed proto stays unknown.
            if(!partial) {
                if(!(global.fields&notification_status)) global.status=MessageNotificationStatus::online;
                if(!(global.fields&notification_quiet)) global.quiet=false;
                global.fields|=notification_status|notification_quiet;
            }
            message_notifications_apply_global(&n->global,global,partial);
        } else reset_value(&n->global);
    } else if(kind==GatewayClientDispatchKind::notification_incomplete) {
        message_notifications_mark_incomplete(&n->settings,event.notification.guild_id);
        n->snapshot_failed|=n->snapshot;
        if(!n->snapshot) log_lost(lost.dropped_entries,0,0,0);
    } else if(kind==GatewayClientDispatchKind::ready_state_complete) {
        n->ready=!n->snapshot && !n->snapshot_failed; application_notifications_wake(a);
    } else if(kind==GatewayClientDispatchKind::message_ack) {
        if(!payload.count && event.read_state.entry.channel_id && event.read_state.entry.message_id)
            application_notifications_ack(a,event.read_state.entry.channel_id);
    } else if(kind==GatewayClientDispatchKind::channel_delete) {
        message_notifications_remove_thread(&n->settings,event.state.id);
        scope_remove(n->channel_scopes,n->channel_scope_count,event.state.id);
        application_notifications_ack(a,event.state.id);
    } else if(kind==GatewayClientDispatchKind::guild_delete) {
        if(!(event.state.fields&gateway_client_state_field_unavailable) || !event.state.unavailable) {
            message_notifications_remove_guild(&n->settings,event.state.id);
            scope_remove(n->guild_scopes,n->guild_scope_count,event.state.id);
            scope_remove_guild(n->channel_scopes,n->channel_scope_count,event.state.id);
        } else {
            // Joined-thread membership is rebuilt on availability, while the
            // user's guild notification choices stay as the user set them.
            u32 kept{};
            for(u32 i=0;i<n->settings.thread_count;++i)
                if(n->settings.threads[i].guild_id!=event.state.id)
                    n->settings.threads[kept++]=n->settings.threads[i];
            n->settings.thread_count=kept; ++n->settings.revision;
        }
    }
    // Only a trailing sidecar changes the scopes, gates and threads; without one the event is fully applied.
    if(event.notification_payload_bytes) apply_sidecar(n,event,payload);
}
MessageReadBadge application_notifications_read_badge(void* context,const GatewayClientEvent& event,
                                                      ConstSlice<u8> payload) noexcept {
    const auto* a=static_cast<Application*>(context);
    if(!a->notifications||!a->account_ui)return MessageReadBadge::none;
    const auto& n=*a->notifications;const auto& state=a->account_ui->chat_state;
    const auto* channel=chat_state_store_find_channel(state,event.message.channel_id);
    if(!channel)return MessageReadBadge::none;
    // Message requests and spam never hold a mention count.
    if(channel_is_private(channel->type)&&state.private_channels)
        if(const auto* record=private_channel_store_find(*state.private_channels,channel->id);
            record&&private_channel_is_request(*record))return MessageReadBadge::none;
    const auto* parent=channel->parent_id?chat_state_store_find_channel(state,channel->parent_id):nullptr;
    const auto* guild=channel->guild_id?chat_state_store_find_guild(state,channel->guild_id):nullptr;
    bool self_role=false;
    if(!self_role_mentioned(state,channel->guild_id,event,payload,&self_role))return MessageReadBadge::none;
    MessageNotificationPolicyInput input{};
    input.settings=&n.settings;input.self_id=state.self_user_id;input.author_id=event.message.author_id;
    input.guild_id=channel->guild_id;input.channel_id=channel->id;input.parent_id=channel->parent_id;
    input.category_id=category_of(parent);
    input.channel_type=channel->type;input.message_type=event.message.type;input.now_ms=clock_unix_milliseconds();
    mention_flags(input,event);
    input.roles_known=guild&&guild->member_roles_known;
    input.role_mention=event.message.mention_role_count!=0;input.self_role_mention=self_role;
    input.guild_default_known=!guild||(guild->settings.known&guild_settings_default_notifications);
    input.guild_default=guild&&guild->settings.default_message_notifications?MessageNotificationLevel::mentions:MessageNotificationLevel::all;
    if(application_friends_notification_gates(input.author_id,&input.gates))
        input.known_gates=notification_gate_blocked|notification_gate_ignored;
    return message_read_badge(input,n.mention_on_all);
}
void application_notifications_message(void* context,const GatewayClientEvent& event,ConstSlice<u8> payload) noexcept {
    auto* a=static_cast<Application*>(context);
    if(!a->notifications || !a->account_ui || event.dispatch_kind!=GatewayClientDispatchKind::message_create) return;
    auto& n=*a->notifications; auto& ui=*a->account_ui; const auto& state=ui.chat_state;
    if(n.profile!=a->account.status.profile_id || !event.has_sequence) return;
    if(n.has_create_sequence && event.sequence<=n.create_sequence) return;
    for(const u64 seen:n.seen)
        if(seen==event.message.id) return;
    n.seen[n.seen_next++%256]=event.message.id;
    n.create_sequence=maximum(n.create_sequence,event.sequence); n.has_create_sequence=true;
    audio_preferences(*a,n); audio_observe(n);
    const bool has_popup_sink=popup_sink(*a,n);
    const auto* channel=chat_state_store_find_channel(state,event.message.channel_id);
    if(!viewable(state,channel)) return;
    const auto* guild=channel->guild_id?chat_state_store_find_guild(state,channel->guild_id):nullptr;
    const auto* parent=channel->parent_id?chat_state_store_find_channel(state,channel->parent_id):nullptr;
    const auto* policy_channel=event.message.type==21?parent:channel;
    if(!viewable(state,policy_channel)) return;
    const auto* policy_parent=policy_channel->parent_id?chat_state_store_find_channel(state,policy_channel->parent_id):nullptr;
    const auto* gs=find_scope(n.guild_scopes,n.guild_scope_count,channel->guild_id);
    const auto* cs=find_scope(n.channel_scopes,n.channel_scope_count,policy_channel->id);
    GatewayMessageEvent message;
    if(!gateway_client_event_as_message(event,payload,&message)) return;
    bool self_role=false;
    if(!self_role_mentioned(state,channel->guild_id,event,payload,&self_role)) return;
    MessageNotificationPolicyInput input{};
    input.settings=&n.settings; input.global=n.global;
    // The account's own Do Not Disturb choice silences this client at once,
    // before the settings echo arrives.
    if(local_dnd(*a)) {
        input.global.status=MessageNotificationStatus::dnd;
        input.global.fields|=notification_status;
        input.global.status_expires_ms=0;
    }
    input.self_id=state.self_user_id; input.author_id=message.author_id; input.guild_id=channel->guild_id;
    input.channel_id=policy_channel->id; input.parent_id=policy_channel->parent_id;
    input.category_id=category_of(policy_parent);
    input.now_ms=clock_unix_milliseconds();
    input.role_mention=event.message.mention_role_count!=0; input.self_role_mention=self_role;
    input.message_flags=message.flags; input.message_type=event.message.type; input.channel_type=policy_channel->type;
    input.ready=n.ready && !n.snapshot && !n.snapshot_failed;
    input.live=n.live; input.type_known=(event.message.fields&gateway_message_field_type)!=0;
    input.identities_known=state.self_user_id && message.author_id && (!channel->guild_id || guild);
    input.roles_known=guild && guild->member_roles_known;
    input.self_mentionable_system=input.message_type==46;
    input.guild_default_known=!channel->guild_id || (gs && (gs->flags&gateway_notification_guild_default_known));
    input.guild_default=gs && (gs->flags&gateway_notification_guild_default_mentions)?MessageNotificationLevel::mentions:MessageNotificationLevel::all;
    mention_flags(input,event);
    input.focused=focused();
    input.selected=policy_channel->id==state.selected_channel_id;
    // This process's own call; a voice state from another client never counts.
    input.current_voice_channel=ui.voice_session.channel_id==policy_channel->id &&
        ui.voice_session.phase!=VoiceSetupPhase::idle;
    input.known_gates=notification_gate_active_application|notification_gate_rpc_suppressed|notification_gate_streamer|notification_gate_overlay|notification_gate_required_action;
    input.gates=(a->account.status.required_action==AccountRequirement::none?0u:notification_gate_required_action)|
        (application_streamer_disable_notifications()?notification_gate_streamer:0u);
    input.known_gates|=n.global_known_gates; input.gates|=n.global_gates;
    if(gs) { input.known_gates|=gs->known_gates; input.gates|=gs->gates; }
    if(cs) { input.known_gates|=cs->known_gates; input.gates|=cs->gates; }
    if(policy_channel->type!=3 && policy_channel->type!=18) input.known_gates|=notification_gate_managed;
    if(channel->type!=1 && channel->type!=3) input.known_gates|=notification_gate_request;
    if(!channel->guild_id) input.known_gates|=notification_gate_lurking;
    u32 relationship_gates{};
    if(application_friends_notification_gates(message.author_id,&relationship_gates)) {
        input.known_gates|=notification_gate_blocked|notification_gate_ignored; input.gates|=relationship_gates;
    }
    speak(*a,n,event,payload,message,*channel,relationship_gates&(notification_gate_blocked|notification_gate_ignored));
    if(event.message.fields&gateway_message_field_author_policy) {
        input.known_gates|=notification_gate_spammer;
        if(event.message.author_public_flags&1048576) input.gates|=notification_gate_spammer;
    }
    input.known_gates|=notification_gate_own_activity;
    // JS tests !==undefined, so a present null instance counts.
    if(event.message.fields&gateway_message_field_activity_instance) {
        u64 interaction_user{};
        if(!gateway_client_event_message_interaction_user(event,payload,&interaction_user)) return;
        if(interaction_user==state.self_user_id) input.gates|=notification_gate_own_activity;
    }
    if(input.message_type!=47) input.known_gates|=notification_gate_changelog;
    else if(!(event.message.mention_flags&gateway_client_message_changelog_present)) {
        input.known_gates|=notification_gate_changelog; input.gates|=notification_gate_changelog;
    }
    // A blocked or ignored user who ran the interaction suppresses its reply.
    // The interaction user stands for interaction_metadata.user.
    if(event.message.fields&gateway_message_field_interaction_metadata) {
        u64 interaction_user{}; u32 interaction_gates{};
        if(!(event.message.mention_flags&gateway_client_message_interaction_metadata_present))
            input.known_gates|=notification_gate_interaction_relationship;
        else if(gateway_client_event_message_interaction_user(event,payload,&interaction_user)) {
            if(!interaction_user) input.known_gates|=notification_gate_interaction_relationship;
            else if(application_friends_notification_gates(interaction_user,&interaction_gates)) {
                input.known_gates|=notification_gate_interaction_relationship;
                if(interaction_gates) input.gates|=notification_gate_interaction_relationship;
            }
        }
    }
    const MessageNotificationDevice device{a->preferences.desktop_enabled,a->preferences.message_sounds_enabled};
    auto outputs=message_notification_outputs({&input,channel->id==state.selected_channel_id,
        a->preferences.selected_message_sounds_enabled},device);
    if(!kNotificationMessageAlerts) { outputs.selected_sound=false; outputs.sound=NotificationMessageSoundRoute::none; }
    // Selected message3 is direct and precedes preview/ordinary transport. It
    // shares message1's sound enablement, but never goes through the throttle.
    if(outputs.selected_sound) sound_submit(n,2,n.audio_epoch);
    if(!outputs.ordinary) return;
    Utf8View author{}; if(!gateway_client_event_message_author_name(event,payload,&author)) return;
    NotificationEntityScope scope{a,channel->guild_id};
    if(!author.bytes) author=application_notification_entity(&scope,MessageMarkdownEntityKind::user,message.author_id);
    if(contains_nul(author)) reset_value(&author);
    if(author.bytes>256) author=utf8_literal("New message");
    char body[1024];
    Utf8View text=preview(*a,channel->guild_id,message.content,body,sizeof(body));
    // A shared Checkpoint card has no text: the body names the card, as the conversation previews do.
    Utf8View card{};
    if(!message.content.bytes&&gateway_client_event_message_checkpoint(event,payload,&card)&&card.bytes) text=card;
    // The title and body are projected before the ordinary sound branch: an invalid author projection must
    // not produce that sound (the selected message3 has already been handled).
    if(outputs.sound==NotificationMessageSoundRoute::direct) sound_submit(n,1,n.audio_epoch);
    else if(outputs.sound==NotificationMessageSoundRoute::popup) sound_throttled(n,1,n.audio_epoch);
    if(!has_popup_sink || !outputs.popup) return;
    auto* display=ensure_display(n);
    if(!display) { log_write(LogLevel::warning,"notifications","display_storage_unavailable"); return; }
    // The author's cached avatar bitmap, when resident; the queue copies the URI.
    char avatar_uri[512];
    Utf8View avatar{};
    if(message.author_id) {
        Utf8View hash{};
        if(!gateway_client_event_message_author_avatar_hash(event,payload,&hash)) reset_value(&hash);
        if(const auto* user=user_store_find(a->account_ui->user_store,message.author_id))
            if(user->avatar_hash_bytes) hash=user_store_avatar_hash(*user);
        avatar=application_notification_avatar_uri(message.author_id,hash,{avatar_uri,sizeof(avatar_uri)});
    }
    const auto admitted=desktop_notification_queue_enqueue(&display->queue,
        {n.profile,n.generation,channel->id,message.id,author,text,avatar,kNotificationMessageAlerts,policy_channel->id,
            outputs.sound==NotificationMessageSoundRoute::popup?n.audio_epoch:0,
            outputs.sound==NotificationMessageSoundRoute::popup?1u:0u});
    if(!admitted.ok()) log_u64(LogLevel::warning,"notifications","display_admission_error",static_cast<u64>(admitted.error));
    else {
#if defined(MAICORD_NOTIFICATIONS_ANDROID)
        admit(n,message.id,message.author_id,channel_is_private(channel->type)?DesktopNotificationKind::direct:
            message_read_badge(input,n.mention_on_all)==MessageReadBadge::mention?DesktopNotificationKind::mention:
            DesktopNotificationKind::message);
#endif
        post_continuation(*a,n);
    }
}
}
