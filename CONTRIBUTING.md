# Contributing to MaiCord

MaiCord is a small, opinionated codebase; these notes keep changes easy to review and the client small and fast.
[AGENTS.md](AGENTS.md) is the one-page rule sheet: read it first. This guide has the procedures behind it, and each area's
design notes are in the `README.md` beside its code ([Per-system seams](#per-system-seams) lists them).

## Before you start

- For anything larger than a bug fix, open an issue first so the approach can be agreed before you write the code. The issue
  forms cover bugs, missing Discord features and performance problems.
- Contributions must not include Discord-owned assets (images, sounds, fonts) or copied client code or bundles; see the
  [disclaimer](README.md#disclaimer). Research notes, captures and client bundles stay on your machine: `Analysis/` and
  `docs/` are git-ignored for this reason.

## Building and testing

One command per system builds the client, audits it and, with `-Test`, builds and runs the test suite:

```bat
tools\build.cmd -Test
```

```sh
sh tools/build.sh --test
```

Both run the build tool (`bin\zap-build.exe` / `bin/zap-build` of the pinned Zap toolchain, with the rules in `rules/`) and
take the same options, in either spelling (`-Test` or `--test`, `-TestNames a,b` or `--test-names a,b`):
[AGENTS.md](AGENTS.md#build-and-test) has the table and the rules of a
run. The others: `-NoUpdater`, `-TestHooks`, `-ExcludeTestLabels a,b`, `-ExcludeTestNames a,b`, `-TestShard core|app`
(Linux CI), `-TestDeadlineSeconds N`, `-ClientWaitSeconds N` (with `-SkipClient`: wait for a client that CI copies in),
`-ProbeCaptureDirectory DIR`, the [`tools/perf`](tools/perf/README.md) probes (`-PerfProbe`, `-StartupProbe`) and
`-Android`. [tools/README.md](tools/README.md) lists every tool.

A run with `-TestNames` links and audits the client only when a named test uses it (`CLIENT` in the rules' `test`
statement), and says so when it does not. A `-KeepIntermediates` run compiles only what changed; an object that compiles
to the same bytes keeps its time, so nothing that reads it runs again.

A full `-Test` run starts each test once every test program is built, while the client's link (most of the run) still
goes on, and runs the tests that use the client after it. `-Test -SkipClient` is the quick test-only run: it builds
neither the client nor its objects and needs no client in the build directory; without one, the tests that use the
client do not run (it names them), and naming one of them with `-TestNames` is an error.

### Windows

- [Building from source](README.md#building-from-source) lists what to install: two Build Tools components (import
  `.vsconfig`; no IDE and no developer shell) and Python. The first run fetches the pinned toolchain (curl and tar, which
  Windows has), which ships the build tool.
- Close MaiCord before rebuilding. The tool never replaces a `MaiCord.exe` that runs from the build directory
  (`..\MaiCord-build\Release`): a `-Test` run then uses it as with `-SkipClient`, any other run stops.
- A local build numbers itself from git as CI numbers master builds
  ([client configuration](tools/release/README.md#client-configuration)), so the updater never offers it an older build, and
  nothing is installed until you choose **Restart to update**. `-NoUpdater` builds a client that never checks for or downloads
  releases, to test against your normal profile.

### Linux

- [Building from source](README.md#building-from-source) lists what to install; `sh tools/build.sh --install` does it on
  Debian and Ubuntu (`--install tests` adds what the suite uses, `--install integration` what the integration scripts use).
- Older hosts (Ubuntu 22.04, Debian 12) build with a stock LLVM, as distribution packages do:
  `MAICORD_LLVM_MAJOR=23 sh tools/build.sh --llvm-bin /usr/lib/llvm-23/bin` (apt.llvm.org's clang 23).
- The build directory is `~/mc-build` (`MAICORD_LINUX_BUILD`); a checkout on a Windows or network mount is rsynced to `~/mc`
  (`MAICORD_LINUX_SOURCE`) first. From Windows, run the script in WSL:
  `wsl -d Ubuntu-Preview --cd <checkout> -- sh tools/build.sh --test`.

### Android

`tools\build.cmd -Android` builds `libmaicord.so` for arm64-v8a (Android 13, API 33) into `..\MaiCord-build\Android`
(target names build other targets, such as `MaiCordCryptoTests`). It needs an LLVM with the AArch64 target and ld.lld
(`-LlvmBin DIR` or `MAICORD_LLVM_BIN`; the pinned Zap release has both). No NDK sysroot is linked: the image links
against stub libraries made from `src/core/android/imports.txt`, and
`python tools/check_android_abi.py [--ndk DIR]` compares MaiCord's declarations of those imports, the AArch64 system
call numbers, the kernel constants and the shared structures with the NDK's headers.

`-Test` also builds the Android tests (`rules/android.txt`) and runs each over adb on the device or emulator it reaches
(`ANDROID_SERIAL` picks one), in `/data/local/tmp/maicord-tests`. A test executable starts at
`tests/support/test_start_android.cpp`: Bionic's linker has already run libc's constructors. The image of such a build
has the test hooks; the next build without `-Test` builds it again. On the API 37 x86_64 emulator image (`mc37`) the
arm64 tests run under translation.

The same run packs `MaiCord.apk` beside the image: the manifest and resources of `android/` (aapt2), the adapter's
`classes.dex` (`android/java`, javac and d8) and the image stored and 16 KiB aligned, written and signed with scheme v2
by `tools/pack_apk.java` with a debug key made once in `..\MaiCord-build\Android\apk`. The APK trusts the system's
certificate authorities alone: a `networkSecurityConfig`, `<trust-anchors>` or `<certificates>` in `android/` stops the
run. It needs the Android SDK (`ANDROID_HOME`, else `C:\Android`: build-tools and `platforms\android-36`) and a JDK on
PATH. Its `versionName` is the build's version and its `versionCode` the updater's number of it
(`MAICORD_UPDATE_VERSION`, else the checkout's tags, as on the desktop:
[`tools/release/README.md`](tools/release/README.md)), so a newer build installs over an older one.
`python tools/check_android_apk.py APK` checks the budget (8,000,000 bytes), the library's data at 16 KiB with
everything else in the gap before it, and its one initializer; CI runs it with the ABI check. A release is signed
with the release key by `tools/release/sign_android.ps1`, never with the debug key. `adb install -r
..\MaiCord-build\Android\MaiCord.apk` puts it on a device or
the emulator. The client's start and loop on Android are in [`src/app/android`](src/app/android/README.md), the window
backend in [`src/platform/window/android`](src/platform/window/android/README.md).

### Toolchain

Both systems build with the [Zap](https://github.com/maj113/zap/releases) release (an LLVM 24 fork) pinned in
`tools/llvm_toolchain.json`. The first run of `tools\build.cmd` or `tools/build.sh` downloads and checks it, and CI caches
the same pin. Another LLVM: `-LlvmBin DIR` or `MAICORD_LLVM_BIN`, and on Linux `MAICORD_LLVM_MAJOR` for a major other than
24. A stock LLVM builds a bigger client. [tools/README.md](tools/README.md#the-llvm-toolchain) has the cache, the contents
of a toolchain release and a new pin.

### Test hooks and the fake Discord

- A test-only environment switch calls `test_hook()` (`include/maicord/core/test_hook.hpp`), never `environment_get()`: a
  shipped client compiles it away. `--test` on Linux and `-TestHooks` on Windows define `MAICORD_TEST_HOOKS`; such an image
  carries a marker string that `tools/audit_image.py --no-test-hooks` rejects (run when a client without hooks links, and by
  `packaging/build_tarball.py`). Ship, package and measure size only from a build without them.
- `tools\build.cmd -TestHooks` builds the Windows client alone with the hooks, in place of the shipping client.
  `tools\run_fake_server_client.ps1 [-Executable PATH] [-World DIR]` runs it against `tools/fake_discord_server.py` with a
  private profile and no account (sign in with any e-mail and password; `-Stop` ends both; redirect its output to a file, not
  a pipe). On Linux `tools/test_discord_wayland.sh --binary <client> STEP...` does the same on headless sway.
  [tools/README.md](tools/README.md#the-fake-discord-server) has the server's variables and the two Windows switches.

### Environment overrides

Overrides a user or an operator may want are not hooks: every build reads them, and they are documented here.

| Variable | System | Effect |
| --- | --- | --- |
| `MAICORD_LIBRARY_PATH` | Linux | Directories searched before the loader's own for every `dlopen`ed library (unusual installs, NixOS) |
| `MAICORD_VAAPI=off`, `MAICORD_VAAPI_DEVICE=/dev/dri/renderD128` | Linux | Disable VA-API hardware decode; pick the render node |
| `MAICORD_SECRET_SERVICE=off` | Linux | Keep the master key in the 0600 key file instead of the Secret Service |
| `MAICORD_NOTIFICATION_BACKEND=portal\|direct` | Linux | Force the notification route |
| `MAICORD_PLUGIN_DEV`, `MAICORD_EFFECT_DEV` | both | Developer Mode folders |
| `MAICORD_FPS_TITLE=1` | both | Frame rate in the window title |
| `MAICORD_OPUS_VECTORS=DIR` | both | Runs `maicord_opus_conformance` (else skipped): `DIR` is `opus_newvectors` from [opus_testvectors-rfc8251.tar.gz](https://opus-codec.org/docs/opus_testvectors-rfc8251.tar.gz). Run it for every change to the Opus decoder: `-Test -TestNames maicord_opus_conformance` (`--test --test-names` on Linux) |

### Linux integration runs

Tests that need an environment the suite cannot assume (a compositor, a sound server, namespaces) are registered disabled and
run through their script, which sets the opt-in variable at configure time (`MAICORD_WAYLAND_INTEGRATION`,
`MAICORD_PULSE_INTEGRATION`, `MAICORD_SPEECHD_INTEGRATION`, `MAICORD_FAKE_DISCORD_INTEGRATION`); status 77 is a skip.
Such a test, and any other opt-in test run by name (`maicord_opus_conformance`), has the label `integration`: it keeps
its own `TIMEOUT`, where every other test stops at 20 s (`-TestTimeoutScale` multiplies both).
`tools/test_linux_integration.sh` runs the CI set; [tools/README.md](tools/README.md#linux-integration-runs) lists the others.

### CI

`.github/workflows/ci.yml` builds, audits and tests the client on Windows (`client`, `tests`) and Linux (`linux-client`,
`linux-tests`). The Linux jobs also run the ABI checks against the installed headers (`tools/check_*_abi.py`),
`packaging/check.sh` and `tools/test_linux_integration.sh` (reported, not failing, until the repository variable
`MAICORD_LINUX_INTEGRATION_BLOCKING` is `true`); `distros` runs the portable tests in glibc and musl distribution containers
(`tools/test_linux_distros.sh --list`).

- To reproduce a distribution in WSL: build with `sh tools/build.sh --test --keep-intermediates`, install podman, run
  `sudo mount --make-rshared /`, then `tools/test_linux_distros.sh --build ~/mc-build debian-12`.
- A test that belongs in the portable set is added to `tools/linux_portable_tests.txt`. It must hold on any host: no
  installed-package assumptions, no `MAICORD_TEST_FONT_SET`, skips return 77.
- Validate workflow changes with `actionlint` and `zizmor`, at the versions `workflow-lint.yml` pins (it runs both on every
  change under `.github`). Keep actions pinned by SHA, permissions minimal and concurrency as it is.
- Jobs use the Python of the hosted images (`windows-2025`, `ubuntu-24.04`). Do not add `actions/setup-python` or pip
  packages to a job that builds or ships.

## Build files

`rules/build.txt` describes the rules that the build tool reads (statements, tags, patterns), names the project for it
(`project MaiCord`: the build directory, the toolchain cache, the `MAICORD_` variables, the locks and the test entry
symbols) and includes the others:

| File | Contents |
| --- | --- |
| `build.txt` | The compiler and linker contract, the optimisation tiers and the order of the other files |
| `generated.txt` | Generated inputs: the packed UI data (`tools/pack_*.py`), the Windows shaders and sounds, the GLSL shader pack (Linux and Android) and the Wayland bindings |
| `libraries.txt`, `windows.txt`, `linux.txt`, `android.txt` | The static libraries the clients share (a source prefixed `windows:`, `linux:`, `android:` or `linux,android:` belongs to those systems only) and those one system builds, with that system's client |
| `client.txt` | The Windows client, its updater identity, the image audit, the source rules (`tools/check_source_rules.py`), and the licenses and fonts beside the executable |
| `size_policy.txt` | The one list of size-compiled sources, Windows and Linux paths side by side (Android takes the Linux policy) |
| `tests.txt`, `linux_tests.txt` | Every test program and case of each system |

- Source order in the library statements is the archive member order: append new files instead of re-sorting the lists.
- **Size.** `size_policy.txt` sets the optimisation level per source: on Linux a new `src/app` unit is size-compiled by
  default, and any other new `src` unit compiles `-Os` instead of `-O2` unless that file's list of hot code names it. A unit
  goes on that list only for a measurement (instructions and best-of-five wall time at both levels) that shows `-Os` more than
  2% slower; record the method and the numbers in the file.

### Registering tests

```
program MaiCordFooTests TEST tests/ foo
    ENTRY maicord_foo_tests_entry LIBS maicord_core kernel32
test MaiCordFooTests TIMEOUT 10 CASE maicord_foo
```

- A test is a `program ... TEST` statement and one `test` statement per set of cases in `rules/tests.txt` (Windows) and
  `rules/linux_tests.txt` (Linux). A test keeps one name, labels and sources on every system it runs on; a platform
  difference inside one is an `#if` in the test. A test of code one system builds, or a fixture that calls Windows API
  directly (BCrypt, Winsock, GDI, UI Automation, the registry, a real window), is in that system's file alone.
- `test` takes `TIMEOUT s`, `SKIP status`, `LOCK name`, `LABELS ...`, `ENV NAME=value...`, `DEPENDS target...`, `CLIENT`
  (the case uses the client), `DISABLED VARIABLE` (it runs only when the variable is set) and then `CASE name argument...`
  for each case.
- Tests link non-LTO copies of the shipping libraries (`TEST`): list a library in `LIBS`, the whole link line in order.
  On Windows `tests/` sources compile at `-O1` but for the pixel-heavy ones the end of `rules/tests.txt` lists (code from
  `src/` keeps its shipping `-O3`; Linux compiles both at `-O2`). The `src/` sources the client compiles for size (`-Oz`,
  `rules/size_policy.txt`) compile at `-O0` in the tests.
- Small tests share a program: a `bundle` statement lists the members' sources, libraries and include directories (add
  what a new member needs there), and each case runs its own entry symbol (`test BUNDLE ENTRY symbol CASE ...`), so a
  bundled test must not define symbols another member or library defines.
- Application and UI fixtures that need no Win32 window run on Linux over the headless window;
  `tests/support/win32_test_compat.hpp` supplies the few Win32 file, console and process calls shared tests make, for tests
  only.
- Tests live in `tests/<module>/<folder>/`, mirroring the code under test, with shared helpers in `tests/support/` and data in
  `tests/fixtures/`. A test or probe too large for one file is split beside itself into `<stem>_<part>.cpp` files that share a
  private `<stem>_internal.hpp`; the core suite's cases live in the `core_*.cpp` parts listed in
  `tests/core_test_cases.inc`, with the expectation sink in `tests/test_main.cpp`.

## Project layout

```
include/maicord/   public headers; each module's folders mirror its src/ folders (sdk/: the plugin API, sys/: the Win32
                   and Linux system declarations, os/ and gpu/: the per-system seams)
src/app/           the client by feature: shell (window, input, startup), chat, voice, account, guild, media, settings,
                   gateway, net, plugins, store, packages (theme, effect and link install), update, ..., and each
                   system's entry (windows, linux)
src/core/          freestanding runtime: memory, strings, JSON, containers, the log
src/model/         chat state: chat, guild, user, voice, notifications
src/protocol/      Discord wire formats: gateway, http, auth, encoding, messages, voice, ...
src/ui/            framework (core, layout, kit, widgets, controls, theme, text) and scenes by feature
src/render/        renderer: d3d11, text, media atlases, effects, shaders
src/gpu/           GPU backends: d3d11 (Windows), gles (Linux)
src/os/            Linux system layer behind include/maicord/os
src/text/          text engine: unicode, opentype, fonts, shaping, scripts, layout
src/media/         decoders: image, video, audio, containers, compression
src/platform/      per-system services (table below)
tests/             unit tests mirroring src/, shared support/, fixtures/, generated/ data and integration/ probes
samples/           example plugins and background effects
rules/, config/    build rules; application manifest and resource scripts
tools/             build scripts, PE and ELF audits, QA scripts, perf harness, release scripts, the maicord-plugin tool
packaging/         Linux packages, AppImage, installer and repositories
third_party/       Lucide icons, Wayland protocol XML
assets/            fonts, icons, flags, sounds, the Linux desktop files, the example theme and license notices
```

### Per-system seams

Shared code reaches the system only through these. Interfaces are under `include/maicord`; a linked directory has a README
with the area's design and test notes.

| Seam | Interface | Windows | Linux |
| --- | --- | --- | --- |
| Files, threads, waits, processes, text, paths, local time | `os/*.hpp` | inline forwarders, `os/windows/*.inl` | [`src/os/linux`](src/os/linux/README.md) |
| Memory, app paths, environment, images, resources, clock, libraries | `core/{virtual_memory,heap,data_path,module,resource,time,shared_library}.hpp` | | [`src/core/linux`](src/core/linux/README.md): runtime, libc and ELF contract |
| Sockets, I/O loop | `platform/net` | completion ports | io_uring, [`src/platform/net/linux`](src/platform/net/linux/README.md) |
| Window service | `platform/window/{window,event,key,pump}.hpp` | `src/platform/window/win32`; glue `src/app/windows` | [`src/platform/window/wayland`](src/platform/window/wayland/README.md) ([`third_party/wayland`](third_party/wayland/README.md)); glue `src/app/linux`. Android: [`src/platform/window/android`](src/platform/window/android/README.md), glue `src/app/android` |
| GPU | `gpu/api.hpp` | Direct3D 11, `src/gpu/d3d11` | OpenGL ES 3.1 over EGL, [`src/gpu/gles`](src/gpu/gles/README.md) |
| Client shaders | | HLSL, `src/render/shaders` | GLSL ES 3.10 twins packed with Python, [`src/render/shaders/gles`](src/render/shaders/gles/README.md); only plugin effects use DXC and SPIRV-Cross |
| Renderer, effects, Lottie geometry | [`src/render`](src/render/README.md), shared | | |
| Text input | `ui/text/secure_text_store.hpp` | TSF | text-input-v3, `src/ui/text/linux` |
| Audio, speech | `platform/audio` | WASAPI, SAPI; in-house AAC | [`src/platform/audio`](src/platform/audio/README.md): `pulse`, `speechd`; in-house AAC |
| Video decode | `platform/decode/gpu_stream_decoder.hpp` | DXVA | [`src/platform/decode`](src/platform/decode/README.md): `vaapi`, `software`, `linux`; Android: AMediaCodec, `android` |
| Go Live encode | `platform/encode/gpu_stream_encoder.hpp` | Media Foundation hardware transforms | VA-API, [`src/platform/encode`](src/platform/encode/README.md) |
| Go Live capture | `platform/capture/screen_capture.hpp`, `platform/audio/stream_audio.hpp` | Windows.Graphics.Capture, DXGI Desktop Duplication, WASAPI process loopback | ScreenCast portal and PipeWire, [`src/platform/capture`](src/platform/capture/README.md) |
| Crypto, TLS | `platform/crypto`, `platform/net` | CNG, SChannel; AES-GCM and ChaCha20-Poly1305 in-house | system OpenSSL 3 or 4, `src/platform/crypto/openssl`; AES-GCM in-house. Android: Conscrypt through JNI, [`src/platform/crypto/android`](src/platform/crypto/android/README.md) |
| Desktop: shell open, notifications, spell checker, security keys | `platform/desktop` | | [`src/platform/desktop`](src/platform/desktop/README.md) over the in-house D-Bus client, [`src/platform/dbus`](src/platform/dbus/README.md) |
| Accessibility | | UI Automation, `src/platform/uia` | AT-SPI, [`src/platform/atspi`](src/platform/atspi/README.md) |
| System fonts | `platform/font` | GDI | fontconfig, [`src/platform/font`](src/platform/font/README.md) |
| Time zones, dates | `os/local_time.hpp` | | [`src/platform/time`](src/platform/time/README.md) |
| Plugin loader, catalog | [`src/app/plugins`](src/app/plugins/README.md) | PE | ELF |
| Client entry, identity, updater, OS text | `src/app/shell`, `src/app/update` | `src/app/windows` | [`src/app/linux`](src/app/linux/README.md), `src/app/update/linux` |
| Packaging, release | | [`tools/release`](tools/release/README.md) | [`packaging`](packaging/README.md) |

Android (`rules/android.txt`) builds the Linux sources where they are pure or need only the kernel, and its own
backends beside them: system fonts from `fonts.xml` (`src/platform/font/android`), AAudio (`src/platform/audio/android`),
the clipboard, links and notifications over JNI (`src/platform/desktop/android`), video decode through AMediaCodec
(`src/platform/decode/android`). D-Bus, AT-SPI, fontconfig, PulseAudio, VA-API and PipeWire are not built; a seam that needs
the Java adapter (file picker, capture, speech) reports unavailable.

- A Windows forwarder must compile to the same code as the Win32 call it replaces.
- Shared code never calls `VirtualAlloc` or `HeapAlloc`: page-granular memory is `pages_*`, heap blocks are
  `heap_allocate`/`heap_free`. A worker's entry is `u32 f(void*)`, never `DWORD WINAPI`.
- A failed `os/` call leaves a Win32 code in `thread_last_error()`; `network_last_error()` keeps the Winsock values. File
  sharing is an advisory `flock` on Linux: a test for both systems asserts sharing under `#if defined(_WIN32)`.

## Themes, effects and plugins

[README.md](README.md#themes-effects-and-plugins) says what each kind is. Formats and tools:

- **Themes**: [`assets/themes/README.md`](assets/themes/README.md).
- **Background effects**: [`samples/effects/README.md`](samples/effects/README.md); the runtime is in
  [`src/render/README.md`](src/render/README.md#background-effects).
- **Plugins**: the SDK in [`include/maicord/sdk/README.md`](include/maicord/sdk/README.md), examples in
  [`samples/plugins`](samples/plugins), the loader in [`src/app/plugins/README.md`](src/app/plugins/README.md).
- [`tools/maicord-plugin`](tools/maicord-plugin) creates, builds, checks and packs plugins and builds effects (Python 3.9+;
  no Visual Studio on Windows, clang and ld.lld on Linux). The catalog is the
  [MaiCord-plugins](https://github.com/maj113/MaiCord-plugins) repository; its index is described in
  [`tools/release/README.md`](tools/release/README.md#plugin-catalog).

## Code guidelines

[AGENTS.md](AGENTS.md#code-rules) states every rule in a line; these need more.

- **System declarations.** Everything compiles with `-nostdinc` and without unwind tables. Intrinsics go
  in `include/maicord/sys/simd.hpp` as clang defines them, and the AVX2 ones of `MAICORD_HASWELL` functions in
  `include/maicord/sys/simd_haswell.hpp`; only the conformance units use the SDK headers (`MAICORD_SDK_INCLUDES`). New
  Win32 imports need a reason.
- **Compiler baseline.** Every unit compiles for Haswell without AVX2 and FMA (`/arch:AVX2` or `-march=haswell`, with
  `-mno-avx2 -mno-fma`): BMI1, BMI2, LZCNT, MOVBE and F16C need no attribute, and `__builtin_ctzll` and the like become
  one instruction. AVX2 goes in `MAICORD_HASWELL` functions. The baseline leaves FMA off, as it changes rounding: FMA
  goes in `MAICORD_HASWELL_FMA` functions, through the fmadd intrinsics, in visible-only math (below). The
  processor features come from the processor name, not from `-m` switches, so `MAICORD_ANY_PROCESSOR` removes them all
  from the code that runs before the processor check. The image audit proves that on every link
  (`tools/check_processor_entry.py`).
- **Visible-only output.** What is only seen or heard ([AGENTS.md](AGENTS.md#code-rules) lists it) is compared with
  `psnr_db` (`tests/support/psnr.hpp`, the tests' one PSNR and decibel implementation) against a floor: 48 dB for 8-bit
  pixels against MaiCord's previous output (every sample one level off reaches 48.1 dB), lower only where another GPU or
  decoder is the reference and differs more. Check the floor per picture or frame, so that a defect in one picture
  cannot hide in the mean of many. Bit-exact checks stay for exact output and for two paths that must agree.
- **No unwind tables.** Frame-based exception dispatch stops at the first MaiCord frame, so the tests report crashes from a
  vectored handler and crash-dump stacks through MaiCord code are heuristic. Only the perf probe, which walks stacks
  in-process, configures with `MAICORD_UNWIND_TABLES`.
- **Structs default to zero without initializers.** A struct with any default member initializer, even `= {}`, makes each
  `T x{}` store its fields one by one; without them it is a single fill. Leave zero-valued members bare and value-initialise
  (`T x{}`, `T{}`), and encode a nonzero default so that zero is the default (`hidden` rather than `visible = true`, a
  minus-one count); `T x;` leaves members unset.
- **One implementation means no function table.** A table of function pointers, a hook or a callback struct with one shipped
  implementation costs an indirect call, a load and a null check per use and blocks inlining: call the implementation by
  name. Seams with several implementations (text input targets, upload sources, settings pages, video sinks, the Linux
  decoder tiers) or one per system stay tables, as do the `dlopen`/`GetProcAddress` tables, COM vtables and the plugin ABI.
- **Tests fake at link time.** A test defines the function it fakes and the link takes that definition over the library's. A
  fake replaces a whole source file, so a replaceable function sits in a file of its own and the test lists its fake in
  `SOURCES` (`tests/support/voice_log_sink.cpp` for `src/app/voice/log_record.cpp`). A test that links application code lists
  `tests/support/account_module_fake.cpp` for the account module (`account_module_*`, `app/account/account_module_api.hpp`):
  it refuses every call unless the test sets the entry's hook
  (`g_account_fake.message_ack = fake`; restore it when the case ends). A test of the module itself links the module.
- **Window events.** Shared app and UI code never sees a window message or an `HWND`: the backend hands `WindowEvent`s
  (`platform/window/event.hpp`) to one sink, and the app acts on the window through the `window_*` calls of
  `platform/window/window.hpp`. Pointer, wheel, cursor and context-menu events reach handlers in content pixels; handlers use
  the predicates of `src/app/shell/window_events.hpp` (`input_press`, `input_release`, `input_double`, ...) and the DIP
  conversions of `input.hpp`. What stays Windows-only (UI Automation, tray, single instance) is a function of
  `src/app/windows/platform_window.cpp`, not a case in the dispatcher. Handler tests drive the headless backend through
  `tests/support/window_fixture.hpp` (`maicord_window_null` before `maicord_platform` in `LIBS`); only tests of the Windows
  backend itself and the few that need real window state or a swap chain create windows.
- **GPU.** Shared code never touches `ID3D11*` or `D3D11_*`; the Windows decoders, Windows-only tests and tools, and the DXGI
  error codes `account_media.cpp` maps are the exceptions. A new GPU operation is declared in
  `include/maicord/gpu/api.hpp`, defined inline in `gpu/d3d11/api.inl` and out of line in `src/gpu/gles`; the Windows wrapper
  must compile to the call it replaces (compare per object with the previous commit, not whole executables: LTO moves code).
  A creation call that fills a description runs once per resource and is out of line on both (`src/gpu/d3d11/resources.cpp`).
- **Shaders.** [The twins' README](src/render/shaders/gles/README.md#keeping-a-twin-in-step) has the steps for changing an
  HLSL shader with its GLSL twin. A change that moves the pixels of a shader or of the ui quads, glyph or media scenes
  gives their PSNR against the old PNGs under `tests/gpu/golden` (the tests print it) and renews them from Direct3D 11
  with `tools/update_gpu_goldens.py`; the Linux renders must match them within the tolerances of the scene headers
  (`tests/gpu/*_scene.hpp`, `png_golden.hpp`).
- **Constant buffers.** An HLSL cbuffer keeps the layout its C++ struct has under HLSL packing, and Linux reads the same
  buffer as a std140 uniform block (a `float3` or `uint2` that straddles a register, or a `packoffset` gap, differs). Where
  the two differ, name the bytes with scalars and the gaps with `_unused_` members inside `#if defined(__spirv__)` (the
  spelling the GLSL twin's block copies and plugin effects compile with); `tools/check_cbuffer_layout.py` (every build)
  rejects a divergent cbuffer or a twin block whose members are elsewhere.
- **Logging.** One event is one line: build it with `LogEvent` (`core/log_event.hpp`) and `write` it once, never one
  `log_u64` per value, and keep user names, paths and account ids out of it. The log is `maicord.log` in
  `%LOCALAPPDATA%\MaiCord\logs` or `$XDG_STATE_HOME/maicord/logs` (at 16 MiB it moves to `maicord.previous.log`);
  `core/log.hpp` documents the line format, `src/app/shell/startup_record.hpp` each session's `[start]` record,
  `memory_summary.hpp` the `[memory] summary` line (and Android's per-surface `[memory] gpu` line) and
  `protocol/media/embed_player.hpp` the `[media] playback_quality` line of a YouTube playback start (with Developer
  Mode on, a `playback_format` line for each offered format follows it).
  A `[media] audio_fallback from=opus to=aac` line follows when the client cannot read the WebM file of the Opus
  format and plays the AAC format of the same list.
- **Source layout.** Each module (`app`, `ui`, `render`, `gpu`, `protocol`, `model`, `text`, `media`, `platform`) is split
  into topic folders, and `include/maicord/<module>/<folder>/` mirrors `src/<module>/<folder>/`. Put a new file in the folder
  of its feature; a header private to a module stays beside its sources. File names drop a prefix the folder already states
  (`src/app/chat/messages/send.cpp`, not `application_message_send.cpp`) and, in `src/app`, the `application_` prefix of the
  client-side glue, unless the shorter name would collide in the folder; `account_` (the account module's side of a feature)
  is kept. Symbol names are unaffected.
- Public headers in `include/maicord/` document ownership and failure behavior: keep those comments accurate. Format with the
  repository `.clang-format` and match the file you are editing.

## Pull requests

- Keep each PR to one topic and use imperative commit subjects, for example `ui: fix member list scroll clamp`. Labels are
  added from the changed paths.
- CI must pass ([CI](#ci)).
- Describe what you checked by hand. Mention any EXE, DLL or Linux image size change, and back performance changes with
  before/after numbers from [`tools/perf`](tools/perf/README.md). Include screenshots for UI changes, with personal data and
  server content redacted.
- Don't edit `.github/workflows/release.yml` and the signing tools in the same PR as unrelated changes.

## Licensing

MaiCord is licensed under the [Mozilla Public License 2.0](LICENSE). Contributions are accepted under the same license.
Third-party code must come with its license under `third_party/` or `assets/licenses/`.
