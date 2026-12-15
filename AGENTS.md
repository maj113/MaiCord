# Working on MaiCord

Rules for agents and contributors. [CONTRIBUTING.md](CONTRIBUTING.md) has the detail (build, toolchain, test fakes, environment
overrides, per-system seams); each area's design notes are in the `README.md` beside its code.

## Build and test

`tools\build.cmd` (Windows) and `tools/build.sh` (Linux; WSL: `wsl -d Ubuntu-Preview --cd <checkout> -- sh tools/build.sh ...`)
run the build tool (`zap-build` of the pinned Zap toolchain, rules in `rules/`). Both take these options, in either spelling (`-Test` or `--test`):

|Option||
|---|---|
|`-Test`|also build and run the suite|
|`-TestNames a,b`|only these tests; links the client only if one uses it|
|`-SkipClient`|quick test-only run: no client build; tests use the client already built (without one, those tests do not run)|
|`-KeepIntermediates`|keep objects and `compile_commands.json`|
|`-LlvmBin DIR`|another LLVM (default: the Zap pin in `tools/llvm_toolchain.json`, which the first run fetches)|
|`-TestTimeoutScale N`|multiply every test timeout (Windows: also the 20 s suite deadline, unless `-TestDeadlineSeconds` sets it)|
|`-System linux`|on Windows: build the Linux client (with `-Test` also its tests) into `..\MaiCord-build\Linux`; the cases run in WSL in one `wsl.exe` call of the toolchain's `zap-build-linux` (`MAICORD_WSL_DISTRO`, else the default distribution), which needs python3 and, for the plugin_compile cases, the pinned LLVM in `~/.cache/maicord-toolchain` (`tools/build.sh` fetches it). No build runs in WSL.|

- Windows builds only into the sibling `..\MaiCord-build\Release` (`Android` and `Linux` beside it for `-Android` and
  `-System linux`): no other build trees, staging copies, QA directories or archives; delete unwanted output. A
  `MaiCord.exe` that runs from it is never replaced (`-Test` then uses it as with `-SkipClient`); never close someone's
  running client. `-TestHooks` replaces the shipping client there.
- Linux builds into `~/mc-build` on ext4, never under `/mnt` (`MAICORD_LINUX_SOURCE`/`MAICORD_LINUX_BUILD` select others; use
  your own on a shared machine). A checkout on a Windows mount is copied to `~/mc` first.
- Runs on one build directory wait for each other (Windows: a mutex named after it; Linux: `.lock` beside it); test runs wait
  machine-wide (`Local\MaiCordTestRun`, `~/.maicord-linux-test.lock`), and the 20 s check starts after that wait.
- A run leaves only the client, its runtime assets and the tool's state (in `tree`). With `-KeepIntermediates` a run
  compiles only what changed; finish with a normal run.
- Every link audits the client (`tools/audit_image.py`). Linux `--test` and Windows `-TestHooks` builds define
  `MAICORD_TEST_HOOKS`: ship, package and measure size only from builds without them.
- CI builds with `MAICORD_REQUIRE_DEFLATE_CACHE=1`. After changing a shader, icon, flag or emoji table, the settings
  catalog, the permission grid or the built-in commands, build with `MAICORD_UPDATE_DEFLATE_CACHE=1` set (every pack then
  searches its missing streams; Linux GLSL pack: also `tools/build_gles_shader_pack.py`) and commit
  `tools/deflate_cache.txt`; check release candidates with the variable set.
- The suite finishes within 20 s. Tests assert outputs and counts (operations, allocations, bytes), never wall-clock times.
- Tests guard only important or risky contracts:
  - Discord wire bytes, request metadata, session lifetimes, rate limits and challenge handling;
  - cryptography and secret handling;
  - codec conformance (exact lossless and entropy decoding, PSNR floors for visible-only output);
  - persisted formats and migrations;
  - update and signature checks;
  - the platform ABI checks;
  - bugs that shipped.

  Before adding a test, name the regression it catches that no other test catches; layout, glue, styling and
  mechanical code get none. A test that fails on a behaviour-preserving change pins implementation: delete it. A test
  that forces a state shipping code cannot reach goes, together with the guard or seam that only it needs.
- Linux integration runs are `tools/test_*.sh` (CI set: `tools/test_linux_integration.sh`). Validate workflow changes with
  `actionlint` and `zizmor`.
- Work on one system must not change the other's client (`python tools/compare_image.py OLD NEW`).

## Code rules

- Discord API, authentication, Gateway: consult [Userdoccers](https://docs.discord.food/) (MCP `https://docs.discord.food/mcp`:
  `search_docs`, `fetch_page`; pages via the sitemap), Discord's official docs and the local client research. Keep regression
  tests for request metadata, session lifetimes, rate limits and challenge handling.
- Freestanding C++23: no STL, CRT, exceptions or RTTI; use `include/maicord/core`. No unwind tables: no SEH, unhandled-exception
  filters or stack walks through MaiCord frames.
- `-nostdinc`: SDK, C library and compiler declarations (intrinsics too) live in `include/maicord/sys` and `core/win32_*.hpp`
  (Linux: `include/maicord/sys/linux`), declared exactly as the SDK and compiler declare them. Add what you use there; a
  generated conformance unit checks them each build.
- Compiler baseline: Haswell without AVX2 and FMA (`/arch:AVX2` or `-march=haswell`, `-mno-avx2 -mno-fma`); do not change it.
  AVX2 only in hand-written `MAICORD_HASWELL` functions (`include/maicord/sys/simd_haswell.hpp`), FMA only in
  `MAICORD_HASWELL_FMA` ones, with no other path: the minimum processor is Haswell. Each client's entry checks the processor
  first (`maicord/app/shell/processor_check.hpp`); code running before the check returns is `MAICORD_ANY_PROCESSOR`. FMA only
  in visible-only math (next rule), via the fmadd intrinsics, in a function starting with `#pragma clang fp contract(off)` so
  both systems fuse the same operations. AArch64 (Android: Armv8.0-A with NEON, CRC32, AES and PMULL, which the same
  processor check requires; nothing newer without a run-time check) compiles the same code: an intrinsic clang
  builds on an x86 builtin gets its portable twin with x86's exact result in `simd.hpp` or `simd_haswell.hpp`, checked
  against x86 by `tests/core/simd_portable.cpp`; other x86-only code (asm, `__builtin_ia32_*`) stays under
  `#if defined(__x86_64__)` with its portable twin beside it.
- Visible-only output, what is only seen or heard (pixels of blends, blurs, gradients, transitions, antialiasing and shader
  math; lossy decoders: Opus, JPEG, WebP/VP8, video), is held to a PSNR floor against its reference and the same look, not
  bit for bit (`tests/support/psnr.hpp`); Opus float paths to libopus (RFC 8251 `opus_compare` plus a PSNR floor). A change
  that moves it gives the PSNR against the previous output, and turns a bit-exact pin it moves into a floor. Exact stay:
  layout and hit-test geometry (positions, sizes, the clip rectangles that decide what is hit or shown), two paths that
  must agree (measure and draw), SILK, lossless formats (PNG, GIF, lossless WebP) and entropy decoding, protocol and
  request bytes, hashes and keys (another algorithm keeps equal inputs equal and collisions negligible).
- UI colours, radii and spacing come from theme tokens (`include/maicord/ui/theme/tokens.inc`).
- An HLSL shader in `src/render/shaders` and its hand-written GLSL ES 3.10 twin in `src/render/shaders/gles` change in one
  commit; `tools/check_shader_twins.py --stamp <twin>` records the reviewed pair.
- Each client is at most 6,500,000 bytes (Linux stripped); report a change in either. `rules/size_policy.txt` is the one list
  of size-compiled sources.
- Performance and size work needs before/after numbers (`tools/perf/run_perf.ps1`: CPU, wakeups, allocations, memory; the
  client sizes). A change making a measured hot path more than 2% slower does not go in; keep only changes that pay.
- No test-only code in `src`: tests link fakes; a test-only switch goes through `test_hook()` (`core/test_hook.hpp`), and only
  for a contract the list above keeps. User and operator environment overrides are documented in CONTRIBUTING.md.
- Handlers take `WindowEvent`s, never window messages; shared code calls `gpu_*` only and releases with `gpu_release`.
- Never ship Discord-owned assets (icons, sounds, illustrations, fonts) or copied client code; research stays in the
  git-ignored `Analysis/` and `docs/`. Name things by what they do, not after Discord or reverse-engineering artifacts.
- Never log tokens, passwords, signed URLs or message content.

## Linux rules

- One freestanding PIE with its own `_start`, raw syscalls, no CRT. `DT_NEEDED` is `libc.so.6` alone, symbol versions at most
  GLIBC_2.34, and the same bytes run on musl (`tools/retarget_libc.py`); `tools/audit_image.py` enforces it. A new
  libc import must be defined by musl (else weak) and appear in the stubs, `ALLOWED_IMPORTS` and `tools/check_libc_abi.py`'s
  pins.
- Every other library is `dlopen`ed through `core/shared_library.hpp`: absent means unavailable, never a crash. A new `dlopen`ed
  function needs its table entry (no unused ones) and passes `tools/check_dlopen_abi.py <library>` (or
  `tools/check_video_abi.py`).
- Kernel floor 6.1: use its interface unconditionally, no version probes or older-kernel alternatives; newer interfaces only
  for a real win, naming the kernel. File-system gaps (RENAME_NOREPLACE) are not kernel versions. The network loop is io_uring
  only: without it the client exits at startup naming the cause (containers need `--security-opt seccomp=unconfined`).
- Shared code reaches the system only through the seams (`include/maicord/os`, `platform`, `gpu/api.hpp`,
  `core/{virtual_memory,heap,data_path,module,resource,time,shared_library}.hpp`). Where systems differ, the Windows branch stays
  under `#if defined(_WIN32)` with the Linux one beside it. The Win32 value vocabulary (`Interlocked*`, SRW locks,
  `LONG`/`DWORD`/`HANDLE`, `WAIT_*`, `ERROR_*`) stays in shared code; behaviour has neutral names.
- Shown text naming the system goes through `MAICORD_OS_TEXT("Windows ...", "your desktop ...")`;
  `tools/check_linux_ui_text.py` fails when shown text names Windows on Linux.
- Each Linux test gets private `XDG_DATA_HOME`, `XDG_STATE_HOME`, `XDG_CACHE_HOME` and `MAICORD_SECRET_SERVICE=off`; opt-in
  integration tests need their script.
- The client identity is the host platform's official desktop client (`client_user_agent.hpp`); bump the Linux constants and
  `tests/app/account/client_identity.cpp` together. Android's is the official Android client (the `__ANDROID__` branch of
  the same header, its wire format JSON over zstd-stream); bump it with `tests/app/account/client_identity_android.cpp`.
- Packaging: application id `io.github.maj113.MaiCord`. `packaging/nfpm/nfpm.yaml` is the source of the dependency lists the
  other recipes repeat (`packaging/check_recipes.py`); `packaging/check.sh` and `check_artifacts.sh` are the gates. Only the
  tarball install (it carries `.maicord-portable`) and the glibc AppImage self-update; musl installs never do. Never write or
  submit a Flathub manifest (its policy refuses AI-generated manifests and AI-opened submissions).

## Build files and commits

- `rules/build.txt` describes the rules and includes the others: libraries both systems build are in `libraries.txt`
  (`windows:`/`linux:` prefixes mark one-system entries), the others in `windows.txt`, `linux.txt` and `android.txt`;
  `src/app` and `src/ui` build for both.
- When a change breaks a test, decide which one is wrong: fix the code if the test guards a kept contract, delete the test
  if it pins implementation. Register tests in `rules/tests.txt` (Windows) and `rules/linux_tests.txt` (Linux). A test on
  the headless window lists `maicord_window_null` before `maicord_platform`.
- Imperative subject lines, one topic per commit.
