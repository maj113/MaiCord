#pragma once

#include "maicord/app/chat/channel_memory.hpp"

namespace maicord::app_detail {

// Per-account last channel per server. Loaded when the account starts and
// seeded as the startup restoration target; written debounced, flushed on stop.
void application_channel_memory_start(u64 profile_id) noexcept;
// Writes any pending change and detaches from the account.
void application_channel_memory_stop() noexcept;
// Records selection changes and performs the due write.
void application_channel_memory_pump(u64 now_ms) noexcept;
// Zero entry when the guild has no remembered channel.
ChannelMemoryEntry application_channel_memory_recall(u64 guild_id) noexcept;
// Immediate while a selection change is unobserved, else the write deadline; 0 for none.
u64 application_channel_memory_next_wake() noexcept;
// The profile the memory belongs to, zero while detached.
u64 application_channel_memory_profile() noexcept;
// The channel tabs of the account's file (loaded at start, empty without one); setting them schedules the write.
ConstSlice<ChannelMemoryTab> application_channel_memory_tabs() noexcept;
void application_channel_memory_set_tabs(ConstSlice<ChannelMemoryTab> tabs) noexcept;
// The pinned conversations of the account's file in the user's order (empty while detached). Pinning, unpinning and
// moving one schedule the write and rebuild Home's list; false when nothing changed.
ConstSlice<u64> application_channel_memory_pinned() noexcept;
bool application_channel_memory_pin(u64 channel_id, bool pinned) noexcept;
bool application_channel_memory_move_pin(u64 channel_id, u64 target_id, bool after) noexcept;

} // namespace maicord::app_detail
