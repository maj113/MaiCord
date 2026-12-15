// The media viewer on Android's touch screen (shell/touch_viewer.hpp): the touch presentation of the shared viewer
// (app/media/image_viewer.cpp keeps its items, requests, video and actions), its gestures and motion
// (ui/media/touch_viewer.hpp), the message strip under the picture and More's menu. The menu maps Discord's rows to the
// viewer's actions: Save (the viewer's Save), Forward (the forward dialog), Share (the system's share sheet: an
// ACTION_SEND intent in a chooser with the picture as a PNG file, else the item's link), Open in Browser (the viewer's
// Open original) and Jump to Message. React opens the reaction picker on the message; like Forward and Jump to Message
// it closes the viewer first, which the picker and the dialog would sit under. The star left of More saves or removes
// the GIF it shows as a favourite (media/gif_favorite_star.hpp).
#include "../shell/touch_viewer.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../chat/messages/forward.hpp"
#include "../media/gif_favorite_star.hpp"
#include "../media/image_viewer.hpp"
#include "../media/picker.hpp"
#include "../notifications/notifications.hpp"
#include "../media/video.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "android.hpp"
#include "maicord/core/android/jni.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/os/date_format.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/local_time.hpp"
#include "maicord/platform/desktop/clipboard_image.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/chat/messages/rich_layout.hpp"
#include "maicord/ui/media/touch_viewer.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/text/timestamp_format.hpp"

namespace maicord {
using namespace app_detail;
namespace {

// The strip's strings for one revision of one message; `width` is the text column they were measured in.
struct Strip {
    u64 message_id;
    u32 revision, timestamps;
    float width;
    char name[128], tag[32], time[64], text[512];
    UiImageViewerMessage message;
    bool shown;
};

struct State {
    UiTouchViewer motion;
    u64 generation; // the viewer's open (ApplicationImageViewer::reveal_generation) the motion belongs to
    bool shown, scrubbing; // scrubbing: a finger drags the video's controls (the seek bar), not the viewer
    bool fullscreen, turned; // the system bars are hidden; the screen is held in landscape (immerse)
    Strip strip;
} g;

constexpr const char* kIntent = "android/content/Intent";

// Hands an ACTION_SEND intent to the system's chooser.
void send(JniScope& jni, jobject intent) noexcept {
    const jobject chooser =
        intent ? jni.call_static(kIntent, "createChooser",
                                 "(Landroid/content/Intent;Ljava/lang/CharSequence;)Landroid/content/Intent;", intent,
                                 static_cast<jobject>(nullptr))
               : nullptr;
    jni_start_activity(jni, chooser);
}

// An ACTION_SEND intent of this MIME type.
jobject send_intent(JniScope& jni, const char* type) noexcept {
    const jobject intent = jni.make(kIntent, "(Ljava/lang/String;)V", jni.text("android.intent.action.SEND"));
    jni.call<jobject>(intent, kIntent, "setType", "(Ljava/lang/String;)Landroid/content/Intent;", jni.text(type));
    return intent;
}

void share_link(Utf8View url) noexcept {
    char text[2048];
    if (!url.bytes || url.bytes >= sizeof(text)) return;
    copy_bytes(text, url.data, url.bytes);
    text[url.bytes] = 0;
    JniScope jni;
    const jobject intent = send_intent(jni, "text/plain");
    jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
                      jni.text("android.intent.extra.TEXT"), jni.text(text));
    send(jni, intent);
}

// Offers the shown picture as a PNG file: its decoded pixels (at most the 2048-DIP tier the viewer holds), written to
// <cache>/maicord/share/ and read by the receiving app through the adapter's provider (Files.java) with the read the
// share grants; the next process removes it (application_android_share_files_clear). The viewer keeps only the
// pixels, not the downloaded file. False when the picture is a video or not resident, or the file cannot be written.
bool share_picture() noexcept {
    const auto& viewer = g_app.image_viewer;
    if (viewer.scene.video) return false;
    constexpr u32 capacity = 2048u * 2048u * 4u;
    const u64 png_capacity = clipboard_image_png_bytes(2048, 2048);
    const usize bytes = capacity + static_cast<usize>(png_capacity);
    auto* memory = static_cast<u8*>(commit_pages(bytes));
    if (!memory) return false;
    u32 width = 0, height = 0;
    const MediaAssetKey keys[]{viewer.key, viewer.fallback};
    bool read = false;
    for (const auto& key : keys)
        read = read || (media_asset_key_valid(key) &&
                        renderer_read_media_rgba(&g_app.renderer, key, {memory, capacity}, &width, &height));
    const u64 png = read ? clipboard_image_encode_png(memory, width, height, width * 4,
                                                      {memory + capacity, static_cast<u32>(png_capacity)})
                         : 0;
    // One file per item: image-<attachment or message>.png.
    char name[48] = "image-";
    u32 name_bytes = 6;
    name_bytes += decimal_write(name + name_bytes, viewer.attachment_id ? viewer.attachment_id : viewer.message_id);
    copy_bytes(name + name_bytes, ".png", 5);
    name_bytes += 4;
    wchar_t relative[64] = L"share/";
    for (u32 i = 0; i <= name_bytes; ++i) relative[6 + i] = static_cast<wchar_t>(name[i]);
    wchar_t path[1024];
    const bool written = png && cache_path(path, 1024, relative, true).ok() &&
                         file_write_new(path, memory + capacity, static_cast<u32>(png));
    pages_release(memory, bytes);
    if (!written) return false;
    static constexpr char kFiles[] = "content://io.github.maj113.MaiCord.files/";
    char uri[sizeof(kFiles) + sizeof(name)];
    copy_bytes(uri, kFiles, sizeof(kFiles) - 1);
    copy_bytes(uri + sizeof(kFiles) - 1, name, name_bytes + 1);
    constexpr jint kGrantRead = 1; // Intent.FLAG_GRANT_READ_URI_PERMISSION
    JniScope jni;
    const jobject stream = jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                           jni.text(uri));
    const jobject intent = stream ? send_intent(jni, "image/png") : nullptr;
    jni.call<jobject>(intent, kIntent, "putExtra",
                      "(Ljava/lang/String;Landroid/os/Parcelable;)Landroid/content/Intent;",
                      jni.text("android.intent.extra.STREAM"), stream);
    jni.call<jobject>(intent, kIntent, "addFlags", "(I)Landroid/content/Intent;", kGrantRead);
    send(jni, intent);
    return intent != nullptr;
}

// The message's Markdown as plain text, its entities named as notifications name them, each spoiler as "[Spoiler]";
// its length.
u32 plain_text(u64 guild_id, Utf8View source, char (&output)[512]) noexcept {
    static char text[1024];
    static u32 styles[1024];
    static TextStyleSpan spans[64];
    NotificationEntityScope scope{&g_app, guild_id};
    MessageMarkdownOptions options{};
    options.context = &scope;
    options.resolve_entity = application_notification_entity;
    source.bytes = utf8_truncated_length(source, 768);
    const auto parsed = message_markdown_parse(source, {text, 1024}, {styles, 1024}, {spans, 64}, options);
    if (!parsed.ok()) return 0;
    static constexpr char kSpoiler[] = "[Spoiler]";
    u32 used = 0;
    bool hidden = false;
    for (u32 i = 0; i < parsed.text.bytes; ++i) {
        const bool spoiler = (styles[i] & text_style_spoiler) != 0;
        if (spoiler && !hidden && used + sizeof(kSpoiler) - 1 <= sizeof(output)) {
            copy_bytes(output + used, kSpoiler, sizeof(kSpoiler) - 1);
            used += sizeof(kSpoiler) - 1;
        }
        hidden = spoiler;
        if (!spoiler && used < sizeof(output)) output[used++] = parsed.text.data[i];
    }
    return utf8_truncated_length({output, used}, used);
}

// Discord's viewer date: the day as MM/DD/YYYY (moment's L, zero-padded) and the time of day, "12/02/2026 11:42 AM".
TimestampFormatResult viewer_date(u64 sent, u64 now, Slice<char> output) noexcept {
    CalendarTime local{};
    wchar_t day[16];
    const int units = local_time_from_unix(static_cast<i64>(sent), &local)
                          ? format_date(nullptr, 0, &local, L"MM/dd/yyyy", day, 16)
                          : 0;
    if (units <= 1 || output.count < static_cast<u32>(units)) return {};
    u32 used = 0;
    for (int i = 0; i + 1 < units; ++i) output.data[used++] = static_cast<char>(day[i]);
    output.data[used++] = ' ';
    const auto time =
        format_timestamp_local(static_cast<i64>(sent), 't', now, {output.data + used, output.count - used});
    return time.ok ? TimestampFormatResult{0, used + time.bytes, true} : TimestampFormatResult{};
}

// The width and the lines of `text` in the strip's faces (UiTextPen's labels: the normal face), or zero.
UiTextMeasureValue measure(u64 message_id, u16 item, Utf8View text, u32 style, float width, bool wrap) noexcept {
    UiTextMeasureValue value{};
    const TextStyleSpan span{0, text.bytes, style, 0, {}};
    if (text.bytes && g_app.renderer.message_measure_cache)
        ui_text_measure_cache_measure(g_app.renderer.message_measure_cache,
                                      {{message_id, hash64_words(kHash64Seed, text.data, text.bytes), 0, item, 0},
                                       text,
                                       {&span, style ? 1u : 0u},
                                       {width, 4096},
                                       !wrap,
                                       UiTextFace::normal},
                                      &value);
    return value;
}

// The strip of the viewer's message: author, server tag, time and text. None for a search result or a message the
// timeline no longer holds.
const UiImageViewerMessage* compose_strip(const ApplicationImageViewer& viewer) noexcept {
    auto& s = g.strip;
    const auto* ui = g_app.account_ui;
    const auto& store = g_app.message_view.store;
    const auto found = message_store_find(store, viewer.message_id);
    const auto* record =
        ui && !viewer.search_result && found.ok() ? message_store_resolve(store, found.handle) : nullptr;
    if (!record) {
        s.shown = false;
        return nullptr;
    }
    const float width = ui_image_viewer_strip_text_width(viewer.scene);
    if (s.shown && s.message_id == record->id && s.revision == record->revision &&
        s.timestamps == timestamp_format_revision() && s.width == width)
        return &s.message;
    s = {};
    s.message_id = record->id;
    s.revision = record->revision;
    s.timestamps = timestamp_format_revision();
    s.width = width;
    const auto* channel = chat_state_store_find_channel(ui->chat_state, record->channel_id);
    const u64 guild_id = channel ? channel->guild_id : 0;
    // The server nickname, else the user's name.
    Utf8View name{};
    if (const auto* member = guild_id ? guild_member_store_find(ui->guild_member_store, guild_id, record->author_id)
                                      : nullptr)
        name = guild_member_store_nickname(*member);
    const auto* user = user_store_find(ui->user_store, record->author_id);
    if (!name.bytes && user) name = user_store_name(ui->user_store, *user);
    const u32 name_bytes = utf8_truncated_length(name, sizeof(s.name));
    copy_bytes(s.name, name.data, name_bytes);
    // The server tag the author shows (the message header's).
    const auto* appearance = user_appearance_find(ui->user_store.appearance, record->author_id);
    const Utf8View tag = appearance && appearance->primary_enabled && !appearance->bot ? appearance->primary_tag.view()
                                                                                       : Utf8View{};
    const u32 tag_bytes = utf8_truncated_length(tag, sizeof(s.tag));
    copy_bytes(s.tag, tag.data, tag_bytes);
    // Today's time of day, else the calendar date and time.
    const u64 now = clock_unix_milliseconds() / 1000, sent = record->timestamp_ms / 1000;
    char day[32], today[32];
    const auto sent_day = format_timestamp_local(static_cast<i64>(sent), 'd', now, {day, sizeof(day)});
    const auto today_day = format_timestamp_local(static_cast<i64>(now), 'd', now, {today, sizeof(today)});
    const bool same_day =
        sent_day.ok && today_day.ok && sent_day.bytes == today_day.bytes && bytes_equal(day, today, sent_day.bytes);
    const auto time = same_day ? format_timestamp_local(static_cast<i64>(sent), 't', now, {s.time, sizeof(s.time)})
                               : viewer_date(sent, now, {s.time, sizeof(s.time)});
    // Text that is only its embed's link (a GIF's) shows none, as in the chat and Discord's viewer.
    Utf8View content = message_store_content(store, found.handle);
    if (const auto* rich = message_rich_store_find(ui->message_rich_store, record->id);
        rich && rich->message_revision == record->revision &&
        message_rich_embed_suppresses_content(ui->message_rich_store, *rich, content))
        content = {};
    const u32 text_bytes = plain_text(guild_id, content, s.text);
    const Utf8View name_view{s.name, name_bytes}, tag_view{s.tag, tag_bytes}, text_view{s.text, text_bytes};
    const u32 lines = measure(record->id, 3, text_view, 0, width, true).line_count;
    s.message = {record->author_id,
                 name_view,
                 tag_view,
                 {s.time, time.ok ? time.bytes : 0},
                 text_view,
                 measure(record->id, 1, name_view, text_style_bold, width, false).size.width,
                 measure(record->id, 2, tag_view, text_style_bold | text_style_subtext, width, false).size.width,
                 static_cast<u8>(text_bytes ? (lines > 1 ? 2 : 1) : 0)};
    s.shown = true;
    return &s.message;
}

u8 menu_rows(const ApplicationImageViewer& viewer) noexcept {
    const bool url = application_image_viewer_url().bytes != 0;
    return static_cast<u8>((viewer.scene.can_save ? 1u << ui_image_viewer_menu_save : 0) |
                           (!viewer.search_result && application_message_forward_available(viewer.message_id)
                                ? 1u << ui_image_viewer_menu_forward
                                : 0) |
                           (url ? 1u << ui_image_viewer_menu_share | 1u << ui_image_viewer_menu_open : 0) |
                           (viewer.channel_id && viewer.message_id ? 1u << ui_image_viewer_menu_jump : 0));
}

// The viewer's video in full screen (application_video_viewer_fullscreen), as Discord's mobile player shows it: the
// system bars hide (a swipe from an edge shows them for a moment) and a wide video holds the screen in landscape.
// Leaving full screen, or the viewer, shows the bars and gives the orientation back to the sensor and the user.
void immerse(bool on, bool wide) noexcept {
    const bool turn = on && wide;
    if (on == g.fullscreen && turn == g.turned) return;
    constexpr char kController[] = "android/view/WindowInsetsController";
    constexpr jint kSystemBars = 7;        // WindowInsets.Type.systemBars(): the status, navigation and caption bars
    constexpr jint kTransientBySwipe = 2;  // WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
    constexpr jint kSensorLandscape = 6;   // ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
    constexpr jint kUnspecified = -1;      // ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
    JniScope jni;
    if (on != g.fullscreen) {
        const jobject window = jni.call<jobject>(jni_activity(), "android/app/Activity", "getWindow",
                                                 "()Landroid/view/Window;");
        const jobject controller = jni.call<jobject>(window, "android/view/Window", "getInsetsController",
                                                     "()Landroid/view/WindowInsetsController;");
        if (on) jni.call<void>(controller, kController, "setSystemBarsBehavior", "(I)V", kTransientBySwipe);
        jni.call<void>(controller, kController, on ? "hide" : "show", "(I)V", kSystemBars);
    }
    if (turn != g.turned)
        jni.call<void>(jni_activity(), "android/app/Activity", "setRequestedOrientation", "(I)V",
                       turn ? kSensorLandscape : kUnspecified);
    g.fullscreen = on;
    g.turned = turn;
}

// Gives a shown viewer the touch presentation, its strip and its menu's rows; one opened since the last look starts at
// rest. False without one.
bool follow(u64 now_us) noexcept {
    auto& viewer = g_app.image_viewer;
    if (!viewer.scene.active) {
        g.shown = false;
        g.strip.shown = false;
        g.scrubbing = false;
        immerse(false, false);
        return false;
    }
    if (!g.shown || g.generation != viewer.reveal_generation) {
        g.shown = true;
        g.generation = viewer.reveal_generation;
        touch_viewer_open(&g.motion, now_us);
    }
    immerse(application_video_viewer_fullscreen(), viewer.scene.pixels.width > viewer.scene.pixels.height);
    ui_image_viewer_set_touch(&viewer.scene, application_touch_shell_safe_area());
    ui_image_viewer_set_touch_message(&viewer.scene, compose_strip(viewer));
    ui_image_viewer_set_menu(&viewer.scene, menu_rows(viewer), viewer.scene.menu);
    return true;
}

void pick(u32 row) noexcept {
    const auto& viewer = g_app.image_viewer;
    const u64 channel = viewer.channel_id, message = viewer.message_id;
    switch (row) {
    case ui_image_viewer_menu_save:
        application_image_viewer_activate(ui_image_viewer_save);
        break;
    case ui_image_viewer_menu_forward:
        application_image_viewer_close();
        application_message_forward_open(message);
        break;
    case ui_image_viewer_menu_share:
        if (!share_picture()) share_link(application_image_viewer_url());
        break;
    case ui_image_viewer_menu_open:
        application_image_viewer_activate(ui_image_viewer_open_original);
        break;
    case ui_image_viewer_menu_jump:
        application_image_viewer_close();
        application_navigate_known_message(channel, message);
        break;
    default: break;
    }
}

// A drag that starts on the video's shown controls moves them as a mouse's drag does: Discord's seek bar follows the
// finger. True while it does.
bool scrub(const UiGestureEvent& event) noexcept {
    const UiPoint start{event.x - event.dx, event.y - event.dy}, point{event.x, event.y};
    if (event.kind == UiGestureKind::pan_start && g_app.image_viewer.scene.video &&
        application_video_viewer_controls_at(start)) {
        g.scrubbing = application_video_viewer_pointer(VideoPointer::down, start);
        application_video_viewer_pointer(VideoPointer::move, point);
        return true;
    }
    if (!g.scrubbing) return false;
    if (event.kind == UiGestureKind::pan) application_video_viewer_pointer(VideoPointer::move, point);
    else if (event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::release ||
             event.kind == UiGestureKind::cancel) {
        application_video_viewer_pointer(VideoPointer::up, point);
        g.scrubbing = false;
    }
    return true;
}

}

void app_detail::application_android_share_text(Utf8View text) noexcept { share_link(text); }

void app_detail::application_android_share_files_clear() noexcept {
    wchar_t path[1024];
    const DataPathResult folder = cache_path(path, 1024, L"share");
    DirIter files{};
    if (!folder.ok() || !dir_open(&files, path)) return;
    DirEntry entry;
    while (dir_next(&files, &entry)) {
        u32 length = folder.length;
        path[length] = 0;
        if (entry.kind == FileKind::regular && wide_append(path, 1024, &length, L"/") &&
            wide_append(path, 1024, &length, entry.name))
            file_remove(path);
    }
    dir_close(&files);
}

bool application_touch_viewer_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    if (!follow(now_us)) return false;
    auto& viewer = g_app.image_viewer;
    if (viewer.closing) return true;
    if (scrub(event)) {
        application_request_frame();
        return true;
    }
    const UiTouchViewerAction action = touch_viewer_gesture(&g.motion, &viewer.scene, event, now_us);
    switch (action.kind) {
    case UiTouchViewerActionKind::button:
        if (action.value == ui_image_viewer_react) {
            // The picker opens over the chat at the pill's place.
            const u64 message = viewer.message_id;
            const UiRect pill = ui_image_viewer_button(viewer.scene, ui_image_viewer_react);
            application_image_viewer_close();
            application_media_picker_open_reaction(message, pill);
        } else if (action.value == ui_image_viewer_star) {
            application_gif_favorite_viewer_press();
        } else {
            application_image_viewer_activate(static_cast<u32>(action.value));
        }
        break;
    case UiTouchViewerActionKind::menu:
        pick(static_cast<u32>(action.value));
        break;
    case UiTouchViewerActionKind::click:
        application_touch_shell_click(action.x, action.y);
        break;
    case UiTouchViewerActionKind::page: {
        const u8 shown = viewer.item_index;
        application_image_viewer_activate(action.value > 0 ? ui_image_viewer_next : ui_image_viewer_previous);
        touch_viewer_paged(&g.motion, viewer.scene, viewer.item_index != shown ? action.value : 0, now_us);
        break;
    }
    case UiTouchViewerActionKind::close:
        application_image_viewer_dismiss();
        break;
    default: break;
    }
    if (viewer.scene.active) touch_viewer_step(&g.motion, &viewer.scene, now_us);
    application_request_frame();
    return true;
}

bool application_touch_viewer_frame(u64 present_us) noexcept {
    return follow(present_us) && touch_viewer_step(&g.motion, &g_app.image_viewer.scene, present_us);
}

bool application_touch_viewer_back(u64 now_us) noexcept {
    if (!follow(now_us)) return false;
    // Back closes an open menu first, then leaves full screen (as Android's players do), then closes the viewer.
    auto& scene = g_app.image_viewer.scene;
    if (scene.menu) {
        ui_image_viewer_set_menu(&scene, scene.menu_rows, false);
        application_request_frame();
        return true;
    }
    if (application_video_viewer_leave_fullscreen()) return true;
    touch_viewer_back(&g.motion);
    application_image_viewer_dismiss();
    return true;
}

void application_touch_viewer_back_progress(float progress, u64 now_us) noexcept {
    // A Back that leaves full screen does not move the picture.
    if (follow(now_us) && !g_app.image_viewer.closing && !g_app.image_viewer.scene.menu &&
        !application_video_viewer_fullscreen()) {
        touch_viewer_back_progress(&g.motion, g_app.image_viewer.scene, progress, now_us);
        touch_viewer_step(&g.motion, &g_app.image_viewer.scene, now_us);
    }
}

void application_touch_viewer_back_cancel(u64 now_us) noexcept {
    if (follow(now_us)) touch_viewer_back_cancel(&g.motion, now_us);
}

}
