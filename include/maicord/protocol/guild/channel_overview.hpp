#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {
inline constexpr u32 kChannelOverviewNameCodepoints = 100;
inline constexpr u32 kChannelOverviewTopicCodepoints = 1'024;
inline constexpr u32 kChannelOverviewNameBytes = kChannelOverviewNameCodepoints * 4;
inline constexpr u32 kChannelOverviewTopicBytes = kChannelOverviewTopicCodepoints * 4;
#if defined(MAICORD_TOUCH_SHELL)
// The touch fields add default_auto_archive_duration and parent_id (up to 70 bytes).
inline constexpr u32 kChannelOverviewMaximumBodyBytes =
    (kChannelOverviewNameCodepoints + kChannelOverviewTopicCodepoints) * 6 + 256;
#else
inline constexpr u32 kChannelOverviewMaximumBodyBytes =
    (kChannelOverviewNameCodepoints + kChannelOverviewTopicCodepoints) * 6 + 128;
#endif
inline constexpr u32 kChannelOverviewMaximumSlowmodeSeconds = 21'600;
inline constexpr u64 kChannelOverviewRouteId = 0x43484F5645525657ull;
enum ChannelOverviewField : u8 {
    channel_overview_name = 1,
    channel_overview_topic = 2,
    channel_overview_slowmode = 4,
    channel_overview_nsfw = 8,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch Channel Settings (Discord mobile's): Hide After Inactivity, a new thread's
    // default_auto_archive_duration in minutes, and the category, parent_id (zero as null).
    channel_overview_archive = 16,
    channel_overview_parent = 32,
    channel_overview_all = 63
#else
    channel_overview_all = 15
#endif
};
enum class ChannelOverviewOperation : u8 { fetch, update };
enum class ChannelOverviewError : u8 { none, input, json, duplicate, identity, type, field, capacity };
struct ChannelOverviewResult {
    u32 bytes{};
    ChannelOverviewError error{};
    u8 fields{};
    constexpr bool ok() const noexcept { return error == ChannelOverviewError::none; }
};
// Fully owned UTF-8, no borrowed response strings or NUL requirement.
struct ChannelOverviewSnapshot {
    u64 channel_id{}, guild_id{};
    u32 name_bytes{}, topic_bytes{}, slowmode_seconds{};
    u8 known_fields{}, type{};
    bool nsfw{};
#if defined(MAICORD_TOUCH_SHELL)
    u32 archive_minutes{};
    u64 parent_id{};
#endif
    char name[kChannelOverviewNameBytes]{}, topic[kChannelOverviewTopicBytes]{};
};
struct ChannelOverviewPatch {
    Utf8View name{}, topic{};
    u32 slowmode_seconds{};
    u8 fields{};
    bool nsfw{};
#if defined(MAICORD_TOUCH_SHELL)
    u32 archive_minutes{};
    u64 parent_id{};
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
// Hide After Inactivity's durations (minutes): 1 Hour, 24 Hours, 3 Days, 1 Week.
inline constexpr u32 kChannelOverviewArchiveMinutes[]{60, 1'440, 4'320, 10'080};
#endif
Utf8View channel_overview_name_view(const ChannelOverviewSnapshot&) noexcept;
Utf8View channel_overview_topic_view(const ChannelOverviewSnapshot&) noexcept;
bool channel_overview_patch_valid(const ChannelOverviewPatch&) noexcept;
// Requires id/guild_id/type/name; absent optional fields take their defaults.
// Success fields reports actual wire presence. Failures preserve output.
ChannelOverviewResult channel_overview_decode(Utf8View, ChannelOverviewSnapshot* output) noexcept;
ChannelOverviewResult channel_overview_write_target(u64 channel_id, Slice<u8>) noexcept;
// Only selected fields are serialized. Output remains untouched on failure.
ChannelOverviewResult channel_overview_write_patch(const ChannelOverviewPatch&, Slice<u8>) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
static_assert(sizeof(ChannelOverviewSnapshot) == 4'544);
static_assert(sizeof(ChannelOverviewPatch) == 56);
#else
static_assert(sizeof(ChannelOverviewSnapshot) == 4'528);
static_assert(sizeof(ChannelOverviewPatch) == 40);
#endif
} // namespace maicord
