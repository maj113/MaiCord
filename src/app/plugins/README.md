# Native plugin loader

`loader.cpp` loads native plugins. The `_WIN32` half is the PE loader; the `#else` half is the Linux ELF loader: freestanding shared
objects. The descriptor rules (`maicord_plugin_v6`) are shared.

Android builds no plugin runtime: both loaders take x86-64 images only, which an arm64 phone cannot run.
`android/absent.cpp` answers for the runtime as a client with no plugin enabled; the catalog of effects and themes, its
Developer console (`dev_console.cpp`), the host checks of its index (`http.cpp`) and the send and mark read of a
notification's Reply and Mark as read (`pipeline_host.cpp`) stay. Settings has no Plugins page there, and a plugin's
`maicord://install/plugin/...` link is refused.

## Linux loader

- `plugin_directory_open` pins every ancestor with `O_PATH|O_DIRECTORY|O_NOFOLLOW`: owned by root or the user, not writable by
  others unless sticky; the plugins directory the user's alone. A link (Fedora Atomic's `/home`, a link to `var/home`) is
  followed only when root or the user owns it and its directory passed that check, at most 40 in all; its target may not
  contain `.` or `..`. The pin keeps the resolved path.
- `plugin_image_load` opens the leaf relative to the pin with `O_NOFOLLOW` (a regular file of the user that nobody else can write,
  whose `/proc/self/fd` path is the pinned path and name), moves it into a sealed `memfd` with `sendfile`, maps the copy, hashes
  and checks the ELF on that mapping and `dlopen`s `/proc/self/fd/N` of the copy with `RTLD_NOW|RTLD_LOCAL`: what was hashed and
  checked is what runs. The memfd takes no `MFD_EXEC`/`MFD_NOEXEC_SEAL` (Linux 6.3's flags); a system with `vm.memfd_noexec=2`
  refuses plugins. Windows reads the DLL once into memory, hashes and checks those bytes, and `LoadLibraryExW` maps the file the
  open handle keeps from being written; everything after the open and the bytes is one shared path.
- The copy stays open while the plugin is loaded (`PluginImage::sealed_token`): glibc returns an already loaded module for a
  repeated name.
- `image_check` requires: x86-64 `ET_DYN`, no entry, `PT_INTERP` or `PT_TLS`; readable and never W+X loads; a non-executable
  `PT_GNU_STACK`; no `DT_NEEDED`, initializer, finalizer or text relocation; no undefined, TLS or IFUNC symbol; one exported symbol,
  `maicord_plugin_v6`, as data; only `R_X86_64_RELATIVE` relocations.
- `MC_CALL` is empty (System V) and `MC_EXPORT` a default-visibility attribute off Windows. `tools/maicord-plugin build|check|dev|pack
  --target linux` builds and checks a `.so` from the same `plugin.cpp` (`_check_elf` mirrors the loader). A catalog plugin version's
  Linux file is the source member `linux` of `plugin_index.py` (reader 4 lists it as the version's `file`, `files/<sha256>.so`; a
  version without one is not in `index-4.json`).

## Tests

`maicord_plugin_loader_elf` is the policy test (a fixture per defect, symlinks, modes, a renamed pin). `maicord_plugin_abi` checks the
samples' image shape (read from the file's section headers), descriptors and entry points. `maicord_plugin_binding|network|pipeline|ui`
run the Windows runtime tests over `.so` builds (`rules/linux_tests.txt`; the built plugins are in `plugins/` of the build
directory).
`maicord_plugin_compile_*` check the SDK's diagnostics.

The runtime calls the application by name: the `plugin_host_*` functions of `include/maicord/app/plugins/{ui,pipeline,surfaces}.hpp`,
defined by `ui_host.cpp`, `pipeline_host.cpp` and `surface_host.cpp`. A test that links runtime objects links `fake_ui_host.cpp`,
`fake_actions.cpp` (both record what they were asked) and `fake_reader.cpp` (an empty cache) from `tests/app/plugins` instead, or
defines the functions of a side itself (the `test` statements of `rules/tests.txt`).

## Catalog and effects

The official catalog (MaiCord-plugins) lists each effect's interface 4 package for the Linux client in `index-4.json`
(`kCatalogIndexFile` in `catalog_index.hpp`; `index-3.json` on Windows keeps the DXBC packages; `tools/release/plugin_index.py`:
reader level 4, the effect item's source member `universal`, `check_source`, `check_universal`). `maicord_catalog_effects` takes a
signed catalog of `tests/gpu/effects` packages through verify, list, download, parse, install and removal; with
`MAICORD_CATALOG_E2E_DIR` and `MAICORD_CATALOG_E2E_KEY` set it takes the effects of a site the catalog scripts built.
`application_catalog_browse` restores the catalog itself when the account session has not; the Themes page is signed-in only
(`page_allowed`).
