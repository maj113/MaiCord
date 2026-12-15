# Android network layer

`network.cpp` implements the loop of `include/maicord/platform/net/network.hpp` on epoll: the same model as the Linux
io_uring loop (`src/platform/net/linux`), an operation started on a caller-owned object finishes as exactly one
completion from `network_loop_poll`. An app's seccomp policy has no io_uring calls (bionic
`libc/SECCOMP_ALLOWLIST_APP.TXT`, `SYSCALLS.TXT`), so Android cannot use the ring. Everything else is the Linux
layer's: addresses, connected datagrams, the getaddrinfo pool (Bionic's, with its positive `EAI_*` codes), files and
the loopback sockets (`rules/android.txt`, `maicord_net`), and the two loops share the ready list, the
posted stack, the completions poll returns, the start of a connect and the connection and signal calls
(`network_completion_shared.inc`, `network_connect_shared.inc`, `network_calls_shared.inc` in `src/platform/net/linux`).
The TLS client is the platform's (Conscrypt).

## Backend

- One epoll descriptor and one non-blocking eventfd per loop, used by the loop's thread only. Other threads (the
  lookup pool, `network_signal_post`) push on the loop's lock-free stack and write the eventfd, as on Linux.
- A socket joins the epoll set when it opens (edge-triggered: in, out, read hang-up), and leaves it when it closes.
- Starting an operation makes its system call at once. One that would block (`EAGAIN`, a connect in progress) waits in
  the loop's list; when epoll reports its descriptor, the poll makes the call again. A send that moves part of its
  buffer continues with the rest; it completes with everything or an error. A datagram's reads keep the Linux order:
  only the oldest posted slot's read is made (`receive_queue` in `src/platform/net/linux/datagram.cpp`).
- A connect learns its result from `connect()` itself: `0` (or `EISCONN`) once connected, `EALREADY` while the
  handshake runs, the socket's error when it failed. An early readiness report costs one call, never a wrong result.
- Files: `pread`/`pwrite` on the loop's thread when the operation starts. The app's own storage answers from the page
  cache or the flash at once; there is no helper thread and nothing to cancel.

## Rules

- One completion per operation, however it ends. Closing a connection or datagram bumps its generation (its
  completions read as stale) and finishes each waiting operation of its descriptor as cancelled
  (`ERROR_OPERATION_ABORTED`) before the descriptor closes. Operations that already finished stay in the ready list.
- Buffers and the owner stay alive until the `*_pending` flag clears, as on Windows and Linux.

## Tests

`tests/platform/net/network_loop.cpp` is the contract of all three systems: streams, a send of 32 MB cancelled on close,
a refused connect and one that nothing answers (3 s), datagrams in slot order with truncation and empty datagrams, name
lookups and their cancel, signals from another thread, files, a 3 MB send and 140 connections with 280 requests queued
at once. `tools\build.cmd -Android -Test` builds it as `MaiCordNetworkLoopTests` and runs it over adb
(CONTRIBUTING.md, Android).
