// The composer's media sheet on Android, as Discord's mobile client has it: the add button opens it in the keyboard's
// place, a grid of the camera tile then the recent photos and videos (newest first) under a floating bar of Photos
// (the system Photo Picker), Poll (where the conversation takes one) and Files (the documents picker). A tap on a photo
// checks it at once and attaches it in its turn through the composer's paste (clipboard_android_offer, as a share
// does; the picker prepares one photo at a time, MediaSheetPicks); a tap on a checked photo takes it off; Send beside
// the bar sends them. The bar's and the notice's logic is media_sheet_model.hpp.
//
// The photos come from MediaStore (ContentResolver.query of MediaStore.Files: images and videos), which needs
// READ_MEDIA_IMAGES and READ_MEDIA_VIDEO; Android 14 can give READ_MEDIA_VISUAL_USER_SELECTED alone, the photos the user
// selected (partial access, whose notice asks again to change them). The sheet asks at its first open (the notice is
// the rationale) and never blocks: refused, the grid holds the camera alone and Photos picks. Thumbnails are
// ContentResolver.loadThumbnail's (MediaStore's cached ones), squares at the tiles' pixel size, loaded on two worker
// threads (see Slot) while a shown photo has none, the main thread showing its placeholder meanwhile. The camera tile
// is ACTION_IMAGE_CAPTURE into a new MediaStore image (Pictures/MaiCord), which needs the CAMERA permission MaiCord
// declares for calls.
#include "media_sheet.hpp"
#include "media_sheet_model.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../chat/composer/attachments.hpp"
#include "../chat/composer/composer.hpp"
#include "../chat/messages/history.hpp"
#include "../chat/messages/send.hpp"
#include "../chat/polls/create.hpp"
#include "../media/picker.hpp"
#include "../shell/state.hpp"
#include "maicord/core/android/permission.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/linux/srwlock.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/render/media/atlas.hpp"
#include "maicord/ui/chat/composer/attachment_menu.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"
#include "maicord/ui/media/picker.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/sys/android/graphics.hpp"

namespace maicord::app_detail {
namespace {

constexpr const char* kContext = "android/content/Context";
constexpr char kResolver[] = "android/content/ContentResolver";
constexpr char kCursor[] = "android/database/Cursor";
constexpr char kBitmap[] = "android/graphics/Bitmap";
constexpr const char* kIntent = "android/content/Intent";
constexpr const char* kMediaPermissions[]{"android.permission.READ_MEDIA_IMAGES", "android.permission.READ_MEDIA_VIDEO",
                                          "android.permission.READ_MEDIA_VISUAL_USER_SELECTED"};
constexpr const char* kCameraPermission = "android.permission.CAMERA";
constexpr jint kResultOk = -1; // Activity.RESULT_OK
// The newest photos the sheet lists, the bytes of their names, a load slot's buffer (the largest thumbnail, 512 x 512
// RGBA: media_sheet_thumbnail_side's largest, and a cached MediaStore thumbnail's longest side) and the preview atlas
// keys' base ("MSHT" over MediaStore's _id).
constexpr u32 kCapacity = 1000, kNameBytes = 64 * 1024, kThumbnailSide = 512,
              kPixelBytes = kThumbnailSide * kThumbnailSide * 4;
constexpr u64 kKeyBase = 0x4d53'4854'0000'0000ull;

struct Photo {
    u64 id, bytes;
    u32 name;
    u8 name_bytes, duration_bytes;
    bool video, failed;
    char duration[8];
};
struct Sheet {
    Photo photos[kCapacity];
    char names[kNameBytes];
    // shown_first: the first shown photo at the last frame, whose move tells where the scroll goes (the prefetch).
    u32 count, name_bytes, generation, bar_count, attached_count, shown_first;
    u64 signature;
    MediaSheetAccess access;
    MediaSheetAction actions[kMediaSheetActionCapacity];
    UiMediaPickerBarButton bar[kMediaSheetActionCapacity];
};
Sheet* g_sheet;
// Whether the sheet has asked for the media permissions (the file "media-sheet"), a photo the camera is taking (a
// global reference to its MediaStore row) and a camera tile waiting for the CAMERA permission.
u8 g_asked = 2; // 2: not read yet
jobject g_capture;
bool g_camera_waiting;

void ask(const char* const* permissions, u32 count) noexcept {
    JniScope jni;
    android_permission_request(jni, permissions, count, kMediaSheetRequest);
}

// The "asked" flag, read once and written when the sheet first asks.
bool asked(bool set = false) noexcept {
    wchar_t path[1024];
    if (g_asked == 2)
        g_asked = data_path(path, 1024, L"media-sheet", false).ok() && file_path_kind(path, nullptr);
    if (set && !g_asked && data_path(path, 1024, L"media-sheet", true).ok()) {
        constexpr u8 kAsked = 1;
        file_write_new(path, &kAsked, 1);
        g_asked = 1;
    }
    return g_asked;
}

MediaSheetAccess access() noexcept {
    JniScope jni;
    const bool images = android_permission_granted(jni, kMediaPermissions[0]);
    const bool videos = android_permission_granted(jni, kMediaPermissions[1]);
    return media_sheet_access(images, videos, android_permission_granted(jni, kMediaPermissions[2]), asked());
}

jobject resolver(JniScope& jni) noexcept {
    return jni.call<jobject>(jni_activity(), kContext, "getContentResolver", "()Landroid/content/ContentResolver;");
}

// m:ss, or h:mm:ss from an hour.
u8 duration_text(u64 milliseconds, char (&out)[8]) noexcept {
    u64 seconds = milliseconds / 1000;
    u32 n = 0;
    if (seconds >= 360'000) seconds = 359'999;
    if (seconds >= 3600) {
        n = decimal_write(out, seconds / 3600);
        out[n++] = ':';
        out[n++] = static_cast<char>('0' + seconds / 600 % 6);
        out[n++] = static_cast<char>('0' + seconds / 60 % 10);
    } else n = decimal_write(out, seconds / 60);
    out[n++] = ':';
    out[n++] = static_cast<char>('0' + seconds % 60 / 10);
    out[n++] = static_cast<char>('0' + seconds % 10);
    return static_cast<u8>(n);
}

// The newest images and videos the access shows (none without one).
void query(Sheet& s) noexcept {
    s.count = s.name_bytes = 0;
    ++s.generation;
    if (s.access == MediaSheetAccess::unknown || s.access == MediaSheetAccess::denied) return;
    JniScope jni;
    JNIEnv* env = jni.env;
    jobject files = jni.call_static("android/provider/MediaStore$Files", "getContentUri",
                                    "(Ljava/lang/String;)Landroid/net/Uri;", jni.text("external"));
    constexpr const char* kColumns[]{"_id", "_display_name", "_size", "media_type", "duration"};
    jobjectArray columns = files ? env->NewObjectArray(5, jni.type("java/lang/String"), nullptr) : nullptr;
    for (u32 i = 0; columns && i < 5; ++i)
        env->SetObjectArrayElement(columns, static_cast<jsize>(i), jni.text(kColumns[i]));
    jobject cursor = jni.call<jobject>(
        columns ? resolver(jni) : nullptr, kResolver, "query",
        "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)"
        "Landroid/database/Cursor;",
        files, columns, jni.text("media_type IN (1,3) AND _size > 0"), nullptr, jni.text("date_modified DESC"));
    const jmethodID next = cursor ? jni.method(kCursor, "moveToNext", "()Z") : nullptr;
    const jmethodID number = next ? jni.method(kCursor, "getLong", "(I)J") : nullptr;
    const jmethodID text = number ? jni.method(kCursor, "getString", "(I)Ljava/lang/String;") : nullptr;
    while (text && s.count < kCapacity && env->CallBooleanMethod(cursor, next) && jni.ok()) {
        Photo& photo = s.photos[s.count];
        photo = {};
        photo.id = static_cast<u64>(env->CallLongMethod(cursor, number, 0));
        photo.bytes = static_cast<u64>(env->CallLongMethod(cursor, number, 2));
        photo.video = env->CallLongMethod(cursor, number, 3) == 3;
        const jlong milliseconds = env->CallLongMethod(cursor, number, 4);
        auto name = static_cast<jstring>(env->CallObjectMethod(cursor, text, 1));
        const jsize bytes = name && jni.ok() ? env->GetStringUTFLength(name) : 0;
        // GetStringUTFRegion may write a terminator after the name.
        if (bytes > 0 && bytes < 256 && s.name_bytes + static_cast<u32>(bytes) < kNameBytes) {
            env->GetStringUTFRegion(name, 0, env->GetStringLength(name), s.names + s.name_bytes);
            photo.name = s.name_bytes;
            photo.name_bytes = static_cast<u8>(bytes);
            s.name_bytes += static_cast<u32>(bytes);
            if (photo.video)
                photo.duration_bytes = duration_text(static_cast<u64>(milliseconds), photo.duration);
            ++s.count;
        }
        if (name) env->DeleteLocalRef(name);
    }
    jni.call<void>(cursor, kCursor, "close", "()V");
}

// content://media/external/{images|video}/media/<_id>, a local reference.
jobject photo_uri(JniScope& jni, u64 id, bool video) noexcept {
    char text[64] = "content://media/external/";
    u32 n = 25;
    const char* kind = video ? "video/media/" : "images/media/";
    while (*kind) text[n++] = *kind++;
    text[n + decimal_write(text + n, id)] = 0;
    return jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;", jni.text(text));
}

MediaAssetKey photo_key(u64 id) noexcept {
    return media_asset_local_draft_preview(kKeyBase | (id & 0xffff'ffff'ffffull), 1, MediaAttachmentFormat::png);
}

// The photos the sheet picked for the conversation on screen (MediaSheetPicks), kept after the sheet closes: their
// thumbnails stand in for their attachments' previews until those decode. Another conversation starts with none.
MediaSheetPicks g_picks;
u64 g_picks_channel;
MediaSheetPicks& picks() noexcept {
    const u64 channel = g_app.account_ui ? g_app.account_ui->active_channel_id : 0;
    if (g_picks_channel != channel) {
        reset_value(&g_picks);
        g_picks_channel = channel;
    }
    return g_picks;
}
// The photo's thumbnail while the preview atlas holds it, else none.
MediaAssetKey shown_key(u64 photo) noexcept {
    MediaAtlas* atlas = g_app.renderer.preview_media_atlas;
    return atlas && media_atlas_peek(atlas, photo_key(photo)).ok() ? photo_key(photo) : MediaAssetKey{};
}
// The attachments of the strip's tiles (the picker's tiles are not attachments yet); `out` has room for every tile.
u32 conversation_drafts(ConstSlice<UiComposerAttachmentTile> tiles, u64 (&out)[kAttachmentUploadMaximumCount]) noexcept {
    u32 count = 0;
    for (u32 i = 0; i < tiles.count && count < kAttachmentUploadMaximumCount; ++i)
        if (tiles[i].phase != UiComposerAttachmentPhase::preparing) out[count++] = tiles[i].id;
    return count;
}

// The thumbnails load on worker threads (kMediaSheetLoadSlots), so the main thread never decodes: each frame it plans
// (media_sheet_load_plan), hands a free slot a photo with a CancellationSignal (cancelled when the photo scrolls out
// of the shown and the prefetched rows), and uploads what slots brought back to the preview atlas (the renderer's
// thread); a worker loads into its slot's buffer and wakes the loop (application_media_sheet_turn asks for the frame).
// The lock guards the slots. A closed sheet frees the buffers of idle slots; a running slot's worker frees its own
// (`abandoned`).
enum class SlotState : u8 { idle, queued, running, done, failed };
struct Slot {
    Waitable work;
    Thread* thread;
    jobject signal; // CancellationSignal, a global reference
    u8* pixels;     // kPixelBytes
    u64 photo;
    u32 side, width, height; // the square asked for; what came back
    SlotState state;
    bool video, cancelling, abandoned;
};
struct Loader {
    SRWLOCK lock;
    Slot slots[kMediaSheetLoadSlots];
} g_loader;

// The photo's MediaStore thumbnail (ContentResolver.loadThumbnail: the system's cached one, decoded to a software
// Bitmap) into `pixels`: its middle square read in place (AndroidBitmap_lockPixels) at `side` pixels at most (the
// tile's, so the atlas holds no more than the tiles show), each pixel the mean of four samples a quarter of a step
// apart, RGBA made straight. A worker's.
bool load(u64 id, bool video, jobject signal, u32 side, u8* pixels, u32* width, u32* height) noexcept {
    constexpr unsigned kAlphaMask = 3, kAlphaOpaque = 1; // ANDROID_BITMAP_FLAGS_ALPHA_*
    JniScope jni;
    jobject size = jni.make("android/util/Size", "(II)V", static_cast<jint>(side), static_cast<jint>(side));
    jobject bitmap = jni.call<jobject>(
        size ? resolver(jni) : nullptr, kResolver, "loadThumbnail",
        "(Landroid/net/Uri;Landroid/util/Size;Landroid/os/CancellationSignal;)Landroid/graphics/Bitmap;",
        photo_uri(jni, id, video), size, signal);
    AndroidBitmapInfo info{};
    if (!bitmap || !jni.ok() || AndroidBitmap_getInfo(jni.env, bitmap, &info) != kBitmapResultSuccess)
        return false;
    // Another format (RGB_565, a wide-gamut F16) is made ARGB_8888 first.
    if (info.format != kBitmapFormatRgba8888) {
        jobject argb = jni.call_static("android/graphics/Bitmap$Config", "valueOf",
                                       "(Ljava/lang/String;)Landroid/graphics/Bitmap$Config;", jni.text("ARGB_8888"));
        bitmap = jni.call<jobject>(argb ? bitmap : nullptr, kBitmap, "copy",
                                   "(Landroid/graphics/Bitmap$Config;Z)Landroid/graphics/Bitmap;", argb,
                                   static_cast<jboolean>(false));
        if (!bitmap || !jni.ok() || AndroidBitmap_getInfo(jni.env, bitmap, &info) != kBitmapResultSuccess ||
            info.format != kBitmapFormatRgba8888)
            return false;
    }
    const u32 square = minimum(info.width, info.height);
    const u32 out = minimum(square, side);
    void* locked = nullptr;
    if (!out || out > kThumbnailSide || AndroidBitmap_lockPixels(jni.env, bitmap, &locked) != kBitmapResultSuccess ||
        !locked)
        return false;
    const u8* source = static_cast<const u8*>(locked) + static_cast<usize>((info.height - square) / 2) * info.stride +
                       (info.width - square) / 2 * 4;
    if (out == square) {
        for (u32 y = 0; y < out; ++y)
            copy_bytes(pixels + static_cast<usize>(y) * out * 4, source + static_cast<usize>(y) * info.stride, out * 4);
    } else {
        // The two sample lines in each output line and column, at a quarter and three quarters of its step.
        u32 at[2 * kThumbnailSide];
        for (u32 i = 0; i < 2 * out; ++i)
            at[i] = static_cast<u32>((static_cast<u64>(2 * i + 1) * square) / (4 * out));
        for (u32 y = 0; y < out; ++y) {
            const u8* rows[2]{source + static_cast<usize>(at[2 * y]) * info.stride,
                              source + static_cast<usize>(at[2 * y + 1]) * info.stride};
            u8* pixel = pixels + static_cast<usize>(y) * out * 4;
            for (u32 x = 0; x < out; ++x, pixel += 4)
                for (u32 c = 0; c < 4; ++c)
                    pixel[c] = static_cast<u8>((rows[0][at[2 * x] * 4 + c] + rows[0][at[2 * x + 1] * 4 + c] +
                                                rows[1][at[2 * x] * 4 + c] + rows[1][at[2 * x + 1] * 4 + c] + 2) /
                                               4);
        }
    }
    // Premultiplied pixels made straight (the atlas takes straight RGBA); an opaque thumbnail has none to change.
    for (u32 i = 0; (info.flags & kAlphaMask) != kAlphaOpaque && i < out * out * 4; i += 4) {
        u8* pixel = pixels + i;
        const u32 alpha = pixel[3];
        for (u32 c = 0; alpha && alpha < 255 && c < 3; ++c)
            pixel[c] = static_cast<u8>(minimum<u32>(255, (pixel[c] * 255u + alpha / 2) / alpha));
    }
    AndroidBitmap_unlockPixels(jni.env, bitmap);
    jni.call<void>(bitmap, kBitmap, "recycle", "()V");
    *width = *height = out;
    return jni.ok();
}

// A slot's idle state: no signal, its buffer freed when asked.
void reset_slot(Slot& slot, bool free_buffer) noexcept {
    jni_drop(jni_env(), &slot.signal);
    if (free_buffer && slot.pixels) pages_release(slot.pixels, kPixelBytes);
    slot.pixels = free_buffer ? nullptr : slot.pixels;
    slot.state = SlotState::idle;
    slot.cancelling = slot.abandoned = false;
}

u32 worker(void* argument) noexcept {
    Slot& slot = *static_cast<Slot*>(argument);
    for (;;) {
        wait_one(slot.work, INFINITE);
        AcquireSRWLockExclusive(&g_loader.lock);
        if (slot.state != SlotState::queued) {
            ReleaseSRWLockExclusive(&g_loader.lock);
            continue;
        }
        slot.state = SlotState::running;
        const u64 photo = slot.photo;
        const bool video = slot.video;
        const u32 side = slot.side;
        jobject signal = slot.signal;
        u8* pixels = slot.pixels;
        ReleaseSRWLockExclusive(&g_loader.lock);
        u32 width = 0, height = 0;
        const bool loaded = load(photo, video, signal, side, pixels, &width, &height);
        AcquireSRWLockExclusive(&g_loader.lock);
        if (slot.abandoned) {
            reset_slot(slot, true);
        } else {
            slot.width = width;
            slot.height = height;
            slot.state = loaded ? SlotState::done : SlotState::failed;
        }
        ReleaseSRWLockExclusive(&g_loader.lock);
        loop_wake();
    }
}

// Starts `photo` in the slot (its worker started at the first use). Main thread, under the lock.
bool start_slot(Slot& slot, const Photo& photo, u32 side) noexcept {
    if (!slot.work && !(slot.work = event_create(false, false))) return false;
    if (!slot.thread && !(slot.thread = thread_start(worker, &slot, 256 * 1024, nullptr))) return false;
    if (!slot.pixels && !(slot.pixels = static_cast<u8*>(commit_pages(kPixelBytes)))) return false;
    JniScope jni;
    slot.signal = jni_global(jni, jni.make("android/os/CancellationSignal", "()V"));
    if (!slot.signal) return false;
    slot.photo = photo.id;
    slot.video = photo.video;
    slot.side = side;
    slot.state = SlotState::queued;
    slot.cancelling = false;
    return event_set(slot.work);
}

// The photo attached through the composer's paste, opened while its URI is at hand.
bool attach(JniScope& jni, jobject uri) noexcept {
    const bool attached = uri && clipboard_android_offer(uri) && application_paste_attachments();
    clipboard_android_withdraw();
    return attached && jni.ok();
}

// A new MediaStore image the camera app writes (a global reference), or null.
jobject capture_target() noexcept {
    JniScope jni;
    jobject values = jni.make("android/content/ContentValues", "()V");
    char name[40] = "MaiCord_";
    const u32 n = 8 + decimal_write(name + 8, clock_unix_milliseconds());
    copy_bytes(name + n, ".jpg", 5);
    constexpr char kPut[] = "(Ljava/lang/String;Ljava/lang/String;)V";
    jni.call<void>(values, "android/content/ContentValues", "put", kPut, jni.text("_display_name"), jni.text(name));
    jni.call<void>(values, "android/content/ContentValues", "put", kPut, jni.text("mime_type"), jni.text("image/jpeg"));
    jni.call<void>(values, "android/content/ContentValues", "put", kPut, jni.text("relative_path"),
                   jni.text("Pictures/MaiCord"));
    jobject images = jni.call_static("android/provider/MediaStore$Images$Media", "getContentUri",
                                     "(Ljava/lang/String;)Landroid/net/Uri;", jni.text("external_primary"));
    jobject uri = jni.call<jobject>(values ? resolver(jni) : nullptr, kResolver, "insert",
                                    "(Landroid/net/Uri;Landroid/content/ContentValues;)Landroid/net/Uri;", images,
                                    values);
    return jni_global(jni, uri);
}

// Drops the camera's MediaStore row unless it holds the photo taken, and the reference.
void release_capture(jobject uri, bool keep) noexcept {
    JniScope jni;
    if (!keep)
        jni.call<jint>(resolver(jni), kResolver, "delete", "(Landroid/net/Uri;Ljava/lang/String;[Ljava/lang/String;)I",
                       uri, nullptr, nullptr);
    jni_drop(jni.env, &uri);
}

// ACTION_IMAGE_CAPTURE into a new image (MediaStore.EXTRA_OUTPUT, with the grant to write it), for kMediaSheetRequest.
void capture() noexcept {
    jobject uri = g_capture ? nullptr : capture_target();
    if (!uri) return;
    bool started = false;
    {
        JniScope jni;
        jobject intent = jni.make(kIntent, "(Ljava/lang/String;)V", jni.text("android.media.action.IMAGE_CAPTURE"));
        jni.call<jobject>(intent, kIntent, "putExtra",
                          "(Ljava/lang/String;Landroid/os/Parcelable;)Landroid/content/Intent;", jni.text("output"), uri);
        jni.call<jobject>(intent, kIntent, "addFlags", "(I)Landroid/content/Intent;", static_cast<jint>(3));
        started = jni_start_activity(jni, intent, kMediaSheetRequest);
    }
    if (started) g_capture = uri;
    else release_capture(uri, false);
}

// The access, the photos it shows and the tiles again.
void load(Sheet& s) noexcept {
    s.access = access();
    query(s);
    s.signature = 0;
}

} // namespace

bool application_media_sheet_open() noexcept {
    if (!g_sheet && !(g_sheet = commit_pages<Sheet>())) return false;
    load(*g_sheet);
    if (g_sheet->access == MediaSheetAccess::unknown) {
        ask(kMediaPermissions, 3);
        asked(true);
    }
    return true;
}

void application_media_sheet_close() noexcept {
    // Loads still running are cancelled and give their buffers back themselves; idle slots free theirs now.
    AcquireSRWLockExclusive(&g_loader.lock);
    for (auto& slot : g_loader.slots) {
        if (slot.state == SlotState::queued || slot.state == SlotState::running) {
            JniScope jni;
            jni.call<void>(slot.signal, "android/os/CancellationSignal", "cancel", "()V");
            slot.abandoned = slot.cancelling = true;
        } else {
            reset_slot(slot, true);
        }
    }
    ReleaseSRWLockExclusive(&g_loader.lock);
    if (g_sheet) pages_release(g_sheet, sizeof(Sheet));
    g_sheet = nullptr;
}

bool application_media_sheet_refresh() noexcept {
    if (!g_sheet || !g_app.account_ui) return false;
    Sheet& s = *g_sheet;
    constexpr Utf8View kLabels[]{utf8_literal("Photos"), utf8_literal("Poll"), utf8_literal("Files")};
    constexpr UiIcon kIcons[]{UiIcon::image, UiIcon::poll, UiIcon::attachment};
    const u64 channel = g_app.account_ui->active_channel_id;
    s.bar_count = media_sheet_actions(application_poll_create_available(channel), s.actions);
    for (u32 i = 0; i < s.bar_count; ++i)
        s.bar[i] = {kLabels[static_cast<u32>(s.actions[i])], static_cast<u8>(kIcons[static_cast<u32>(s.actions[i])])};
    const auto tiles = application_attachment_input().tiles;
    s.attached_count = minimum<u32>(static_cast<u32>(tiles.count), kAttachmentUploadMaximumCount);
    // The picks whose attachment went (removed from the strip, or sent) are no longer checked.
    u64 drafts[kAttachmentUploadMaximumCount];
    MediaSheetPicks& p = picks();
    media_sheet_pick_prune(&p, {drafts, conversation_drafts(tiles, drafts)});
    u64 signature = 0x9e37'79b9'7f4a'7c15ull ^ (u64{s.generation} << 8 | s.bar_count);
    for (u32 i = 0; i < s.attached_count; ++i)
        signature = (signature ^ tiles[i].id ^ tiles[i].bytes) * 0x100'0000'01b3ull;
    for (u32 i = 0; i < p.count; ++i) signature = (signature ^ p.items[i].photo) * 0x100'0000'01b3ull;
    const bool changed = signature != s.signature;
    s.signature = signature;
    return changed;
}

// The camera tile, then the photos.
u32 application_media_sheet_count() noexcept { return g_sheet ? 1 + g_sheet->count : 0; }

bool application_media_sheet_resolve(void*, u32 index, UiMediaPickerItem* out) noexcept {
    if (index >= application_media_sheet_count()) return false;
    const Sheet& s = *g_sheet;
    reset_value(out);
    out->id = index + 1;
    out->enabled = true;
    if (!index) {
        out->kind = UiMediaPickerItemKind::category;
        out->label = utf8_literal("Camera");
        return true;
    }
    const Photo& photo = s.photos[index - 1];
    const MediaAssetKey key = photo_key(photo.id);
    out->kind = UiMediaPickerItemKind::photo;
    out->asset_id = key.id;
    out->variant = key.variant;
    out->asset_flags = key.flags;
    out->badge = static_cast<u8>(media_sheet_pick_find(picks(), photo.id));
    out->detail = {photo.duration, photo.duration_bytes};
    return true;
}

Utf8View application_media_sheet_notice() noexcept {
    return g_sheet ? media_sheet_notice(g_sheet->access) : Utf8View{};
}

ConstSlice<UiMediaPickerBarButton> application_media_sheet_bar() noexcept {
    return g_sheet ? ConstSlice<UiMediaPickerBarButton>{g_sheet->bar, g_sheet->bar_count}
                   : ConstSlice<UiMediaPickerBarButton>{};
}

u32 application_media_sheet_attached() noexcept { return g_sheet ? g_sheet->attached_count : 0; }

MediaAssetKey application_media_sheet_thumbnail(u64 draft) noexcept {
    const MediaSheetPicks& p = picks();
    for (u32 i = 0; draft && i < p.count; ++i)
        if (p.items[i].draft == draft) return shown_key(p.items[i].photo);
    return {};
}

MediaAssetKey application_media_sheet_preparing() noexcept {
    const MediaSheetPicks& p = picks();
    for (u32 i = 0; i < p.count; ++i)
        if (p.items[i].preparing) return shown_key(p.items[i].photo);
    return {};
}

u32 application_media_sheet_queued(Slice<MediaAssetKey> out) noexcept {
    const MediaSheetPicks& p = picks();
    u32 count = 0;
    for (u32 i = 0; i < p.count; ++i) {
        if (p.items[i].draft || p.items[i].preparing) continue;
        if (count < out.count) out[count] = shown_key(p.items[i].photo);
        ++count;
    }
    return count;
}

bool application_media_sheet_unqueue(u32 index) noexcept {
    MediaSheetPicks& p = picks();
    for (u32 i = 0; i < p.count; ++i) {
        if (p.items[i].draft || p.items[i].preparing) continue;
        if (!index--) {
            media_sheet_pick_remove(&p, i);
            return refresh_message_composer_ui();
        }
    }
    return true;
}

void application_media_sheet_prepared(ConstSlice<u64> drafts) noexcept {
    media_sheet_pick_prepared(&picks(), drafts);
}

void application_media_sheet_feed() noexcept {
    MediaSheetPicks& p = picks();
    const u32 next = media_sheet_pick_next(p);
    if (next == p.count || application_attachment_picker_busy()) return;
    // The paste starts the picker on the photo, unless the conversation takes no attachment now: then the photo goes.
    // The pick is marked first: the strip the paste refreshes shows it as the photo the picker prepares.
    MediaSheetPick& pick = p.items[next];
    pick.preparing = true;
    JniScope jni;
    if (!attach(jni, photo_uri(jni, pick.photo, pick.video)) || !application_attachment_picker_busy())
        media_sheet_pick_remove(&p, next);
}

bool application_media_sheet_activate(u32 index) noexcept {
    if (index >= application_media_sheet_count()) return true;
    if (!index) return application_media_sheet_camera();
    const Photo& photo = g_sheet->photos[index - 1];
    MediaSheetPicks& p = picks();
    // A checked photo comes off at once: its attachment, the picker's work on it, or its place in the queue.
    if (const u32 at = media_sheet_pick_find(p, photo.id)) {
        const MediaSheetPick pick = p.items[at - 1];
        media_sheet_pick_remove(&p, at - 1);
        if (pick.draft) return application_attachment_remove(pick.draft) || refresh_message_composer_ui();
        if (pick.preparing) return application_attachment_action(popup_action_attachment_cancel_selection);
        return refresh_message_composer_ui();
    }
    u64 drafts[kAttachmentUploadMaximumCount];
    if (conversation_drafts(application_attachment_input().tiles, drafts) + media_sheet_pick_waiting(p) >=
            kAttachmentUploadMaximumCount ||
        !media_sheet_pick_add(&p, photo.id, photo.video))
        return true;
    application_media_sheet_feed();
    return refresh_message_composer_ui();
}

bool application_media_sheet_camera() noexcept {
    application_media_picker_close();
    JniScope jni;
    g_camera_waiting = !android_permission_granted(jni, kCameraPermission);
    if (g_camera_waiting) ask(&kCameraPermission, 1);
    else capture();
    return true;
}

bool application_media_sheet_control(u32 index) noexcept {
    if (!g_sheet) return true;
    Sheet& s = *g_sheet;
    if (index == kUiMediaPickerGalleryNotice) {
        // Again: the system shows its dialog (with partial access, its selection) unless the user turned it off.
        if (media_sheet_notice_asks(s.access)) ask(kMediaPermissions, 3);
        return true;
    }
    if (index > s.bar_count) return true;
    // Closing releases the sheet: what the tap does is read first.
    const bool send = index == s.bar_count;
    const MediaSheetAction action = send ? MediaSheetAction::photos : s.actions[index];
    application_media_picker_close();
    if (send) return queue_message_send() && pump_message_history();
    if (action == MediaSheetAction::poll)
        return !g_app.account_ui || application_poll_create_open(g_app.account_ui->active_channel_id);
    return application_attachment_action(action == MediaSheetAction::files ? popup_action_attachment_upload
                                                                           : popup_action_attachment_media);
}

void application_media_sheet_thumbnails(const UiMediaPickerScene& scene) noexcept {
    MediaAtlas* atlas = g_app.renderer.preview_media_atlas;
    if (!g_sheet || !atlas) return;
    Sheet& s = *g_sheet;
    AcquireSRWLockExclusive(&g_loader.lock);
    // Two uploads a frame (a third waits, its slot busy, for the next frame); a refusal (not a cancel) keeps the
    // photo's placeholder.
    u32 uploads = 0;
    for (auto& slot : g_loader.slots) {
        if (slot.state == SlotState::done) {
            if (uploads == kMediaSheetUploadsPerFrame) continue;
            ++uploads;
            renderer_upload_media_straight_rgba8(&g_app.renderer, photo_key(slot.photo), static_cast<u16>(slot.width),
                                                 static_cast<u16>(slot.height), slot.width * 4,
                                                 {slot.pixels, slot.width * slot.height * 4});
        }
        for (u32 i = 0; slot.state == SlotState::failed && !slot.cancelling && i < s.count; ++i)
            s.photos[i].failed |= s.photos[i].id == slot.photo;
        if (slot.state == SlotState::done || slot.state == SlotState::failed) reset_slot(slot, false);
    }
    // The shown photos without a thumbnail, top first, then the next rows the scroll goes toward (prefetched), and the
    // side their tiles take in pixels.
    u64 shown[64];
    const Photo* photos[64];
    u32 count = 0, first = s.count, last = 0;
    float tile = 0;
    const auto missing = [&](u32 index) noexcept {
        return index < s.count && !s.photos[index].failed && !media_atlas_peek(atlas, photo_key(s.photos[index].id)).ok();
    };
    const auto cells = ui_media_picker_scene_cells(scene);
    for (u32 i = 0; i < cells.count; ++i) {
        const u32 index = cells[i].source_index - 1;
        if (cells[i].item.kind != UiMediaPickerItemKind::photo || index >= s.count ||
            !ui_rect_intersects(cells[i].rectangle, scene.body))
            continue;
        tile = ui_rect_width(cells[i].rectangle);
        first = minimum(first, index);
        last = maximum(last, index);
        if (count < 64 && missing(index)) {
            photos[count] = &s.photos[index];
            shown[count++] = s.photos[index].id;
        }
    }
    if (first < s.count) {
        const bool up = first < s.shown_first;
        s.shown_first = first;
        for (u32 n = 1; n <= kMediaSheetPrefetch && count < 64; ++n) {
            const u32 index = up ? (first >= n ? first - n : s.count) : last + n;
            if (missing(index)) {
                photos[count] = &s.photos[index];
                shown[count++] = s.photos[index].id;
            }
        }
    }
    const u32 side = media_sheet_thumbnail_side(tile * static_cast<float>(g_app.renderer.dpi) / 96.f);
    MediaSheetLoads loads{};
    for (u32 i = 0; i < kMediaSheetLoadSlots; ++i) {
        const auto& slot = g_loader.slots[i];
        const bool busy = slot.state != SlotState::idle;
        loads.photo[i] = busy ? slot.photo : 0;
        loads.cancelling[i] = slot.cancelling;
    }
    const auto plan = media_sheet_load_plan(loads, {shown, count});
    for (u32 i = 0; i < kMediaSheetLoadSlots; ++i) {
        auto& slot = g_loader.slots[i];
        if (plan.cancel[i]) {
            JniScope jni;
            jni.call<void>(slot.signal, "android/os/CancellationSignal", "cancel", "()V");
            slot.cancelling = true;
        }
        for (u32 p = 0; plan.start[i] && p < count; ++p)
            if (shown[p] == plan.start[i] && !start_slot(slot, *photos[p], side)) reset_slot(slot, false);
    }
    ReleaseSRWLockExclusive(&g_loader.lock);
}

void application_media_sheet_turn() noexcept {
    // A worker brought a thumbnail back (it woke the loop): the next frame of the sheet uploads it.
    if (!g_sheet) return;
    AcquireSRWLockShared(&g_loader.lock);
    bool back = false;
    for (const auto& slot : g_loader.slots)
        back |= slot.state == SlotState::done || slot.state == SlotState::failed;
    ReleaseSRWLockShared(&g_loader.lock);
    if (back) application_request_frame();
}

void application_media_sheet_permissions() noexcept {
    if (g_camera_waiting) {
        g_camera_waiting = false;
        JniScope jni;
        if (android_permission_granted(jni, kCameraPermission)) capture();
        return;
    }
    if (g_sheet) {
        load(*g_sheet);
        application_request_frame();
    }
}

void application_media_sheet_captured(int result) noexcept {
    jobject uri = g_capture;
    g_capture = nullptr;
    if (!uri) return;
    // The photo stays in the gallery once taken, attached or not.
    if (result == kResultOk) {
        JniScope jni;
        attach(jni, uri);
    }
    release_capture(uri, result == kResultOk);
}

} // namespace maicord::app_detail
