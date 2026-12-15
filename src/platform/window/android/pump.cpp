// The event ring and the loop calls on Android. The main thread's looper does the sleeping (src/app/android): a turn
// only reads what is ready, so window_wait never blocks, and window_pump hands the ring to the sink.
#include "backend.hpp"
#include "maicord/core/android/system_trace.hpp"
#include "maicord/core/time.hpp"
#include "maicord/platform/window/pump.hpp"

namespace maicord::android_window {

u32 now_ms32() noexcept { return static_cast<u32>(clock_monotonic_milliseconds()); }

WindowEvent& ring_add(EventType type, u32 time_ms) noexcept {
    static WindowEvent overflow;
    WindowEvent& event = g.tail - g.head >= kRingCapacity ? overflow : g.ring[g.tail++ % kRingCapacity];
    event = {};
    event.type = type;
    event.time_ms = time_ms;
    return event;
}

void dispatch(const WindowEvent& event) noexcept {
    WindowEventResult result{};
    if (g.sink) g.sink(event, &result);
    if (result.handled) return;
    if (event.type == EventType::close_requested) g.quit = true;
}

} // namespace maicord::android_window

namespace maicord {

using namespace android_window;

namespace {

bool work_pending() noexcept {
    return g.head != g.tail || g.quit || __atomic_load_n(&g.wake_pending, __ATOMIC_ACQUIRE) != 0;
}

bool is_key_event(EventType type) noexcept {
    return type == EventType::key_down || type == EventType::key_up || type == EventType::character;
}

} // namespace

WindowWaitResult window_wait(const Waitable* set, u32 count, u32, u32) noexcept {
    WindowWaitResult result{};
    if (count > kWaitMaximumCount - 1) {
        result.failed = true;
        return result;
    }
    // The loop's wake (window_post, window_wake, the input queue) is read with the set, which consumes it.
    Waitable all[kWaitMaximumCount];
    for (u32 i = 0; i < count; ++i) all[i] = set[i];
    all[count] = loop_wake_waitable();
    const WaitManyResult waited = wait_many(all, count + 1, 0, 0);
    result.ready_mask = waited.ready_mask & ((u64{1} << count) - 1);
    result.window_input = ((waited.ready_mask >> count) & 1) || work_pending();
    result.timed_out = waited.timed_out && !result.window_input;
    result.failed = waited.failed;
    return result;
}

WindowPumpResult window_pump(u32 max_events, u32 soft_budget_us, const WindowPumpHooks& hooks) noexcept {
    WindowPumpResult result{};
    const SystemTraceSection section("mc:input");
    const i64 started = clock_now();
    const i64 budget = static_cast<i64>(soft_budget_us) * 1000;
    wayland::PostEntry entry;
    while (g.tail - g.head < kRingCapacity && wayland::post_queue_pop(&g.post, &entry)) {
        WindowEvent& event = ring_add(EventType::wake, now_ms32());
        event.wake.cause = entry.cause;
        event.wake.a = entry.a;
        event.wake.b = entry.b;
    }
    if (__atomic_load_n(&g.wake_pending, __ATOMIC_ACQUIRE) && __atomic_exchange_n(&g.wake_pending, 0u, __ATOMIC_ACQ_REL))
        ring_add(EventType::wake, now_ms32()).wake.cause = wake_poke;
    while (result.dispatched < max_events && g.head != g.tail) {
        if (hooks.before_event && !hooks.before_event(hooks.context)) {
            result.before_failed = true;
            break;
        }
        const WindowEvent event = g.ring[g.head++ % kRingCapacity];
        if (!(hooks.key_prefilter && is_key_event(event.type) && hooks.key_prefilter(hooks.context, event)))
            dispatch(event);
        ++result.dispatched;
        if (hooks.after_event) hooks.after_event(hooks.context);
        if (clock_now() - started > budget) break;
    }
    // An empty ring starts again at its first slot: only the pages of the largest burst are ever touched.
    if (g.head == g.tail) g.head = g.tail = 0;
    result.quit = g.quit;
    return result;
}

void window_wake(Window) noexcept {
    __atomic_store_n(&g.wake_pending, 1u, __ATOMIC_RELEASE);
    loop_wake();
}

bool window_post(const Waker& waker, u64 a, u64 b) noexcept {
    if (!__atomic_load_n(&g.post_ready, __ATOMIC_ACQUIRE) || !wayland::post_queue_push(&g.post, {waker.cause, a, b}))
        return false;
    loop_wake();
    return true;
}

} // namespace maicord
