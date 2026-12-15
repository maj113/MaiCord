// The idle upkeep of the Android window-buffer surface (gpu_surface_trim, gpu_surface_trim_deadline) as the loop drives
// it: the loop wakes when the deadline is due and calls the trim each turn. A texture released while the surface is
// idle is due once (the driver's memory goes back with one context cycle), then never again in the same idle spell,
// also when textures keep being released each turn; a new frame starts a new spell. A deadline that stays due would
// wake the loop at once on every turn (a background spin).
#include "maicord/core/log.hpp"
#include "maicord/gpu/api.hpp"
#include "../support/test_check.hpp"

namespace maicord {
namespace {

void release_one_texture(GpuDevice* device) noexcept {
    GpuTexture* texture = nullptr;
    if (gpu_ok(gpu_texture_create(device, {64, 64, GpuFormat::rgba8, GpuUsage::default_, gpu_bind_srv}, nullptr,
                                  &texture)))
        gpu_release(texture);
}

// Turns of 100 ms from `*now` for `turns` turns, a texture released on each: the turns on which the deadline was due.
u32 idle_turns(GpuSurface* surface, GpuDevice* device, u64* now, u32 turns) noexcept {
    u32 due = 0;
    for (u32 turn = 0; turn < turns; ++turn) {
        *now += 100;
        const u64 deadline = gpu_surface_trim_deadline(surface);
        due += deadline != 0 && *now >= deadline;
        gpu_surface_trim(surface, *now);
        release_one_texture(device);
    }
    return due;
}

void run() noexcept {
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context))) {
        check(false, "device creation");
        return;
    }
    GpuSurface surface{};
    // No window: the window-buffer surface without a surface control, as while the activity is stopped.
    check(gpu_ok(gpu_surface_create(device, {nullptr, 64, 64, 96}, &surface)), "surface creation");
    // A driver without the window-buffer extensions presents through the EGL window and has no idle upkeep.
    const bool window_buffers = gpu_surface_target_texture(&surface) == nullptr;
    test_write_line(window_buffers ? "window buffers" : "EGL window path: no idle upkeep");
    u64 now = 1'000;
    check(gpu_ok(gpu_surface_present(&surface, 0, nullptr, 0)), "first frame");
    gpu_surface_trim(&surface, now); // the spell without frames starts here
    release_one_texture(device);
    if (window_buffers)
        check(gpu_surface_trim_deadline(&surface) == now + 10'000, "a released texture is due 10 s after the frame");
    // 60 s idle with a texture released on every turn: one due turn, then the loop sleeps.
    const u32 first = idle_turns(&surface, device, &now, 600);
    check(first == (window_buffers ? 1u : 0u), "one due turn in an idle spell");
    check(gpu_surface_trim_deadline(&surface) == 0, "nothing due after the spell's cycle");
    // A frame starts a new spell: due once more 10 s after it.
    check(gpu_ok(gpu_surface_present(&surface, 0, nullptr, 0)), "second frame");
    const u32 second = idle_turns(&surface, device, &now, 600);
    check(second == (window_buffers ? 1u : 0u), "one due turn in the next spell");
    gpu_surface_release(&surface);
    gpu_device_destroy(&device, &context);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_gpu_surface_trim_entry) {
    maicord::log_open();
    maicord::run();
    maicord::test_exit(maicord::g_failures, "maicord_gpu_surface_trim");
}
