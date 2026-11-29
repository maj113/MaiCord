#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

inline bool key_equal(const UiTextMeasureKey& left, const UiTextMeasureKey& right) noexcept {
    return left.source_id == right.source_id && left.content_signature == right.content_signature &&
           left.source_revision == right.source_revision && left.item == right.item &&
           left.backend_revision == right.backend_revision;
}

inline u64 key_hash(const UiTextMeasureKey& key) noexcept {
    const u64 small = key.source_revision | static_cast<u64>(key.item) << 32u |
                      static_cast<u64>(key.backend_revision) << 48u;
    return hash64_fold(hash64_pair(key.source_id, key.content_signature), small ^ kHash64Secret[2]);
}

// The stamp never wraps: one tick per measurement, 2^64 of them take 584 years at one a nanosecond.
inline u64 next_stamp(UiTextMeasureCache* cache) noexcept {
    return ++cache->stamp;
}

} // namespace

bool ui_text_measure_cache_initialize(UiTextMeasureCache* cache, Slice<UiTextMeasureRecord> storage,
                                      UiTextMeasureBackend backend, void* backend_context) noexcept {
    if (!storage.data || storage.count < kUiTextMeasureCacheWays ||
        storage.count % kUiTextMeasureCacheWays != 0 || !backend) {
        return false;
    }
    reset_value<UiTextMeasureCache>(cache);
    cache->storage = storage;
    cache->backend = backend;
    cache->backend_context = backend_context;
    cache->generation = 1;
    for (u32 index = 0; index < storage.count; ++index) {
        storage[index].generation = 0;
    }
    return true;
}

void ui_text_measure_cache_invalidate(UiTextMeasureCache* cache) noexcept {
    if (!cache->storage.data) {
        return;
    }
    ++cache->generation;
    if (cache->generation == 0) {
        for (u32 index = 0; index < cache->storage.count; ++index) {
            cache->storage[index].generation = 0;
        }
        cache->generation = 1;
    }
}

UiTextMeasureResult ui_text_measure_cache_measure(UiTextMeasureCache* cache,
                                                  const UiTextMeasureRequest& request,
                                                  UiTextMeasureValue* value) noexcept {
    // initialize sets the backend with the storage.
    if (!cache || !cache->storage.data || !value ||
        (request.key.source_id == 0 && request.key.content_signature == 0) ||
        (!request.text.data && request.text.bytes != 0) ||
        (!request.styles.data && request.styles.count != 0) || !ui_size_valid(request.constraint)) {
        return UiTextMeasureResult{UiTextMeasureError::invalid_input, false};
    }
    // A set count that is a power of two (the message cache has 64 sets) takes the same set without a division.
    const u32 set_count = cache->storage.count / kUiTextMeasureCacheWays;
    const u64 hash = key_hash(request.key);
    const u32 first = static_cast<u32>(set_count & (set_count - 1) ? hash % set_count : hash & (set_count - 1)) *
                      kUiTextMeasureCacheWays;
    UiTextMeasureRecord* replacement = nullptr;
    bool replacement_stale = false;
    for (u32 way = 0; way < kUiTextMeasureCacheWays; ++way) {
        UiTextMeasureRecord& record = cache->storage[first + way];
        if (record.generation != cache->generation) {
            if (!replacement_stale) {
                replacement = &record;
                replacement_stale = true;
            }
            continue;
        }
        // A width in the record's range keeps its lines; the height is the same, or both heights hold the text.
        const UiSize asked = request.constraint, kept = record.constraint;
        if (record.face == request.face && key_equal(record.key, request.key) &&
            ((kept.width == asked.width && kept.height == asked.height) ||
             (record.value.size.width <= asked.width && asked.width < record.value.reuse_limit &&
              (kept.height == asked.height || minimum(kept.height, asked.height) >= record.value.size.height)))) {
            record.access_stamp = next_stamp(cache);
            *value = record.value;
            return UiTextMeasureResult{UiTextMeasureError::none, true};
        }
        if (!replacement_stale && (!replacement || record.access_stamp < replacement->access_stamp)) {
            replacement = &record;
        }
    }
    UiTextMeasureValue measured{};
    if (!cache->backend(cache->backend_context, request, &measured) || !ui_size_valid_or_empty(measured.size)) {
        return UiTextMeasureResult{UiTextMeasureError::backend, false};
    }
    replacement->face = request.face;
    replacement->key = request.key;
    replacement->constraint = request.constraint;
    replacement->value = measured;
    replacement->access_stamp = next_stamp(cache);
    replacement->generation = cache->generation;
    *value = measured;
    return UiTextMeasureResult{UiTextMeasureError::none, false};
}

bool ui_text_measure_failure_log_due(UiTextMeasureFailureLog* log, const UiTextMeasureKey& key) noexcept {
    for (u32 index = 0; index < log->count; ++index)
        if (log->sources[index] == key.source_id && log->revisions[index] == key.source_revision)
            return false;
    if (log->count == kUiTextMeasureFailureLogEntries)
        return false;
    log->sources[log->count] = key.source_id;
    log->revisions[log->count++] = key.source_revision;
    return true;
}

} // namespace maicord
