// Voice calls on Android, integrated as a calling app (README.md, "Calls"). The client's voice session drives it each
// loop turn (call_state.hpp decides the steps); every system call goes through JNI on the main thread, and the
// framework's callbacks come back on the main thread too (the main executor and the main looper) through one
// java.lang.reflect.Proxy whose handler is MainActivity (no class of its own in the dex).
//
// - Telecom (Android 14+, the transactional API that androidx core-telecom uses): a self-managed phone account and
//   one call per session, so Bluetooth hands-free, cars and watches show it and answer or end it, a cellular call
//   holds it, and Telecom sets the communication audio mode, takes the audio focus and routes the audio (its
//   endpoints). Without Telecom (Android 13, a device without it, a refused call): the audio mode, the focus and the
//   communication device are set here (AudioManager), a plugged headset is told by its broadcast.
// - The route: call_route_decide over the endpoints offered; the call page's route sheet picks one. Voice-only calls
//   on the phone's own speaker or earpiece watch the proximity sensor (the earpiece when held to the ear), and while
//   the activity is visible a proximity wake lock turns the screen off at the ear.
// - The foreground service (StayService) with the ongoing CallStyle notification (hang up, mute, deafen) replaces Stay
//   connected's for the call: microphone (and camera, media projection for screen share) types, started while visible
//   (Android 14 refuses them from the background); the microphone permission is asked for at the call's start.
// - An incoming DM or group call rings with a CallStyle notification (answer, decline) and a full-screen intent,
//   allowed on Android 14+ to apps with calling (fsi-limits); Answer opens the activity, which joins the call.
// - Picture-in-picture: while the call page shows video, the activity enters it on its own when the user leaves
//   (auto-enter), with mute and hang up as its actions.
#include "call.hpp"
#include "permissions.hpp"
#include "stay_connected.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../chat/private_channel.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "../shell/window_state.hpp"
#include "../account/account_presentation.hpp"
#include "../voice/call.hpp"
#include "../voice/voice.hpp"
#include "../media/media.hpp"
#include "../chat/composer/composer.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/app/gateway/client_voice.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/platform/window/window.hpp"
#include "maicord/protocol/voice/participants.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/media/atlas.hpp"
#include "maicord/ui/guild/icon_media.hpp"
#include "maicord/ui/shell/text_presentation.hpp"
#include "maicord/core/android/permission.hpp"
#include "maicord/sys/android/bionic.hpp"

namespace maicord::app_detail {
namespace {

constexpr const char* kContext = "android/content/Context";
constexpr const char* kIntent = "android/content/Intent";
constexpr const char* kBuilder = "android/app/Notification$Builder";
constexpr char kAudio[] = "android/media/AudioManager";
constexpr char kControl[] = "android/telecom/CallControl";
constexpr char kList[] = "java/util/List";
constexpr char kActionPrefix[] = "io.github.maj113.MaiCord.CALL_";
constexpr char kHangUp[] = "io.github.maj113.MaiCord.CALL_HANG_UP", kMute[] = "io.github.maj113.MaiCord.CALL_MUTE",
               kDeafen[] = "io.github.maj113.MaiCord.CALL_DEAFEN", kDecline[] = "io.github.maj113.MaiCord.CALL_DECLINE",
               kAnswer[] = "io.github.maj113.MaiCord.CALL_ANSWER", kOpen[] = "io.github.maj113.MaiCord.CALL_OPEN",
               kMissed[] = "io.github.maj113.MaiCord.CALL_MISSED";
constexpr char kHeadsetPlug[] = "android.intent.action.HEADSET_PLUG";
constexpr jint kImmutable = 0x04000000;             // PendingIntent.FLAG_IMMUTABLE
constexpr jint kModeNormal = 0, kModeCommunication = 3; // AudioManager.MODE_*
constexpr jint kFocusGain = 1, kFocusLossTransient = -2, kFocusLossTransientDuck = -3; // AudioManager.AUDIOFOCUS_*
constexpr jint kUsageVoiceCommunication = 2, kContentSpeech = 1; // AudioAttributes
constexpr jint kTypeMediaProjection = 0x20, kTypeCamera = 0x40, kTypeMicrophone = 0x80, kTypeSpecialUse = 0x40000000;
constexpr jint kProximitySensor = 8;          // Sensor.TYPE_PROXIMITY
constexpr jint kProximityScreenOff = 32;      // PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK
constexpr jint kWaitForNoProximity = 1;       // PowerManager.RELEASE_FLAG_WAIT_FOR_NO_PROXIMITY
constexpr jint kImportanceLow = 2, kImportanceHigh = 4;
constexpr jint kFlagInsistent = 4;            // Notification.FLAG_INSISTENT: the ring repeats
constexpr jint kForegroundImmediate = 1;      // Notification.FOREGROUND_SERVICE_IMMEDIATE
constexpr jint kDirectionIncoming = 1, kDirectionOutgoing = 2, kAudioCall = 1, kVideoCall = 2; // CallAttributes
constexpr jint kSupportsSetInactive = 2, kSupportsVideo = 16;
constexpr jint kSelfManaged = 0x800, kTransactional = 0x40000, kVideoCalling = 0x408; // PhoneAccount.CAPABILITY_*
constexpr jint kDisconnectLocal = 2, kDisconnectRemote = 3, kDisconnectRejected = 6;  // DisconnectCause
constexpr u32 kRoutes = 8;
// The tag and id of the ringing notification (the ongoing one is the service's, id 1).
constexpr char kRingTag[] = "call";
constexpr jint kRingId = 2;

struct Call {
    CallSession session;
    CallRouting routing;
    // Global references: the Proxy of the framework callbacks and the main executor that calls them; Telecom's phone
    // account and call; the audio focus request of the path without Telecom; the routes offered (Telecom's
    // CallEndpoint list or AudioManager's devices); the proximity sensor, its manager and the screen-off wake lock.
    jobject proxy, executor, account, control, focus, routes, sensors, proximity, screen_lock, headset_receiver;
    CallRoute kinds[kRoutes];
    u32 route_count;
    u64 telecom_channel;   // the channel Telecom's call (or its pending addCall) is for
    u64 started_ms;        // the ongoing notification's chronometer
    u32 types;             // the service's foreground types as last started
    void (*share_ready)();
    float proximity_range, pip_width, pip_height;
    // Telecom checked (and usable); the session on Telecom, the routes Telecom's endpoints, the ring Telecom's
    // incoming call; the audio path without Telecom; the sensor covered and watched; the activity visible; the call
    // held (and deafened for it); the ring declined here; the screen shared; picture-in-picture's auto-enter, and in it.
    bool checked, telecom_ok, telecom, endpoints, incoming, audio_mode, near, sensing, visible, held, held_deaf,
        declined, sharing, pip_auto, pip;
};
Call g;

// The framework's own icon `id` (android.R.drawable: public resource ids, which never change), which needs no resource
// in the APK.
constexpr jint kIconSpeakNow = 0x010800A4;    // ic_btn_speak_now
constexpr jint kIconCallMute = 0x01080076;    // stat_notify_call_mute
constexpr jint kIconSilentMode = 0x01080031;  // ic_lock_silent_mode
constexpr jint kIconCloseCancel = 0x01080038; // ic_menu_close_clear_cancel

jobject system_icon(JniScope& jni, jint id) noexcept {
    return jni.call_static("android/graphics/drawable/Icon", "createWithResource",
                           "(Ljava/lang/String;I)Landroid/graphics/drawable/Icon;", jni.text("android"), id);
}

jobject intent_for(JniScope& jni, const char* component, const char* action, u64 channel) noexcept {
    jobject intent = jni_own_intent(jni, component);
    jni.call<jobject>(intent, kIntent, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;", jni.text(action));
    jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;J)Landroid/content/Intent;",
                      jni.text("channel"), static_cast<jlong>(channel));
    return intent;
}

// A broadcast to Broadcasts (the notification's buttons) or the activity (answer, open), for `channel`.
jobject pending(JniScope& jni, const char* action, u64 channel, bool activity) noexcept {
    jobject intent = intent_for(
        jni, activity ? "io.github.maj113.MaiCord.MainActivity" : "io.github.maj113.MaiCord.Broadcasts", action,
        channel);
    return jni_pending_intent(jni, activity ? "getActivity" : "getBroadcast", intent, kImmutable);
}

jstring channel_title(JniScope& jni, u64 channel_id) noexcept {
    char storage[128];
    Utf8View title = utf8_literal("Voice call");
    if (auto* ui = g_app.account_ui)
        if (const auto* channel = chat_state_store_find_channel(ui->chat_state, channel_id))
            title = channel_is_private(channel->type)
                        ? private_channel_title(ui->chat_state, &ui->user_store, *channel, {storage, sizeof(storage)})
                        : chat_state_store_channel_name(ui->chat_state, *channel);
    char text[130];
    const u32 bytes = title.bytes < sizeof(text) - 1 ? title.bytes : sizeof(text) - 1;
    copy_bytes(text, title.data, bytes);
    text[bytes] = 0;
    return jni.text(text);
}

jobject builder_for(JniScope& jni, const char* channel, jobject style) noexcept {
    jobject builder = jni_notification_builder(jni, channel, jni_notification_icon(jni));
    jni.call<jobject>(builder, kBuilder, "setStyle", "(Landroid/app/Notification$Style;)Landroid/app/Notification$Builder;",
                      style);
    jni.call<jobject>(builder, kBuilder, "setCategory", "(Ljava/lang/String;)Landroid/app/Notification$Builder;",
                      jni.text("call"));
    jni.call<jobject>(builder, kBuilder, "setOngoing", "(Z)Landroid/app/Notification$Builder;", kJniTrue);
    return builder;
}

// A server's picture as Discord's call notification shows it (SystemUI rounds a Person's icon and badges it
// with the small icon): its icon from the image cache, else its acronym in white on Discord's blurple.
jobject guild_picture(JniScope& jni, const GuildRecord& guild) noexcept {
    MediaAssetKey key{};
    const bool icon = g_app.renderer.media_atlas &&
                      guild_icon_media_key(g_app.account_ui->chat_state, guild.id, &key, nullptr);
    const MediaAtlasResult resident = icon ? media_atlas_peek(g_app.renderer.media_atlas, key) : MediaAtlasResult{};
    constexpr u32 kMaximumExtent = 256; // the rail's icons are at most 128 pixels
    if (resident.ok() && resident.width && resident.height && resident.width <= kMaximumExtent &&
        resident.height <= kMaximumExtent) {
        const u32 bytes = resident.width * resident.height * 4u;
        auto* pixels = static_cast<u8*>(commit_pages(bytes));
        u32 width = 0, height = 0;
        jobject bitmap = nullptr;
        if (pixels && renderer_read_media_rgba(&g_app.renderer, key, {pixels, bytes}, &width, &height)) {
            // RGBA bytes to Bitmap's ARGB colours, in place.
            for (u32 i = 0; i < width * height; ++i) {
                const u8* p = pixels + i * 4;
                const u32 argb = u32{p[3]} << 24 | u32{p[0]} << 16 | u32{p[1]} << 8 | p[2];
                copy_bytes(pixels + i * 4, &argb, 4);
            }
            bitmap = jni_argb_bitmap(jni, static_cast<i32>(width), static_cast<i32>(height),
                                     reinterpret_cast<const u32*>(pixels));
        }
        if (pixels) pages_release(pixels, bytes);
        if (bitmap) return bitmap;
    }
    char storage[32];
    u32 characters = 0;
    const Utf8View acronym = ui_guild_acronym(chat_state_store_guild_name(g_app.account_ui->chat_state, guild),
                                              {storage, sizeof(storage) - 1}, &characters);
    storage[acronym.bytes] = 0;
    return jni_initials_bitmap(jni, jni.text(storage), characters);
}

// The call as a Person: its title, and its picture: in a DM the other user's avatar (written for notifications,
// decoded here: SystemUI cannot read the app's files), in a server its icon or acronym, as Discord's shows them.
jobject person(JniScope& jni, u64 channel) noexcept {
    auto* ui = g_app.account_ui;
    const u64 peer = ui ? private_channel_peer(ui->chat_state, channel) : 0;
    const auto* user = peer ? user_store_find(ui->user_store, peer) : nullptr;
    const auto* record = ui && !peer ? chat_state_store_find_channel(ui->chat_state, channel) : nullptr;
    const auto* guild = record && record->guild_id ? chat_state_store_find_guild(ui->chat_state, record->guild_id)
                                                   : nullptr;
    jobject bitmap = guild ? guild_picture(jni, *guild) : nullptr;
    char storage[512], text[513];
    const Utf8View uri =
        user ? application_notification_avatar_uri(peer, user_store_avatar_hash(*user), {storage, sizeof(storage)})
             : Utf8View{};
    if (uri.bytes && uri.bytes < sizeof(text)) {
        copy_bytes(text, uri.data, uri.bytes);
        text[uri.bytes] = 0;
        bitmap = jni_file_bitmap(jni, jni.text(text));
    }
    return jni_person(jni, channel_title(jni, channel), bitmap, true);
}

// A notification action. A title `colored` is white on Discord's light blue button: the system takes a
// background colour span over the whole title as the CallStyle button's colour, which One UI otherwise draws white,
// with the white text unreadable on it.
jobject action(JniScope& jni, jint icon, const char* title, jobject intent, bool colored = false) noexcept {
    jobject text = jni.text(title);
    if (colored) {
        constexpr jint kExclusive = 33; // Spanned.SPAN_EXCLUSIVE_EXCLUSIVE
        jobject span = jni.make("android/text/SpannableString", "(Ljava/lang/CharSequence;)V", text);
        const jint length = jni.call<jint>(span, "android/text/SpannableString", "length", "()I");
        jni.call<void>(span, "android/text/SpannableString", "setSpan", "(Ljava/lang/Object;III)V",
                       jni.make("android/text/style/BackgroundColorSpan", "(I)V", static_cast<jint>(0xFF94B8FFu)), 0,
                       length, kExclusive);
        jni.call<void>(span, "android/text/SpannableString", "setSpan", "(Ljava/lang/Object;III)V",
                       jni.make("android/text/style/ForegroundColorSpan", "(I)V", static_cast<jint>(0xFFFFFFFFu)), 0,
                       length, kExclusive);
        text = span;
    }
    jobject builder = jni.make("android/app/Notification$Action$Builder",
                               "(Landroid/graphics/drawable/Icon;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V",
                               system_icon(jni, icon), text, intent);
    return jni.call<jobject>(builder, "android/app/Notification$Action$Builder", "build",
                             "()Landroid/app/Notification$Action;");
}

// The ongoing call's notification, as Discord's: the conversation's or channel's name and picture, badged
// with a microphone on Discord's blurple (its small icon), its state ("Voice Connected", "Connecting…" until the voice
// connection is up, "Reconnecting…" when it drops after that, "On hold" while a cellular call holds it), the time in
// the call, Hang up (CallStyle's own button), then Mute or Unmute and Deafen or Undeafen.
jobject ongoing_notification(JniScope& jni) noexcept {
    const CallFacts& call = g.session.shown;
    jni_create_channel(jni, jni_system_service(jni, "notification"), "calls", "Calls", kImportanceLow);
    jobject style = jni.call_static("android/app/Notification$CallStyle", "forOngoingCall",
                                    "(Landroid/app/Person;Landroid/app/PendingIntent;)Landroid/app/Notification$CallStyle;",
                                    person(jni, call.channel), pending(jni, kHangUp, call.channel, false));
    jobject builder = builder_for(jni, "calls", style);
    jni.call<jobject>(builder, kBuilder, "setSmallIcon",
                      "(Landroid/graphics/drawable/Icon;)Landroid/app/Notification$Builder;",
                      system_icon(jni, kIconSpeakNow));
    jni.call<jobject>(builder, kBuilder, "setColor", "(I)Landroid/app/Notification$Builder;",
                      static_cast<jint>(0xFF5865F2u));
    jni.call<jobject>(builder, kBuilder, "setContentIntent", "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;",
                      pending(jni, kOpen, call.channel, true));
    jni.call<jobject>(builder, kBuilder, "setWhen", "(J)Landroid/app/Notification$Builder;",
                      static_cast<jlong>(g.started_ms));
    jni.call<jobject>(builder, kBuilder, "setUsesChronometer", "(Z)Landroid/app/Notification$Builder;", kJniTrue);
    jni.call<jobject>(builder, kBuilder, "setForegroundServiceBehavior", "(I)Landroid/app/Notification$Builder;",
                      kForegroundImmediate);
    jni.call<jobject>(builder, kBuilder, "setContentText", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      jni.text(g.held                   ? "On hold"
                               : call.connected         ? "Voice Connected"
                               : g.session.reconnecting ? "Reconnecting\xE2\x80\xA6"
                                                        : "Connecting\xE2\x80\xA6"));
    jni.call<jobject>(builder, kBuilder, "addAction", "(Landroid/app/Notification$Action;)Landroid/app/Notification$Builder;",
                      action(jni, kIconCallMute, call.mute ? "Unmute" : "Mute",
                             pending(jni, kMute, call.channel, false), true));
    jni.call<jobject>(builder, kBuilder, "addAction", "(Landroid/app/Notification$Action;)Landroid/app/Notification$Builder;",
                      action(jni, kIconSilentMode, call.deaf ? "Undeafen" : "Deafen",
                             pending(jni, kDeafen, call.channel, false), true));
    return jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
}

// The ongoing notification again (another mute or deafen state): NotificationManager.notify of the service's id.
void update_notification() noexcept {
    JniScope jni;
    jni.call<void>(jni.ok() ? jni_system_service(jni, "notification") : nullptr, "android/app/NotificationManager", "notify",
                   "(ILandroid/app/Notification;)V", 1, ongoing_notification(jni));
}

// The service with the call's notification and the foreground types it may hold: the microphone once its permission
// is granted, the camera likewise, media projection while sharing the screen; else the special use Stay connected
// declares (the call then still keeps the process in the foreground).
void post_service(JniScope& jni) noexcept {
    jint types = (android_permission_granted(jni, "android.permission.RECORD_AUDIO") ? kTypeMicrophone : 0) |
                 (android_permission_granted(jni, "android.permission.CAMERA") ? kTypeCamera : 0) |
                 (g.sharing ? kTypeMediaProjection : 0);
    if (!types) types = kTypeSpecialUse;
    jobject intent = jni_own_intent(jni, "io.github.maj113.MaiCord.StayService");
    jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;Landroid/os/Parcelable;)Landroid/content/Intent;",
                      jni.text("notification"), ongoing_notification(jni));
    jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;I)Landroid/content/Intent;", jni.text("types"),
                      types);
    jni.call<jobject>(jni_activity(), kContext, "startForegroundService",
                      "(Landroid/content/Intent;)Landroid/content/ComponentName;", intent);
    LogEvent("service").field("types", static_cast<u64>(static_cast<u32>(types))).field("ok", jni.ok())
        .write(jni.ok() ? LogLevel::info : LogLevel::warning, "call");
    // Refused (the background, as when a headset answers a ring): no type is held, and the scope goes on. Telecom's own
    // foreground delegate keeps the process and its microphone meanwhile; Android takes a CallStyle notification only
    // with the service, so it shows when the activity's return starts the service again.
    if (jni_exception_clear(jni.env)) g.types = 0;
}

void ring(u64 channel) noexcept {
    JniScope jni;
    if (!jni.ok()) return;
    jni_create_channel(jni, jni_system_service(jni, "notification"), "ringing", "Incoming calls", kImportanceHigh, true);
    jobject style = jni.call_static(
        "android/app/Notification$CallStyle", "forIncomingCall",
        "(Landroid/app/Person;Landroid/app/PendingIntent;Landroid/app/PendingIntent;)Landroid/app/Notification$CallStyle;",
        person(jni, channel), pending(jni, kDecline, channel, false), pending(jni, kAnswer, channel, true));
    jobject builder = builder_for(jni, "ringing", style);
    // Over the lock screen or with the screen off, the activity opens on its incoming call sheet.
    jni.call<jobject>(builder, kBuilder, "setFullScreenIntent",
                      "(Landroid/app/PendingIntent;Z)Landroid/app/Notification$Builder;",
                      pending(jni, kOpen, channel, true), kJniTrue);
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    const jclass type = notification ? jni.type("android/app/Notification") : nullptr;
    const jfieldID flags = type ? jni.env->GetFieldID(type, "flags", "I") : nullptr;
    if (flags)
        jni.env->SetIntField(notification, flags, jni.env->GetIntField(notification, flags) | kFlagInsistent);
    jni.call<void>(jni_system_service(jni, "notification"), "android/app/NotificationManager", "notify",
                   "(Ljava/lang/String;ILandroid/app/Notification;)V", jni.text(kRingTag), kRingId, notification);
    jni.call<void>(jni_activity(), "android/app/Activity", "setShowWhenLocked", "(Z)V", kJniTrue);
    jni.call<void>(jni_activity(), "android/app/Activity", "setTurnScreenOn", "(Z)V", kJniTrue);
    log_write(jni.ok() ? LogLevel::info : LogLevel::warning, "call", "ring");
}

// The ring of `channel` stopped without an answer here, a decline here or the user in the call from another device:
// as Discord's, the ringing notification becomes a silent "Missed call" with the call's name and picture, whose tap
// opens the conversation.
void missed_call(JniScope& jni, u64 channel) noexcept {
    jobject builder = jni_notification_builder(jni, "ringing", jni_notification_icon(jni));
    jni.call<jobject>(builder, kBuilder, "setContentTitle", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      channel_title(jni, channel));
    jni.call<jobject>(builder, kBuilder, "setContentText", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      jni.text("Missed call"));
    jobject picture = jni.call<jobject>(person(jni, channel), "android/app/Person", "getIcon",
                                        "()Landroid/graphics/drawable/Icon;");
    jni.call<jobject>(builder, kBuilder, "setLargeIcon",
                      "(Landroid/graphics/drawable/Icon;)Landroid/app/Notification$Builder;", picture);
    jni.call<jobject>(builder, kBuilder, "setCategory", "(Ljava/lang/String;)Landroid/app/Notification$Builder;",
                      jni.text("missed_call"));
    jni.call<jobject>(builder, kBuilder, "setSilent", "(Z)Landroid/app/Notification$Builder;", kJniTrue);
    jni.call<jobject>(builder, kBuilder, "setAutoCancel", "(Z)Landroid/app/Notification$Builder;", kJniTrue);
    jni.call<jobject>(builder, kBuilder, "setContentIntent", "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;",
                      pending(jni, kMissed, channel, true));
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    jni.call<void>(notification ? jni_system_service(jni, "notification") : nullptr, "android/app/NotificationManager",
                   "notify", "(Ljava/lang/String;ILandroid/app/Notification;)V", jni.text(kRingTag), kRingId,
                   notification);
    log_write(jni.ok() ? LogLevel::info : LogLevel::warning, "call", "missed");
}

// The ring ends: its notification goes, or turns into the missed call of `missed` when that is nonzero.
void ring_end(u64 missed) noexcept {
    JniScope jni;
    if (missed && jni.ok()) missed_call(jni, missed);
    else
        jni.call<void>(jni.ok() ? jni_system_service(jni, "notification") : nullptr, "android/app/NotificationManager",
                       "cancel", "(Ljava/lang/String;I)V", jni.text(kRingTag), kRingId);
    jni.call<void>(jni_activity(), "android/app/Activity", "setShowWhenLocked", "(Z)V", kJniFalse);
    jni.call<void>(jni_activity(), "android/app/Activity", "setTurnScreenOn", "(Z)V", kJniFalse);
}

// Whether the user is in the call of `channel` from any device (a voice state of theirs there).
bool joined_elsewhere(u64 channel) noexcept {
    const auto* ui = g_app.account_ui;
    const VoiceState* state = ui ? voice_state_store_find(ui->voice_states, 0, ui->chat_state.self_user_id) : nullptr;
    return state && state->channel_id == channel;
}

void wake() noexcept {
    application_repaint();
    if (g_app.window) window_wake(g_app.window);
}

// The Proxy of every callback interface the call uses (Telecom's call callbacks and results, the audio focus, the
// communication device, the proximity sensor), made once with the main executor.
bool ensure_proxy(JniScope& jni) noexcept {
    if (g.proxy) return true;
    const char* names[] = {"android/media/AudioManager$OnAudioFocusChangeListener",
                           "android/media/AudioManager$OnCommunicationDeviceChangedListener",
                           "android/hardware/SensorEventListener", "android/os/OutcomeReceiver",
                           "android/telecom/CallControlCallback", "android/telecom/CallEventCallback"};
    // Telecom's two callback interfaces are Android 14's.
    const jsize count = android_get_device_api_level() >= 34 ? 6 : 4;
    const jclass type = jni.type("java/lang/Class");
    jobjectArray interfaces = type ? jni.env->NewObjectArray(count, type, nullptr) : nullptr;
    for (jsize i = 0; interfaces && i < count && jni.ok(); ++i)
        jni.env->SetObjectArrayElement(interfaces, i, jni.type(names[i]));
    jobject loader = jni.call<jobject>(jni_activity(), kContext, "getClassLoader", "()Ljava/lang/ClassLoader;");
    g.proxy = jni_global(jni, jni.call_static("java/lang/reflect/Proxy", "newProxyInstance",
                                          "(Ljava/lang/ClassLoader;[Ljava/lang/Class;Ljava/lang/reflect/InvocationHandler;)"
                                          "Ljava/lang/Object;",
                                          loader, interfaces, jni_activity()));
    g.executor = jni_global(jni, jni.call<jobject>(jni_activity(), kContext, "getMainExecutor",
                                               "()Ljava/util/concurrent/Executor;"));
    if (!g.proxy || !g.executor) {
        jni_drop(jni.env, &g.proxy);
        jni_drop(jni.env, &g.executor);
        log_write(LogLevel::warning, "call", "proxy_unavailable");
        return false;
    }
    return true;
}

CallRoute endpoint_kind(jint type) noexcept {
    switch (type) {
    case 1: return CallRoute::earpiece;  // CallEndpoint.TYPE_EARPIECE
    case 2: return CallRoute::bluetooth; // TYPE_BLUETOOTH
    case 3: return CallRoute::wired;     // TYPE_WIRED_HEADSET
    case 4: return CallRoute::speaker;   // TYPE_SPEAKER
    default: return CallRoute::none;     // TYPE_STREAMING, TYPE_UNKNOWN
    }
}

CallRoute device_kind(jint type) noexcept {
    switch (type) {
    case 1: return CallRoute::earpiece;                                          // TYPE_BUILTIN_EARPIECE
    case 2: return CallRoute::speaker;                                           // TYPE_BUILTIN_SPEAKER
    case 3: case 4: case 11: case 22: return CallRoute::wired;                   // wired, USB
    case 7: case 23: case 26: case 27: return CallRoute::bluetooth;              // SCO, hearing aid, LE audio
    default: return CallRoute::none;
    }
}

// A route's kind: Telecom's CallEndpoint, or else AudioManager's AudioDeviceInfo.
CallRoute kind_of(JniScope& jni, jobject route, bool endpoint) noexcept {
    if (!route) return CallRoute::none;
    return endpoint ? endpoint_kind(jni.call<jint>(route, "android/telecom/CallEndpoint", "getEndpointType", "()I"))
                    : device_kind(jni.call<jint>(route, "android/media/AudioDeviceInfo", "getType", "()I"));
}

void proximity_follow(JniScope& jni) noexcept;

// Asks for `route` (the first offered of its kind); the system answers with the route it took.
void select(JniScope& jni, CallRoute route) noexcept {
    for (u32 i = 0; i < g.route_count; ++i) {
        if (g.kinds[i] != route) continue;
        jobject target = jni.call<jobject>(g.routes, kList, "get", "(I)Ljava/lang/Object;", static_cast<jint>(i));
        if (g.endpoints)
            jni.call<void>(g.control, kControl, "requestCallEndpointChange",
                           "(Landroid/telecom/CallEndpoint;Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                           target, g.executor, g.proxy);
        else if (jni.call<jboolean>(jni_system_service(jni, "audio"), kAudio, "setCommunicationDevice",
                                    "(Landroid/media/AudioDeviceInfo;)Z", target))
            g.routing.current = route;
        LogEvent("route_request").field("route", static_cast<u64>(route)).field("ok", jni.ok())
            .write(LogLevel::info, "call");
        return;
    }
}

void route_follow(JniScope& jni) noexcept {
    u8 offered = 0;
    for (u32 i = 0; i < g.route_count; ++i)
        if (g.kinds[i] != CallRoute::none) offered |= call_route_bit(g.kinds[i]);
    const CallRoute want = call_route_decide(&g.routing, offered, g.session.shown.video, g.near);
    if (want != g.routing.current && want != CallRoute::none) select(jni, want);
    proximity_follow(jni);
}

// The routes offered: Telecom's endpoints (onAvailableCallEndpointsChanged) or the communication devices.
void take_routes(JniScope& jni, jobject list, bool endpoints) noexcept {
    jni_drop(jni.env, &g.routes);
    g.routes = jni_global(jni, list);
    g.endpoints = endpoints;
    const jint size = jni.call<jint>(g.routes, kList, "size", "()I");
    g.route_count = 0;
    for (jint i = 0; i < size && g.route_count < kRoutes; ++i)
        g.kinds[g.route_count++] =
            kind_of(jni, jni.call<jobject>(g.routes, kList, "get", "(I)Ljava/lang/Object;", i), endpoints);
}

void read_devices(JniScope& jni) noexcept {
    jobject audio = jni_system_service(jni, "audio");
    take_routes(jni, jni.call<jobject>(audio, kAudio, "getAvailableCommunicationDevices", "()Ljava/util/List;"), false);
    g.routing.current = kind_of(jni, jni.call<jobject>(audio, kAudio, "getCommunicationDevice",
                                                       "()Landroid/media/AudioDeviceInfo;"), false);
}

// The proximity sensor while a voice-only call plays on the phone's own speaker or earpiece; with the activity visible,
// the proximity wake lock that turns the screen off at the ear.
void proximity_follow(JniScope& jni) noexcept {
    const CallRoute route = g.routing.current;
    const bool want = g.session.shown.channel && !g.session.shown.video &&
                      (route == CallRoute::earpiece || route == CallRoute::speaker);
    if (want != g.sensing) {
        if (!g.sensors) {
            g.sensors = jni_global(jni, jni_system_service(jni, "sensor"));
            jobject sensor = jni.call<jobject>(g.sensors, "android/hardware/SensorManager", "getDefaultSensor",
                                               "(I)Landroid/hardware/Sensor;", kProximitySensor);
            g.proximity = jni_global(jni, sensor);
            const jclass type = sensor ? jni.type("android/hardware/Sensor") : nullptr;
            const jmethodID range = type ? jni.env->GetMethodID(type, "getMaximumRange", "()F") : nullptr;
            g.proximity_range = range ? jni.env->CallFloatMethod(sensor, range) : 0;
        }
        if (want && g.proximity)
            g.sensing = jni.call<jboolean>(g.sensors, "android/hardware/SensorManager", "registerListener",
                                           "(Landroid/hardware/SensorEventListener;Landroid/hardware/Sensor;I)Z", g.proxy,
                                           g.proximity, static_cast<jint>(3)) &&
                        jni.ok();
        else if (!want && g.sensing) {
            jni.call<void>(g.sensors, "android/hardware/SensorManager", "unregisterListener",
                           "(Landroid/hardware/SensorEventListener;)V", g.proxy);
            g.sensing = g.near = false;
        }
    }
    const bool lock = g.sensing && g.visible;
    if (lock && !g.screen_lock)
        g.screen_lock = jni_global(jni, jni.call<jobject>(jni_system_service(jni, "power"), "android/os/PowerManager", "newWakeLock",
                                                      "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;",
                                                      kProximityScreenOff, jni.text("MaiCord:call")));
    if (!g.screen_lock) return;
    const bool held = jni.call<jboolean>(g.screen_lock, "android/os/PowerManager$WakeLock", "isHeld", "()Z");
    if (lock && !held) jni.call<void>(g.screen_lock, "android/os/PowerManager$WakeLock", "acquire", "()V");
    else if (!lock && held)
        jni.call<void>(g.screen_lock, "android/os/PowerManager$WakeLock", "release", "(I)V", kWaitForNoProximity);
}

// A cellular call (or another app's) took the call over: the session goes deaf (and so silent) until it is back,
// unless the user had deafened it already.
void hold(bool held) noexcept {
    if (held == g.held) return;
    g.held = held;
    const bool deaf = application_voice_view().self_deaf;
    if (held) {
        g.held_deaf = !deaf;
        if (!deaf) application_voice_toggle_deafen();
    } else if (g.held_deaf && deaf) {
        g.held_deaf = false;
        application_voice_toggle_deafen();
    }
    log_write(LogLevel::info, "call", held ? "held" : "resumed");
    if (g.session.shown.channel) update_notification();
}

// MainActivity.onProxy: a framework callback through the Proxy, on the main thread.
jobject on_proxy(JNIEnv* env, jclass, jstring method, jobjectArray arguments) {
    JniScope jni;
    char name[40] = {};
    if (const char* text = method ? env->GetStringUTFChars(method, nullptr) : nullptr) {
        for (u32 i = 0; i + 1 < sizeof(name) && text[i]; ++i) name[i] = text[i];
        env->ReleaseStringUTFChars(method, text);
    }
    const auto is = [&name](const char* expected) noexcept { return c_string_equal(name, expected); };
    const jsize count = arguments ? env->GetArrayLength(arguments) : 0;
    jobject first = count ? env->GetObjectArrayElement(arguments, 0) : nullptr;
    jobject last = count ? env->GetObjectArrayElement(arguments, count - 1) : nullptr;
    // CallControlCallback: each request is done (the last argument's Consumer takes true).
    const bool request = is("onSetActive") || is("onSetInactive") || is("onAnswer") || is("onDisconnect");
    if (!g.telecom_channel && (request || is("onAvailableCallEndpointsChanged") || is("onCallEndpointChanged") ||
                               is("onMuteStateChanged"))) {
        // Telecom's callbacks of a call that ended (they come after its disconnect): only answered.
    } else if (is("onSetActive") || is("onSetInactive")) hold(is("onSetInactive"));
    else if (is("onAnswer")) application_private_call_answer(g.telecom_channel, true);
    else if (is("onDisconnect")) {
        if (g.session.shown.channel) application_voice_leave();
        else if (g.session.shown.ringing) application_private_call_answer(g.session.shown.ringing, false);
        jni_drop(jni.env, &g.control);
        g.telecom_channel = 0;
    } else if (is("onCallStreamingStarted"))
        jni.call<void>(last, "java/util/function/Consumer", "accept", "(Ljava/lang/Object;)V",
                       jni.call_static("java/lang/Boolean", "valueOf", "(Z)Ljava/lang/Boolean;", kJniFalse));
    else if (is("onResult")) {
        // addCall's answer is the call's CallControl; the other requests answer null.
        if (first && jni.env->IsInstanceOf(first, jni.type(kControl))) {
            g.control = jni_global(jni, first);
            // The session already runs on it: a ring answered before Telecom's answer came, or a connected join.
            if (g.session.shown.channel == g.telecom_channel && g.incoming)
                jni.call<void>(g.control, kControl, "answer",
                               "(ILjava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                               g.session.shown.video ? kVideoCall : kAudioCall, g.executor, g.proxy);
            else if (g.session.shown.channel == g.telecom_channel && g.session.shown.connected)
                jni.call<void>(g.control, kControl, "setActive",
                               "(Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V", g.executor, g.proxy);
            g.incoming = g.incoming && g.session.shown.channel != g.telecom_channel;
        }
    } else if (is("onError")) {
        LogEvent("telecom_error").field("pending", !g.control).write(LogLevel::warning, "call");
        if (!g.control && g.telecom_channel) {
            // Telecom refused the call (another call holds it, the system is busy): the audio path without it.
            g.telecom_channel = 0;
            g.telecom = false;
        }
    } else if (is("onAvailableCallEndpointsChanged")) {
        take_routes(jni, first, true);
        route_follow(jni);
    } else if (is("onCallEndpointChanged")) {
        g.routing.current = endpoint_kind(jni.call<jint>(first, "android/telecom/CallEndpoint", "getEndpointType", "()I"));
        LogEvent("route").field("route", static_cast<u64>(g.routing.current)).write(LogLevel::info, "call");
        route_follow(jni);
    } else if (is("onMuteStateChanged")) {
        // A headset's mute button: the session follows Telecom's mute.
        const bool muted = jni.call<jboolean>(first, "java/lang/Boolean", "booleanValue", "()Z");
        if (muted != application_voice_view().self_mute) application_voice_toggle_mute();
    } else if (is("onCommunicationDeviceChanged") && g.audio_mode) {
        read_devices(jni);
        LogEvent("route").field("route", static_cast<u64>(g.routing.current)).write(LogLevel::info, "call");
        route_follow(jni);
    } else if (is("onAudioFocusChange")) {
        const jint change = jni.call<jint>(first, "java/lang/Integer", "intValue", "()I");
        if (change == kFocusGain || change == kFocusLossTransient || change == kFocusLossTransientDuck)
            hold(change != kFocusGain);
    } else if (is("onSensorChanged")) {
        const jclass type = jni.type("android/hardware/SensorEvent");
        const jfieldID field = type ? env->GetFieldID(type, "values", "[F") : nullptr;
        auto* values = field ? static_cast<jfloatArray>(env->GetObjectField(first, field)) : nullptr;
        jfloat distance = 0;
        if (values) env->GetFloatArrayRegion(values, 0, 1, &distance);
        const bool near = distance < g.proximity_range;
        if (near != g.near) {
            g.near = near;
            LogEvent("proximity").field("near", near).write(LogLevel::info, "call");
            route_follow(jni);
        }
    }
    if (request)
        jni.call<void>(last, "java/util/function/Consumer", "accept", "(Ljava/lang/Object;)V",
                       jni.call_static("java/lang/Boolean", "valueOf", "(Z)Ljava/lang/Boolean;", kJniTrue));
    wake();
    return nullptr;
}

// MaiCord's self-managed phone account for transactional calls, registered once per process: Android 14+ with Telecom.
bool telecom_ready(JniScope& jni) noexcept {
    if (g.checked) return g.telecom_ok;
    g.checked = true;
    jobject manager = jni.call<jobject>(jni_activity(), kContext, "getPackageManager",
                                        "()Landroid/content/pm/PackageManager;");
    if (android_get_device_api_level() < 34 ||
        !jni.call<jboolean>(manager, "android/content/pm/PackageManager", "hasSystemFeature", "(Ljava/lang/String;)Z",
                            jni.text("android.software.telecom")))
        return false;
    jobject component = jni.make("android/content/ComponentName", "(Landroid/content/Context;Ljava/lang/String;)V",
                                 jni_activity(), jni.text("io.github.maj113.MaiCord.MainActivity"));
    jobject handle = jni.make("android/telecom/PhoneAccountHandle",
                              "(Landroid/content/ComponentName;Ljava/lang/String;)V", component, jni.text("MaiCord"));
    jobject builder = jni.call_static("android/telecom/PhoneAccount", "builder",
                                      "(Landroid/telecom/PhoneAccountHandle;Ljava/lang/CharSequence;)"
                                      "Landroid/telecom/PhoneAccount$Builder;",
                                      handle, jni.text("MaiCord"));
    jni.call<jobject>(builder, "android/telecom/PhoneAccount$Builder", "setCapabilities",
                      "(I)Landroid/telecom/PhoneAccount$Builder;", kSelfManaged | kTransactional | kVideoCalling);
    jni.call<void>(jni_system_service(jni, "telecom"), "android/telecom/TelecomManager", "registerPhoneAccount",
                   "(Landroid/telecom/PhoneAccount;)V",
                   jni.call<jobject>(builder, "android/telecom/PhoneAccount$Builder", "build",
                                     "()Landroid/telecom/PhoneAccount;"));
    g.account = jni_global(jni, handle);
    g.telecom_ok = g.account != nullptr;
    log_write(g.telecom_ok ? LogLevel::info : LogLevel::warning, "call",
              g.telecom_ok ? "telecom_account" : "telecom_unavailable");
    return g.telecom_ok;
}

// Telecom's call for `channel`, incoming (a ring) or outgoing (a join); its CallControl comes with onResult.
bool telecom_add(JniScope& jni, u64 channel, bool incoming) noexcept {
    if (!telecom_ready(jni)) return false;
    char address[40] = "maicord:";
    decimal_write(address + 8, channel);
    jobject builder = jni.make("android/telecom/CallAttributes$Builder",
                               "(Landroid/telecom/PhoneAccountHandle;ILjava/lang/CharSequence;Landroid/net/Uri;)V",
                               g.account, incoming ? kDirectionIncoming : kDirectionOutgoing,
                               channel_title(jni, channel),
                               jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                               jni.text(address)));
    jni.call<jobject>(builder, "android/telecom/CallAttributes$Builder", "setCallType",
                      "(I)Landroid/telecom/CallAttributes$Builder;", g.session.shown.video ? kVideoCall : kAudioCall);
    jni.call<jobject>(builder, "android/telecom/CallAttributes$Builder", "setCallCapabilities",
                      "(I)Landroid/telecom/CallAttributes$Builder;", kSupportsSetInactive | kSupportsVideo);
    jni.call<void>(jni_system_service(jni, "telecom"), "android/telecom/TelecomManager", "addCall",
                   "(Landroid/telecom/CallAttributes;Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;"
                   "Landroid/telecom/CallControlCallback;Landroid/telecom/CallEventCallback;)V",
                   jni.call<jobject>(builder, "android/telecom/CallAttributes$Builder", "build",
                                     "()Landroid/telecom/CallAttributes;"),
                   g.executor, g.proxy, g.proxy, g.proxy);
    LogEvent("telecom_add").field("incoming", incoming).field("ok", jni.ok()).write(LogLevel::info, "call");
    if (!jni.ok()) return false;
    g.telecom_channel = channel;
    return true;
}

void telecom_end(JniScope& jni, jint cause) noexcept {
    jobject reason = g.control ? jni.make("android/telecom/DisconnectCause", "(I)V", cause) : nullptr;
    jni.call<void>(reason ? g.control : nullptr, kControl, "disconnect",
                   "(Landroid/telecom/DisconnectCause;Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                   reason, g.executor, g.proxy);
    jni_drop(jni.env, &g.control);
    g.telecom_channel = 0;
    g.incoming = false;
}

// Without Telecom: the communication mode (the platform's echo canceller, the voice call volume and route), the
// audio focus (other apps pause or duck; a phone call takes it) and the communication device's changes.
void audio_begin(JniScope& jni) noexcept {
    jobject audio = jni_system_service(jni, "audio");
    jni.call<void>(audio, kAudio, "setMode", "(I)V", kModeCommunication);
    jobject attributes = jni.make("android/media/AudioAttributes$Builder", "()V");
    jni.call<jobject>(attributes, "android/media/AudioAttributes$Builder", "setUsage",
                      "(I)Landroid/media/AudioAttributes$Builder;", kUsageVoiceCommunication);
    jni.call<jobject>(attributes, "android/media/AudioAttributes$Builder", "setContentType",
                      "(I)Landroid/media/AudioAttributes$Builder;", kContentSpeech);
    jobject request = jni.make("android/media/AudioFocusRequest$Builder", "(I)V", kFocusGain);
    jni.call<jobject>(request, "android/media/AudioFocusRequest$Builder", "setAudioAttributes",
                      "(Landroid/media/AudioAttributes;)Landroid/media/AudioFocusRequest$Builder;",
                      jni.call<jobject>(attributes, "android/media/AudioAttributes$Builder", "build",
                                        "()Landroid/media/AudioAttributes;"));
    jni.call<jobject>(request, "android/media/AudioFocusRequest$Builder", "setOnAudioFocusChangeListener",
                      "(Landroid/media/AudioManager$OnAudioFocusChangeListener;)Landroid/media/AudioFocusRequest$Builder;",
                      g.proxy);
    g.focus = jni_global(jni, jni.call<jobject>(request, "android/media/AudioFocusRequest$Builder", "build",
                                            "()Landroid/media/AudioFocusRequest;"));
    jni.call<jint>(audio, kAudio, "requestAudioFocus", "(Landroid/media/AudioFocusRequest;)I", g.focus);
    jni.call<void>(audio, kAudio, "addOnCommunicationDeviceChangedListener",
                   "(Ljava/util/concurrent/Executor;Landroid/media/AudioManager$OnCommunicationDeviceChangedListener;)V",
                   g.executor, g.proxy);
    // A wired headset plugged in or out: Broadcasts brings it (a receiver registered while the call runs).
    auto* type = jni_app_class(jni, "io.github.maj113.MaiCord.Broadcasts");
    const jmethodID make = type ? jni.env->GetMethodID(type, "<init>", "()V") : nullptr;
    g.headset_receiver = jni_global(jni, make ? jni.env->NewObject(type, make) : nullptr);
    jni.call<jobject>(g.headset_receiver ? jni_activity() : nullptr, kContext, "registerReceiver",
                      "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)Landroid/content/Intent;",
                      g.headset_receiver, jni.make("android/content/IntentFilter", "(Ljava/lang/String;)V",
                                                   jni.text(kHeadsetPlug)));
    g.audio_mode = jni.ok();
    read_devices(jni);
    LogEvent("audio_mode").field("ok", g.audio_mode).write(g.audio_mode ? LogLevel::info : LogLevel::warning, "call");
}

void audio_end(JniScope& jni) noexcept {
    jobject audio = jni_system_service(jni, "audio");
    jni.call<void>(audio, kAudio, "clearCommunicationDevice", "()V");
    jni.call<void>(audio, kAudio, "removeOnCommunicationDeviceChangedListener",
                   "(Landroid/media/AudioManager$OnCommunicationDeviceChangedListener;)V", g.proxy);
    if (g.focus)
        jni.call<jint>(audio, kAudio, "abandonAudioFocusRequest", "(Landroid/media/AudioFocusRequest;)I", g.focus);
    jni.call<void>(audio, kAudio, "setMode", "(I)V", kModeNormal);
    jni.call<void>(g.headset_receiver ? jni_activity() : nullptr, kContext, "unregisterReceiver",
                   "(Landroid/content/BroadcastReceiver;)V", g.headset_receiver);
    jni_drop(jni.env, &g.focus);
    jni_drop(jni.env, &g.headset_receiver);
    g.audio_mode = false;
}

// The call page with video enters picture-in-picture by itself when the user leaves the app (Android 12+ auto-enter),
// 16:9, with Mute and Hang up; elsewhere it does not.
void picture_in_picture_follow() noexcept {
    const bool want = g.session.shown.channel && g.session.shown.video && application_call_visible();
    if (want == g.pip_auto) return;
    JniScope jni;
    jobject builder = jni.ok() ? jni.make("android/app/PictureInPictureParams$Builder", "()V") : nullptr;
    constexpr char kPip[] = "android/app/PictureInPictureParams$Builder";
    jni.call<jobject>(builder, kPip, "setAutoEnterEnabled", "(Z)Landroid/app/PictureInPictureParams$Builder;",
                      static_cast<jboolean>(want));
    if (want) {
        jni.call<jobject>(builder, kPip, "setAspectRatio",
                          "(Landroid/util/Rational;)Landroid/app/PictureInPictureParams$Builder;",
                          jni.make("android/util/Rational", "(II)V", 16, 9));
        jobject actions = jni.make("java/util/ArrayList", "()V");
        const u64 channel = g.session.shown.channel;
        const jint icons[] = {kIconCallMute, kIconCloseCancel};
        const char* titles[] = {"Mute", "Hang up"};
        const char* names[] = {kMute, kHangUp};
        for (u32 i = 0; i < 2; ++i)
            jni.call<jboolean>(actions, "java/util/ArrayList", "add", "(Ljava/lang/Object;)Z",
                               jni.make("android/app/RemoteAction",
                                        "(Landroid/graphics/drawable/Icon;Ljava/lang/CharSequence;Ljava/lang/CharSequence;"
                                        "Landroid/app/PendingIntent;)V",
                                        system_icon(jni, icons[i]), jni.text(titles[i]), jni.text(titles[i]),
                                        pending(jni, names[i], channel, false)));
        jni.call<jobject>(builder, kPip, "setActions", "(Ljava/util/List;)Landroid/app/PictureInPictureParams$Builder;",
                          actions);
    }
    jni.call<void>(jni_activity(), "android/app/Activity", "setPictureInPictureParams",
                   "(Landroid/app/PictureInPictureParams;)V",
                   jni.call<jobject>(builder, kPip, "build", "()Landroid/app/PictureInPictureParams;"));
    g.pip_auto = want && jni.ok();
    LogEvent("pip_auto").field("on", g.pip_auto).write(LogLevel::info, "call");
}

// The microphone's permission, asked for at a call's start while the activity is visible (permissions.hpp): the voice
// capture opens once it is granted (it checks each second), and the service then takes the microphone type.
void ask_microphone() noexcept {
    if (!application_window_minimized())
        application_android_permission(AndroidPermissionUse::call_microphone);
}

void begin(JniScope& jni, const CallFacts& call) noexcept {
    g.started_ms = clock_unix_milliseconds();
    g.routing = {0, CallRoute::none, CallRoute::none};
    g.held = g.held_deaf = false;
    if (g.telecom_channel == call.channel && g.incoming) {
        // The ring Telecom knows was answered here: its call is answered (onResult answers it if it comes later).
        jni.call<void>(g.control, kControl, "answer", "(ILjava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                       call.video ? kVideoCall : kAudioCall, g.executor, g.proxy);
        g.telecom = true;
    } else {
        if (g.telecom_channel) telecom_end(jni, kDisconnectLocal);
        g.telecom = telecom_add(jni, call.channel, false);
    }
    g.incoming = g.incoming && !g.control; // Answered now, or by onResult when its CallControl comes.
    if (!g.telecom) audio_begin(jni);
    application_android_stay_register();
    post_service(jni);
    ask_microphone();
    if (!g.telecom) route_follow(jni);
}

void end(JniScope& jni) noexcept {
    if (g.telecom) telecom_end(jni, kDisconnectLocal);
    else audio_end(jni);
    g.telecom = g.sharing = false;
    g.types = 0;
    g.share_ready = nullptr;
    jni_drop(jni.env, &g.routes);
    g.route_count = 0;
    g.routing = {0, CallRoute::none, CallRoute::none};
    proximity_follow(jni);
    hold(false);
    // The ongoing notification goes with the call. Stopping the service removes it only while the service holds it;
    // a service the background refused leaves the one update_notification posted, ongoing and not dismissible.
    // Stay connected then posts its own under the same id, or the service stops.
    jni.call<void>(jni_system_service(jni, "notification"), "android/app/NotificationManager", "cancel", "(I)V", 1);
    application_android_stay_after_call();
}

// The activity's intent from the call's notifications: Answer joins the ringing call, the ongoing call's tap (or the
// full-screen intent) opens the call page. Each is taken once.
void take_intent(JniScope& jni) noexcept {
    static jmethodID get_intent, get_action;
    jobject intent = jni.call_cached<jobject>(get_intent, jni_activity(), "android/app/Activity", "getIntent",
                                              "()Landroid/content/Intent;");
    jstring action = jni.call_cached<jstring>(get_action, intent, kIntent, "getAction", "()Ljava/lang/String;");
    const char* text = action ? jni.env->GetStringUTFChars(action, nullptr) : nullptr;
    if (!text) return;
    const bool answer = c_string_equal(text, kAnswer);
    const bool page = !answer && c_string_equal(text, kOpen);
    const bool missed = c_string_equal(text, kMissed);
    jni.env->ReleaseStringUTFChars(action, text);
    if (!answer && !page && !missed) return;
    const u64 channel = static_cast<u64>(jni.call<jlong>(intent, kIntent, "getLongExtra", "(Ljava/lang/String;J)J",
                                                         jni.text("channel"), static_cast<jlong>(0)));
    jni.call<jobject>(intent, kIntent, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;", nullptr);
    if (answer) application_private_call_answer(channel, true);
    else if (missed) application_navigate_known_message(channel, 0);
    else if (g.session.shown.channel) application_call_open(0, 0);
}

// A camera in the call: the voice server's announced cameras (op 12).
bool camera_on() noexcept {
    GatewayClientVoiceVideoSnapshot snapshot{};
    if (!g_app.account.instance || !account_module_voice_video_snapshot(g_app.account.instance, &snapshot))
        return false;
    for (u32 i = 0; i < snapshot.count && i < kGatewayVoiceVideoUsers; ++i)
        if (snapshot.users[i].ssrc && snapshot.users[i].kind == VoiceSourceKind::video) return true;
    return false;
}

}

void application_android_call_pump() noexcept {
    const UiVoicePanelView voice = application_voice_view();
    CallFacts now{};
    if (voice.state == UiVoicePanelState::connecting || voice.state == UiVoicePanelState::connected) {
        now.channel = voice.channel_id;
        now.connected = voice.state == UiVoicePanelState::connected;
        now.mute = voice.self_mute || voice.server_mute;
        now.deaf = voice.self_deaf || voice.server_deaf;
        now.video = now.connected && camera_on();
    }
    now.ringing = application_private_call_ringing();
    const bool visible = !application_window_minimized();
    const CallFacts was = g.session.shown;
    const u32 steps = call_session_step(&g.session, now);
    const bool shown = visible && !g.visible;
    g.visible = visible;
    if (!steps && !shown && !(visible && now.ringing)) {
        picture_in_picture_follow();
        return;
    }
    JniScope jni;
    // The callbacks' Proxy is made at a call's first step, not at the first turn the activity is shown: without a call
    // that turn only takes the intent and follows the proximity sensor, which needs the Proxy only during a call.
    // Making it generates a Proxy class at run time and loads Telecom's classes (each start, before the first frame).
    if (!jni.ok() || (steps && !ensure_proxy(jni))) return;
    if (steps & kCallRingEnd) {
        ring_end(was.ringing && now.channel != was.ringing && !g.declined && !joined_elsewhere(was.ringing)
                     ? was.ringing
                     : 0);
        if (g.telecom_channel == was.ringing && now.channel != was.ringing)
            telecom_end(jni, g.declined ? kDisconnectRejected : kDisconnectRemote);
        g.declined = false;
    }
    if (steps & kCallEnd) end(jni);
    if (steps & kCallBegin) begin(jni, now);
    // Telecom (headsets, cars, the system's mute) shows the user's own mute; it echoes it to onMuteStateChanged.
    if (steps & (kCallActive | kCallNotify))
        jni.call<void>(g.control, kControl, "requestMuteState",
                       "(ZLjava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                       static_cast<jboolean>(voice.self_mute), g.executor, g.proxy);
    if (steps & kCallActive)
        jni.call<void>(g.control, kControl, "setActive", "(Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                       g.executor, g.proxy);
    if ((steps & kCallNotify) && g.held && !now.deaf) {
        // The user undeafened a call another call holds: it is active again (Telecom holds the other one, as
        // a phone's resume does). Telecom does not resume it by itself when the other call ends.
        g.held = g.held_deaf = false;
        jni.call<void>(g.control, kControl, "setActive", "(Ljava/util/concurrent/Executor;Landroid/os/OutcomeReceiver;)V",
                       g.executor, g.proxy);
        log_write(LogLevel::info, "call", "resumed");
    }
    if (steps & (kCallActive | kCallNotify)) update_notification();
    if (steps & kCallRoute) route_follow(jni);
    if (steps & kCallRing) {
        ring(now.ringing);
        g.incoming = telecom_add(jni, now.ringing, true);
    }
    if (shown) {
        // In front again: the microphone type the background refused, the proximity wake lock.
        if (now.channel && !(g.types & kTypeMicrophone) &&
            android_permission_granted(jni, "android.permission.RECORD_AUDIO"))
            post_service(jni);
        proximity_follow(jni);
    }
    if (shown || (visible && now.ringing)) take_intent(jni);
    picture_in_picture_follow();
}

void application_android_call_natives(JNIEnv* env, jclass activity) noexcept {
    const JNINativeMethod natives[] = {
        {"onProxy", "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;", jni_native<on_proxy>()}};
    if (env->RegisterNatives(activity, natives, 1) != kJniOk) jni_exception_clear(env);
}

void application_android_call_foreground(JNIEnv*, jclass, jint types) {
    g.types = static_cast<u32>(types);
    LogEvent("foreground").field("types", static_cast<u64>(g.types)).write(LogLevel::info, "call");
    if ((types & kTypeMediaProjection) && g.share_ready) {
        auto* ready = g.share_ready;
        g.share_ready = nullptr;
        ready();
    }
}

void application_android_call_broadcast(JniScope& jni, jobject intent, const char* action) noexcept {
    const auto is = [action](const char* name) noexcept { return c_string_equal(action, name); };
    if (is(kHeadsetPlug)) {
        if (g.audio_mode) {
            read_devices(jni);
            route_follow(jni);
        }
        return;
    }
    if (!c_string_starts(action, kActionPrefix)) return;
    const u64 channel = static_cast<u64>(jni.call<jlong>(intent, kIntent, "getLongExtra", "(Ljava/lang/String;J)J",
                                                         jni.text("channel"), static_cast<jlong>(0)));
    const bool session = channel && channel == g.session.shown.channel;
    if (is(kHangUp) && session) {
        application_voice_leave();
        application_call_close();
    } else if (is(kMute) && session) application_voice_toggle_mute();
    else if (is(kDeafen) && session) application_voice_toggle_deafen();
    else if (is(kDecline)) {
        g.declined = true;
        application_private_call_answer(channel, false);
    }
    LogEvent("action").field("channel", channel).field("session", session).write(LogLevel::info, "call");
    wake();
}

void application_android_call_permissions() noexcept {
    if (!g.session.shown.channel) return;
    JniScope jni;
    if (jni.ok() && !(g.types & kTypeMicrophone) && android_permission_granted(jni, "android.permission.RECORD_AUDIO"))
        post_service(jni);
}

bool application_android_call_active() noexcept { return g.session.shown.channel != 0; }

bool application_android_call_share(bool on, void (*ready)()) noexcept {
    if (!g.session.shown.channel) return false;
    g.sharing = on;
    g.share_ready = on ? ready : nullptr;
    JniScope jni;
    if (jni.ok()) post_service(jni);
    return jni.ok();
}

CallRoute application_android_call_route() noexcept { return g.routing.current; }

bool application_android_call_routes_open(UiRect anchor) noexcept {
    JniScope jni;
    if (!jni.ok() || !g.route_count) return false;
    PopupItem items[kRoutes]{};
    char names[kRoutes][64];
    u32 count = 0;
    for (u32 i = 0; i < g.route_count; ++i) {
        const CallRoute kind = g.kinds[i];
        if (kind == CallRoute::none) continue;
        Utf8View label = kind == CallRoute::earpiece ? utf8_literal("Phone")
                         : kind == CallRoute::speaker ? utf8_literal("Speaker")
                         : kind == CallRoute::wired   ? utf8_literal("Headphones")
                                                      : utf8_literal("Bluetooth");
        if (kind == CallRoute::bluetooth) {
            jobject route = jni.call<jobject>(g.routes, kList, "get", "(I)Ljava/lang/Object;", static_cast<jint>(i));
            jobject name = g.endpoints ? jni.call<jobject>(route, "android/telecom/CallEndpoint", "getEndpointName",
                                                         "()Ljava/lang/CharSequence;")
                                     : jni.call<jobject>(route, "android/media/AudioDeviceInfo", "getProductName",
                                                         "()Ljava/lang/CharSequence;");
            jstring text = jni.call<jstring>(name, "java/lang/Object", "toString", "()Ljava/lang/String;");
            const char* utf = text ? jni.env->GetStringUTFChars(text, nullptr) : nullptr;
            if (utf) {
                u32 bytes = 0;
                while (utf[bytes] && bytes < sizeof(names[0])) ++bytes;
                label = {names[count], utf8_copy_truncated(names[count], sizeof(names[0]), {utf, bytes})};
                jni.env->ReleaseStringUTFChars(text, utf);
            }
        }
        auto& item = items[count++];
        item = {label, popup_action_call_route_first + i,
                static_cast<u16>(popup_item_enabled | (kind == g.routing.current ? popup_item_checked : 0)), 0};
        item.presentation = ui_menu_row_presentation(kind == CallRoute::earpiece  ? UiIcon::phone
                                                     : kind == CallRoute::speaker ? UiIcon::speaker
                                                                                  : UiIcon::headphones);
    }
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::popover, g.session.shown.channel, {items, count}, anchor,
                          application_viewport_dips(), 280.0f)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::call_route);
    application_repaint();
    return true;
}

bool application_android_call_route_pick(u32 row) noexcept {
    if (row >= g.route_count || g.kinds[row] == CallRoute::none) return false;
    g.routing.chosen = g.kinds[row];
    JniScope jni;
    if (!jni.ok()) return false;
    select(jni, g.kinds[row]);
    proximity_follow(jni);
    return true;
}

bool application_android_call_picture_in_picture() noexcept {
    if (!g.pip_auto && !g.pip) return false;
    // The window's size changes on entering and leaving: the activity is asked only then.
    const UiRect viewport = application_viewport_dips();
    if (viewport.right != g.pip_width || viewport.bottom != g.pip_height) {
        g.pip_width = viewport.right;
        g.pip_height = viewport.bottom;
        JniScope jni;
        g.pip = jni.call<jboolean>(jni.ok() ? jni_activity() : nullptr, "android/app/Activity",
                                   "isInPictureInPictureMode", "()Z") != 0;
    }
    return g.pip;
}

}
