// Stay connected (on unless the user turns it off in Settings, Notifications): Discord pushes only to
// its own app, so MaiCord keeps the active account's gateway session open itself while the activity is stopped, and
// the notifications owner posts what arrives by the desktop's mute and mention rules.
//
// - A foreground service (StayService.java, specialUse) holds the process in the foreground state: the cached-app
//   freezer leaves it alone and its network stays up in Doze. Android 12+ refuses to start one from the background,
//   so it starts while the activity is visible (or while MaiCord is exempt from battery optimization, which allows
//   it) and runs until the account stops, the user turns the setting off or the process ends.
// - While it runs, the file `stay-service` says so (kMarker). When the process ends without the service's stop (the
//   system ended it, the phone restarted, MaiCord was updated), the service comes back by itself (START_STICKY), or
//   Broadcasts at BOOT_COMPLETED and MY_PACKAGE_REPLACED starts it; either way only when the file is there (Java reads
//   it before anything loads the library). The service then starts the client without an activity
//   (application_android_stay_restart). Its byte counts the starts without an activity that have not reached a
//   connected gateway since: at the third the file goes, and only the app's next session with the service brings it
//   back (a client that cannot start never loops).
// - The stopped activity is the user away (the window service's idle watch): the presence goes idle with afk, and
//   the user's other devices keep getting Discord's pushes.
// - Doze stops the processor between wakes, and the gateway worker's waits do not count that time. While MaiCord is
//   exempt from battery optimization (asked for once, the documented case of a chat app whose service offers it no
//   push), an exact alarm wakes the processor at each heartbeat and reconnect deadline; a wake lock holds it until the
//   heartbeat is on the wire (stay_schedule.hpp; at most kWakeMs). The alarm is a listener's (Broadcasts.onAlarm):
//   exact without a permission, in Doze for an exempt app (AlarmManagerService.setImpl:
//   FLAG_ALLOW_WHILE_IDLE_UNRESTRICTED), and delivered with no broadcast. Without the exemption no alarm is set, and
//   the session sleeps with the phone and resumes when it wakes.
// - The radio costs more than the processor: a heartbeat that finds it idle wakes it, and it stays up for its tail
//   after. So while the activity is stopped, a heartbeat at least half an interval old goes whenever the radio is up
//   anyway: when the default network becomes active (another app's transfer; a Broadcasts is the listener while the
//   service runs) and with each frame that comes in without the window's focus (the gateway worker); the interval
//   then counts from it (gateway_lifecycle_beat_early).
// - Broadcasts.java brings a notification's Reply and Mark as Read, the alarm and the default network's activity here,
//   and the call's actions to call.cpp. A call takes the service over with its own notification and types (call.cpp)
//   and gives it back here.
#include "call.hpp"
#include "stay_connected.hpp"
#include "stay_schedule.hpp"
#include "../account/application_account_module.hpp"
#include "../notifications/notifications.hpp"
#include "../shell/state.hpp"
#include "../shell/window_state.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/protocol/gateway/commands.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/text.hpp"
#include "maicord/platform/desktop/notifications.hpp"

namespace maicord::app_detail {
namespace {

// The state file's byte: Stay connected turned off; the exemption asked for.
constexpr u8 kOff = 1, kAsked = 2;
// The starts without an activity that may fail before the file `stay-service` goes (kMarker).
constexpr u8 kRestartTries = 2;
constexpr jint kElapsedRealtimeWakeup = 2; // AlarmManager.ELAPSED_REALTIME_WAKEUP: CLOCK_BOOTTIME, as the gateway's
constexpr jint kPartialWakeLock = 1;       // PowerManager.PARTIAL_WAKE_LOCK
constexpr jint kImportanceMin = 1;         // NotificationManager.IMPORTANCE_MIN: silent, folded in the shade
constexpr jint kImmutable = 0x04000000;    // PendingIntent.FLAG_IMMUTABLE
constexpr jlong kWakeMs = 3000;
constexpr char kAlarmManager[] = "android/app/AlarmManager";
constexpr char kWakeLock[] = "android/os/PowerManager$WakeLock";
constexpr const char* kContext = "android/content/Context";
constexpr const char* kIntent = "android/content/Intent";
constexpr const char* kBuilder = "android/app/Notification$Builder";
constexpr char kAlarmTag[] = "MaiCord:heartbeat";
constexpr wchar_t kState[] = L"stay-connected", kMarker[] = L"stay-service";

struct Stay {
    // Global references, made on first use: the AlarmManager and the alarm's tag, the wake lock, and the listener of
    // the default network's activity and of the alarm (a Broadcasts, made when the natives are registered).
    jobject alarms, alarm_tag, wake_lock, radio;
    StaySchedule schedule;
    u8 state; // kOff | kAsked
    u8 tries; // the marker's byte, while the service runs
    // dropping: the service was started again but has nothing to keep; it stops once in the foreground.
    // listening: the listener is added. radio_up: the default network became active (set on a binder thread, taken
    // by the loop's turn).
    bool loaded, registered, running, awake, dropping, listening, radio_up;
    // The gateway's next deadline for the alarm (CLOCK_BOOTTIME milliseconds); whether the activity is away, when the
    // alarm is armed for it if MaiCord was exempt from battery optimization at the activity's stop (exact). In front,
    // the processor is awake and the worker keeps its own deadlines.
    u64 alarm_ms;
    bool armed, exact;
    // The gateway was told the activity is away (application_android_stay_turn), and the member list it parks, taken
    // when the activity went away.
    bool background;
    GatewayParkedList parked;
};
Stay g;

// The byte of the data file `name`; false when there is none.
bool read_byte(const wchar_t* name, u8* value) noexcept {
    wchar_t path[1024];
    if (!data_path(path, 1024, name, false).ok()) return false;
    const FileHandle file = file_open(path, {FileAccess::read, FileCreate::existing, 0, 0});
    if (file == INVALID_HANDLE_VALUE) return false;
    u32 read = 0;
    const bool ok = file_read(file, value, 1, &read) && read == 1;
    file_close(file);
    return ok;
}

bool write_byte(const wchar_t* name, u8 value) noexcept {
    wchar_t path[1024];
    return data_path(path, 1024, name, true).ok() && file_write_new(path, &value, 1);
}

void load() noexcept {
    if (g.loaded) return;
    g.loaded = true;
    if (!read_byte(kState, &g.state)) g.state = 0;
}

bool save() noexcept { return write_byte(kState, g.state); }

// The marker of a running service with `tries` starts without an activity behind it, or (`keep` false) none.
void mark(bool keep, u8 tries) noexcept {
    g.tries = tries;
    wchar_t path[1024];
    if (keep && !write_byte(kMarker, tries))
        log_write(LogLevel::warning, "stay_connected", "marker_write_failed");
    else if (!keep && data_path(path, 1024, kMarker, false).ok())
        file_remove(path); // none there is the same
}

// MaiCord is on the battery-optimization allowlist: its alarms go off in Doze, its wake locks are held in Doze, and it
// may start a foreground service from the background.
bool exempt(JniScope& jni) noexcept {
    return jni.call<jboolean>(jni_system_service(jni, "power"), "android/os/PowerManager",
                              "isIgnoringBatteryOptimizations", "(Ljava/lang/String;)Z",
                              jni.text("io.github.maj113.MaiCord")) &&
           jni.ok();
}

// The documented request of an app whose core function needs the exemption: the system's own dialog, once.
void ask_exemption() noexcept {
    if (g.state & kAsked) return;
    JniScope jni;
    if (!jni.ok() || exempt(jni)) return;
    jobject intent = jni.make(kIntent, "(Ljava/lang/String;Landroid/net/Uri;)V",
                              jni.text("android.settings.REQUEST_IGNORE_BATTERY_OPTIMIZATIONS"),
                              jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                              jni.text("package:io.github.maj113.MaiCord")));
    jni_start_activity(jni, intent);
    g.state |= kAsked;
    save();
    log_write(LogLevel::info, "stay_connected", jni.ok() ? "exemption_asked" : "exemption_unavailable");
}

// The service's ongoing notification on its own silent channel ("Connection"), which the user can turn off.
jobject connected_notification(JniScope& jni) noexcept {
    jni_create_channel(jni, jni_system_service(jni, "notification"), "connection", "Connection", kImportanceMin);
    jobject builder = jni_notification_builder(jni, "connection", jni_notification_icon(jni));
    jni.call<jobject>(builder, kBuilder, "setContentTitle", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      jni.text("MaiCord is connected"));
    jni.call<jobject>(builder, kBuilder, "setContentIntent", "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;",
                      jni_pending_intent(jni, "getActivity", jni_own_intent(jni, "io.github.maj113.MaiCord.MainActivity"),
                                         kImmutable));
    jni.call<jobject>(builder, kBuilder, "setOngoing", "(Z)Landroid/app/Notification$Builder;", static_cast<jboolean>(1));
    jni.call<jobject>(builder, kBuilder, "setCategory", "(Ljava/lang/String;)Landroid/app/Notification$Builder;",
                      jni.text("service"));
    return jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
}

// While the service runs, the default network's activity reaches on_broadcast (Broadcasts.onNetworkActive): `on`
// adds the listener, else it goes.
void listen_radio(bool on) noexcept {
    if (on == g.listening || !g.radio) return;
    JniScope jni;
    jni.call<void>(jni.ok() ? jni_system_service(jni, "connectivity") : nullptr, "android/net/ConnectivityManager",
                   on ? "addDefaultNetworkActiveListener" : "removeDefaultNetworkActiveListener",
                   "(Landroid/net/ConnectivityManager$OnNetworkActiveListener;)V", g.radio);
    g.listening = on && jni.ok();
}

// While a call holds the service (call.cpp) its notification stays: the session counts as kept, and the call gives
// the service back at its end (application_android_stay_after_call).
void start_service() noexcept {
    if (application_android_call_active()) {
        g.running = true;
        listen_radio(true);
        return;
    }
    JniScope jni;
    jobject intent = jni.ok() ? jni_own_intent(jni, "io.github.maj113.MaiCord.StayService") : nullptr;
    jobject notification = intent ? connected_notification(jni) : nullptr;
    jni.call<jobject>(notification ? intent : nullptr, kIntent, "putExtra",
                      "(Ljava/lang/String;Landroid/os/Parcelable;)Landroid/content/Intent;", jni.text("notification"),
                      notification);
    // ForegroundServiceStartNotAllowedException when the system counts MaiCord as in the background.
    jni.call<jobject>(notification ? jni_context() : nullptr, kContext, "startForegroundService",
                      "(Landroid/content/Intent;)Landroid/content/ComponentName;", intent);
    g.running = notification && jni.ok();
    if (g.running) {
        mark(true, 0);
        listen_radio(true);
    }
    log_write(g.running ? LogLevel::info : LogLevel::warning, "stay_connected",
              g.running ? "service_started" : "service_refused");
}

// Holds the processor up from an alarm until its work is on the wire (stay_schedule.hpp; at most kWakeMs), or lets
// it go. Once each alarm: the lookups are kept.
void hold_awake(bool hold) noexcept {
    if (!hold && !g.awake) return;
    JniScope jni;
    if (!jni.ok()) return;
    if (!g.wake_lock) {
        jobject lock = jni.call<jobject>(jni_system_service(jni, "power"), "android/os/PowerManager", "newWakeLock",
                                         "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;", kPartialWakeLock,
                                         jni.text("MaiCord:heartbeat"));
        jni.call<void>(lock, kWakeLock, "setReferenceCounted", "(Z)V", static_cast<jboolean>(0));
        g.wake_lock = jni_global(jni, lock);
    }
    static jmethodID acquire, release;
    if (hold) jni.call_cached<void>(acquire, g.wake_lock, kWakeLock, "acquire", "(J)V", kWakeMs);
    else jni.call_cached<void>(release, g.wake_lock, kWakeLock, "release", "()V");
    g.awake = hold && g.wake_lock && jni.ok();
}

// The processor wakes at `due_ms` (CLOCK_BOOTTIME) for the gateway; `due_ms` 0 cancels the alarm. Once each heartbeat:
// the manager, the tag and the lookups are kept.
void alarm_at(u64 due_ms) noexcept {
    if (!g.radio || (!due_ms && !g.alarms)) return;
    JniScope jni;
    if (!jni.ok()) return;
    if (!g.alarms) {
        jobject manager = jni_system_service(jni, "alarm");
        jstring tag = jni.text(kAlarmTag);
        if (!manager || !tag || !jni.ok()) return;
        g.alarms = jni.env->NewGlobalRef(manager);
        g.alarm_tag = jni.env->NewGlobalRef(tag);
    }
    static jmethodID cancel, set_exact;
    if (!due_ms)
        jni.call_cached<void>(cancel, g.alarms, kAlarmManager, "cancel", "(Landroid/app/AlarmManager$OnAlarmListener;)V",
                              g.radio);
    else
        jni.call_cached<void>(set_exact, g.alarms, kAlarmManager, "setExact",
                              "(IJLjava/lang/String;Landroid/app/AlarmManager$OnAlarmListener;Landroid/os/Handler;)V",
                              kElapsedRealtimeWakeup, static_cast<jlong>(due_ms), g.alarm_tag, g.radio,
                              static_cast<jobject>(nullptr));
}

// The activity went away (`away`) or came back: the alarm is armed for the gateway's next deadline while it is away
// and MaiCord is exempt from battery optimization, else cancelled.
void arm(bool away) noexcept {
    g.armed = away;
    if (away) {
        JniScope jni;
        g.exact = jni.ok() && exempt(jni);
    }
    alarm_at(away && g.exact ? g.alarm_ms : 0);
}

void stop_now() noexcept {
    JniScope jni;
    jni.call<jboolean>(jni.ok() ? jni_context() : nullptr, kContext, "stopService", "(Landroid/content/Intent;)Z",
                       jni_own_intent(jni, "io.github.maj113.MaiCord.StayService"));
    log_write(LogLevel::info, "stay_connected", "service_stopped");
}

void stop_service() noexcept {
    alarm_at(0);
    hold_awake(false);
    listen_radio(false);
    mark(false, 0);
    if (!g.running) return;
    g.running = false;
    if (!application_android_call_active()) stop_now();
}

// StayService.onForeground: the call's types, and the stop of a service started again with nothing to keep.
void on_foreground(JNIEnv* env, jclass type, jint types) {
    application_android_call_foreground(env, type, types);
    if (g.dropping) {
        g.dropping = false;
        stop_now();
    }
}

// Broadcasts.onWake: the alarm, on the main thread, wakes the gateway's worker; the default network's activity, on a
// binder thread, is the loop's turn's (application_android_stay_turn).
void on_wake(JNIEnv*, jclass, jboolean alarm) {
    if (!alarm) {
        __atomic_store_n(&g.radio_up, true, __ATOMIC_RELEASE);
        return;
    }
    hold_awake(true);
    if (g_app.account.instance) account_module_gateway_wake(g_app.account.instance);
    log_write(LogLevel::info, "stay_connected", "alarm");
}

// Broadcasts.onBroadcast: Reply and Mark as Read go to the notifications owner, the call's actions to call.cpp.
void on_broadcast(JNIEnv*, jclass, jobject intent) {
    JniScope jni;
    jstring action = jni.call<jstring>(intent, kIntent, "getAction", "()Ljava/lang/String;");
    const char* name = action ? jni.env->GetStringUTFChars(action, nullptr) : nullptr;
    if (!name) return;
    const auto is = [name](const char* text) noexcept { return c_string_equal(name, text); };
    const bool reply = is(kDesktopNotificationReply), answer = reply || is(kDesktopNotificationRead);
    if (!answer) application_android_call_broadcast(jni, intent, name);
    jni.env->ReleaseStringUTFChars(action, name);
    if (!answer) return;
    // RemoteInput's result: the reply's text, as UTF-8 (Discord takes at most 4000 characters).
    char text[4000 * 3];
    u32 bytes = 0;
    if (reply) {
        jobject results = jni.call_static("android/app/RemoteInput", "getResultsFromIntent",
                                          "(Landroid/content/Intent;)Landroid/os/Bundle;", intent);
        jobject sequence = jni.call<jobject>(results, "android/os/Bundle", "getCharSequence",
                                             "(Ljava/lang/String;)Ljava/lang/CharSequence;", jni.text("reply"));
        jstring string = jni.call<jstring>(sequence, "java/lang/Object", "toString", "()Ljava/lang/String;");
        const jsize units = string ? jni.env->GetStringLength(string) : 0;
        const jchar* chars = units > 0 && units <= 4000 ? jni.env->GetStringChars(string, nullptr) : nullptr;
        if (chars) {
            bytes = utf16_to_utf8(reinterpret_cast<const wchar_t*>(chars), static_cast<u32>(units), text, sizeof(text),
                                  true);
            jni.env->ReleaseStringChars(string, chars);
        }
        if (!bytes) return;
    }
    application_notifications_answer(&g_app, desktop_notifications_android_target(intent), reply, {text, bytes});
}

// Broadcasts.java is the app's class: the framework's FindClass does not see it, the application's class loader does.
void register_natives() noexcept {
    g.registered = true;
    JniScope jni;
    auto* type = jni_app_class(jni, "io.github.maj113.MaiCord.Broadcasts");
    const JNINativeMethod natives[] = {
        {"onBroadcast", "(Landroid/content/Intent;)V", jni_native<on_broadcast>()},
        {"onWake", "(Z)V", jni_native<on_wake>()}};
    const JNINativeMethod service_natives[] = {{"onForeground", "(I)V", jni_native<on_foreground>()}};
    auto* stay = type ? jni_app_class(jni, "io.github.maj113.MaiCord.StayService") : nullptr;
    if (!type || !stay || !jni.ok() || jni.env->RegisterNatives(type, natives, 2) != kJniOk ||
        jni.env->RegisterNatives(stay, service_natives, 1) != kJniOk) {
        log_write(LogLevel::warning, "stay_connected", "natives_unavailable");
        return;
    }
    // Broadcasts calls the native from now on; before, it takes a broadcast as one to a process without the client
    // (an update's or the boot's at the activity's start), instead of the call that would fail.
    if (jfieldID registered = jni.env->GetStaticFieldID(type, "registered", "Z"))
        jni.env->SetStaticBooleanField(type, registered, kJniTrue);
    // The listener of the default network's activity and of the alarm: a Broadcasts of its own.
    const jmethodID make = jni.env->GetMethodID(type, "<init>", "()V");
    jobject radio = make ? jni.env->NewObject(type, make) : nullptr;
    g.radio = jni_global(jni, radio);
}

} // namespace

void application_android_stay_gateway(const GatewayClientEvent& event) noexcept {
    load();
    if (!g.registered) register_natives();
    if (event.kind == GatewayClientEventKind::stopped) {
        stop_service();
        return;
    }
    // The wake lock goes once the alarm's work is on the wire; the alarm wakes the processor for the next deadline,
    // the next heartbeat or the reconnect's attempt.
    const StayWake wake = stay_wake(&g.schedule, event);
    if (wake.release) hold_awake(false);
    if (wake.alarm_ms) {
        g.alarm_ms = wake.alarm_ms;
        if (g.armed && g.exact) alarm_at(wake.alarm_ms);
    }
    switch (event.kind) {
    case GatewayClientEventKind::heartbeat_acknowledged: break;
    // A connected session: the starts without an activity count from none again.
    case GatewayClientEventKind::resumed:
    case GatewayClientEventKind::ready:
        if (g.running && g.tries) mark(true, 0);
        break;
    default: return;
    }
    if ((g.state & kOff) || g.running) return;
    const bool visible = !application_window_minimized();
    if (visible && event.kind == GatewayClientEventKind::ready) ask_exemption();
    JniScope jni;
    if (visible || exempt(jni)) start_service();
}

void application_android_stay_turn() noexcept {
    // Away, the gateway drops the guild subscriptions the background shows nothing of and parks the shown member list
    // past its end (gateway_client_set_background), with Stay connected or not. Told again each turn while away: a
    // gateway the account restarted begins in front.
    if (const bool hidden = !application_window_shown(); g_app.account.instance && (hidden || g.background)) {
        if (hidden && !g.background) application_member_list_park(&g.parked);
        account_module_gateway_background(g_app.account.instance, hidden, g.parked);
        g.background = hidden;
    }
    // The alarm is armed while the activity is not shown (application_android_stay_hidden at its stop; here for a
    // start without one) and cancelled when it is shown again: in front it only woke a processor that was awake (an
    // alarm and a wake lock each heartbeat).
    const bool away = g.running && !application_window_shown();
    if (away != g.armed) arm(away);
    if (!__atomic_load_n(&g.radio_up, __ATOMIC_RELAXED) || !__atomic_exchange_n(&g.radio_up, false, __ATOMIC_ACQUIRE))
        return;
    if (g.running && application_window_minimized() && g_app.account.instance)
        account_module_gateway_wake(g_app.account.instance);
}

void application_android_stay_hidden() noexcept {
    if (!g.running || g.armed) return;
    arm(true);
}

bool application_android_stay_connected() noexcept {
    load();
    return !(g.state & kOff);
}

bool application_android_stay_connected_set(bool on) noexcept {
    load();
    g.state = static_cast<u8>(on ? g.state & ~kOff : g.state | kOff);
    const bool saved = save();
    if (!on) stop_service();
    else if (g_app.account.instance && !g.running) {
        ask_exemption();
        start_service();
    }
    return saved;
}

void application_android_stay_register() noexcept {
    if (!g.registered) register_natives();
}

bool application_android_stay_restart_begin() noexcept {
    load();
    u8 tries = 0;
    if ((g.state & kOff) || !read_byte(kMarker, &tries)) return false;
    if (tries >= kRestartTries) {
        mark(false, 0);
        log_write(LogLevel::warning, "stay_connected", "restart_given_up");
        return false;
    }
    mark(true, static_cast<u8>(tries + 1));
    log_write(LogLevel::info, "stay_connected", "restart");
    return true;
}

jobject application_android_stay_restart(JNIEnv* env) noexcept {
    load();
    if (!g.registered) register_natives();
    const bool keep = g_app.account.instance && !(g.state & kOff);
    g.running = keep;
    g.dropping = !keep;
    if (keep) listen_radio(true);
    else mark(false, 0);
    jobject kept = nullptr;
    {
        JniScope jni;
        kept = jni_global(jni, jni.ok() ? connected_notification(jni) : nullptr);
    }
    jobject local = kept ? env->NewLocalRef(kept) : nullptr;
    jni_drop(env, &kept);
    return local;
}

void application_android_stay_after_call() noexcept {
    load();
    const bool keep = g.running && !(g.state & kOff);
    g.running = !keep;
    if (keep) {
        // The call's CallStyle notification goes with the service that holds it: an update in its place under the
        // same id left the phone's system bar showing the call, ongoing, with its buttons, after the call. Stay
        // connected then starts the service again with its own notification.
        stop_now();
        start_service();
    } else stop_service();
}

} // namespace maicord::app_detail
