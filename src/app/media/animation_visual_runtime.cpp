#include "maicord/app/media/animation_visual_runtime.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/deadline.hpp"

namespace maicord {

void animation_visual_runtime_suspend(AnimationVisualRuntime* runtime, u64 now_us) noexcept {
    animation_timeline_suspend(&runtime->timeline, now_us);
}

void animation_visual_runtime_resume(AnimationVisualRuntime* runtime, u64 now_us) noexcept {
    const u64 elapsed = animation_timeline_resume(&runtime->timeline, now_us);
    // Codec completions still refer to the frame/generation requested before
    // the pause. Keep their timeline tokens synchronized without restarting
    // decoding or discarding compositing state.
    for (u32 i = 0; elapsed && i < runtime->pending_advance_count; ++i)
        runtime->pending_advances[i].scheduled_at_us =
            deadline_after(runtime->pending_advances[i].scheduled_at_us, elapsed);
}

bool animation_visual_runtime_initialize(
    AnimationVisualRuntime* runtime) noexcept {
    reset_value<AnimationVisualRuntime>(runtime);
    if (!stable_storage_initialize(
            &runtime->entries, kAnimationVisualMaximumCapacity,
            kAnimationVisualInitialCapacity, sizeof(AnimationTimelineEntry), true) ||
        !stable_storage_initialize(
            &runtime->buckets, kAnimationVisualMaximumCapacity * 2u,
            kAnimationVisualInitialCapacity * 2u, sizeof(u32),
            true) ||
        !stable_storage_initialize(
            &runtime->visual_storage, kAnimationVisualMaximumCapacity,
            kAnimationVisualInitialCapacity, sizeof(AnimationVisualState), true)) {
        animation_visual_runtime_release(runtime);
        return false;
    }
    runtime->visuals =
        stable_storage_data<AnimationVisualState>(runtime->visual_storage);
    animation_timeline_initialize(
        &runtime->timeline,
        Slice<AnimationTimelineEntry>{
            stable_storage_data<AnimationTimelineEntry>(runtime->entries),
            runtime->entries.capacity},
        Slice<u32>{stable_storage_data<u32>(runtime->buckets),
                   runtime->buckets.capacity});
#if defined(__ANDROID__)
    // A phone presents a frame only when something changed: GIFs of one rate share one present a frame
    // (AnimationTimeline::coalesce) instead of one each, which halves the frames two chat GIFs cost at rest.
    runtime->timeline.coalesce = true;
#endif
    return true;
}

AnimationTimelineResult animation_visual_runtime_publish(
    AnimationVisualRuntime* runtime,
    const AnimationTimelineDescriptor& descriptor,
    u64 monotonic_now_us) noexcept {
    if (!runtime->visuals) return {AnimationTimelineError::invalid_argument, 0};
    AnimationTimelineResult published = animation_timeline_publish(
        &runtime->timeline, descriptor, monotonic_now_us);
    if (published.error != AnimationTimelineError::no_capacity ||
        runtime->timeline.capacity >= kAnimationVisualMaximumCapacity)
        return published;
    // One slot more than a capacity below the maximum: one doubling, at most to the maximum.
    const u32 capacity = minimum(runtime->timeline.capacity * 2u, kAnimationVisualMaximumCapacity);
    if (!stable_storage_reserve(&runtime->entries, capacity) ||
        !stable_storage_reserve(&runtime->buckets, capacity * 2u) ||
        !stable_storage_reserve(&runtime->visual_storage, capacity))
        return published;
    animation_timeline_grow_storage(
        &runtime->timeline,
        Slice<AnimationTimelineEntry>{stable_storage_data<AnimationTimelineEntry>(runtime->entries), capacity},
        Slice<u32>{stable_storage_data<u32>(runtime->buckets), capacity * 2u});
    return animation_timeline_publish(
        &runtime->timeline, descriptor, monotonic_now_us);
}

void animation_visual_runtime_reset(AnimationVisualRuntime* runtime) noexcept {
    animation_timeline_reset(&runtime->timeline);
    for (u32 index = 0; index < runtime->visual_storage.capacity; ++index)
        reset_value<AnimationVisualState>(&runtime->visuals[index]);
    runtime->pending_advance_count = 0;
}

void animation_visual_runtime_release(AnimationVisualRuntime* runtime) noexcept {
    stable_storage_release(&runtime->visual_storage);
    stable_storage_release(&runtime->buckets);
    stable_storage_release(&runtime->entries);
    reset_value<AnimationVisualRuntime>(runtime);
}

}
