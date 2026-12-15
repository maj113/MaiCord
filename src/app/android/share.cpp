// What other apps hand MaiCord through MainActivity.onOpen (desktop_notifications_android_route), on the main thread:
// - ACTION_SEND / ACTION_SEND_MULTIPLE (the share sheet): the text and the streams (content URIs, opened at once while
//   the grant holds: clipboard_android_offer) wait for a conversation. A direct share (one of the conversation
//   shortcuts the notifications push) names it; one of another saved account's conversations switches to that account
//   first, as Discord's app does (no confirmation). Otherwise the quick switcher opens for the user to pick one, on the
//   active account (Discord's share has no account picker). The text goes into that conversation's composer and the
//   files into its attachment tray, through the composer's paste; the user sends. Closing the switcher without a pick
//   drops the share.
// - ACTION_VIEW of a Discord link (discord.gg, discord.com/invite|channels, discord://): the link opens in MaiCord, as a
//   desktop protocol link does (application_desktop_open_link).
// - ACTION_VIEW of a login link (https://discord.com/ra/..., Scan QR Code's code): its login confirmation
//   (account/remote_auth_login.hpp) once the account is connected, as Discord's app opens it after its connection.
// Links MaiCord opens itself go the same way (application_android_open_link): Discord's in the app, the rest in a
// Custom Tab. MaiCord's own update intents go to the updater: the install session's status
// (application_updates_install_status) and the tap on the update's notification (application_updates_restart).
#include "../account/account_ui_runtime.hpp"
#include "../account/application_account_switch.hpp"
#include "../account/remote_auth_login.hpp"
#include "../chat/composer/attachments.hpp"
#include "../chat/composer/composer.hpp"
#include "../notifications/desktop.hpp"
#include "../shell/content_input.hpp"
#include "../shell/quick_switcher.hpp"
#include "../shell/state.hpp"
#include "../update/android/install.hpp"
#include "../update/updates.hpp"
#include "android.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/text.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/platform/desktop/notifications.hpp"
#include "maicord/platform/desktop/shell_open.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"
#include "share_route.hpp"

namespace maicord::app_detail {
namespace {

enum class Phase : u8 { idle, switching, choose, picking, conversation, deliver };

struct Share {
    Phase phase;
    bool files, navigated, switch_started;
    // A direct share to another saved account: that account, until the switch to it is done.
    u64 profile;
    // The conversation it goes to; while a person was picked, the channel shown before (their DM comes next).
    u64 channel, before;
    u64 deadline_ms;
    u32 text_bytes;
    char text[kMessageComposerMaximumBytes];
};
Share g;
// A login link's fingerprint, waiting for the account's connection.
char g_login[kRemoteAuthMaximumScannedFingerprintBytes];
u32 g_login_bytes;

// A login link keeps its fingerprint for application_android_share_turn; false for any other link.
bool login_link(const wchar_t* url, u32 units) noexcept {
    char text[kDesktopUrlCapacity];
    const u32 bytes = utf16_to_utf8(url, units, text, kDesktopUrlCapacity, true);
    const Utf8View fingerprint = bytes ? remote_auth_link_fingerprint({text, bytes}) : Utf8View{};
    if (!fingerprint.bytes) return false;
    copy_bytes(g_login, fingerprint.data, fingerprint.bytes);
    g_login_bytes = fingerprint.bytes;
    application_request_frame();
    return true;
}

// A person's DM or a navigation waits this long for its channel.
constexpr u64 kChannelWaitMs = 15'000;

void drop() noexcept {
    clipboard_android_withdraw();
    g.phase = Phase::idle;
    g.text_bytes = 0;
}

// The intent's string extra `name` as UTF-8 in `output` (CharSequence.toString); its length, 0 when absent or too long.
u32 text_extra(JniScope& jni, jobject intent, const char* name, Slice<char> output) noexcept {
    jobject sequence = jni.call<jobject>(intent, "android/content/Intent", "getCharSequenceExtra",
                                         "(Ljava/lang/String;)Ljava/lang/CharSequence;", jni.text(name));
    jstring text = jni.call<jstring>(sequence, "java/lang/Object", "toString", "()Ljava/lang/String;");
    const jsize units = text ? jni.env->GetStringLength(text) : 0;
    const jchar* chars = units ? jni.env->GetStringChars(text, nullptr) : nullptr;
    if (!chars) return 0;
    const u32 bytes = utf16_to_utf8(reinterpret_cast<const wchar_t*>(chars), static_cast<u32>(units), output.data,
                                    output.count, false);
    jni.env->ReleaseStringChars(text, chars);
    return bytes;
}

void share(JniScope& jni, jobject intent, bool multiple) noexcept {
    drop();
    constexpr const char* kIntent = "android/content/Intent";
    constexpr char kList[] = "java/util/ArrayList";
    g.text_bytes = text_extra(jni, intent, "android.intent.extra.TEXT", {g.text, sizeof(g.text)});
    // The streams: the ClipData the sender's startActivity made of EXTRA_STREAM, else EXTRA_STREAM itself.
    u32 streams = 0;
    jobject clip = jni.call<jobject>(intent, kIntent, "getClipData", "()Landroid/content/ClipData;");
    const jint items = jni.call<jint>(clip, "android/content/ClipData", "getItemCount", "()I");
    for (jint i = 0; i < items; ++i) {
        jobject item = jni.call<jobject>(clip, "android/content/ClipData", "getItemAt",
                                         "(I)Landroid/content/ClipData$Item;", i);
        if (jobject uri = jni.call<jobject>(item, "android/content/ClipData$Item", "getUri", "()Landroid/net/Uri;"))
            streams += clipboard_android_offer(uri);
    }
    jstring stream_key = jni.text("android.intent.extra.STREAM");
    if (!streams && multiple) {
        jobject list = jni.call<jobject>(intent, kIntent, "getParcelableArrayListExtra",
                                         "(Ljava/lang/String;)Ljava/util/ArrayList;", stream_key);
        const jint count = jni.call<jint>(list, kList, "size", "()I");
        for (jint i = 0; i < count; ++i)
            if (jobject uri = jni.call<jobject>(list, kList, "get", "(I)Ljava/lang/Object;", i))
                streams += clipboard_android_offer(uri);
    } else if (!streams) {
        if (jobject uri = jni.call<jobject>(intent, kIntent, "getParcelableExtra",
                                            "(Ljava/lang/String;)Landroid/os/Parcelable;", stream_key))
            streams += clipboard_android_offer(uri);
    }
    g.files = streams != 0;
    if (!g.files && !g.text_bytes) {
        drop();
        return;
    }
    // A direct share names a conversation of the active account, or of another saved one to switch to first; any other
    // goes through the switcher.
    char id[40];
    jstring shortcut = jni.call<jstring>(intent, kIntent, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;",
                                         jni.text("android.intent.extra.shortcut.ID"));
    const jsize id_bytes = shortcut ? jni.env->GetStringUTFLength(shortcut) : 0;
    u64 profile = 0, channel = 0;
    if (id_bytes > 0 && id_bytes < 40) {
        jni.env->GetStringUTFRegion(shortcut, 0, jni.env->GetStringLength(shortcut), id);
        android_share_target({id, static_cast<u32>(id_bytes)}, &profile, &channel);
    }
    const bool direct = channel && profile == g_app.account.status.profile_id;
    const AccountSwitchEntry entry = channel && !direct ? application_account_switch_to_user(profile)
                                                        : AccountSwitchEntry::unknown;
    const bool other = entry != AccountSwitchEntry::unknown;
    g.channel = direct || other ? channel : 0;
    g.profile = other ? profile : 0;
    g.switch_started = entry == AccountSwitchEntry::started;
    g.navigated = false;
    g.phase = direct ? Phase::deliver : other ? Phase::switching : Phase::choose;
    g.deadline_ms = clock_monotonic_milliseconds() + kChannelWaitMs;
    LogEvent("share").field("files", streams).field("text_bytes", g.text_bytes).field("direct", direct)
        .field("switch", other).write(LogLevel::info, "android");
    application_request_frame();
}

bool view(JniScope& jni, jobject intent) noexcept {
    jstring data = jni.call<jstring>(intent, "android/content/Intent", "getDataString", "()Ljava/lang/String;");
    const jsize units = data ? jni.env->GetStringLength(data) : 0;
    const jchar* chars = units ? jni.env->GetStringChars(data, nullptr) : nullptr;
    if (!chars) return false;
    wchar_t link[kDesktopUrlCapacity];
    const wchar_t* url = reinterpret_cast<const wchar_t*>(chars);
    const bool login = login_link(url, static_cast<u32>(units));
    const u32 length = login ? 0 : android_discord_link({url, static_cast<u32>(units)}, {link, kDesktopUrlCapacity});
    jni.env->ReleaseStringChars(data, chars);
    return login || (length && application_desktop_open_link({link, length}));
}

void route(jobject intent) noexcept {
    JniScope jni;
    jstring action = jni.call<jstring>(intent, "android/content/Intent", "getAction", "()Ljava/lang/String;");
    const char* name = action ? jni.env->GetStringUTFChars(action, nullptr) : nullptr;
    if (!name) return;
    auto is = [name](const char* text) noexcept { return c_string_equal(name, text); };
    const bool send = is("android.intent.action.SEND"), multiple = is("android.intent.action.SEND_MULTIPLE");
    const bool link = is("android.intent.action.VIEW"), status = is(kUpdateInstallStatusAction),
               install = is(kUpdateInstallAction);
    jni.env->ReleaseStringUTFChars(action, name);
    if (send || multiple) share(jni, intent, multiple);
    else if (link) view(jni, intent);
    else if (status) application_updates_install_status(intent);
    else if (install) application_updates_restart();
}

void deliver() noexcept {
    if (g.text_bytes)
        composer_apply_result(message_composer_insert_utf8(&g_app.message_composer, {g.text, g.text_bytes}), true);
    if (g.files) application_paste_attachments();
    LogEvent("share_delivered").field("channel_id", g.channel).write(LogLevel::info, "android");
    drop();
}

}

void application_android_share_start() noexcept { desktop_notifications_android_route(route); }

// The switcher's pick (quick_switcher.cpp), before it navigates there: a channel, or a person whose DM opens next.
void application_android_share_picked(u64 channel_id, bool person) noexcept {
    if (g.phase != Phase::picking) return;
    g.channel = channel_id;
    g.navigated = true;
    g.before = g_app.account_ui ? g_app.account_ui->active_channel_id : 0;
    g.phase = person ? Phase::conversation : channel_id ? Phase::deliver : Phase::picking;
    g.deadline_ms = clock_monotonic_milliseconds() + kChannelWaitMs;
}

void application_android_share_turn() noexcept {
    // A login link opens once (a refused open drops it) when the account is connected.
    if (g_login_bytes && g_app.renderer_ready && application_account_connected()) {
        application_remote_auth_open({g_login, g_login_bytes});
        g_login_bytes = 0;
    }
    if (g.phase == Phase::idle) return;
    const auto* ui = g_app.account_ui;
    const bool ready = ui && g_app.account.instance && !g_app.login.visible;
    switch (g.phase) {
    case Phase::switching:
        if (application_account_switch_busy()) break;
        if (g_app.account.status.profile_id == g.profile) {
            if (ready) {
                g.phase = Phase::deliver;
                g.deadline_ms = clock_monotonic_milliseconds() + kChannelWaitMs;
            }
            break;
        }
        if (!g.switch_started) {
            const AccountSwitchEntry entry = application_account_switch_to_user(g.profile);
            g.switch_started = entry == AccountSwitchEntry::started;
            if (entry != AccountSwitchEntry::unknown) break;
        }
        // The switch ended on another account: the share goes to the switcher of the active one.
        g.phase = Phase::choose;
        g.channel = 0;
        return;
    case Phase::choose:
        // Waits for a signed-in session; the switcher opens once it can.
        if (ready && application_quick_switcher_open() && application_quick_switcher_active())
            g.phase = Phase::picking;
        return;
    case Phase::picking:
        if (!application_quick_switcher_active()) drop();
        return;
    case Phase::conversation:
        if (ready && ui->active_channel_id && ui->active_channel_id != g.before) {
            g.channel = ui->active_channel_id;
            g.phase = Phase::deliver;
        }
        break;
    case Phase::deliver:
        if (!ready) break;
        if (ui->active_channel_id != g.channel && !g.navigated)
            g.navigated = application_navigate_known_message(g.channel, 0);
        if (ui->active_channel_id == g.channel && g_app.message_composer.channel_id == g.channel) {
            deliver();
            return;
        }
        break;
    default: return;
    }
    if (clock_monotonic_milliseconds() > g.deadline_ms) {
        LogEvent("share_dropped").field("channel_id", g.channel).write(LogLevel::info, "android");
        drop();
    }
}

bool application_android_open_link(const wchar_t* url, u32 units) noexcept {
    if (login_link(url, units)) return true;
    wchar_t link[kDesktopUrlCapacity];
    DesktopLinkTarget target{};
    const u32 length = android_discord_link({url, units}, {link, kDesktopUrlCapacity});
    if (length && desktop_link_parse({link, length}, &target))
        return application_desktop_open_link({link, length});
    return desktop_open_target(g_app.window, url);
}

}
