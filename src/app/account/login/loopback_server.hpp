#pragma once

#include "maicord/core/deadline.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/platform/net/socket.hpp"

namespace maicord {

// The socket worker shared by the browser sign-in receiver and the captcha
// bridge: one loopback-only listener (SO_EXCLUSIVEADDRUSE), at most one
// connected client at a time, bounded request/response buffers in one locked
// arena, and an event-driven loop that ends on the stop event or when the
// owner's step hook says so. Each owner embeds LoopbackServer as the base of
// its runtime block, which must come from zeroed memory, and supplies a
// constant LoopbackProfile. Hooks run on the worker thread.
enum class LoopbackFailure : u8 { event, network, ports_busy };
enum class LoopbackRequest : u8 {
    more,     // incomplete: keep reading; a full buffer closes the client
    respond,  // the response is in place: server->response_bytes is set
    close,    // reject without a response
};
enum class LoopbackStart : u8 { none, event, thread };

struct LoopbackServer;
struct LoopbackState {
    u64 now;          // the owner's clock, so tests may drive time
    u64 deadline_ms;  // the whole attempt; also bounds each client
    bool expires;     // the deadline ends the worker rather than only a client
    bool accepting;   // a new client may connect
};
struct LoopbackProfile {
    // Refreshes the state; false ends the worker (after recording its phase).
    bool (*step)(LoopbackServer*, LoopbackState*) noexcept;
    void (*fail)(LoopbackServer*, LoopbackFailure, u32 native) noexcept;
    // The listener is ready on port.
    void (*bound)(LoopbackServer*, u16 port) noexcept;
    // New request bytes arrived: wire[0, wire_bytes).
    LoopbackRequest (*request)(LoopbackServer*) noexcept;
    // Erases the owner's request/response partitions when a client closes.
    void (*wipe)(LoopbackServer*) noexcept;
    u16 first_port, port_count;  // port_count 0: any port the OS assigns
    u32 wire_bytes, response_offset;
    int backlog;
    bool replace_idle;  // an idle connection yields to a newer one
};

struct LoopbackServer {
    const LoopbackProfile* profile;
    SRWLOCK lock;
    SecureBuffer storage;
    HANDLE stop_event, wake_event, notification, thread;
    SocketWatch listener_watch, client_watch;
    Socket listener, client;
    u64 client_deadline;
    u8 *wire, *response;
    u32 wire_bytes, response_bytes, response_sent;
};

// Wire and response point into storage, which the caller has initialized.
// wake_event, when true, creates an auto-reset event the owner may signal to
// make the worker re-run its step hook.
LoopbackStart loopback_start(LoopbackServer* server, const LoopbackProfile* profile, bool wake_event,
                             u32* native_error) noexcept;
inline void loopback_notify(LoopbackServer* server) noexcept { event_set(server->notification); }
// Signals stop and waits; returns the wait result.
u32 loopback_join(LoopbackServer* server, u32 timeout_ms) noexcept;
void loopback_close_client(LoopbackServer* server) noexcept;
// Releases handles and storage and frees the block of owner_bytes.
void loopback_destroy(LoopbackServer* server, u32 owner_bytes) noexcept;

// Helpers for the owners' runtime blocks. A runtime derives from
// LoopbackServer and holds `status` (phase, error, native_error) after it; its
// public phase/error enums share starting, waiting, cancelled, stopping, none and stop.
template <typename Runtime>
inline constexpr u32 loopback_owner_bytes = static_cast<u32>(align_up(sizeof(Runtime), usize{4096}));
template <typename Runtime>
using LoopbackPhase = decltype(static_cast<Runtime*>(nullptr)->status.phase);
template <typename Runtime>
using LoopbackError = decltype(static_cast<Runtime*>(nullptr)->status.error);
template <typename Runtime>
using LoopbackStatus = decltype(static_cast<Runtime*>(nullptr)->status);
template <typename Runtime>
auto loopback_snapshot(Runtime* runtime) noexcept {
    AcquireSRWLockShared(&runtime->lock);
    const auto status = runtime->status;
    ReleaseSRWLockShared(&runtime->lock);
    return status;
}
// Moves a live attempt to its terminal phase and erases its secrets. Live(phase)
// and Erase(runtime) are the owner's; Erase runs under the exclusive lock.
template <auto Live, auto Erase, typename Runtime>
void loopback_terminal(Runtime* runtime, LoopbackPhase<Runtime> phase, LoopbackError<Runtime> error,
                       u32 native) noexcept {
    AcquireSRWLockExclusive(&runtime->lock);
    if (Live(runtime->status.phase)) {
        runtime->status.phase = phase; runtime->status.error = error; runtime->status.native_error = native;
        Erase(runtime);
    }
    ReleaseSRWLockExclusive(&runtime->lock);
    loopback_notify(runtime);
}
template <typename Runtime>
void loopback_bound(LoopbackServer* server, u16 port) noexcept {
    auto* runtime = static_cast<Runtime*>(server);
    AcquireSRWLockExclusive(&runtime->lock);
    if (runtime->status.phase == LoopbackPhase<Runtime>::starting) {
        runtime->status.port = port;
        runtime->status.phase = LoopbackPhase<Runtime>::waiting;
    }
    ReleaseSRWLockExclusive(&runtime->lock);
    loopback_notify(runtime);
}
// Frees the runtime block behind an owner handle and clears the handle.
template <typename Runtime, typename Owner>
void loopback_release(Owner* owner) noexcept {
    auto* runtime = static_cast<Runtime*>(owner->runtime);
    if (!runtime) return;
    loopback_destroy(runtime, loopback_owner_bytes<Runtime>); owner->runtime = nullptr;
}
// Commits the runtime block of an empty owner and its secure storage, starting `generation` with its deadline
// timeout_ms from now. Null on failure, with the owner left empty and the failure in *failed.
template <typename Runtime, typename Owner>
Runtime* loopback_create(Owner* owner, u64 generation, u32 timeout_ms, u32 storage_bytes, LoopbackStatus<Runtime>* failed) noexcept {
    auto* runtime = static_cast<Runtime*>(commit_pages(loopback_owner_bytes<Runtime>));
    *failed = {}; failed->error = LoopbackError<Runtime>::memory;
    if (!runtime) { failed->native_error = thread_last_error(); return nullptr; }
    owner->runtime = runtime;
    runtime->status.generation = generation; runtime->status.phase = LoopbackPhase<Runtime>::starting;
    runtime->status.deadline_ms = deadline_after(clock_monotonic_milliseconds(), timeout_ms);
    const auto secured = secure_buffer_initialize(&runtime->storage, storage_bytes);
    if (secured.ok()) return runtime;
    failed->native_error = secured.native_error; loopback_release<Runtime>(owner); return nullptr;
}
// Starts the owner's worker; a failed start releases the runtime and reports why.
template <typename Runtime, typename Owner>
LoopbackStatus<Runtime> loopback_launch(Owner* owner, const LoopbackProfile* profile, bool wake_event) noexcept {
    auto* runtime = static_cast<Runtime*>(owner->runtime);
    LoopbackStatus<Runtime> status{};
    const LoopbackStart started = loopback_start(runtime, profile, wake_event, &status.native_error);
    if (started == LoopbackStart::none) return loopback_snapshot(runtime);
    loopback_release<Runtime>(owner);
    status.error = started == LoopbackStart::event ? LoopbackError<Runtime>::event : LoopbackError<Runtime>::thread;
    return status;
}
// Cancels a live (or stopping) attempt and erases its secrets under the lock, then joins the worker and releases the
// runtime. A failed join leaves the runtime live in the stopping phase for a retry; the returned status is the one to
// report either way.
template <auto Live, auto Erase, typename Runtime, typename Owner>
auto loopback_stop(Owner* owner, u32 timeout_ms) noexcept {
    auto* runtime = static_cast<Runtime*>(owner->runtime);
    if (!runtime) return LoopbackStatus<Runtime>{};
    AcquireSRWLockExclusive(&runtime->lock);
    if (Live(runtime->status.phase) || runtime->status.phase == LoopbackPhase<Runtime>::stopping) {
        runtime->status.phase = LoopbackPhase<Runtime>::cancelled; runtime->status.error = LoopbackError<Runtime>::none;
    }
    Erase(runtime);
    ReleaseSRWLockExclusive(&runtime->lock);
    const DWORD waited = loopback_join(runtime, timeout_ms);
    if (waited == WAIT_OBJECT_0) {
        const auto status = loopback_snapshot(runtime);
        loopback_release<Runtime>(owner);
        return status;
    }
    AcquireSRWLockExclusive(&runtime->lock);
    runtime->status.phase = LoopbackPhase<Runtime>::stopping; runtime->status.error = LoopbackError<Runtime>::stop;
    runtime->status.native_error = waited == WAIT_TIMEOUT ? WAIT_TIMEOUT : thread_last_error();
    const auto status = runtime->status;
    ReleaseSRWLockExclusive(&runtime->lock);
    return status;
}
// The copy_url/take result: success, else invalid input (or output_too_small
// when capacity) with the bytes the writer reported.
SecureBufferResult loopback_output_result(bool ok, bool capacity, u32 bytes) noexcept;
inline SecureBufferResult loopback_output_error() noexcept { return loopback_output_result(false, false, 0); }

}
