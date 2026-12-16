# Tools

Every script documents its options in its header or `--help`. [CONTRIBUTING.md](../CONTRIBUTING.md#building-and-testing)
describes the build and test runs. [`perf/`](perf/README.md) and [`release/`](release/README.md) have their own READMEs.

| Tools | Use |
| --- | --- |
| `build.cmd`, `build.sh` | The build: the entry points, which run the pinned toolchain's build tool `zap-build` on `../rules` (options in [AGENTS.md](../AGENTS.md#build-and-test)) |
| `pack_apk.java` | The APK that the Android build (`build.cmd -Android`) packs and signs ([CONTRIBUTING.md](../CONTRIBUTING.md#android)) |
| `check_android_apk.py APK`, `check_android_abi.py [--ndk DIR]`, `check_jni_natives.py` | The APK's budget and layout and the Android declarations against the NDK's headers (CI), and the Java natives that must wake the loop (the source rules) |
| `android_startup_trace.cpp`, `android_startup_order.py` | Write `rules/android_startup.order` from a trace of an Android start (`--option startup_trace`) |
| `llvm_toolchain.json` | The pinned toolchain ([below](#the-zap-toolchain)) |
| The scripts that `../rules` runs | Generated inputs: packed data (`pack_*.py`, `optimal_deflate.py`, `deflate_cache.txt`, `embed_fixture.py`), the shader packs, the icon pack, regional flags, the emoji catalog and Wayland bindings |
| `test_deflate_cache_writers.py` | A registered test: builds that update `deflate_cache.txt` at the same time keep each other's streams |
| `audit_image.py [--no-test-hooks] [--processor-entry-map MAP]` | The PE and ELF audit that every client link runs |
| `check_processor_entry.py` | The audit's check that the client runs only first x86-64 instructions until its processor check decides; alone, its self-test |
| `check_source_rules.py` | The source rules that every client link runs: shader twins, constant buffers, the example theme |
| `check_libc_abi.py`, `check_video_abi.py`, `check_dlopen_abi.py {openssl,pulse,speechd,fido2,pipewire}` | Compare the libc pins and the `dlopen` tables with the installed `-dev` headers (CI) |
| `check_linux_ui_text.py` | Fails when the Linux client's text names Windows (a registered test) |
| `retarget_libc.py --libc musl IN OUT` | The musl form of a Linux image (`src/core/linux/README.md`) |
| `compare_image.py OLD NEW` | Compares two builds, PE or ELF, section by section (the build identity ignored): work on one system must not change the other's client |
| `update_gpu_goldens.py` | Renews `tests/gpu/golden` from Direct3D 11 after a shader or scene change |
| `generate_opus_decoder_references.py`, `opus_reference_decode.c` | Renews libopus's decode that `maicord_opus_decoder_vectors` compares with (`tests/fixtures/opus_decoder_vectors/references.bin`) |
| `generate_aac_fixtures.py [--fdk-aac-enc PATH] [CASE ...]` | Renews the AAC-LC and HE-AAC fixtures and libavcodec's decode that `maicord_aac` compares with (`tests/fixtures/aac`; PyAV, and FDK's `aac-enc` for HE-AAC) |
| `linux_memory_report.py PID` | Splits a running Linux client's resident memory by mapping |
| `linux_portable_tests.py`, `linux_portable_tests.txt` | The portable test set that CI runs in distribution containers |
| `maicord-plugin/` | The plugin and effect tool for plugin authors ([SDK](../include/maicord/sdk/README.md)) |
| `glsl_translate.py`, `fetch_linux_shader_toolchain.py`, `linux_shader_toolchain.json`, `shadertool/` | HLSL to GLSL for the Linux section of a plugin effect (`maicord-plugin effect build --glsl`) |
| `fake_discord_server.py`, `fake_discord_world.py`, `run_fake_server_client.ps1`, `test_go_live_loopback.py` | A fake Discord ([below](#the-fake-discord-server)), its Windows runner and the Go Live loopback test's driver |
| `test_*.sh`, `client_flow.py`, `sway_test.sh`, `qa_common.sh`, `dbus_test_bus.sh`, `wayland_pointer.py` | The Linux integration runs ([below](#linux-integration-runs)) |
| `analysis/` | The CodeQL gate of `.github/workflows/analysis.yml` |

## The Zap toolchain

Local builds and CI (`.github/actions/setup-toolchain`) fetch the [Zap](https://github.com/maj113/zap/releases)
release pinned in `llvm_toolchain.json` through `build.cmd` / `build.sh` (curl and tar). They check the pinned SHA-256
and keep the toolchain in `%LOCALAPPDATA%\MaiCord-toolchain\<tag>` / `~/.cache/maicord-toolchain/<tag>`
(`MAICORD_TOOLCHAIN_CACHE`, else `$XDG_CACHE_HOME/maicord-toolchain`): `rules/build.txt`'s `project MaiCord` names these
for the build tool. CI caches it per system, keyed by the hash of `llvm_toolchain.json`. The build compiles with clang's
GNU-style driver on both systems.

Each Zap toolchain release of `maj113/zap` (`.github/workflows/zap-release.yml` there) must provide:

- a tag `zap-YYYY.MM.DD` or `zap-YYYY.MM.DD.N`;
- the asset `zap-x86_64-windows.zip`, whose root is the toolchain directory: `bin\clang.exe`, `bin\lld-link.exe`,
  `bin\llvm-ar.exe`, `bin\zap-build.exe` (the build tool, which `build.cmd` runs) and `bin\zap-build-linux` (its Linux
  build, which runs the cases of `-System linux -Test` in WSL), and clang's resource headers in
  `lib\clang\<major>\include`. The zip carries each program once: `build.cmd` adds `bin\clang++.exe` (of `clang.exe`)
  and `bin\ld.lld.exe` (of `lld-link.exe`) as hard links when it fetches the toolchain. The executables import only
  ntdll and kernel32, so no redistributable is needed;
- the asset `zap-x86_64-linux.tar.xz`, whose root is the toolchain directory too: `bin/clang`, `bin/clang++`,
  `bin/ld.lld`, `bin/llvm-ar` and `bin/zap-build` (the build tool, which `build.sh` runs; built on Ubuntu 24.04), and
  clang's resource headers in `lib/clang/<major>/include` (the ABI checks compile the system's headers with them);
- the `.sha256` of each asset, the archive's hex SHA-256.

To move to a new release, set `tag`, `sha256` and `linux.sha256` in `llvm_toolchain.json`.

The fork's code generation options are in `../rules/build.txt` (the `fork` tag): the pinned release gets them, another
LLVM (`-LlvmBin`) builds without them, so a stock LLVM builds a bigger client instead of failing.

Windows has no developer shell: the build tool finds the `.vsconfig` components where VsDevCmd would. It puts the
toolchain first on `PATH`, then the newest Windows SDK's `bin\<version>\x64` (`rc`, `mt`, `fxc`). It sets `LIB` to the
SDK's import libraries and `INCLUDE` to its headers and the MSVC toolset's C and C++ headers; no unit of the build
compiles against them.

## Linux integration runs

The scripts run on headless sway with private buses, profiles and servers, and never touch the user's session.
`sh build.sh --install integration` installs what they need on Debian and Ubuntu. `test_linux_integration.sh` is the
CI set: `test_wayland_window.sh`, `test_gpu_surface.sh`, `test_client_wayland.sh`, `test_atspi.sh`, `test_dbus.sh`,
`test_pulse_audio.sh` and `test_speechd.sh`. `test_linux_distros.sh` runs the portable tests in distribution containers (CI).

The other scripts drive opt-in tests or run by hand:

- `test_capture_pipewire.sh`, `test_pulse_stall.sh` and `test_dbus_real.sh` run against a private PipeWire, a PulseAudio
  that stalls, and the real portal and keyring.
- `test_discord_wayland.sh` runs the client signed in against the fake Discord, in a private user, network and mount
  namespace. The scripts built on it are opt-in test cases (`MAICORD_FAKE_DISCORD_INTEGRATION=1`).
- `client_flow.py` drives the client with clicks, typing (`wtype`), scroll and screenshots. Its `shot:` step re-applies the
  output scale first: headless sway scans a full-screen window out directly, and a bare `grim` then shows a stale frame.
  `keys:A,B,...` sends several keys from one virtual keyboard, because each new keyboard moves the focus and closes a menu.

## The fake Discord server

`fake_discord_server.py` serves REST and the user gateway over TLS with no account; its docstring is the reference. Sign in
with any e-mail and password. The account routes take the password `hunter2`, the authenticator code `123456` and the
verification code `424242`. The server answers only what the client reads: an unknown request is 404 and logged.

| Variable | Effect |
| --- | --- |
| `MAICORD_FAKE_WORLD=DIR` | A fuller made-up world in place of the QA guild (`fake_discord_world.py`); `MAICORD_FAKE_WORLD_NOW=MS` pins its clock |
| `MAICORD_FAKE_EXTRA_MESSAGES=FILE` | More seeded messages (format in `test_discord_wayland.sh`'s header) |
| `MAICORD_FAKE_GUILD_FEATURES=A,B` | The guild's features (`GUILD_TAGS` by default) |
| `MAICORD_FAKE_AUTOMATION_EXTERNAL=1` | Another moderator changes the webhook, integration, command permission and AutoMod lists |
| `MAICORD_FAKE_PROFILE_TRAITS=JSON` | The guild profile's traits |
| `MAICORD_FAKE_GAME_FRIEND=1`, `MAICORD_FAKE_MESSAGE_REQUEST=1` | The other user is a friend playing a game; a stranger's DM waits as a message request |
| `MAICORD_FAKE_SERVER_HUB=1` or `empty` | A published Server Hub and a Boost Goal (header of `fake_discord_server.py`); `empty` answers the hub with 404 |
| `MAICORD_FAKE_NITRO=1`, `MAICORD_FAKE_ROLE=1` | The account has Nitro; the guild has the "QA Role" |
| `MAICORD_FAKE_QUIET=1` | The guild has "quiet", a text channel without a topic (the voice and stage rows move down a row) |
| `MAICORD_FAKE_STREAM_CODEC` | The Go Live codec |

On Linux `test_discord_wayland.sh` points the client at the server with a private hosts file and `SSL_CERT_FILE`. On Windows
a client built with `build.cmd -TestHooks` takes two switches instead (`include/maicord/platform/net/test_server.hpp`):

- `MAICORD_TEST_SERVER=127.0.0.1:PORT` answers every name lookup with that address and port.
- `MAICORD_TEST_CA_FILE=cert.pem` trusts only the certificates in that file, through a private chain engine. The system and
  user stores do not change. The certificate must cover `discord.com`, `gateway.discord.gg`, `cdn.discordapp.com` and
  `media.discordapp.net`.

A hooks client with only one of the switches, a value that does not parse or a CA file it cannot use exits at startup (status
3, reason in the log, component `test_hooks`), before any network access. `run_fake_server_client.ps1` does all of this on
Windows (CONTRIBUTING.md).
