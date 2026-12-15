#include "maicord/core/heap.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/shared_library.hpp"
#include "gpu/gles/internal.hpp"
#include "gpu/gles/video_planes_internal.hpp"
#if defined(__ANDROID__)
#include "maicord/core/time.hpp"
#include "maicord/sys/android/media.hpp"
#include "maicord/sys/linux/calls.hpp"
#endif

namespace maicord {
namespace {

using namespace gles;

GlesSurface g_surface;
GpuFrameRequest g_frame_request;

#if !defined(__ANDROID__)
struct WaylandEglApi {
    void* (*create)(void* surface, int width, int height);
    void (*destroy)(void* window);
    void (*resize)(void* window, int width, int height, int dx, int dy);
};
SharedLibrary g_wayland_egl;
WaylandEglApi g_wayland_egl_api;

bool load_wayland_egl() noexcept {
    if (g_wayland_egl_api.create) return true;
    if (!shared_library_open(&g_wayland_egl, "libwayland-egl.so.1")) {
        log_write(LogLevel::error, "gpu", "libwayland-egl.so.1 is not available");
        return false;
    }
    // The three functions, in the order of WaylandEglApi's members.
    static constexpr char kNames[] = "wl_egl_window_create\0wl_egl_window_destroy\0wl_egl_window_resize\0";
    static_assert(shared_library_name_count(kNames) * sizeof(void*) == sizeof(WaylandEglApi));
    if (shared_library_resolve(g_wayland_egl, &g_wayland_egl_api, sizeof(g_wayland_egl_api), kNames)) {
        g_wayland_egl_api = {};
        shared_library_close(&g_wayland_egl);
        log_write(LogLevel::error, "gpu", "libwayland-egl.so.1 lacks wl_egl_window_*");
        return false;
    }
    return true;
}
#endif

// Widens `into` to cover `other`; an empty `into` becomes `other`.
void merge(GpuRect* into, const GpuRect& other) noexcept {
    if (into->right <= into->left) {
        *into = other;
        return;
    }
    into->left = other.left < into->left ? other.left : into->left;
    into->top = other.top < into->top ? other.top : into->top;
    into->right = other.right > into->right ? other.right : into->right;
    into->bottom = other.bottom > into->bottom ? other.bottom : into->bottom;
}

// The bounding box of the rectangles, clamped to the frame.
GlesDamage damage_of(const GpuRect* dirty, u32 count, u32 width, u32 height) noexcept {
    GlesDamage damage{};
    if (!dirty || count == 0) {
        damage.full = true;
        return damage;
    }
    for (u32 index = 0; index < count; ++index) {
        GpuRect rectangle = dirty[index];
        rectangle.left = rectangle.left < 0 ? 0 : rectangle.left;
        rectangle.top = rectangle.top < 0 ? 0 : rectangle.top;
        rectangle.right = rectangle.right > static_cast<i32>(width) ? static_cast<i32>(width) : rectangle.right;
        rectangle.bottom = rectangle.bottom > static_cast<i32>(height) ? static_cast<i32>(height) : rectangle.bottom;
        if (rectangle.right > rectangle.left && rectangle.bottom > rectangle.top)
            merge(&damage.box, rectangle);
    }
    return damage; // nothing changed: an empty box, an empty blit and a swap that names one pixel (present_buffer)
}

// The damage of a frame in the history (newest first).
void record_damage(GlesSurface& s, const GlesDamage& damage) noexcept {
    for (u32 index = kGlesDamageHistory - 1; index > 0; --index) s.history[index] = s.history[index - 1];
    s.history[0] = damage;
    if (s.history_count < kGlesDamageHistory) ++s.history_count;
}

// Widens `box` by the damage of history entries [first, end); true when one of them was the whole frame.
bool merge_history(const GlesSurface& s, u32 first, u32 end, GpuRect* box) noexcept {
    for (u32 older = first; older < end; ++older) {
        const GlesDamage& damage = s.history[older];
        if (damage.full) return true;
        if (damage.box.right > damage.box.left) merge(box, damage.box);
    }
    return false;
}

// A present that shows nothing: the frame's video reads and finished fences are still settled.
GpuStatus drop_frame() noexcept {
#if defined(__ANDROID__)
    gles::video_planes_publish_reads(-1);
#endif
    gles::poll_fences();
    return kGpuOk;
}

// The end of a present that showed its frame: the memory the shader compiler freed since the last one goes back to the
// system, and a GPU reset shows.
GpuStatus finish_present(GpuDevice& d) noexcept {
    if (d.trim_pending) {
        d.trim_pending = false;
        gles::release_pack_text(d);
        heap_trim();
    }
    gles::poll_fences();
    return check_reset("present");
}

GpuStatus make_frame(GlesSurface* surface, u32 width, u32 height) noexcept {
    GpuDevice& device = gles::device();
    GpuTexture* frame = nullptr;
    GpuRtv* target = nullptr;
    const GpuTextureDesc description{width, height, GpuFormat::rgba8, GpuUsage::default_,
                                     static_cast<u8>(gpu_bind_srv | gpu_bind_rtv)};
    GpuStatus status = gpu_texture_create(&device, description, nullptr, &frame);
    if (gpu_ok(status)) status = gpu_rtv_create(&device, frame, &target);
    if (!gpu_ok(status)) {
        gpu_release(frame);
        return status;
    }
    gpu_release(surface->own_target);
    gpu_release(surface->frame);
    surface->frame = frame;
    surface->own_target = target;
    surface->target = target;
    surface->width = width;
    surface->height = height;
    surface->history_count = 0;
    surface->needs_full = true;
    return kGpuOk;
}

// The window half of a surface: made not current, then the EGL surface and the wl_egl_window go. Offscreen has neither.
void release_window(GpuDevice* device, GlesSurface* s) noexcept {
    if (s->surface) {
        device->egl.eglMakeCurrent(device->display, egl::kNoSurface, egl::kNoSurface, device->context);
        device->egl.eglDestroySurface(device->display, s->surface);
    }
#if !defined(__ANDROID__)
    if (s->window) g_wayland_egl_api.destroy(s->window);
#endif
}

// The frame permit is the flag that tells gpu_frame_try_acquire there is one to take. The compositor's frame callback
// runs on the loop's own thread, and the window service then keeps the loop from sleeping (Wayland: window_wait; Android:
// window_android's frame_done), so the flag alone grants it. The clock's eventfd is set only where no window ticks
// the loop: at the creation of a desktop surface (the first frame) and by an offscreen present (`clock_signaled`).
#if !defined(__ANDROID__)
void set_clock(GlesSurface* s) noexcept {
    event_set(s->clock);
    s->clock_signaled = true;
    s->clock_set = true;
}
#endif

#if defined(__ANDROID__)
// The surface's own presentation: the renderer draws into a window buffer (a hardware buffer under an EGLImage), and a
// surface control under the activity's window shows it. A frame draws into a buffer the compositor handed back whose
// release fence has signaled, so nothing waits on a fence. Two buffers alternate while frames follow each other; one
// more is made, up to four, once none is free within kMoreBufferWaitMs. The compositor signals the release of the
// buffer it replaced at its next composition, so after an idle spell the buffer replaced last is not free yet; and a
// frame each vsync keeps four busy (drawn into, waiting for the previous latch, latched, shown): with three, a fling
// on the SM-X210 (Adreno 619) waited 5-17 ms for a buffer in every other frame and showed a frame each second vsync.
// The buffers beyond two go again once no frame drew into them for kBufferTrimMs, and after kBufferTrimMs without a
// frame (gpu_surface_trim). A buffer that missed several frames is repainted where they changed
// (gpu_surface_begin_frame). There is no EGL window surface, so neither the window's own buffer queue (four or five
// buffers of the window's size on the S24 Ultra) nor the frame and its blit exist. A device without the EGL extensions,
// or a window that refuses a surface control, uses the EGL window surface and the frame instead.
constexpr u32 kNoBuffer = kGlesWindowBuffers;
// How long a frame waits for a free buffer before it makes one more, and at most for any.
constexpr u32 kMoreBufferWaitMs = 4;
constexpr u32 kBufferWaitMs = 100;
// How long the surface goes without a frame before it keeps two buffers only.
constexpr u64 kBufferTrimMs = 10'000;
// How long an applied transaction holds the next frame back while its latch (the commit callback) is late.
constexpr u64 kCommitWaitMs = 50;

// The last buffer number given: a hand-back of a buffer released since (another size or window, or a trim) names a
// number no buffer has. The lock orders a hand-back against the main thread's release of buffers.
LONG g_buffer_serial;
volatile LONG g_buffer_lock;

void lock_buffers() noexcept {
    while (InterlockedExchange(&g_buffer_lock, 1)) YieldProcessor();
}

void unlock_buffers() noexcept { InterlockedExchange(&g_buffer_lock, 0); }

// A present in flight: its completion hands back the buffer it replaced on the surface control.
struct Completion {
    ASurfaceControl* control; // a reference of its own until the completion
    u32 buffer;
    LONG serial; // the buffer's (GlesWindowBuffer::serial), 0 none
    LONG frame;  // the frame that buffer showed (GlesSurface::shown_frame)
};
constexpr u32 kCompletions = 8;
Completion g_completions[kCompletions];
u32 g_next_completion;

// The compositor's completion of a present, on one of its threads: the replaced buffer and the fence it may be drawn
// into after.
void completed(void* context, ASurfaceTransactionStats* stats) noexcept {
    const Completion& completion = *static_cast<const Completion*>(context);
    int fence = ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, completion.control);
    ASurfaceControl_release(completion.control);
    GlesSurface& s = g_surface;
    lock_buffers();
    if (completion.buffer < kNoBuffer && completion.serial && s.buffers[completion.buffer].serial == completion.serial) {
        GlesWindowBuffer& b = s.buffers[completion.buffer];
        if (fence >= 0 && static_cast<LONG>(static_cast<u32>(completion.frame) - static_cast<u32>(s.on_screen)) > 0)
            WriteRelease(&s.on_screen, completion.frame);
        if (const LONG old = InterlockedExchange(&b.fence, fence >= 0 ? fence + 1 : 0))
            sys_close(static_cast<int>(old - 1));
        fence = -1;
        WriteRelease(&b.held, 0); // after the fence: buffer_free reads held, then the fence
    }
    unlock_buffers();
    if (fence >= 0) sys_close(fence);
    event_set(s.released);
}

void committed(void*, ASurfaceTransactionStats*) noexcept;

// The present of the buffer `index` of frame `frame` becomes the one in flight (under the buffer lock): the buffer
// shown until then is what its completion hands back. The caller applies the transaction after the lock (apply_taken).
Completion* take_locked(GlesSurface& s, u32 index, LONG frame) noexcept {
    ASurfaceControl* control = static_cast<ASurfaceControl*>(s.control);
    Completion& completion = g_completions[g_next_completion++ % kCompletions];
    ASurfaceControl_acquire(control);
    completion = {control, s.shown, s.shown < kNoBuffer ? s.buffers[s.shown].serial : 0, s.shown_frame};
    s.shown = index;
    s.shown_frame = frame;
    s.committing = true;
    s.committing_ms = clock_monotonic_milliseconds();
    return &completion;
}

// Applies a transaction take_locked took: its completion hands the replaced buffer back, and its commit lets the next
// frame go. Outside the buffer lock, as the compositor's callbacks take that lock.
void apply_taken(ASurfaceTransaction* transaction, Completion* completion) noexcept {
    ASurfaceTransaction_setOnComplete(transaction, completion, completed);
    ASurfaceTransaction_setOnCommit(transaction, nullptr, committed);
    ASurfaceTransaction_apply(transaction);
    ASurfaceTransaction_delete(transaction);
}

// Drops the frame waiting for a commit (under the buffer lock): never shown, its buffer is free again.
void drop_pending_locked(GlesSurface& s) noexcept {
    if (!s.pending) return;
    ASurfaceTransaction_delete(static_cast<ASurfaceTransaction*>(s.pending));
    s.pending = nullptr;
    if (s.pending_buffer < kNoBuffer) WriteRelease(&s.buffers[s.pending_buffer].held, 0);
}

// SurfaceFlinger latched the transaction in flight, on one of its threads: the frame waiting for that goes now.
void committed(void*, ASurfaceTransactionStats*) noexcept {
    GlesSurface& s = g_surface;
    ASurfaceTransaction* transaction = nullptr;
    Completion* completion = nullptr;
    lock_buffers();
    s.committing = false;
    if (s.pending && s.control) {
        transaction = static_cast<ASurfaceTransaction*>(s.pending);
        s.pending = nullptr;
        completion = take_locked(s, s.pending_buffer, s.pending_frame);
    }
    unlock_buffers();
    if (transaction) apply_taken(transaction, completion);
}

// The window's own layer gets one opaque buffer of the window's size, under the surface control that shows the frames.
// SurfaceFlinger takes a layer's bounds from its buffer (or crop), and with neither the window gets an empty touchable
// region and no touch (LayerSnapshotBuilder.cpp: getInputBounds, and fillInputFrameInfo clears the region when the
// bounds are invalid); the bounds also crop the child surface control, so a smaller buffer hides the frames (the
// window's queue sets no destination frame, so nothing scales the buffer). The buffer is RGB 565, the smallest format a
// window takes, and posted by the CPU without a write: a new graphics buffer is zero (black), and the child covers it.
// Width and height 0 take the window's size. A nonzero size sets NATIVE_WINDOW_SCALING_MODE_SCALE_TO_WINDOW, so the
// window's queue takes the buffer while its own size still changes (BLASTBufferQueue::rejectBuffer).
bool post_window_buffer(void* window, u32 width, u32 height) noexcept {
    ANativeWindow* native = static_cast<ANativeWindow*>(window);
    ANativeWindow_Buffer buffer{};
    if (ANativeWindow_setBuffersGeometry(native, static_cast<i32>(width), static_cast<i32>(height),
                                         kWindowFormatRgb565) != 0 ||
        ANativeWindow_lock(native, &buffer, nullptr) != 0)
        return false;
    return ANativeWindow_unlockAndPost(native) == 0;
}

// What gpu_surface_target answers from now: `target`, unless gpu_surface_set_target moved it.
void retarget(GlesSurface& s, GpuRtv* target) noexcept {
    if (s.target == s.own_target) s.target = target;
    s.own_target = target;
}

bool make_buffer(GpuDevice& d, GlesWindowBuffer* b, u32 width, u32 height) noexcept {
    const AHardwareBuffer_Desc desc{width, height, 1, kHardwareBufferFormatRgba8,
                                    kHardwareBufferGpuSampled | kHardwareBufferGpuColorOutput |
                                        kHardwareBufferComposerOverlay,
                                    0, 0, 0};
    AHardwareBuffer* buffer = nullptr;
    if (AHardwareBuffer_allocate(&desc, &buffer) != 0) return false;
    b->buffer = buffer;
    b->serial = ++g_buffer_serial;
    b->image = hardware_buffer_image(d, buffer);
    b->texture = b->image ? image_texture(d, b->image, width, height) : nullptr;
    if (b->texture && gpu_ok(gpu_rtv_create(&d, b->texture, &b->target))) return true;
    gpu_release(b->texture);
    if (b->image) hardware_buffer_image_release(d, b->image);
    AHardwareBuffer_release(buffer);
    clear_bytes(b, static_cast<u32>(sizeof(*b)));
    return false;
}

// Releases one window buffer (the compositor keeps its own reference to one it shows or has not handed back yet); its
// hand-back no longer counts. Under the buffer lock.
void release_buffer(GpuDevice& d, GlesWindowBuffer& b) noexcept {
    gpu_release(b.target);
    gpu_release(b.texture);
    if (b.image) hardware_buffer_image_release(d, b.image);
    if (b.buffer) AHardwareBuffer_release(static_cast<AHardwareBuffer*>(b.buffer));
    if (b.fence) sys_close(static_cast<int>(b.fence - 1));
    clear_bytes(&b, static_cast<u32>(sizeof(b)));
}

// Releases every window buffer, and frames draw into the idle target until a frame picks a new buffer.
void free_buffers(GlesSurface& s) noexcept {
    GpuDevice& d = gles::device();
    retarget(s, s.idle_target);
    lock_buffers();
    drop_pending_locked(s);
    s.committing = false;
    for (GlesWindowBuffer& b : s.buffers) release_buffer(d, b);
    s.back = s.shown = kNoBuffer;
    unlock_buffers();
}

// Takes the surface control off the window.
void drop_control(GlesSurface& s) noexcept {
    if (!s.control) return;
    ASurfaceControl* control = static_cast<ASurfaceControl*>(s.control);
    lock_buffers();
    drop_pending_locked(s);
    s.committing = false;
    s.control = nullptr;
    unlock_buffers();
    ASurfaceTransaction* transaction = ASurfaceTransaction_create();
    ASurfaceTransaction_reparent(transaction, control, nullptr);
    ASurfaceTransaction_apply(transaction);
    ASurfaceTransaction_delete(transaction);
    ASurfaceControl_release(control);
}

// Whether the compositor is done with `b`: handed back, and its release fence (if any) signaled (then closed).
bool buffer_free(GlesWindowBuffer& b) noexcept {
    if (ReadAcquire(&b.held)) return false;
    const LONG fence = ReadAcquire(&b.fence);
    if (!fence) return true;
    PollFd poll{static_cast<int>(fence - 1), kPollIn, 0};
    const TimeSpec now{};
    if (sys_ppoll(&poll, 1, &now) != 1) return false;
    if (InterlockedCompareExchange(&b.fence, 0, fence) == fence) sys_close(static_cast<int>(fence - 1));
    return true;
}

// The buffer a frame draws into: a free one (the one drawn last, which misses the least), else a new one while there
// are fewer than two, else one more once none came free within kMoreBufferWaitMs, or at once after a trim (the trim
// released the buffer that would have come free). The buffers are tried newest first, so that only the first free one
// has its release fence polled (a ppoll each).
bool choose_back(GlesSurface& s) noexcept {
    for (u32 waited = 0;; ++waited) {
        u32 best = kNoBuffer, empty = kNoBuffer, made = 0, tried = 0;
        for (u32 i = 0; i < kGlesWindowBuffers; ++i) {
            if (!s.buffers[i].buffer) empty = empty == kNoBuffer ? i : empty;
            else ++made;
        }
        for (u32 round = 0; round < made && best == kNoBuffer; ++round) {
            u32 next = kNoBuffer;
            for (u32 i = 0; i < kGlesWindowBuffers; ++i)
                if (s.buffers[i].buffer && !(tried >> i & 1) &&
                    (next == kNoBuffer || s.buffers[i].drawn > s.buffers[next].drawn))
                    next = i;
            tried |= 1u << next;
            if (buffer_free(s.buffers[next])) best = next;
        }
        if (best == kNoBuffer && empty != kNoBuffer && (made < 2 || waited >= kMoreBufferWaitMs || s.trimmed)) {
            if (!make_buffer(gles::device(), &s.buffers[empty], s.width, s.height)) return false;
            s.trimmed = false;
            best = empty;
        }
        if (best != kNoBuffer) {
            s.back = best;
            return true;
        }
        if (waited >= kBufferWaitMs) return false;
        wait_one(s.released, 1);
    }
}

GpuStatus attach_egl_window(GlesSurface& s, void* window) noexcept;

// The window buffers failed: the EGL window surface and the frame from now on.
GpuStatus fall_back(GlesSurface& s) noexcept {
    log_write(LogLevel::warning, "gpu", "window_buffers_failed: presenting through the EGL window surface");
    drop_control(s);
    free_buffers(s);
    s.direct = false;
    s.repaint = true;
    s.own_target = s.target = nullptr; // the idle target stays the idle target's
    const GpuStatus status = make_frame(&s, s.width, s.height);
    if (!gpu_ok(status)) return status;
    return s.window ? attach_egl_window(s, s.window) : kGpuOk;
}

// A frame drawn into a window buffer goes to the surface control: the buffer with the fence of its drawing, and the
// damage since the frame on screen. The buffer it replaces comes back with that present's completion.
GpuStatus present_buffer(GlesSurface& s, const GpuRect* dirty, u32 dirty_count) noexcept {
    flush_barriers();
    ++s.frames;
    // No window, no buffer, or a window that takes none now: the frame is dropped, and its buffer keeps it.
    const GlesDamage damage = damage_of(dirty, dirty_count, s.width, s.height);
    record_damage(s, damage);
    if (!s.control || s.back == kNoBuffer || (g_frame_request && !g_frame_request())) {
        if (s.back != kNoBuffer) s.buffers[s.back].drawn = s.frames;
        return drop_frame();
    }
    GlesWindowBuffer& b = s.buffers[s.back];
    ASurfaceControl* control = static_cast<ASurfaceControl*>(s.control);
    ASurfaceTransaction* transaction = ASurfaceTransaction_create();
    // The frame's fence also covers its video reads; the transaction takes the descriptor.
    const i32 fence = submit_fence();
    gles::video_planes_publish_reads(fence);
    ASurfaceTransaction_setBuffer(transaction, control, static_cast<AHardwareBuffer*>(b.buffer), fence);
    // Each transaction says so: one that a newer frame replaces before its apply would take the flag with it.
    ASurfaceTransaction_setBufferTransparency(transaction, control, kSurfaceTransparencyOpaque);
    // The damage is against what the display shows, which need not be the last frame presented: SurfaceFlinger drops
    // a frame that a later one replaces in the same latch, and keeps only that later one's damage (a hand-back with no
    // fence). A display updating only the damage (MediaTek's partial update) then keeps the dropped frame's change
    // out of the screen. So the region is that of every frame since the one on screen: the whole buffer when that one
    // is unknown or older than the history.
    const u32 since = static_cast<u32>(s.frames) - static_cast<u32>(s.on_screen);
    GlesDamage sent = damage;
    sent.full = sent.full || !s.on_screen || since > s.history_count || merge_history(s, 1, since, &sent.box);
    // A region without a rectangle damages the whole buffer (HWC2 setLayerSurfaceDamage): a frame that changed nothing
    // names one pixel.
    const ARect rectangle = sent.full ? ARect{0, 0, static_cast<i32>(s.width), static_cast<i32>(s.height)}
                            : sent.box.right > sent.box.left
                                ? ARect{sent.box.left, sent.box.top, sent.box.right, sent.box.bottom}
                                : ARect{0, 0, 1, 1};
    ASurfaceTransaction_setDamageRegion(transaction, control, &rectangle, 1u);
    b.drawn = s.frames;
    WriteRelease(&b.held, 1);
    // At most one transaction is between its apply and its latch. Two that SurfaceFlinger latches together show only
    // the later one: the 13T Pro dropped a quarter of the frames of a scroll so, unevenly spaced on the screen. A
    // frame presented before the last one's latch waits for it, replacing any frame that waited before; one whose
    // latch is overdue (kCommitWaitMs) no longer holds the next back.
    Completion* completion = nullptr;
    lock_buffers();
    if (s.committing && clock_monotonic_milliseconds() - s.committing_ms > kCommitWaitMs)
        s.committing = false;
    drop_pending_locked(s);
    if (s.committing) {
        s.pending = transaction;
        s.pending_buffer = s.back;
        s.pending_frame = static_cast<LONG>(s.frames);
    } else {
        completion = take_locked(s, s.back, static_cast<LONG>(s.frames));
    }
    unlock_buffers();
    if (completion) apply_taken(transaction, completion);
    s.back = kNoBuffer;
    return finish_present(gles::device());
}
#endif

} // namespace

// Everything of an EGL window surface needs the device's display and configuration.
void gpu_surface_prepare(const GpuSurfaceDesc&, GpuSurface*) {}

GpuStatus gpu_surface_create(GpuDevice* device, const GpuSurfaceDesc& desc, GpuSurface* out) {
    GlesSurface& s = g_surface;
    if (out->impl || s.created || desc.width == 0 || desc.height == 0) return kGpuInvalidArgument;
    // A null window is an offscreen surface: the frame target alone, for tests and tools that read the pictures back.
#if defined(__ANDROID__)
    // Android: the activity's window comes later and goes while the app is stopped; gpu_surface_set_window attaches
    // it to the frame made here.
    constexpr bool windowed = false;
#else
    const bool windowed = desc.window != nullptr;
#endif
    if (windowed && !device->native_display) {
        log_write(LogLevel::error, "gpu", "a surface needs a device made with gpu_device_set_native_display");
        return kGpuUnsupported;
    }
#if !defined(__ANDROID__)
    if (windowed && !load_wayland_egl()) return kGpuUnsupported;
#endif
    clear_bytes(&s, static_cast<u32>(sizeof(s)));
    if (windowed) {
#if !defined(__ANDROID__)
        s.window = g_wayland_egl_api.create(desc.window, static_cast<int>(desc.width), static_cast<int>(desc.height));
#endif
        if (!s.window) {
            log_write(LogLevel::error, "gpu", "wl_egl_window_create failed");
            return kGpuFail;
        }
        const egl::Int opaque_attributes[] = {egl::kPresentOpaqueExt, egl::kTrue, egl::kNone};
        s.surface = device->egl.eglCreateWindowSurface(device->display, device->config, s.window,
                                                       device->present_opaque ? opaque_attributes : nullptr);
        if (!s.surface) {
            LogEvent("eglCreateWindowSurface_failed").hex("egl_error", static_cast<u32>(device->egl.eglGetError()))
                .write(LogLevel::error, "gpu");
            release_window(device, &s);
            s = {};
            return kGpuFail;
        }
    }
    gles::claim_context(); // the prestart worker must be done with the context first
    if (windowed && !device->egl.eglMakeCurrent(device->display, s.surface, s.surface, device->context)) {
        log_write(LogLevel::error, "gpu", "the window surface cannot be made current");
        release_window(device, &s);
        s = {};
        return kGpuFail;
    }
#if defined(__ANDROID__)
    // The window buffers where the device can make them: the frames before the window draw into a 1 x 1 target.
    GpuStatus status = kGpuOk;
    s.back = s.shown = kNoBuffer;
    if (window_buffers_supported(*device)) {
        s.direct = true;
        s.width = desc.width;
        s.height = desc.height;
        s.released = event_create(false, false);
        status = gpu_texture_create(device, {1, 1, GpuFormat::rgba8, GpuUsage::default_,
                                             static_cast<u8>(gpu_bind_srv | gpu_bind_rtv)},
                                    nullptr, &s.idle_texture);
        if (gpu_ok(status)) status = gpu_rtv_create(device, s.idle_texture, &s.idle_target);
        s.own_target = s.target = s.idle_target;
    } else {
        status = make_frame(&s, desc.width, desc.height);
    }
    log_write(LogLevel::info, "gpu", s.direct ? "presentation=window_buffers" : "presentation=egl_window");
#else
    const GpuStatus status = make_frame(&s, desc.width, desc.height);
#endif
    if (!gpu_ok(status)) {
        release_window(device, &s);
        s = {};
        return status;
    }
#if defined(__ANDROID__)
    s.clock = event_create(false, false);
#else
    // Set: the loop's first wait for a frame returns at once.
    s.clock = event_create(false, true);
    s.clock_signaled = true;
#endif
    s.clock_set = true;
    s.swap_interval = -1;
    s.created = true;
    out->impl = &s;
#if defined(__ANDROID__)
    if (desc.window) return gpu_surface_set_window(out, desc.window);
#endif
    return kGpuOk;
}

GpuStatus gpu_surface_resize(GpuSurface* surface, u32 width, u32 height) {
    GlesSurface& s = *surface->impl;
    if (width == 0 || height == 0) return kGpuInvalidArgument;
    if (width == s.width && height == s.height) return kGpuOk;
#if defined(__ANDROID__)
    if (s.direct) {
        // Buffers of the new size come with the next frame, which draws everything.
        free_buffers(s);
        s.width = width;
        s.height = height;
        s.repaint = true;
        if (s.control && !post_window_buffer(s.window, width, height))
            log_write(LogLevel::warning, "gpu", "window_input_buffer_failed");
        return kGpuOk;
    }
#else
    if (s.window)
        g_wayland_egl_api.resize(s.window, static_cast<int>(width), static_cast<int>(height), 0, 0);
#endif
    s.resized = true;
    return make_frame(&s, width, height);
}

GpuRtv* gpu_surface_target(const GpuSurface* surface) {
    return surface->impl ? surface->impl->target : nullptr;
}

u32 gpu_surface_width(const GpuSurface* surface) { return surface->impl ? surface->impl->width : 0; }

u32 gpu_surface_height(const GpuSurface* surface) { return surface->impl ? surface->impl->height : 0; }

bool gpu_surface_valid(const GpuSurface* surface) { return surface->impl != nullptr; }

GpuFormat gpu_surface_format(const GpuSurface*) { return GpuFormat::rgba8; }

GpuTexture* gpu_surface_target_texture(const GpuSurface* surface) {
    const GlesSurface& s = *surface->impl;
#if defined(__ANDROID__)
    // The window buffer drawn into or shown last (none before the window), or a gpu_surface_set_target target's texture.
    if (s.direct) return s.target->texture == s.idle_texture ? nullptr : s.target->texture;
#endif
    // The frame, or the texture a gpu_surface_set_target target was made over.
    return s.target == s.own_target ? s.frame : s.target->texture;
}

void gpu_surface_set_target(GpuSurface* surface, GpuRtv* target) {
    GlesSurface& s = *surface->impl;
    s.target = target ? target : s.own_target;
}

GpuStatus gpu_surface_present(GpuSurface* surface, u32 sync_interval, const GpuRect* dirty, u32 dirty_count) {
    (void)sync_interval; // the swap never blocks here: the frame clock paces
    GpuDevice& d = gles::device();
    GpuContext& c = gles::context();
    gl::Api& gl = d.gl;
    GlesSurface& s = *surface->impl;
#if defined(__ANDROID__)
    if (s.direct) return present_buffer(s, dirty, dirty_count);
#endif
    const i32 width = static_cast<i32>(s.width), height = static_cast<i32>(s.height);
    if (!s.surface) {
#if defined(__ANDROID__)
        // No window yet, or the activity is stopped: the frame is dropped, and the next one is shown whole.
        s.needs_full = true;
        return drop_frame();
#else
        // Offscreen: the frame is the product; there is nothing to blit or swap, and the next frame may start at once.
        flush_barriers();
        s.needs_full = false;
        set_clock(&s);
        return finish_present(d);
#endif
    }
    if (s.swap_interval != 0) {
        d.egl.eglSwapInterval(d.display, 0);
        s.swap_interval = 0;
    }
    flush_barriers();
    // The compositor's answer to this frame is the frame clock's next tick: asked before the swap commits the buffer.
    // A window that takes no buffer now (hidden) refuses: the frame is dropped, and the next one is shown whole.
    if (g_frame_request && !g_frame_request()) {
        s.needs_full = true;
        return drop_frame();
    }

    // What this back buffer misses: the damage of this frame and of the frames drawn since it was last shown.
    GlesDamage now = damage_of(dirty, dirty_count, s.width, s.height);
    if (s.needs_full)
        now.full = true; // the compositor must take the whole frame as well
    GlesDamage region = now;
    egl::Int age = 0;
    if (d.caps.buffer_age) d.egl.eglQuerySurface(d.display, s.surface, egl::kBufferAgeExt, &age);
    const bool moved = s.offset_x != 0 || s.offset_y != 0;
    region.full = region.full || moved || age <= 0 || static_cast<u32>(age) > s.history_count + 1 ||
                  merge_history(s, 0, static_cast<u32>(age - 1), &region.box);
    if (region.full) region.box = {0, 0, width, height};

    // The frame's row 0 is the top; the window's default framebuffer has y = 0 at the bottom: the blit flips.
    const u32 frame_fbo = texture_framebuffer(s.frame);
    if (!frame_fbo) return kGpuFail;
    // The window surface takes its new size at the swap after wl_egl_window_resize, not before: until then a blit is
    // clipped to the old size. So the first present after a resize blits and swaps twice, the second time into the
    // framebuffer of the right size (both go to the compositor in the same dispatch).
    bool swapped = false;
    for (u32 pass = s.resized ? 2 : 1; pass > 0; --pass) {
        gl.glDisable(gl::kScissorTest);
        gl.glBindFramebuffer(gl::kReadFramebuffer, frame_fbo);
        gl.glBindFramebuffer(gl::kDrawFramebuffer, 0);
        if (moved) {
            // The window has no alpha (its EGL config is XRGB), so the strips the move leaves bare show the picture at
            // rest, drawn first, instead of the transparent desktop a Direct3D composition visual lets through.
            gl.glBlitFramebuffer(0, 0, width, height, 0, height, width, 0, gl::kColorBufferBit, gl::kNearest);
            gl.glBlitFramebuffer(0, 0, width, height, s.offset_x, height - s.offset_y, width + s.offset_x,
                                 -s.offset_y, gl::kColorBufferBit, gl::kNearest);
        } else if (region.box.right > region.box.left) {
            gl.glBlitFramebuffer(region.box.left, region.box.top, region.box.right, region.box.bottom, region.box.left,
                                 height - region.box.top, region.box.right, height - region.box.bottom,
                                 gl::kColorBufferBit, gl::kNearest);
        }
        gl.glEnable(gl::kScissorTest);
        c.applied_draw_framebuffer = kUnknown;

        // The compositor learns only what changed against what it shows (this frame's damage, not the catch-up). A
        // swap without a rectangle damages the whole surface (EGL_KHR_swap_buffers_with_damage): a frame that changed
        // nothing names one pixel.
        if (!now.full && !moved && d.egl.eglSwapBuffersWithDamage) {
            const bool changed = now.box.right > now.box.left;
            const egl::Int rectangle[4] = {changed ? now.box.left : 0, changed ? height - now.box.bottom : height - 1,
                                           changed ? now.box.right - now.box.left : 1,
                                           changed ? now.box.bottom - now.box.top : 1};
            swapped = d.egl.eglSwapBuffersWithDamage(d.display, s.surface, rectangle, 1);
        } else {
            swapped = d.egl.eglSwapBuffers(d.display, s.surface);
        }
    }
    s.resized = false;
#if defined(__ANDROID__)
    // The fence after the swap covers the frame's video reads.
    gles::video_planes_publish_reads(-1);
#endif
    record_damage(s, now);
    s.needs_full = false;
    if (!swapped) {
        LogEvent("eglSwapBuffers_failed").hex("egl_error", static_cast<u32>(d.egl.eglGetError())).write(LogLevel::error, "gpu");
        s.needs_full = true;
        return kGpuFail;
    }
    return finish_present(d);
}

GpuStatus gpu_surface_set_offset(GpuSurface* surface, float x, float y, bool* needs_present) {
    GlesSurface& s = *surface->impl;
    const i32 offset_x = static_cast<i32>(x < 0 ? x - 0.5f : x + 0.5f);
    const i32 offset_y = static_cast<i32>(y < 0 ? y - 0.5f : y + 0.5f);
    const bool changed = offset_x != s.offset_x || offset_y != s.offset_y;
    s.offset_x = offset_x;
    s.offset_y = offset_y;
#if defined(__ANDROID__)
    // The surface control moves the shown buffer: nothing is drawn or presented again.
    if (s.direct) {
        if (changed && s.control) {
            ASurfaceTransaction* transaction = ASurfaceTransaction_create();
            ASurfaceTransaction_setPosition(transaction, static_cast<ASurfaceControl*>(s.control), offset_x, offset_y);
            ASurfaceTransaction_apply(transaction);
            ASurfaceTransaction_delete(transaction);
        }
        if (needs_present) *needs_present = false;
        return kGpuOk;
    }
#endif
    if (changed) s.needs_full = true;
    if (needs_present) *needs_present = changed;
    return kGpuOk;
}

void gpu_surface_release(GpuSurface* surface) {
    if (!surface || !surface->impl) return;
    GlesSurface& s = *surface->impl;
    GpuDevice& d = gles::device();
#if defined(__ANDROID__)
    if (s.direct) {
        drop_control(s);
        free_buffers(s);
        s.own_target = nullptr;
    }
    gpu_release(s.idle_target);
    gpu_release(s.idle_texture);
    waitable_close(s.released);
#endif
    gpu_release(s.own_target);
    gpu_release(s.frame);
    release_window(&d, &s);
    waitable_close(s.clock);
    s = {};
    surface->impl = nullptr;
}

Waitable gpu_frame_clock_waitable(const GpuSurface* surface) {
    return surface->impl ? surface->impl->clock : nullptr;
}

// Taking the permit is the flag alone while nothing set the eventfd (every frame callback). After a set (the first
// frame, an offscreen present) the take reads the eventfd: a wait on the waitable itself may have taken the signal,
// and the take then finds the descriptor empty.
bool gpu_frame_try_acquire(GpuSurface* surface) {
    GlesSurface& s = *surface->impl;
    if (!s.clock_set) return false;
    s.clock_set = false;
#if !defined(__ANDROID__)
    if (s.clock_signaled) {
        s.clock_signaled = false;
        return wait_one(s.clock, 0) == WAIT_OBJECT_0;
    }
#endif
    return true;
}

// A Wayland surface has no queue of swap slots to exhaust: the swap never blocks, so a present that comes without a
// frame callback (a resize paints at once) simply goes ahead. The wait takes a callback that has arrived and returns.
bool gpu_frame_wait(GpuSurface* surface, u32) {
    (void)gpu_frame_try_acquire(surface);
    return true;
}

// No system call: the window service that delivers the callback keeps its loop from sleeping. An eventfd signal still
// pending (the first frame's) is drained, or it would wake every later wait on the waitable.
void gpu_surface_frame_callback(GpuSurface* surface) {
    GlesSurface& s = *surface->impl;
#if !defined(__ANDROID__)
    if (s.clock_signaled) {
        s.clock_signaled = false;
        (void)wait_one(s.clock, 0);
    }
#endif
    s.clock_set = true;
}

void gpu_surface_set_frame_request(GpuFrameRequest request) noexcept { g_frame_request = request; }

#if defined(__ANDROID__)
namespace {

// The EGL window surface on `window`, made current: the frame's blit goes there.
GpuStatus attach_egl_window(GlesSurface& s, void* window) noexcept {
    GpuDevice& d = gles::device();
    s.surface = d.egl.eglCreateWindowSurface(d.display, d.config, window, nullptr);
    if (!s.surface) {
        LogEvent("eglCreateWindowSurface_failed").hex("egl_error", static_cast<u32>(d.egl.eglGetError()))
            .write(LogLevel::error, "gpu");
        return kGpuFail;
    }
    if (!d.egl.eglMakeCurrent(d.display, s.surface, s.surface, d.context)) {
        log_write(LogLevel::error, "gpu", "the window surface cannot be made current");
        release_window(&d, &s);
        s.surface = nullptr;
        return kGpuFail;
    }
    // The new EGL surface dequeues its first buffer at the window's current size: the next present blits and swaps
    // once. Only a resize of the frame (gpu_surface_resize) presents twice.
    return kGpuOk;
}

} // namespace

GpuStatus gpu_surface_set_window(GpuSurface* surface, void* window) {
    GpuDevice& d = gles::device();
    GlesSurface& s = *surface->impl;
    release_window(&d, &s);
    s.surface = nullptr;
    s.window = window;
    s.history_count = 0;
    s.needs_full = true;
    s.swap_interval = -1;
    if (s.direct) {
        // A stopped activity keeps no window buffers; the next window's first frame makes them and draws everything.
        drop_control(s);
        free_buffers(s);
        s.repaint = true;
        if (!window) return kGpuOk;
        s.control = ASurfaceControl_createFromWindow(static_cast<ANativeWindow*>(window), "MaiCord");
        if (!s.control) return fall_back(s);
        if (!post_window_buffer(window, 0, 0))
            log_write(LogLevel::warning, "gpu", "window_input_buffer_failed");
        return kGpuOk;
    }
    return window ? attach_egl_window(s, window) : kGpuOk;
}

bool gpu_surface_begin_frame(GpuSurface* surface, GpuRect* missed) {
    GlesSurface& s = *surface->impl;
    *missed = {};
    const bool repaint = s.repaint;
    s.repaint = false;
    if (!s.direct || !s.control) return repaint;
    if (s.back == kNoBuffer && !choose_back(s)) {
        // No buffer could be made, or none came free: this frame is drawn into the idle target, present_buffer drops it,
        // and the next frame tries again. The EGL window surface is no way out, as the window's CPU-posted buffer
        // (post_window_buffer) keeps EGL from the window.
        retarget(s, s.idle_target);
        s.repaint = false;
        return true;
    }
    const GlesWindowBuffer& b = s.buffers[s.back];
    retarget(s, b.target);
    // The frames drawn since this buffer was: the renderer repaints the last one's damage itself, the older ones' here.
    const u64 missing = s.frames - b.drawn;
    return repaint || b.drawn == 0 || missing > s.history_count ||
           merge_history(s, 1, static_cast<u32>(missing), missed);
}

u64 gpu_surface_window_bytes(const GpuSurface* surface) {
    const GlesSurface& s = *surface->impl;
    // The window's own RGB 565 buffer (post_window_buffer) and the buffers made for the surface control.
    u64 bytes = s.direct && s.control ? u64{s.width} * s.height * 2 : 0;
    for (const GlesWindowBuffer& b : s.buffers) bytes += gpu_texture_bytes(b.texture);
    return bytes;
}

namespace {

u32 made_buffers(const GlesSurface& s) noexcept {
    u32 made = 0;
    for (const GlesWindowBuffer& b : s.buffers) made += b.buffer != nullptr;
    return made;
}

} // namespace

// After kBufferTrimMs without a frame, the buffers beyond two go: the shown one stays, and of the others the one the
// next frame takes (free, else drawn last). That frame then draws at once; the buffer the compositor has not handed
// back yet is the one released, and its memory returns when the compositor lets it go.
// Then, once in each spell without frames, when textures were released before it, the context is made not current and
// current again: Adreno's driver keeps the memory of a deleted texture for its next textures and returns what it keeps
// beyond its own reserve only when the context stops being current (S24 Ultra, Adreno 750: three deleted 1440 x 3120
// textures stayed 54 MiB until then, which returned 17.6 MiB; six deleted 8 MiB pages returned 59 MiB; one cycle
// 0.1-0.3 ms). The context never stops being current otherwise, so without this a process keeps the most texture memory
// it ever had. Textures released later in the same spell wait for the next one: the deadline is due at most once a
// spell, and never while trim could not act (a buffer chosen and not presented), so an idle loop does not wake for it.
void gpu_surface_trim(GpuSurface* surface, u64 now_ms) {
    if (!surface->impl || !surface->impl->direct) return;
    GlesSurface& s = *surface->impl;
    if (s.frames != s.trim_frames) {
        s.trim_frames = s.frames;
        s.trim_since_ms = now_ms;
        s.pool_trimmed = false;
        // Frames that come slower than the compositor hands buffers back (a looping GIF after a fling) draw into two
        // buffers only: one beyond two that no frame drew into in kBufferTrimMs goes.
        if (now_ms - s.busy_since_ms >= kBufferTrimMs) {
            u32 made = made_buffers(s);
            lock_buffers();
            for (u32 i = 0; i < kGlesWindowBuffers && made > 2; ++i) {
                GlesWindowBuffer& b = s.buffers[i];
                if (b.buffer && i != s.shown && i != s.back && b.drawn <= s.busy_frames) {
                    release_buffer(gles::device(), b);
                    s.trimmed = true;
                    --made;
                }
            }
            unlock_buffers();
            s.busy_frames = s.frames;
            s.busy_since_ms = now_ms;
        }
        return;
    }
    if (now_ms - s.trim_since_ms < kBufferTrimMs || s.back != kNoBuffer) return;
    GpuDevice& d = gles::device();
    if (made_buffers(s) > 2) {
        u32 spare = kNoBuffer;
        bool spare_free = false;
        for (u32 i = 0; i < kGlesWindowBuffers; ++i) {
            GlesWindowBuffer& b = s.buffers[i];
            if (!b.buffer || i == s.shown) continue;
            const bool free = buffer_free(b);
            if (spare == kNoBuffer || free > spare_free || (free == spare_free && b.drawn > s.buffers[spare].drawn)) {
                spare = i;
                spare_free = free;
            }
        }
        lock_buffers();
        for (u32 i = 0; i < kGlesWindowBuffers; ++i)
            if (s.buffers[i].buffer && i != s.shown && i != spare) release_buffer(d, s.buffers[i]);
        s.trimmed = true;
        unlock_buffers();
    }
    if (!s.pool_trimmed) gpu_return_released_memory();
    s.pool_trimmed = true;
}

void gpu_return_released_memory() {
    GpuDevice& d = gles::device();
    if (!d.released_texture_bytes) return;
    d.released_texture_bytes = 0;
    d.egl.eglMakeCurrent(d.display, egl::kNoSurface, egl::kNoSurface, egl::kNoContext);
    d.egl.eglMakeCurrent(d.display, egl::kNoSurface, egl::kNoSurface, d.context);
}

u64 gpu_surface_trim_deadline(const GpuSurface* surface) {
    const GlesSurface* s = surface->impl;
    return s && s->direct && s->back == kNoBuffer &&
                   (made_buffers(*s) > 2 || (!s->pool_trimmed && gles::device().released_texture_bytes))
               ? s->trim_since_ms + kBufferTrimMs
               : 0;
}
#endif

} // namespace maicord
