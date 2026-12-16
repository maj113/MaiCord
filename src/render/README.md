# The renderer on both systems

`src/render` (the `D3D11Renderer` logic, text, layout, media, caption, effects, presentation and damage) builds on Linux over the same
`gpu_*` calls (`rules/libraries.txt`: `maicord_render_core`, `maicord_atlas_gpu`, `maicord_renderer`, `maicord_paint_program`, with
the scene library `maicord_ui` and the theme in `maicord_theme`). The GPU backends are `src/gpu/d3d11` and `src/gpu/gles`.

- `renderer_initialize` takes a `GpuSurfaceDesc`: the application passes `renderer_window_surface(window)`; a null window is an offscreen
  surface on the GLES backend (the frame texture alone, no swap; `gpu_surface_target_texture` reads it back), which is how Linux tests
  run.
- Shared renderer code names no HWND, `GetTickCount64` or `GetClientRect`: the clock is `core/time.hpp`, files `core/data_path.hpp` and
  `os/file.hpp`, local dates `os/local_time.hpp`.
- A new renderer test is written against `gpu_*` and the renderer API (`gpu_surface_target_texture`, and `test_readback` of
  `tests/support`), not `ID3D11*`, so it runs on both systems. The opt-in capture probes of `tests/integration` (website
  screenshots, effect previews) are Windows-only: they own an HWND and read the swap chain.
- `tests/render/scenes.cpp` is one source for both systems, with the scenes of renderer bugs that shipped: the sign-in screen's
  glyphs through the glyph trim, the surface size through a live resize, a DM panel bio's spoiler and the buffers released at
  shutdown. It runs on llvmpipe, with `GALLIUM_DRIVER=d3d12` on WSL, and on Windows over a hidden window. Text differs between
  the systems by design (system fonts), so scenes check residency, ink, theme colours and counts, not text pixels.
- GPU handles are released with `gpu_release`, never `com_release` (a handle is a COM object on Windows only).

## Atlases

Every growable GPU surface (the identity and preview media atlases, both animation frame caches, the glyph coverage and colour atlases)
is a paged surface (`gpu_paged_texture_*`, `include/maicord/gpu/api.hpp`) under one shelf allocator (`text/glyph_atlas.cpp`): a
virtual height of up to eight fixed pages that shelves never cross. Rows are backed as shelves open (Direct3D 11: 128 or 256-row bands
of 64 KiB tiles of one tiled texture; OpenGL ES: a whole texture per page) and returned at idle trim, so a surface never grows,
compacts or copies, and nothing visible is evicted or moved to make room. 10 s after the window was hidden (minimized, in the
notification area, a stopped activity), both animation frame caches are emptied (`renderer_set_shown`), and on Android the preview
atlas too; the owners request what shows when the window returns. On Windows, 1 s later, the device is trimmed (`gpu_device_trim`).
What the allocator keeps beyond the visible set is bounded
(`GlyphAtlasPaging::budget_rows`): past it, the least recently used slot that is not visible takes the request. A glyph atlas that
runs out of entry records before pixels (`kRendererAtlasEntryCapacity`, small glyphs) empties its least recently used idle shelves
until an eighth of the records is free, so a burst of new glyphs evicts once, not once a glyph. Fixed-size profile media
(effect layers, banners, nameplates) have pools of their own pages (`kMediaAtlasProfilePools`), reused in ring order. Every entry keeps
`kMediaAtlasPadding` clear texels around it, so a page holds pictures up to its size less twice that. The CDN sizes what it can to the
drawn width (profile card images); what it cannot (effect layers, some at about twice their 450x880 slot) the media worker fits at
decode, every animation frame included, with an area-average filter (`media_fit_*`, `app/media/local_preview_thumbnail.hpp`). A video
picture is converted at the integer GPU reduction that fits a page (`media_atlas_video_step`): the preview pages are 2576 wide so a
1440p stream keeps its own size, and a wider or portrait one is reduced rather than refused (a refused call picture is a black tile). Uploads
validate sizes before any device call; a refused upload fails its asset alone, which backs off (`media_asset_failures.hpp`), never the
session. Out of virtual space (every page full of visible pictures) an upload is refused and logged (`media_atlas_out_of_virtual_space`).

Quads sample a page at a time where pages are separate textures (`kGpuPagedBindings`, OpenGL ES): media quads carry v in their page's
rows and their page in `RendererMediaDrawStorage::binding_data`; glyph quads keep v in the whole surface and the upload turns it into
their page's rows. Draws split where consecutive quads change page and bind that page's view; Direct3D 11 never splits.

Paged surfaces are never render targets: media atlases are written by compute and copies and cleared through their UAV
(`gpu_clear_uav_rect`), so a remapped tile of the Direct3D 11 tiled texture needs no clear through its new mapping (the rule for
renderable tiled resources, which partial entry clears cannot meet). Unbacked bands map nothing, and an empty surface releases its
pool, which lives until the GPU is done with it; otherwise a pool shrinks only once the GPU has passed the unmaps that freed its last
bands: ResizeTilePool frees memory at once, so shrinking it under queued writes frees memory the GPU still uses. Newly backed
rows are undefined until written: media allocations are cleared with their padding before a picture lands, and glyph rasters
write their gutter.
Under the Direct3D 11 debug layer every compute write through a surface's UAV reports `NULL_TILE_MAPPING_ACCESS_WARNING`: a
`Texture2D` UAV spans the whole texture, unbacked bands included, though no shader or copy touches unbacked rows
(`gpu_paged_texture_backed`).

The glyph atlas runs on the clock its idle trim check is given; until that check first observes it, what the first screens
allocated counts as allocated then. The trim evicts glyphs nothing used within `kRendererGlyphProtectMs` once
`kRendererGlyphIdleTrimMs` passed without a new glyph, and content text built again from the stale flag replaces the quads of what
it evicted. The title stream (the sign-in screen, the bootstrap title) is retained quads nothing rebuilds, so the trim pins its
glyphs; the caption rebuilds its own when the atlas evicts. A glyph that the last trim evicted and that text draws again is
visible: it is not a new glyph and arms no trim (`trimmed_keys`, one bit per key hash). Else each trim evicted the glyphs on
screen again, and an idle client built its text and drew a frame every `kRendererGlyphIdleTrimMs`.

## Pills

A mention's background (`d3d11/glyph_text.cpp`, `mention_pill`) and a composer chip (a command option or the game search token,
`text_edit_layout_pill_geometry`, called by `composer_chip_geometry`) are centred on their text, not on the line box: ascent reserves room for
accents, so a font's ascent and descent box sits high on the glyphs (Segoe UI's centre is .41 em above the baseline, the ink of
"@game" .24 em). `include/maicord/text/layout/pill_extent.hpp` puts a pill's centre .24 em above the baseline and gives it a height in
ems, so it holds at every size and scale; both follow the baseline the text is really drawn on (`text_whole_pixels`, the same
rounding `glyph_text.cpp` draws with: text snaps its origin and each baseline to whole device pixels). A chip is 1.6 em tall, a mention 1.4 em. The
layout's decorations still report the line box (hit regions use it); only the drawn quad moves.

## Background effects

Effects run through the shared pass executor (`d3d11/effect_renderer.cpp`, built into `maicord_effect_host`). A package of `.mcfx`
interface 4 carries a GLSL section (type 10, one entry per DXBC shader: `include/maicord/gpu/glsl_shader.hpp`) next to the DXBC, which
Windows ignores and Linux runs through `gpu_*_shader_create_blob`. `tools/maicord-plugin/mcfx_tool.py effect build --glsl auto|yes|no
[--dxbc-from PACKAGE]` makes it with `tools/glsl_translate.py` (DXC and SPIRV-Cross, pinned in `tools/linux_shader_toolchain.json`; the
client's own shaders are hand-written GLSL, `src/render/shaders/gles`, and use none of it;
`MAICORD_GLSL_TOOLCHAIN=<dir>` names a prebuilt toolchain). MaiCord-plugins' `scripts/build_universal.py` makes the catalog package from the
Windows build, and `plugin_index.py` (`check_source`, `check_universal`) checks it.

## Lottie stickers

`lottie_program.cpp` builds its masks with the in-house vector geometry engine on both systems
(`include/maicord/render/effects/vector_geometry.hpp`): `vector_geometry.cpp` (figures of cubics or polylines in the arenas of one
`Factory`, rounded rectangles and ellipses, transforms, flattening), `vector_overlay.cpp` (flatten to a tolerance, snap to an integer
grid, split every crossing exactly, a sweep for the winding numbers, rings that keep the original curves between crossings: the four
combinations and the area of a nonzero fill; the last two results stay split, so a chain of merges or masks that takes the last result
as an operand does not build it again) and `vector_stroke.cpp` (caps, miter, bevel and round joins with the miter clip, polygon
outlines, one per figure or separate pieces where an inner join folds). Fills are nonzero everywhere; nothing is reference counted.
The factory a compile releases is kept for the next one with its arenas trimmed to their first 16 KiB, so a sticker's frames do not
reserve and fault in fresh arenas each.
It replaced Direct2D, whose answers the tests keep as their reference.

A change is checked by `maicord_lottie_geometry` (a fixed list of shapes, combinations and strokes: areas and coverage against
`tests/render/effects/golden/lottie_geometry.bin`, what Direct2D answered; and cases with exact answers: shared, collinear and touching
edges, self-crossing, tangent and zero-area outlines, huge and tiny coordinates, chains of combinations) and `maicord_lottie_program`
(the generated corpus `tests/render/effects/corpus`, compiled and compared mask by mask with
`golden/lottie_program.bin`, what the compiler made on Direct2D). Both write nothing and need no GPU. `MAICORD_LOTTIE_PROGRAM_CAPTURE`
set to a path writes the current build's digests instead. The sticker files the client shows are not ours to ship; to compare them
anyway, list their paths in a file (`MAICORD_LOTTIE_CORPUS_LIST`), capture their digests with `MAICORD_LOTTIE_CORPUS_CAPTURE` and compare
another build or system with `MAICORD_LOTTIE_CORPUS_COMPARE`. The COLR paint graph test (`maicord_colr_source`) runs on Windows
only.

## Touch shell pages

The touch shell (Android, `ui/shell/touch_stack.hpp`) lays its two pages out side by side in one scene: the page on screen at x = 0,
the page a transition brings in one screen width to its right. While a page slides, `renderer_set_stack_pose` names a shift for each
page and the split between them, and `d3d11_renderer_draw_stream` draws the shell's batches (every surface below the media picker)
twice: as the lower page shifted left of the split, then a black scrim quad from its own one-quad buffer over that part, then as the
upper page shifted right of the split. Overlays draw once over both. Nothing is laid out, shaped or rebuilt while the page slides; at
rest the pose is zero and the shell draws once, as on the desktop. Shell labels without a scene clip share the root's scissor, which
covers both pages.

The pages' own scenes follow the same pose. The You page's profile card is drawn with the shell (as the DM profile panel), so it moves
with its page. The inbox of the Notifications page is a popup surface: while a page slides it takes the upper page's shift (it is never
the lower page). Settings' list and section are the settings scene's two pages (`UiSettingsScene::stack_width`), laid out side by side
as the shell's are; over the settings scene the same two passes draw its batches. When the list slides on or off a shell page, the lower
page is the frozen shell, the settings backdrop that dialogs use, drawn as one picture under the pose's shift (the backdrop is captured
with the pose at rest and only while that transition runs).

Four more poses move laid-out content without a rebuild. A bottom sheet (`renderer_set_sheet_pose`) draws the popup
scene's menu, or the gallery layer of the expression picker, that many DIPs below its laid-out place while it slides or
a finger holds it, over a black scrim (the transition's one-quad draw) that dims everything under it; the menu has a
layer of its own over the popup layer, so the Notifications page's inbox stays with its page under the sheet. A popout
shown as a sheet (`renderer_set_sheet_card`: the profile and server tag popouts) draws at its place in the sheet at rest
too, as the expression keyboard's grid draws scrolled until its next layout (`renderer_set_grid_scroll`), so a partial
present also covers its damage moved by both poses (`cover_resting_poses`): otherwise a GIF's next frame or a name effect
there repainted its laid-out place, and each window buffer kept what it last drew. The
stretch overscroll (`renderer_set_stretch`) and a message swiped to reply (`renderer_set_row_shift`) pose only a list's
scrolling content (`stretch_pose.hpp`): the batches its clip holds, its paint, glyphs and media alike, so a row takes
one transform; a shell list's labels whose ink fits their own clip share a wider one, so those centred in the list are
its content too, cut to it as they upload. Over the message timeline only the batches before those that lie over it
count (from the edit overlay on, except its link chips' icons; the media after the chips'; the glyphs after its own).
The paint, text and media uploads map the y of those quads as AOSP's StretchEffect does and move those in the swiped
row along x. Their batch clips move with them (a reply spine's corner stays on its spine) and are cut to the timeline, so
a row swiped past the pane's edge never shows over the channel list beside it. Such a batch may touch
its whole clip, so the run look-back never reorders it. While a stretch or a swipe poses content, a partial present
widens to the whole viewport: the damage of a GIF's next frame names the laid-out place, not the posed one. The
bars over the timeline, the typing row, the composer, panels, popups and the scrollbar stay. The same one-quad draw
puts the reply icon (resolved in the icon atlas) in the gap at a swiped row's right end, fading in up to the threshold.
A held element's press feedback (`renderer_set_press_scale`, the You Bar at .98 as Discord's) is a pose of the same
kind: every quad centred in the pressed rectangle, of any batch whose clip meets it, shrinks toward its centre as it
uploads; layout and hits stay, and nothing is posed at rest.
While older messages load at the timeline's start, the unread bar's scene shows a spinner on a floating disc below
the bars (`UiUnreadBannerScene::older_loading`); a pull there loads them rather than stretching.

A text field's selection handles and edit toolbar (`renderer_set_touch_selection`, geometry in
`ui/text/touch_selection.hpp`) are up to nine paint quads the host gives in DIPs: two teardrops (a disc and the square
quarter that points at the text), or the caret's disc on a stem, and a pill of icon buttons. They are drawn after the
shell's pages and the reply icon, under the sheets and the popups, by the same draw from its own small buffer, with
their icons resolved in the icon atlas; a change damages the whole viewport.

The screen reader's accessibility focus ring (`renderer_set_access_focus`, `src/app/android/accessibility.cpp`) is one
paint quad, a border with no fill, drawn by the same draw after everything else, the toast included: Android draws no
accessibility focus on a window whose surface the app takes. A change damages the whole viewport.
