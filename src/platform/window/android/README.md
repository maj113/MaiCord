# The Android window backend

The window service (`include/maicord/platform/window`) over NativeActivity's window, as the activity glue
(`src/app/android`) hands it NativeActivity's callbacks (`include/maicord/platform/window/android.hpp`). Everything runs
on the main thread but `window_post` and `window_wake`.

| File | What |
|---|---|
| `window.cpp` | the one window (the activity's), its metrics and state, the settings, the window flags (keep-screen-on, `FLAG_SECURE`) |
| `input.cpp` | the input queue on the main looper: keys, mouse and touches |
| `pump.cpp` | the event ring, `window_wait` (reads, never sleeps) and `window_pump` |
| `frame.cpp` | Choreographer's vsync as the frame clock; the refresh rate while something moves |

## Loop

The application's loop runs one turn at a time (`application_turn`, `src/app/shell/run.hpp`): the main thread's looper
does the sleeping on the turn's waitables and timeout (`src/app/android/entry.cpp`), and `window_wait` only reads them.
The loop's own wake (`loop_wake_waitable`) is set by `window_post`, `window_wake`, the input queue and every callback that
queues an event, so a turn follows each of them.

## Frames

Each present asks for one Choreographer callback (`window_frame_callback_request`, the GPU surface's frame request), which
grants the next frame permit through the frame listener (`gpu_surface_frame_callback`): an idle client gets no vsync
callbacks. A loop that waits for the frame clock with no callback outstanding asks for one itself
(`window_android_request_vsync`). The looper runs the callback outside a turn, so the callback wakes the loop. A present
only records its time; the next one within 100 ms asks the window for the display's highest refresh
rate at its resolution (`ANativeWindow_setFrameRate`; the rate comes from `Display.getSupportedModes` then, once: no JNI
before motion); 300 ms after the last present a timer on the looper gives the choice back to the system. The frame
time of the last callback is `window_android_frame_ns`. A present while the activity is stopped or has no window is dropped
(`window_frame_callback_request` refuses, and the surface draws the next frame whole).

## Input

- A touch screen gives every contact its own events (`touch_down`, `touch_move`, `touch_up`, `touch_cancel`, with the
  contact's id and the sample's time); a move's history samples come first, oldest first. A mouse stays `pointer_*` and
  `wheel`.
- The activity glue turns the touches into gestures for the touch shell (`src/app/android/touch.cpp`).
- The pointer capture is never refused: the window gets every sample of a touch and of a held mouse button anyway.
  It holds from `window_capture_pointer` to `window_release_capture`, which reports `capture_lost` to the sink at
  once, as the desktop backends do; widgets that take it on a press (buttons, drags) see the release the touch shell
  sends for a tap.
- Keys: the ones text fields and shortcuts need are translated (letters, digits, Enter, Tab, the arrows, ...); the
  character a key types comes from `KeyCharacterMap` through JNI (the NDK has none). Back is left to the system, which
  gives it to the adapter's back callback (`src/app/android/adapter.cpp`).
- The text-input calls only let the text store hold the window's text input: the adapter's input connection
  (`src/app/android/adapter.cpp`) edits the field and shows and hides the soft keyboard.
- A call or a video keeps the screen on (`window_wayland_set_idle_inhibit`: `FLAG_KEEP_SCREEN_ON`), and Streamer Mode
  keeps the window out of screenshots and recordings (`window_set_capture_excluded`: `FLAG_SECURE`), both through
  `ANativeActivity_setWindowFlags`.
- Touch exploration (TalkBack) turns a finger on the screen into hover events of the touch screen: they go to the
  listener the accessibility server sets (`window_android_set_explore_listener`, `src/app/android/accessibility.cpp`),
  never to the touches.

## Settings

`platform_settings_read` gives Android's double tap (300 ms within 100 dp), the caret's 500 ms blink, the night mode and
the device's animations: the activity glue reads the animation scales (`src/app/android/system_settings.cpp`) and a
change (`window_android_set_animations`) comes as `settings_changed` with `settings_motion`, as a new night mode comes
with `settings_scheme`.

## Density

`dpi = densityDpi * 96 / 160` (`android_dpi`): one DIP is one dp, exactly for every densityDpi that is a multiple of 5.
Layout and hit tests convert with the same dpi (`src/app/shell/input.hpp`); `window.cpp` checks the common densities at
compile time. A new density (Display size) comes as `scale_changed` with the same pixel size, read from the activity's
current resources: they get a new AssetManager for it, and the one NativeActivity holds keeps the density of the
activity's start. With no resize to follow, the shell lays the interface out again for it (`application_zoom_apply`).

## Not yet

The bell, activation tokens and global shortcuts report unavailable.
