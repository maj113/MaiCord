#include "../shell/qr_scanner.hpp"
#include "../account/remote_auth_login.hpp"
#include "../notifications/desktop.hpp"
#include "../shell/state.hpp"
#include "../shell/toast.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/media/image/qr_decode.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/capture/camera_capture.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "share_route.hpp"

namespace maicord::app_detail {
namespace {

constexpr u32 kPayloadBytes = kScannedCodeMaximumBytes;
constexpr MediaAssetKey kPicture = media_asset_call_video(1, 0x51524353);
static_assert(media_asset_key_valid(kPicture));

struct Scanner {
    QrDecoder decoder;
    CaptureTarget target;
    CameraCapture* camera;
    UiQrScanner scene;
    u32 sequence;
    u32 frames;
    u32 found;
    u32 ended;
    u32 payload_bytes;
    u8 payload[kPayloadBytes];
};
Scanner* g;

void on_extent(void*, u32, u32) noexcept {}

void on_ended(void* context, CaptureEnd reason) noexcept {
    __atomic_store_n(&static_cast<Scanner*>(context)->ended, static_cast<u32>(reason) + 1, __ATOMIC_RELEASE);
    loop_wake();
}

void on_luma(void* context, const u8* pixels, u32 width, u32 height, u32 stride) noexcept {
    auto* s = static_cast<Scanner*>(context);
    if (__atomic_load_n(&s->found, __ATOMIC_ACQUIRE)) return;
    const bool hd = width == 1280 && height == 720;
    if ((!hd && (width != 640 || height != 480)) || stride < width) {
        on_ended(context, CaptureEnd::unsupported);
        return;
    }
    ++s->frames;
    const QrDecodeResult read = qr_decode(&s->decoder, {pixels, hd ? QrFrameSize::hd : QrFrameSize::vga, stride - width},
                                          {s->payload, kPayloadBytes});
    if (!read.ok()) return;
    s->payload_bytes = read.bytes;
    __atomic_store_n(&s->found, 1u, __ATOMIC_RELEASE);
    loop_wake();
}

void close() noexcept {
    camera_stop(g->camera);
    g_app.renderer.qr_scanner = nullptr;
    LogEvent("qr_scanner").field("frames", g->frames).field("found", g->found).write(LogLevel::info, "android");
    pages_release(g, sizeof(Scanner));
    g = nullptr;
    application_repaint();
}

void fail(Utf8View text) noexcept { application_toast_show(UiToastKind::failure, text); }

void layout() noexcept {
    const float dips = 96.f / static_cast<float>(maximum<u32>(g_app.renderer.dpi, 1));
    const UiRect viewport{0, 0, static_cast<float>(g_app.renderer.width) * dips,
                          static_cast<float>(g_app.renderer.height) * dips};
    const float top = g_app.login_scene.insets.top;
    if (ui_rect_equal(viewport, g->scene.viewport) && top == g->scene.top_inset) return;
    g->scene.viewport = viewport;
    g->scene.top_inset = top;
    ++g->scene.revision;
    application_repaint();
}

void open_code() noexcept {
    char text[kPayloadBytes];
    const u32 bytes = g->payload_bytes;
    copy_bytes(text, g->payload, bytes);
    close();
    const Utf8View value{text, bytes};
    wchar_t link[kDesktopUrlCapacity];
    u32 units = 0;
    const ScannedCode code = scanned_code_read(value, {link, kDesktopUrlCapacity}, &units);
    if (code == ScannedCode::login) {
        if (!application_remote_auth_open(remote_auth_link_fingerprint(value)))
            fail(utf8_literal("The QR code login could not start. Scan the code again."));
        return;
    }
    // A code never leaves the app: a Discord link goes to the in-app link route, other text is refused.
    if (code != ScannedCode::discord_link || !application_desktop_open_link({link, units}))
        fail(utf8_literal("This QR code has no Discord login, invite or message link."));
}

}

void application_touch_qr_scanner_open() noexcept {
    if (g || !g_app.renderer_ready || !g_app.renderer.graphics.device) return;
    g = commit_pages<Scanner>();
    if (!g) return;
    g->scene.active = true;
    g->scene.picture = kPicture;
    layout();
    g_app.renderer.qr_scanner = &g->scene;
    g->camera = camera_start({&g->target, g_app.renderer.graphics.device, CameraFacing::back},
                             {g, on_extent, on_ended, on_luma});
    if (!g->camera) {
        close();
        fail(utf8_literal("The camera could not start. Try again."));
        return;
    }
    application_repaint();
}

bool application_touch_qr_scanner_active() noexcept { return g != nullptr; }

bool application_touch_qr_scanner_gesture(const UiGestureEvent& event, u64) noexcept {
    if (!g) return false;
    if (event.kind == UiGestureKind::tap && ui_rect_contains(ui_qr_scanner_close(g->scene), event.x, event.y))
        close();
    return true;
}

bool application_touch_qr_scanner_back() noexcept {
    if (!g) return false;
    close();
    return true;
}

bool application_touch_qr_scanner_frame(u64) noexcept {
    if (!g) return false;
    if (__atomic_load_n(&g->found, __ATOMIC_ACQUIRE)) {
        open_code();
        return false;
    }
    if (const u32 ended = __atomic_load_n(&g->ended, __ATOMIC_ACQUIRE)) {
        close();
        fail(static_cast<CaptureEnd>(ended - 1) == CaptureEnd::denied
                 ? utf8_literal("MaiCord needs camera access to scan QR codes. Allow it in Android's settings.")
                 : utf8_literal("The camera stopped. Try again."));
        return false;
    }
    layout();
    GpuVideoFrame frame{};
    u32 sequence = 0;
    if (camera_preview(g->camera, &frame, &sequence)) {
        if (sequence != g->sequence) {
            g->sequence = sequence;
            const bool turned = frame.rotation & 1;
            const u32 width = turned ? frame.height : frame.width, height = turned ? frame.width : frame.height;
            if (renderer_present_video_frame(&g_app.renderer, kPicture, frame).ok()) {
                if (width != g->scene.picture_width || height != g->scene.picture_height) {
                    g->scene.picture_width = width;
                    g->scene.picture_height = height;
                    ++g->scene.revision;
                }
                application_repaint();
            }
        }
        gpu_release(frame.chroma);
        gpu_release(frame.luma);
        gpu_release(frame.texture);
    }
    return true;
}

}
