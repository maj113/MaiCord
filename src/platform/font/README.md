# System fonts on Linux

`linux/` replaces the GDI `SystemFontLocator` (`include/maicord/platform/font/system_font_locator.hpp`).

- `libfontconfig.so.1` is opened with `dlopen` for a family, weight and slant (`fontconfig.hpp` lists the functions used). One load
  serves every locator (FcInit and FcFini act on the process's configuration), and it closes 5 s after the last catalog query
  (`system_font_locator_close_due`, called by the Wayland loop's wait): the default families and the first catalog batches of a
  startup or a sign-in parse the configuration once instead of once a batch (4.4 ms each with Ubuntu 24.04's 443 fonts; open, it
  holds about 100 KB of heap and 2.2 MB of clean mapped cache files). With no libfontconfig an in-house scan reads the directories
  of `fonts.conf` (`<dir>`/`<include>`, `FONTCONFIG_FILE`/`FONTCONFIG_PATH`, the XDG and NixOS roots).
- Defaults come from `default_fonts.hpp`: GTK `settings.ini` and KDE `kdeglobals`, else fontconfig's `sans-serif`; Noto Color Emoji for
  emoji. The portal's interface and monospace fonts reach the text system through `application_platform_desktop_fonts()`
  (`src/app/linux/desktop_fonts.cpp`) before the first text.
- System fallback asks `FcFontSort` for the route's sample scalar first, then the generated range table
  `src/ui/text/generated/linux_fallback_data.inc` (from Unicode 17.0.0, CJK variants per language). The sample is the first assigned
  scalar of the route: only last-resort fonts such as Unifont cover an unassigned one (U+3040 opens the Hiragana route).
- Colour bitmap emoji (CBLC/CBDT and sbix, PNG images) are read by `maicord_font_color` on Linux and Android
  (`src/text/opentype`; Windows' Segoe UI Emoji is COLR) and reach the colour atlas through `colr_paint_upload_pixels`.
  Such a face (sbix without COLR included) is a bitmap face: its glyf outlines, where it has them, are never drawn.
- CFF2 outlines (variable CFF) are read on Linux only (`cff2_open` and `cff2_outline` in `src/text/opentype`): NixOS and Fedora ship
  Noto Sans CJK as one CFF2 collection, `NotoSansCJK-VF.otf.ttc`.
- Names and ranges that differ per system sit under `#if defined(_WIN32)` in `src/ui/text/native_text_catalog*.inc` and
  `native_system_fallback*.inc`.

## Android (`android/`)

The same locator interface over the framework's configuration and the NDK's system font matcher. `/system/etc/fonts.xml`
lists each font file of `/system/fonts` with its weight, slant and collection index and the generic families: the process
reads it once into one index (673 fonts on the API 37 emulator, about 0.8 ms warm under arm64 translation), which the
default families and the text catalogs share. A family name opens only the files whose names start with its letters (Noto
Sans CJK JP is face 0 of `NotoSansCJK-Regular.ttc`) and reads their family names with the text engine's parser, once per
face.

fonts.xml is not the configuration the system draws with. Since Android 15 the framework loads
`/system/etc/font_fallback.xml` with the OEM's `/product/etc/fonts_customization.xml` (`SystemFonts.java`), which an app
may not read, and font updates replace files under `/data/fonts/files`. A Galaxy Tab A9+ (One UI, Android 16) lists only
Noto's emoji in fonts.xml, but its `dumpsys font` shows Samsung's chain: `SamsungColorEmoji.ttf` first for emoji, the SEC
script fonts, an updated `NotoColorEmoji.ttf` under `/data/fonts`. Samsung's `fonts_additional.xml` is a second whole
list that matches neither. So the faces that do not come from a generic family come from the system itself, through
`AFontMatcher_match` (`include/maicord/sys/android/font.hpp`, API 29): the file and collection index that Minikin draws a
scalar with in `sans-serif` for the user's locale.

- Defaults (`linux/default_fonts.cpp`, each role at its first use): `sans-serif`'s face for the interface, `monospace`, `serif`,
  `cursive`, and the face the matcher names for U+1F600 for emoji. A face the text engine refuses is never offered. The
  interface is AOSP's variable `Roboto-Regular.ttf` (wght, wdth and ital: the engine sets the first two axes and keeps
  ital upright), else `RobotoStatic-Regular.ttf` (one static weight; bold is synthesized).
- System fallback: when a scalar misses the requested family, the catalog asks once per range of its route table, and
  again for each scalar the range's families all miss (the range of U+2300 also holds the circled Latin letters
  U+24B6..U+24E9; `chain_fallback` in `src/ui/text/native_system_fallback.inc`, Android only). The locator asks the
  matcher, checks the named face's cmap (for a scalar no face has, the matcher names its default face) and names that face;
  a family of the answer joins the range. The route table's own Noto families (`linux_fallback_data.inc`) follow. A face
  the matcher names by a path outside the index (`/data/fonts`, a face fonts.xml does not list) joins the index and wins
  over a listed face of the same name. The log keeps each question's cost (`fallback_us`).
- The answers persist in the cache directory (`font-fallback.bin`, `font_configuration.cpp`, host-tested by
  `maicord_android_font_configuration`: for each scalar asked, the face's path and collection index, or none; at most 128
  scalars, the oldest replaced first, with a checksum). A later launch reads the file at its first fallback question and
  takes a known scalar's face without asking, reading only its name; a kept face that no longer opens (an updated font
  moved) is asked for again. The key is fonts.xml's size, write time and an FNV-1a of its bytes, `ro.build.fingerprint`
  and the user's locale; another key, another version (3 since the matcher), a damaged file or a relative path empties
  the cache, which then fills again.
- The system's font files open without a share lock: SELinux denies an app's flock on them and logs each denial.
- Emoji formats: COLRv1 (Android 13 and later on AOSP) through `maicord_font`, CBDT and sbix through `maicord_font_color`.
  The API 37 emulator image ships `NotoColorEmoji.ttf` as an `sbix` font (215 MB of PNG strikes at 41, 61, 109 and 164
  ppem) whose glyf holds only a box per emoji. Drawn from those outlines, every emoji is a solid rectangle in the text
  colour, which is what a Pixel 10 on Android 16 showed before sbix was read.

## Line boxes

A line box on Linux is sized by the primary font alone, as under Discord's fixed CSS line height: a span drawn with a system fallback
face or the emoji face takes the ascent and descent of the face the text asked for (`line_metrics_binding` in
`src/ui/text/native_text_styled.inc`, which feeds the paragraph fitter's per-span `SfntFontLineParts`). Noto Sans Symbols (hhea
1480/-570 against Noto Sans 1069/-293) therefore neither lifts the baseline nor grows the line, the header row or the mention pill.
Windows keeps the union of the faces, as DirectWrite computes it and the tests compare. `maicord_native_system_text` checks height,
baseline and pill.

## Tests

`rules/linux_tests.txt`. The tests hold on any host and are strict about installed families only when
`MAICORD_TEST_FONT_SET=ubuntu` (the registry sets it; the packages are `fonts-dejavu-core`, `fonts-noto-core`, `fonts-noto-cjk`,
`fonts-noto-color-emoji`, `fonts-liberation`). `maicord_font_locator` also runs on NixOS, where libfontconfig is found only
through `NIX_LD_LIBRARY_PATH` or the scan answers.
