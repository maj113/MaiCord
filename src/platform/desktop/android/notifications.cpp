// maicord/platform/desktop/notifications.hpp on Android through NotificationManager: one MessagingStyle notification
// per conversation with the conversation's picture, a reaction or friend request alone, the channel by kind, Reply and
// Mark as Read, the tap that opens the message, the permission request; src/platform/desktop/README.md (Android) has
// the rest.
#include "maicord/platform/desktop/notifications.hpp"
#include "maicord/core/android/permission.hpp"
#include "maicord/core/ascii.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"

#include "framework.hpp"

namespace maicord {
namespace {

// PendingIntent.FLAG_IMMUTABLE, FLAG_MUTABLE (RemoteInput writes the reply into the intent), FLAG_UPDATE_CURRENT.
constexpr jint kImmutable = 0x04000000, kMutable = 0x02000000, kUpdate = 0x08000000;
constexpr jint kSemanticReply = 1, kSemanticMarkAsRead = 2; // Notification.Action.SEMANTIC_ACTION_*
// A conversation's notification: its tag "<profile hex>:<channel hex>" and this id; a reaction's or friend request's
// (kSingle): "<profile hex>:<channel hex>:<message hex>", a friend request's channel being its user. The profile's
// notifications are one group (its key the tag's "<profile hex>:"), whose summary has that key as its tag and the id
// kSummary.
constexpr jint kConversation = 1, kSummary = 2, kSingle = 3;
constexpr u32 kGroupLength = 17; // "<profile hex>:"
constexpr u32 kTagCapacity = 52; // "<profile hex>:<channel hex>:<message hex>" and its NUL
constexpr jint kBrand = static_cast<jint>(0xFF8B5CF6u); // the launcher icon's tile (res/values/values.xml)
constexpr jint kGroupAlertChildren = 2; // Notification.GROUP_ALERT_CHILDREN: the summary never alerts
constexpr const char* kPermission = "android.permission.POST_NOTIFICATIONS";
// The channels by DesktopNotificationKind, made once per process (making one again only renames it: Android keeps the
// importance it was made with). They alert as the user sets them in the system: direct messages, mentions and friend
// requests pop up with sound and vibration (IMPORTANCE_HIGH), server messages and reactions sound (IMPORTANCE_DEFAULT),
// as Discord's channels of the same names.
struct Channel {
    const char *id, *name;
    jint importance;
};
constexpr Channel kChannels[5] = {{"messages", "Server messages", 3}, {"mentions", "Mentions", 4},
                                  {"direct", "Direct messages", 4},   {"reactions", "Reactions", 3},
                                  {"friends", "Friend requests", 4}};
constexpr const char* kBuilder = "android/app/Notification$Builder";
constexpr const char* kIntent = "android/content/Intent";
constexpr char kManager[] = "android/app/NotificationManager";
constexpr char kStyle[] = "android/app/Notification$MessagingStyle";
constexpr char kActionBuilder[] = "android/app/Notification$Action$Builder";

struct Runtime {
    Waker wake;
    // The taps (MainActivity.onOpen) the UI thread has not taken yet.
    DesktopNotificationActivation activations[kDesktopNotificationActivationCapacity];
    u32 activation_count;
    // prepared: the channels are made and the permission granted or asked for. asking: a Show waits, for the user's
    // answer or (not prepared) for the activity to come in front so that it can ask.
    bool initialized, prepared, asking;
};
Runtime g_runtime{};

// What every notification uses and the process never sees change, found once (look_up): the application context and
// its NotificationManager (global references) and the small icon. The runtime's reset keeps it.
struct Calls {
    jobject context, manager;
    jint icon; // nonzero once all of it is found
};
Calls g_calls;

Runtime* runtime_of(DesktopNotifications* notifications) noexcept {
    return notifications && notifications->runtime == &g_runtime ? &g_runtime : nullptr;
}

// "<profile hex>:", then of `parts` (1 to 3) "<channel hex>" and ":<message hex>"; NUL-terminated, the length.
u32 tag_text(u64 profile, u64 channel, u64 message, u32 parts, char (&output)[kTagCapacity]) noexcept {
    u32 length = 0;
    const u64 values[3] = {profile, channel, message};
    for (u32 part = 0; part < parts; ++part) {
        if (part == 2) output[length++] = ':';
        for (i32 shift = 60; shift >= 0; shift -= 4)
            output[length++] = ascii_hex_digit(static_cast<u32>(values[part] >> shift));
        if (part == 0) output[length++] = ':';
    }
    output[length] = 0;
    return length;
}

// Fills g_calls once: true when all of it is there.
bool look_up(JniScope& jni) noexcept {
    if (g_calls.icon) return true;
    jobject context = jni_context();
    jobject manager = jni_system_service(jni, "notification");
    // The mark: the small icon every notification needs.
    const jint icon = jni_notification_icon(jni);
    if (!icon || !manager) return false;
    g_calls = {jni_global(jni.env, context), jni_global(jni.env, manager), icon};
    return g_calls.context && g_calls.manager;
}

// The channels by kind (made again, only their names can change).
bool make_channels(JniScope& jni) noexcept {
    for (const auto& channel : kChannels)
        jni_create_channel(jni, g_calls.manager, channel.id, channel.name, channel.importance);
    return jni.ok();
}

// The channels, and the permission request while it is missing: true when a Show waits, for the answer of the request
// (desktop_notifications_permission_answered comes with it) or for the activity in front, which the request needs (the
// client may run on in the background, or without an activity): the owner shows it again when the activity has focus.
bool prepare(JniScope& jni) noexcept {
    if (!look_up(jni) || !make_channels(jni)) return false;
    if (android_permission_granted(jni, kPermission)) {
        g_runtime.prepared = true;
        return false;
    }
    if (!jni.call<jboolean>(jni_activity(), "android/app/Activity", "hasWindowFocus", "()Z"))
        return jni.ok();
    const bool asked = android_permission_request(jni, &kPermission, 1, 1);
    g_runtime.prepared = true;
    return asked;
}

// An explicit intent to MaiCord's `component` that names the message; Intent.setIdentifier keeps the PendingIntents of
// two conversations apart (it is part of their identity, the extras are not).
jobject message_intent(JniScope& jni, const char* component, const char* action, DesktopNotificationActivation target,
                       jstring tag) noexcept {
    jobject intent = jni.make(kIntent, "()V");
    jni.call<jobject>(intent, kIntent, "setClassName", "(Landroid/content/Context;Ljava/lang/String;)Landroid/content/Intent;",
                      g_calls.context, jni.text(component));
    if (action)
        jni.call<jobject>(intent, kIntent, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;", jni.text(action));
    jni.call<jobject>(intent, kIntent, "setIdentifier", "(Ljava/lang/String;)Landroid/content/Intent;", tag);
    const char* names[3] = {"profile", "channel", "message"};
    const u64 ids[3] = {target.profile_id, target.channel_id, target.message_id};
    for (u32 i = 0; i < 3; ++i)
        jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;J)Landroid/content/Intent;", jni.text(names[i]),
                          static_cast<jlong>(ids[i]));
    return intent;
}

jobject pending(JniScope& jni, const char* kind, jobject intent, jint flags) noexcept {
    return jni_pending_intent(jni, kind, intent, flags | kUpdate);
}

// A broadcast action (Broadcasts.java) that shows no UI; Reply asks for its text first.
jobject action(JniScope& jni, const char* name, const char* label, jint semantic, DesktopNotificationActivation target,
               jstring tag, bool reply) noexcept {
    jobject intent = message_intent(jni, "io.github.maj113.MaiCord.Broadcasts", name, target, tag);
    jobject builder = jni.make(kActionBuilder,
                               "(Landroid/graphics/drawable/Icon;Ljava/lang/CharSequence;Landroid/app/PendingIntent;)V",
                               nullptr, jni.text(label),
                               pending(jni, "getBroadcast", intent, reply ? kMutable : kImmutable));
    if (reply) {
        jobject input = jni.make("android/app/RemoteInput$Builder", "(Ljava/lang/String;)V", jni.text("reply"));
        jni.call<jobject>(input, "android/app/RemoteInput$Builder", "setLabel",
                          "(Ljava/lang/CharSequence;)Landroid/app/RemoteInput$Builder;", jni.text(label));
        jni.call<jobject>(builder, kActionBuilder, "addRemoteInput",
                          "(Landroid/app/RemoteInput;)Landroid/app/Notification$Action$Builder;",
                          jni.call<jobject>(input, "android/app/RemoteInput$Builder", "build", "()Landroid/app/RemoteInput;"));
    }
    jni.call<jobject>(builder, kActionBuilder, "setSemanticAction", "(I)Landroid/app/Notification$Action$Builder;",
                      semantic);
    return jni.call<jobject>(builder, kActionBuilder, "build", "()Landroid/app/Notification$Action;");
}

// Calls `visit(notification)` for each of this app's shown notifications (StatusBarNotification) whose tag starts with
// `prefix` and, when `id` is nonzero, has that id.
template <class Visit> void each_shown(JniScope& jni, const char* prefix, u32 length, jint id, Visit visit) noexcept {
    const char* status = "android/service/notification/StatusBarNotification";
    auto* shown = jni.call<jobjectArray>(g_calls.manager, kManager, "getActiveNotifications",
                                         "()[Landroid/service/notification/StatusBarNotification;");
    const jsize count = shown && jni.ok() ? jni.env->GetArrayLength(shown) : 0;
    for (jsize i = 0; i < count && jni.ok(); ++i) {
        jobject entry = jni.env->GetObjectArrayElement(shown, i);
        auto* tag = jni.call<jstring>(entry, status, "getTag", "()Ljava/lang/String;");
        const char* text = tag ? jni.env->GetStringUTFChars(tag, nullptr) : nullptr;
        if (text) {
            u32 same = 0;
            while (same < length && text[same] == prefix[same]) ++same;
            jni.env->ReleaseStringUTFChars(tag, text);
            if (same == length && (!id || jni.call<jint>(entry, status, "getId", "()I") == id))
                visit(entry, tag);
        }
        jni.env->DeleteLocalRef(tag);
        jni.env->DeleteLocalRef(entry);
    }
}

// The profile's notifications (but its summary) that show, but those posted or withdrawn just now, which the
// manager's list may not have yet: the one whose tag is `except`, or with `prefix` all whose tag starts with it.
u32 shown_besides(JniScope& jni, const char* group, const char* except, bool prefix) noexcept {
    u32 count = 0;
    const u32 length = c_string_length(except);
    each_shown(jni, group, kGroupLength, 0, [&](jobject entry, jstring tag) noexcept {
        if (jni.call<jint>(entry, "android/service/notification/StatusBarNotification", "getId", "()I") == kSummary)
            return;
        const char* text = jni.env->GetStringUTFChars(tag, nullptr);
        if (!text) return;
        u32 same = 0;
        while (same < length && text[same] == except[same]) ++same;
        count += same != length || (!prefix && text[same]);
        jni.env->ReleaseStringUTFChars(tag, text);
    });
    return count;
}

// Two or more notifications of a profile show under one summary, as the system's group header with their count; one
// shows alone (the system shows no summary over a single child). `shown` is the count of notifications shown now. A
// summary goes only with the last notification: cancelling it withdraws every notification of its group. The summary
// never alerts and opens MaiCord.
void summarize(JniScope& jni, const char* group, u32 shown) noexcept {
    jstring key = jni.text(group);
    if (shown < 2) {
        if (!shown)
            jni.call<void>(g_calls.manager, kManager, "cancel", "(Ljava/lang/String;I)V", key, kSummary);
        return;
    }
    jobject open = jni.make(kIntent, "()V");
    jni.call<jobject>(open, kIntent, "setClassName", "(Landroid/content/Context;Ljava/lang/String;)Landroid/content/Intent;",
                      g_calls.context, jni.text("io.github.maj113.MaiCord.MainActivity"));
    jni.call<jobject>(open, kIntent, "setIdentifier", "(Ljava/lang/String;)Landroid/content/Intent;", key);
    jobject builder = jni_notification_builder(jni, kChannels[0].id, g_calls.icon);
    jni.call<jobject>(builder, kBuilder, "setGroup", "(Ljava/lang/String;)Landroid/app/Notification$Builder;", key);
    jni.call<jobject>(builder, kBuilder, "setGroupSummary", "(Z)Landroid/app/Notification$Builder;",
                      static_cast<jboolean>(1));
    jni.call<jobject>(builder, kBuilder, "setGroupAlertBehavior", "(I)Landroid/app/Notification$Builder;",
                      kGroupAlertChildren);
    jni.call<jobject>(builder, kBuilder, "setAutoCancel", "(Z)Landroid/app/Notification$Builder;", static_cast<jboolean>(1));
    jni.call<jobject>(builder, kBuilder, "setCategory", "(Ljava/lang/String;)Landroid/app/Notification$Builder;",
                      jni.text("msg"));
    jni.call<jobject>(builder, kBuilder, "setContentIntent", "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;",
                      pending(jni, "getActivity", open, kImmutable));
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    jni.call<void>(notification ? g_calls.manager : nullptr, kManager, "notify",
                   "(Ljava/lang/String;ILandroid/app/Notification;)V", key, kSummary, notification);
}

// The conversation's MessagingStyle with the messages it shows (recovered from its notification), else a new one for
// the user ("You"); after look_up.
jobject conversation_style(JniScope& jni, const char* tag, u32 length) noexcept {
    jobject style = nullptr;
    each_shown(jni, tag, length, kConversation, [&](jobject entry, jstring) noexcept {
        jobject notification = jni.call<jobject>(entry, "android/service/notification/StatusBarNotification",
                                                 "getNotification", "()Landroid/app/Notification;");
        jobject builder = jni.call_static(kBuilder, "recoverBuilder",
                                          "(Landroid/content/Context;Landroid/app/Notification;)"
                                          "Landroid/app/Notification$Builder;",
                                          g_calls.context, notification);
        jobject found = jni.call<jobject>(builder, kBuilder, "getStyle", "()Landroid/app/Notification$Style;");
        if (found && jni.env->IsInstanceOf(found, jni.type(kStyle))) style = found;
    });
    if (style || !jni.ok()) return style;
    return jni.make(kStyle, "(Landroid/app/Person;)V", jni_person(jni, jni.text("You"), nullptr, false));
}

// UTF-8 text as a Java string, nothing once the scope failed (a JNI call with an exception pending is not allowed).
jstring utf8(JniScope& jni, Utf8View text) noexcept {
    return jni.ok() ? android_desktop::string_utf8(jni.env, text) : nullptr;
}

// A picture the application wrote (a file:// URI of a PNG in the app's files, which SystemUI cannot read: it is decoded
// here and sent as a bitmap), else `initials` drawn in its place; null without either.
jobject picture(JniScope& jni, Utf8View uri, Utf8View initials) noexcept {
    if (jobject bitmap = uri.bytes ? jni_file_bitmap(jni, utf8(jni, uri)) : nullptr) return bitmap;
    u32 characters = 0;
    for (u32 i = 0; i < initials.bytes; ++i) characters += (static_cast<u8>(initials.data[i]) & 0xC0) != 0x80;
    return characters ? jni_initials_bitmap(jni, utf8(jni, initials), characters) : nullptr;
}

// What every notification of a message, reaction or friend request carries: the mark on MaiCord's colour as its badge,
// the picture of its conversation or person, the profile's group, the tap, and its dismissal with the tap.
void dress(JniScope& jni, jobject builder, jobject bitmap, jstring group, jobject open, const char* category) noexcept {
    jni.call<jobject>(builder, kBuilder, "setColor", "(I)Landroid/app/Notification$Builder;", kBrand);
    if (bitmap)
        jni.call<jobject>(builder, kBuilder, "setLargeIcon", "(Landroid/graphics/Bitmap;)Landroid/app/Notification$Builder;",
                          bitmap);
    jni.call<jobject>(builder, kBuilder, "setGroup", "(Ljava/lang/String;)Landroid/app/Notification$Builder;", group);
    jni.call<jobject>(builder, kBuilder, "setContentIntent",
                      "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;",
                      pending(jni, "getActivity", open, kImmutable));
    jni.call<jobject>(builder, kBuilder, "setAutoCancel", "(Z)Landroid/app/Notification$Builder;", static_cast<jboolean>(1));
    jni.call<jobject>(builder, kBuilder, "setCategory", "(Ljava/lang/String;)Landroid/app/Notification$Builder;",
                      jni.text(category));
}

// The conversation's long-lived shortcut, which puts its notification in the system's Conversations section and the
// conversation in the share sheet (direct share: its category is the share-target of res/xml/shortcuts.xml), with the
// conversation's picture as its icon (the system draws a conversation's notification with it, as Discord's). In a
// scope of its own: a refused shortcut (ShortcutManager's limits) leaves the notification as it is.
void conversation_shortcut(jstring id, jstring label, jobject intent, jobject bitmap) noexcept {
    JniScope jni;
    const char* type = "android/content/pm/ShortcutInfo$Builder";
    jobject builder = jni.make(type, "(Landroid/content/Context;Ljava/lang/String;)V", g_calls.context, id);
    jni.call<jobject>(builder, type, "setShortLabel", "(Ljava/lang/CharSequence;)Landroid/content/pm/ShortcutInfo$Builder;",
                      label);
    if (bitmap)
        jni.call<jobject>(builder, type, "setIcon",
                          "(Landroid/graphics/drawable/Icon;)Landroid/content/pm/ShortcutInfo$Builder;",
                          jni.call_static("android/graphics/drawable/Icon", "createWithBitmap",
                                          "(Landroid/graphics/Bitmap;)Landroid/graphics/drawable/Icon;", bitmap));
    jni.call<jobject>(builder, type, "setLongLived", "(Z)Landroid/content/pm/ShortcutInfo$Builder;",
                      static_cast<jboolean>(1));
    jni.call<jobject>(builder, type, "setIntent", "(Landroid/content/Intent;)Landroid/content/pm/ShortcutInfo$Builder;",
                      intent);
    jni.call<jobject>(builder, type, "setCategories", "(Ljava/util/Set;)Landroid/content/pm/ShortcutInfo$Builder;",
                      jni.call_static("java/util/Collections", "singleton", "(Ljava/lang/Object;)Ljava/util/Set;",
                                      jni.text("io.github.maj113.MaiCord.SHARE")));
    jobject shortcut = jni.call<jobject>(builder, type, "build", "()Landroid/content/pm/ShortcutInfo;");
    jobject shortcuts = shortcut ? jni_system_service(jni, "shortcut") : nullptr;
    jni.call<void>(shortcuts, "android/content/pm/ShortcutManager", "pushDynamicShortcut",
                   "(Landroid/content/pm/ShortcutInfo;)V", shortcut);
}

// A reaction or a friend request alone: the person's name and picture over the text, opening the message reacted to
// or the friends list; after look_up.
bool show_single(JniScope& jni, const DesktopNotificationPayload& payload) noexcept {
    const DesktopNotificationActivation& target = payload.target;
    char tag_bytes[kTagCapacity], group[kTagCapacity];
    tag_text(target.profile_id, target.channel_id ? target.channel_id : target.message_id, target.message_id, 3,
             tag_bytes);
    tag_text(target.profile_id, 0, 0, 1, group);
    jstring tag = jni.text(tag_bytes);
    jobject builder = jni_notification_builder(jni, kChannels[static_cast<u32>(payload.kind)].id, g_calls.icon);
    jni.call<jobject>(builder, kBuilder, "setContentTitle", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      utf8(jni, payload.title));
    jni.call<jobject>(builder, kBuilder, "setContentText", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      utf8(jni, payload.body));
    dress(jni, builder, picture(jni, payload.avatar_file_uri, {}), jni.text(group),
          message_intent(jni, "io.github.maj113.MaiCord.MainActivity", nullptr, target, tag), "social");
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    jni.call<void>(notification ? g_calls.manager : nullptr, kManager, "notify",
                   "(Ljava/lang/String;ILandroid/app/Notification;)V", tag, kSingle, notification);
    if (!notification || !jni.ok()) return false;
    summarize(jni, group, shown_besides(jni, group, tag_bytes, false) + 1);
    return true;
}

// The message joins its conversation's notification, which is posted again with its messages' count (the launcher's
// badge adds them up) in the profile's group, with the conversation's picture (a server's or group's; in a direct
// message the author's); after look_up.
bool show(JniScope& jni, const DesktopNotificationPayload& payload) noexcept {
    if (payload.kind > DesktopNotificationKind::direct) return show_single(jni, payload);
    char tag_bytes[kTagCapacity];
    const u32 tag_length = tag_text(payload.target.profile_id, payload.target.channel_id, 0, 2, tag_bytes);
    jstring tag = jni.text(tag_bytes);
    jstring body = utf8(jni, payload.body);
    jobject style = body ? conversation_style(jni, tag_bytes, tag_length) : nullptr;
    jobject avatar = picture(jni, payload.avatar_file_uri, {});
    jni.call<jobject>(style, kStyle, "addMessage",
                      "(Ljava/lang/CharSequence;JLandroid/app/Person;)Landroid/app/Notification$MessagingStyle;", body,
                      static_cast<jlong>(clock_unix_milliseconds()),
                      jni_person(jni, utf8(jni, payload.title), avatar, false));
    jstring conversation = payload.conversation.bytes ? utf8(jni, payload.conversation) : nullptr;
    jobject bitmap =
        conversation ? picture(jni, payload.conversation_icon_uri, payload.conversation_initials) : avatar;
    jni.call<jobject>(style, kStyle, "setConversationTitle",
                      "(Ljava/lang/CharSequence;)Landroid/app/Notification$MessagingStyle;", conversation);
    jni.call<jobject>(style, kStyle, "setGroupConversation", "(Z)Landroid/app/Notification$MessagingStyle;",
                      static_cast<jboolean>(payload.conversation.bytes != 0));
    // The tap and the shortcut open MaiCord at the message (a shortcut's intent needs an action).
    jobject open = style ? message_intent(jni, "io.github.maj113.MaiCord.MainActivity", "android.intent.action.VIEW",
                                          payload.target, tag)
                         : nullptr;
    if (open && jni.ok())
        conversation_shortcut(tag, conversation ? conversation : utf8(jni, payload.title), open, bitmap);
    jobject builder = open ? jni_notification_builder(jni, kChannels[static_cast<u32>(payload.kind)].id, g_calls.icon)
                           : nullptr;
    jni.call<jobject>(builder, kBuilder, "setStyle", "(Landroid/app/Notification$Style;)Landroid/app/Notification$Builder;",
                      style);
    jni.call<jobject>(builder, kBuilder, "setShortcutId", "(Ljava/lang/String;)Landroid/app/Notification$Builder;", tag);
    jobject messages = jni.call<jobject>(style, kStyle, "getMessages", "()Ljava/util/List;");
    jni.call<jobject>(builder, kBuilder, "setNumber", "(I)Landroid/app/Notification$Builder;",
                      jni.call<jint>(messages, "java/util/List", "size", "()I"));
    char group[kTagCapacity];
    tag_text(payload.target.profile_id, 0, 0, 1, group);
    dress(jni, builder, bitmap, jni.text(group), open, "msg");
    const char* add = "(Landroid/app/Notification$Action;)Landroid/app/Notification$Builder;";
    jni.call<jobject>(builder, kBuilder, "addAction", add,
                      action(jni, kDesktopNotificationReply, "Reply", kSemanticReply, payload.target, tag, true));
    jni.call<jobject>(builder, kBuilder, "addAction", add,
                      action(jni, kDesktopNotificationRead, "Mark as read", kSemanticMarkAsRead, payload.target, tag,
                             false));
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    jni.call<void>(notification ? g_calls.manager : nullptr, kManager, "notify",
                   "(Ljava/lang/String;ILandroid/app/Notification;)V", tag, kConversation, notification);
    if (!notification || !jni.ok()) return false;
    summarize(jni, group, shown_besides(jni, group, tag_bytes, false) + 1);
    return true;
}

// Cancels this app's notifications whose tag starts with `prefix`; the last withdrawn conversation (`prefix` its whole
// tag) takes its group's summary with it.
void cancel_where(const char* prefix, u32 length) noexcept {
    JniScope jni;
    if (!jni.ok() || !look_up(jni)) return;
    each_shown(jni, prefix, length, 0, [&](jobject entry, jstring tag) noexcept {
        jni.call<void>(g_calls.manager, kManager, "cancel", "(Ljava/lang/String;I)V", tag,
                       jni.call<jint>(entry, "android/service/notification/StatusBarNotification", "getId", "()I"));
    });
    if (length <= kGroupLength) return;
    char group[kGroupLength + 1];
    copy_bytes(group, prefix, kGroupLength);
    group[kGroupLength] = 0;
    summarize(jni, group, shown_besides(jni, group, prefix, true));
}

// The application's route for the other intents (desktop_notifications_android_route).
void (*g_route)(jobject) noexcept;

// MainActivity.onOpen: the extras of a notification's content intent (message_intent) name the message to open; any
// other intent (a share, a link) goes to the application's route.
void on_open(JNIEnv*, jclass, jobject intent) {
    const DesktopNotificationActivation target = desktop_notifications_android_target(intent);
    Runtime& runtime = g_runtime;
    // Every notification's intent names a message (a friend request's: its user, with no channel).
    if (!target.message_id) {
        if (g_route && intent) g_route(intent);
        return;
    }
    if (!runtime.initialized || runtime.activation_count == kDesktopNotificationActivationCapacity) return;
    runtime.activations[runtime.activation_count++] = target;
    window_post(runtime.wake, 0, 0);
}

} // namespace

DesktopNotificationActivation desktop_notifications_android_target(jobject intent) noexcept {
    JniScope jni;
    const char* names[3] = {"profile", "channel", "message"};
    u64 ids[3] = {};
    for (u32 i = 0; i < 3; ++i)
        ids[i] = static_cast<u64>(jni.call<jlong>(intent, kIntent, "getLongExtra", "(Ljava/lang/String;J)J",
                                                  jni.text(names[i]), static_cast<jlong>(0)));
    return {ids[0], ids[1], ids[2]};
}

// On the main thread inside application_start (the activity's onCreate, or Stay connected's service), before
// MainActivity calls onOpen. MainActivity is the app's class: the application's class loader finds it.
DesktopNotificationResult desktop_notifications_initialize(DesktopNotifications* notifications,
                                                           const DesktopNotificationConfig& config) noexcept {
    reset_value(&g_runtime);
    JniScope jni;
    const JNINativeMethod natives[] = {{"onOpen", "(Landroid/content/Intent;)V", jni_native<on_open>()}};
    auto* activity = jni_app_class(jni, "io.github.maj113.MaiCord.MainActivity");
    if (!activity || !jni.ok() || jni.env->RegisterNatives(activity, natives, 1) != kJniOk)
        return {DesktopNotificationError::transport, 0};
    g_runtime.wake = config.wake;
    g_runtime.initialized = true;
    notifications->runtime = &g_runtime;
    return {};
}

DesktopNotificationShowResult desktop_notifications_show_once(DesktopNotifications* notifications,
                                                              const DesktopNotificationPayload& payload) noexcept {
    DesktopNotificationShowResult shown;
    if (!runtime_of(notifications)) return shown;
    if (!payload.title.bytes) {
        shown.result = {DesktopNotificationError::invalid_input, 0};
        return shown;
    }
    JniScope jni;
    if (jni.ok() && !g_runtime.prepared) g_runtime.asking = prepare(jni);
    if (g_runtime.asking) {
        shown.state = DesktopNotificationShowState::deferred;
        shown.result = {};
        return shown;
    }
    const bool found = jni.ok() && look_up(jni);
    // Refused: the user's choice, not an error.
    if (found && !android_permission_granted(jni, kPermission)) {
        shown.result = {};
        return shown;
    }
    if (!found || !show(jni, payload)) {
        shown.result = {DesktopNotificationError::transport, 0};
        return shown;
    }
    shown.state = DesktopNotificationShowState::submitted;
    shown.result = {};
    return shown;
}

// The page of the conversation's own channel: made from its kind's channel (importance, sound, vibration) when the
// user has not set the conversation apart yet, so that the page and later notifications are the conversation's alone.
bool desktop_notifications_android_conversation_settings(u64 profile, u64 channel,
                                                         DesktopNotificationKind kind) noexcept {
    JniScope jni;
    if (!jni.ok() || !look_up(jni) || !make_channels(jni)) return false;
    constexpr char kChannel[] = "android/app/NotificationChannel";
    const Channel& parent = kChannels[static_cast<u32>(kind)];
    char tag[kTagCapacity];
    tag_text(profile, channel, 0, 2, tag);
    jstring parent_id = jni.text(parent.id), conversation = jni.text(tag);
    // The conversation's channel, else its kind's (the manager answers with the parent until one exists).
    jobject found = jni.call<jobject>(g_calls.manager, kManager, "getNotificationChannel",
                                      "(Ljava/lang/String;Ljava/lang/String;)Landroid/app/NotificationChannel;",
                                      parent_id, conversation);
    if (found && !jni.call<jobject>(found, kChannel, "getConversationId", "()Ljava/lang/String;")) {
        // Its id: "<kind>:<tag>".
        char id[64];
        u32 length = 0;
        const char* parts[3] = {parent.id, ":", tag};
        for (const char* part : parts)
            for (u32 i = 0; part[i]; ++i)
                id[length++] = part[i];
        id[length] = 0;
        jobject own = jni.make(kChannel, "(Ljava/lang/String;Ljava/lang/CharSequence;I)V", jni.text(id),
                               jni.text(parent.name), jni.call<jint>(found, kChannel, "getImportance", "()I"));
        jni.call<void>(own, kChannel, "setConversationId", "(Ljava/lang/String;Ljava/lang/String;)V", parent_id,
                       conversation);
        jni.call<void>(own, kChannel, "setSound", "(Landroid/net/Uri;Landroid/media/AudioAttributes;)V",
                       jni.call<jobject>(found, kChannel, "getSound", "()Landroid/net/Uri;"),
                       jni.call<jobject>(found, kChannel, "getAudioAttributes", "()Landroid/media/AudioAttributes;"));
        jni.call<void>(own, kChannel, "enableVibration", "(Z)V",
                       jni.call<jboolean>(found, kChannel, "shouldVibrate", "()Z"));
        jni.call<void>(own, kChannel, "setVibrationPattern", "([J)V",
                       jni.call<jobject>(found, kChannel, "getVibrationPattern", "()[J"));
        jni.call<void>(own ? g_calls.manager : nullptr, kManager, "createNotificationChannel",
                       "(Landroid/app/NotificationChannel;)V", own);
    }
    jobject intent = jni.make(kIntent, "(Ljava/lang/String;)V", jni.text("android.settings.CHANNEL_NOTIFICATION_SETTINGS"));
    const char* names[3] = {"android.provider.extra.APP_PACKAGE", "android.provider.extra.CHANNEL_ID",
                            "android.provider.extra.CONVERSATION_ID"};
    const jstring values[3] = {jni.text("io.github.maj113.MaiCord"), parent_id, conversation};
    for (u32 i = 0; i < 3; ++i)
        jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
                          jni.text(names[i]), values[i]);
    return jni_start_activity(jni, intent);
}

void desktop_notifications_permission_answered() noexcept {
    if (!g_runtime.asking) return;
    g_runtime.asking = false;
    window_post(g_runtime.wake, 0, 0);
}

bool desktop_notifications_android_ask() noexcept {
    if (!g_runtime.initialized || g_runtime.asking) return g_runtime.asking;
    JniScope jni;
    if (!jni.ok() || !look_up(jni) || android_permission_granted(jni, kPermission) ||
        !jni.call<jboolean>(jni_activity(), "android/app/Activity", "hasWindowFocus", "()Z"))
        return false;
    g_runtime.asking = android_permission_request(jni, &kPermission, 1, 1);
    return g_runtime.asking;
}

bool desktop_notifications_android_asking() noexcept { return g_runtime.asking; }

void desktop_notifications_android_route(void (*route)(jobject intent) noexcept) noexcept {
    g_route = route;
}

// A conversation is one notification: removing a message of it removes the conversation.
DesktopNotificationResult desktop_notifications_remove_message(DesktopNotifications* notifications,
                                                               DesktopNotificationActivation target) noexcept {
    return desktop_notifications_remove_channel(notifications, target.profile_id, target.channel_id);
}

DesktopNotificationResult desktop_notifications_remove_channel(DesktopNotifications* notifications, u64 profile,
                                                               u64 channel) noexcept {
    if (!runtime_of(notifications)) return {DesktopNotificationError::closed, 0};
    char tag[kTagCapacity];
    cancel_where(tag, tag_text(profile, channel, 0, 2, tag));
    return {};
}

DesktopNotificationResult desktop_notifications_remove_profile(DesktopNotifications* notifications,
                                                               u64 profile) noexcept {
    if (!runtime_of(notifications)) return {DesktopNotificationError::closed, 0};
    char tag[kTagCapacity];
    cancel_where(tag, tag_text(profile, 0, 0, 1, tag));
    return {};
}

// The NotificationSetting values: 0 enabled; 1 disabled for the application (the permission refused or the app's
// notifications turned off).
DesktopNotificationResult desktop_notifications_setting(DesktopNotifications* notifications, u32* setting) noexcept {
    if (!runtime_of(notifications) || !setting) return {DesktopNotificationError::invalid_input, 0};
    JniScope jni;
    const bool enabled = jni.ok() && look_up(jni) &&
                         jni.call<jboolean>(g_calls.manager, kManager, "areNotificationsEnabled", "()Z");
    if (!jni.ok()) return {DesktopNotificationError::transport, 0};
    *setting = enabled ? 0u : 1u;
    return {};
}

#include "../linux/notification_activations.inc"

void desktop_notifications_release(DesktopNotifications* notifications) noexcept {
    if (!runtime_of(notifications)) return;
    reset_value(&g_runtime);
    notifications->runtime = nullptr;
}

} // namespace maicord
