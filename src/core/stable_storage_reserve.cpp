// In a file of its own: a test that needs a refused commit links tests/support/stable_storage_reserve_fake.cpp.
#include "maicord/core/stable_storage.hpp"

namespace maicord {
bool stable_storage_reserve(StableStorage* storage,
                            u32 required_capacity) noexcept {
    if (!storage || !storage->arena.base || required_capacity == 0 ||
        required_capacity > storage->reserved_capacity) {
        return false;
    }
    if (required_capacity <= storage->capacity) {
        return true;
    }
    const usize bytes = static_cast<usize>(required_capacity - storage->capacity) * storage->element_bytes;
    const ArenaMark mark = arena_mark(&storage->arena);
    // Every caller passes a power-of-two alignment that divides element_bytes (alignof and sizeof of the element, or
    // message_rich_store's 8-byte slab blocks): the bump needs no test, and the elements stay contiguous.
    void* allocation = storage->zero_new
                           ? arena_bump_zero(&storage->arena, bytes,
                                             storage->alignment)
                           : arena_bump(&storage->arena, bytes,
                                        storage->alignment);
    u8* expected = storage->arena.base +
                   static_cast<usize>(storage->capacity) *
                       storage->element_bytes;
    if (allocation != expected) {
        arena_rewind(&storage->arena, mark);
        return false;
    }
    storage->capacity = required_capacity;
    return true;
}
} // namespace maicord
