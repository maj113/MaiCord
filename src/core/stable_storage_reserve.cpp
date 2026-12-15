// In a file of its own: a test that needs a refused commit links tests/support/stable_storage_reserve_fake.cpp.
#include "maicord/core/stable_storage.hpp"

namespace maicord {
bool stable_storage_reserve(StableStorage* storage,
                            u32 required_capacity) noexcept {
    if (!storage || !storage->arena.base || required_capacity == 0 ||
        required_capacity > storage->reserved_capacity)
        return false;
    if (required_capacity <= storage->capacity) return true;
    const usize bytes = static_cast<usize>(required_capacity - storage->capacity) * storage->element_bytes;
    // The arena's offset is capacity * element_bytes from a page-aligned base, and element_bytes is a multiple of the
    // element's alignment (sizeof of the element, or message_rich_store's slab blocks, multiples of 8 by its
    // static_assert): the elements stay contiguous and aligned. A refused allocation leaves the offset as it was.
    void* const added = storage->zero_new ? arena_allocate_zero(&storage->arena, bytes, 1)
                                          : arena_allocate(&storage->arena, bytes, 1);
    if (!added) return false;
    storage->capacity = required_capacity;
    return true;
}
} // namespace maicord
