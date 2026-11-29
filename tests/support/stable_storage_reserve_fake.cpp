// Fake of src/core/stable_storage_reserve.cpp: the real reserve, refused above g_stable_storage_reserve_limit as a
// refused page commit is. A set g_stable_storage_reserve_hook replaces it, for probes over plain arrays. A test that
// changes either restores it.
#include "maicord/core/stable_storage.hpp"
#define stable_storage_reserve stable_storage_commit
#include "../../src/core/stable_storage_reserve.cpp"
#undef stable_storage_reserve

namespace maicord {
u32 g_stable_storage_reserve_limit = ~0u;
bool (*g_stable_storage_reserve_hook)(StableStorage*, u32) noexcept = nullptr;
bool stable_storage_reserve(StableStorage* storage, u32 required_capacity) noexcept {
    if (g_stable_storage_reserve_hook) return g_stable_storage_reserve_hook(storage, required_capacity);
    return required_capacity <= g_stable_storage_reserve_limit && stable_storage_commit(storage, required_capacity);
}
} // namespace maicord
