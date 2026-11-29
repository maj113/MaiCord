# Clear URLs

Removes tracking parameters (`utm_*`, `fbclid`, `gclid` and other common ones)
from the links in messages you send, and from edits of your messages.

| Setting | Type | Default |
|---|---|---|
| Also clean edited messages (`on_edit`) | Toggle | on |
| Extra parameters to remove (`extra`) | Text list, one name per line; a trailing `*` matches by prefix | empty |

Permissions: `message_send`, implied by its `pre_send` and `pre_edit` hooks.

`plugin.cpp` is the whole plugin: a settings schema, two hooks and the
descriptor, written with `maicord/sdk/plugin.hpp` (ABI 6). The DLL it builds
(a shared object on Linux)
has no entry point, no TLS, no imports and one export, `maicord_plugin_v6`, a
`const` descriptor, so loading it runs none of its code.

## Building

Inside the MaiCord repository, `cmake/test_registry.cmake` builds it and the other samples with the
`maicord_plugin` helper from `cmake/test_support.cmake` (a DLL on Windows, a shared object on Linux).
On its own, `maicord-plugin build` builds it; the compiler and linker commands it runs, for both
systems, are in `include/maicord/sdk/README.md` ("A plugin in C++" and "On Linux").

`MC_RUNTIME` makes `plugin.hpp` define the few compiler helpers a CRT would
otherwise provide (`memcpy`, `memset`, `memmove`, `memcmp`, and on Windows
`__chkstk`, `_fltused`); define it in exactly one translation unit.
