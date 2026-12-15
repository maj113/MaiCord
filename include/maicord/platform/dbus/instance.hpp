#pragma once

#include "maicord/core/base.hpp"

// Single instance and protocol links, the Linux twin of the Windows named mutex and WM_COPYDATA in
// platform/desktop/integration.hpp: the first process owns the profile; a later ordinary launch hands its request (a
// discord:// or maicord:// link, or just "show yourself") to the first one and exits.
//
// The channel is org.freedesktop.Application (Activate and Open) on a well-known session bus name, the application id
// ("io.github.maj113.MaiCord", which is also the .desktop file's basename), so launchers and `gio open` reach it too.
// The name is per profile when a profile key is given, so a test profile never reaches the user's client. Without a
// session bus nothing carries a request: the first process holds an exclusive lock on instance.lock in the data
// directory, and a later launch on the same data exits (refused) with a message on standard error.
//
// UI thread. The primary's requests arrive inside the session bus processing.

namespace maicord::dbus {

// 2048 bytes of package URL plus the scheme and path around it, as DesktopLaunch::url.
inline constexpr u32 kLaunchUrlCapacity = 2200;
inline constexpr u32 kLaunchTokenCapacity = 128;

struct LaunchRequest {
    bool startup;      // --startup: started by the session's autostart
    bool url_present;
    u32 url_bytes;
    char url[kLaunchUrlCapacity];  // UTF-8, kept verbatim; the link parser validates it
    char activation_token[kLaunchTokenCapacity];  // an xdg-activation token for focus, "" when none
};

struct InstanceConfig {
    const char* application_id;  // "io.github.maj113.MaiCord": a valid D-Bus name
    const char* profile_key;     // null or "" for the default profile; any other string names another profile
};

enum class InstanceResult : u8 {
    primary,    // this process owns the profile: go on and start
    forwarded,  // the running instance has the request: exit
    refused,    // another process owns the profile and did not take the request: exit, never start a second client
    unguarded,  // neither the session bus nor the lock file could be used: start without the guard (logged)
};

// Takes the profile or hands `request` to its owner (waiting up to `timeout_ms` for that owner's reply).
InstanceResult instance_acquire(const InstanceConfig& config, const LaunchRequest& request, u32 timeout_ms) noexcept;

// Called for each request that reaches the primary: a forwarded launch, or Activate/Open from a launcher. Requests that
// arrive before a handler is set wait (the last one is kept).
using InstanceHandler = void (*)(const LaunchRequest& request) noexcept;
void instance_set_handler(InstanceHandler handler) noexcept;

void instance_release() noexcept;

// "io.github.maj113.MaiCord" or "io.github.maj113.MaiCord.p<16 hex>" for a profile key, and the object path of that name
// ("/io/github/maj113/MaiCord"). False when `out` is too small or the id is not a valid D-Bus name.
bool instance_bus_name(const char* application_id, const char* profile_key, char* name, u32 name_capacity, char* path,
                       u32 path_capacity) noexcept;

} // namespace maicord::dbus
