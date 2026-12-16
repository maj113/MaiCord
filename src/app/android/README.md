# The Android client

`libmaicord.so` (rules/android.txt): the shell (`src/app/shell`) over the libraries, with this directory's
entry and window glue, the window backend of `src/platform/window/android` and the OpenGL ES backend on the activity's
window. The APK (`tools\build.cmd -Android`) adds the manifest, the resources and the adapter of `android/`.

## Start and loop (`entry.cpp`)

- NativeActivity calls `ANativeActivity_onCreate` on the main thread inside `Activity.onCreate`, before the activity has
  a window. Everything starts there: the JNI handles, the data paths (`internalDataPath`, `getCacheDir`), the window
  size (`WindowManager.getCurrentWindowMetrics`), then `application_start` (the log, the preferences, the GPU device on
  its worker, the account prestart, the window, the renderer and the UI: `application_run` up to its loop).
- Before any other code, `processor_too_old()` checks for the CRC32 and Cryptography Extensions. On a processor without
  them the entry starts nothing: the adapter's `refuse` shows the reason in a dialog, and closing it ends the activity.
- The loop cannot own the main thread, which must return to the framework. Each turn (`application_turn`) ends with the
  next wait (`application_wait`): its waitables, the loop's wake and a timer for its timeout are descriptors on the main
  looper, added and removed as the set changes, and any of them runs the next turn. After a waitable's close
  (`waitable_closes`) all are added again: the closed descriptor's number can come back for a new waitable, which the
  looper does not watch until then.
- `onNativeWindowCreated` attaches the GPU surface to the window, `onNativeWindowDestroyed` detaches it.
  `onNativeWindowRedrawNeeded` grants a frame permit and runs turns until a frame was swapped: the system shows the window
  and takes the splash away when it returns, and the adapter removes the splash at once (`setOnExitAnimationListener`).
- `onStart`/`onStop` show and hide the window (a stopped activity takes no frames); `onConfigurationChanged` rereads the
  density, night mode and font size (from the activity's current resources: a new density gives them a new
  AssetManager), and a new density lays the interface out again at once, as the window keeps its pixel size;
  `onLowMemory` purges the heap. Rotation, resizing, density, theme and font size changes keep the activity
  (`configChanges`).
- The client outlives its activity. Back at Home moves the task to the background (the system's default back would
  finish the activity: `MainActivity.finishAfterTransition`), so the next start is hot. A destroyed activity (finished,
  or its task swiped out of the recent apps) leaves the client running without a window, held by the Stay connected
  service or cached until the system ends the process; the next activity takes it over (`ANativeActivity_onCreate`
  returns before `application_start`), and `jni_activity()` stays a valid Context in between.
- A start that clears the task (`FLAG_ACTIVITY_CLEAR_TASK`) creates the next activity before the last one stops and is
  destroyed. Only the newest activity's callbacks drive the client: the last one's stop, focus and configuration are
  ignored, its window and input queue are let go only while the client still uses them, and its destroy removes only
  its own accessibility listeners (`replaced_activity_destroyed`).
- Since the process can end after any `onStop` without a desktop exit, `onStop` saves what must survive and the client
  keeps running: the startup shell and the account image first (below), then the drafts (committed at once) and the
  preferences writer's last write (`application_preferences_flush`), within 100 ms together.
- **Account image** (`src/app/account/account_image.cpp`, `account_images.cpp`, `MAICORD_ACCOUNT_IMAGE`). Each account
  keeps two files beside its startup shell. `active.model` holds the chat state, the read states, the conversations and
  the users in their memory layout. It also holds the Gateway session and the sequence that the stores applied.
  `active.pages` holds the kept chat pages and the page of the touch shell. The key of the shell seals both files.
  The job that reads the shell reads them too, in parallel with the GPU device and the Gateway dial. The attach applies
  them after the shell, so the first frame shows the screen that the user left. The shell writes them on its debounce
  of 3 s, after READY and at the account stop. `onStop` captures them on the main thread. If the session is younger
  than 180 s, the first HELLO sends RESUME instead of IDENTIFY. Otherwise READY applies as a diff. `onStart` asks the
  Gateway to connect now: a cut socket connects again at once. No session followed the image's chat page. The latest
  page of the server decides it in place at the start and again at READY (`message_timeline_reconcile_page`). A
  message that the server no longer has goes, and edits and reactions take the server's state.
- The window focus reaches the client at once, not through the event ring: right after `onWindowFocusChanged` the
  system asks for the input connection, and the focused field must hold the window's text input by then.

## Window (`platform_window.cpp`)

The window is full screen (no caption bar). Choreographer's vsync is the frame clock: every present asks for the next
callback, which grants the surface's frame permit, and a wait for the frame clock asks for one too (`entry.cpp`). The
callback runs on the main thread and wakes the loop itself, so the permit is a flag: the clock's descriptor is never set,
and the looper does not watch it.
Fonts: the UI family resolves before the GPU device wait.

## Touch (`touch.cpp`)

The window's sink takes the touches before the shell's event chain: each becomes a `UiTouch` in the layout's DIPs and
microseconds for the gesture recognizer (`ui/input/gesture.hpp`), and each gesture it completes goes to the touch shell
(`shell/touch_shell.hpp`), which dispatches taps as clicks and long presses as context menus. The recognizer's press and
long-press timeouts shorten the looper's timer (`entry.cpp`); a lost focus cancels the gesture. Each vsync callback poses
the touch shell's motion for the frame's time and asks for the next frame while it moves. It asks for one more frame
when a page transition comes to rest: that frame lays the settings pages out where they rest, so the first tap hits them.

## The adapter (`adapter.cpp`, `android/java`)

Java calls the natives outside the loop's turn: each table names its functions through `jni_native` (core/android/jni.hpp),
which wakes the loop after the call, and `tools/check_jni_natives.py` holds every table to it. The input connection's
natives go through `jni_native_quiet` instead: they wake the loop themselves after an edit, and not for a read of the
text or a key they leave to the input queue (the input method makes several such calls for each key).

The Java classes hold no logic: each method is one native call or one framework call (the file provider's query
builds its one-row cursor of name and size).

- **Input connection.** `Editor` is a view that draws nothing and holds the focus; its `Connection` (a
  `BaseInputConnection` without an `Editable`) hands every keyboard edit to the text store that holds the window's text
  input (`secure_text_store_ime_*` in `ui/text/secure_text_store.hpp`): compose, commit with `newCursorPosition`,
  composing region, finish (the text stays), delete around the selection and the composition (units or code points),
  select and batches. The keyboard reads the text around the caret from the store, at most 2,048 units. The password
  field never shows its text to a keyboard: it gets a password `EditorInfo`, and the committed text and deletes reach it
  as character and Backspace events. The keyboard's own Select all, Cut, Copy and Paste (`performContextMenuAction`)
  are the toolbar's commands.
- **The Enter key per field** (`editor_info.hpp`). The composer's `EditorInfo` is multi-line text with no Enter action,
  as in Discord's app, so the keyboard's Enter key shows a line break; so are lines elsewhere (Settings' multi-line
  editors, a forum post's body). The keyboard sends it as `KEYCODE_ENTER` through `sendKeyEvent`: the adapter takes
  that key (`MainActivity.key`) and breaks the line at the caret (`secure_text_store_ime_break_line`). A committed line
  break (a paste) goes in as text. Only the composer's Send button sends: no field shows Send. A search field
  (Settings', the messages', the emoji and GIF search, the members' and the conversations') is Search with no
  suggestions of the keyboard (its results are the suggestions: Gboard shows its toolbar instead, as over Chrome's
  address bar). Any other one-line field is Done (a form, a Settings editor, a code, the password), Next for the
  sign-in name and a forum post's title. The sign-in name is an e-mail address field, the code of an authenticator
  app or a text message is a number field, and a backup code is a visible password (letters and digits, no
  suggestions or capitals), as its field shows it. The action key presses Enter after the word being composed is
  committed (the sign-in name's Enter moves on to the password), Tab for the forum post's title. A hardware keyboard's
  Enter still sends and Shift+Enter breaks the line, as on a desktop.
- **Keys.** Key events (Gboard sends Backspace as `KEYCODE_DEL` through `sendKeyEvent`, a hardware keyboard sends all
  of them) reach the field through the input queue. A composition ends before one (it keeps its text), and after it the
  input connection keeps the field's text, as an EditText's key listener does: the keyboard is told of the selection
  only. A restart there would end Gboard's key repeat, so a held Backspace deleted one character.
- **Telling the keyboard.** After each keyboard edit and each loop turn, the adapter compares the focused field with
  what the keyboard has: another field (its `EditorInfo` kind) or
  text the client changed itself (`SecureTextImeField::stale`: a send, a draft, a paste from a menu) restarts the input
  connection and shows or hides the keyboard; a moved selection or composition is an `updateSelection` (none inside a
  batch). New text in the same field keeps the keyboard as it is, as an EditText's `setText` does: one the user hid
  (Back) stays down. A tap on the field brings back a keyboard the user hid; a tap elsewhere (the messages) does not.
  A send clears the composer into a new document, which the
  composer's text input binds only at its next key: the adapter has it bind the new document first
  (`application_composer_text_input_synchronize`), so the connection restarts for the same field and the keyboard
  stays up after a send, as in Discord's app.
- **Leaving a field.** The focused field keeps the text focus while its page stays in front, as in Discord's app
  (`touch_text_focus_leaves`). Three events take the focus from the field: a pop or a push away from its page (at the
  start of the slide), a finger's drag of the pages (the swipe to Home, at the drag's start, as Discord's app puts the
  keyboard away there), and a sheet without a field over it. The composer then lets its focus go
  (`release_message_composer_focus`), and the keyboard hides (`softInput(false)`). The keyboard comes back only when
  the user taps a field, so an open keyboard cannot lift pages that have no field. The login page covers the shell,
  which stays laid out beneath it: there no gesture reaches the shell (`UiTouchStack::covered`), so a tap on the
  login's controls cannot push a hidden page (the You Bar rises above the keyboard under them) and take the focus.
- **The sign-in page.** A window shorter than the card (a phone held sideways, or the keyboard up), or a font size that
  outgrows its rows, gives the card the whole window, as Discord's own page has it: the rows close up, a wide window keeps
  the form at the card's width, and the QR column goes when it no longer fits. The rows' heights follow the font size
  (`LoginScene::text_scale`, the theme's body size over 16). What does not fit scrolls: a finger moves the form
  (`application_login_scroll_list`, through `touch_scroll_gesture` as the lists are), and the form brings the focused
  field and its label into view (`reveal_offset`) when the focus is new and when the window or the keyboard moves,
  with the status line under it, so an error stays above the keyboard. Its fields, buttons and links are at least
  `kUiTouchTarget` (48) high.
- **The multi-factor step.** A page of its own ("Verify it's you", no sign-in name), on the first method in Discord's
  order that the phone can use (the security key has no ceremony here, so a passkey account opens on its app code or
  its backup code). "Use another method" opens the list of the account's methods: a card of table rows, each with the
  touch radio of the settings pages (`ui_touch_radio_paint`), the step's method chosen. A tap moves the choice (the
  radio crossfades over `kUiTouchSelectionMotion`, ticked each frame by `application_login_motion_synchronize`), and
  Continue opens the chosen method; Back closes the list.
- **Leaving the chat.** The composer's state belongs to the chat page (`touch_chat_scope_leaves`, followed in
  `follow_pages`): when the chat is no longer the page in front, or another channel is picked beside it, the host
  closes the media sheet and the expression keyboard (`application_media_picker_close`), the composer's popups
  (autocomplete, commands, the `+` menus, the edit menu), an edit in place, a recording (it stops and is kept for
  review) or a playing preview, and the composer's focus. Every way off the chat does it at the start of the leave:
  back, a swipe, the back arrow, a pushed page (details, You, Notifications, Settings, search). A predictive back
  that is cancelled keeps all of it. The draft, its reply and its attachments stay with their channel.
- **Another app, and back.** The window never raises the keyboard by itself (`SOFT_INPUT_STATE_ALWAYS_HIDDEN`, set
  after NativeActivity's own state): the Editor view is always a text editor, so Android showed it at each start. When
  the window loses the focus, the focused field keeps it (`application_android_window_focus`). When the window comes
  back, the field's keyboard comes back with it if it was up, as Discord's does.
- **Holding the keyboard.** An emoji keyboard in the keyboard's place hides the soft keyboard over the focused field
  (`application_android_soft_input(false)`). The field keeps the focus and the input connection. While the hold lasts,
  neither a tap nor new text in that field (an emoji put in) shows the keyboard. `application_android_soft_input(true)`
  shows it again, and another field (or none) ends the hold. `application_android_soft_input_release()` ends it and
  leaves the keyboard down: the emoji keyboard closed by back or by a drag, the next tap on the field shows it. The
  composer's emoji button gives the focus to the composer's field, and a hold taken while no field has the focus holds
  the next field that takes it, so an emoji put in never raises the keyboard.
- **Back.** `OnBackInvokedCallback` is registered only while the touch shell can go back
  (`application_touch_shell_can_go_back`), so the system plays its back-to-home animation at Home. Back closes the
  media viewer, then a sheet, then anything else the desktop's Escape closes (`d3d11_renderer_escape_open`: a form, a
  menu, a card, a dialog, a popout, the thread browser, pinned messages), by sending that Escape; only then does it pop
  a page. Android 14 and later get `OnBackAnimationCallback` (`BackAnimation`): started and progressed hold the page's
  pop (or the viewer's drag to close) at the gesture's progress, cancelled springs it back, invoked runs
  `application_touch_shell_back`; over another overlay the progress moves nothing and the release closes it. Android
  13 invokes back without progress.
- **Insets.** The window is edge to edge on every version. The system bars and the cutout (all four edges) and the
  keyboard's own bottom inset go to the touch shell in DIPs. While the keyboard moves, a `WindowInsetsAnimation`
  callback gives its inset at each frame and the laid-out insets wait for its end, so the composer rides the keyboard.
  The keyboard lifts only the pages, and only while a field on them holds the text input
  (`application_android_page_field`: the composer's text input's message and search fields): beside Home (two panes)
  the rail, the list and the You Bar stay on the navigation bar, and a dialog's or a form's field lifts no page (the
  safe area keeps them clear of it). The laid-out keyboard inset gives its height, which the emoji keyboard takes
  (`application_android_keyboard_height`, DIPs, kept after the keyboard hides). Beside Home the media sheet spans the
  chat page and rests at most 37.5 % of the window high.
- **Results and images.** `onActivityResult` is one native, `onResult`, which `entry.cpp` registers and dispatches by
  request code (2: the documents and photo pickers of `src/platform/desktop/android/file_picker.cpp`). A text field's
  `EditorInfo` (not a search field's or the sign-in's) takes images and videos (`contentMimeTypes`), so a keyboard's
  GIF, sticker or clipboard image arrives as `commitContent`: its read grant is taken for the open and released, and
  the content is attached through the composer's paste.

## Shares and links (`share.cpp`)

`MainActivity.onOpen` gives every intent that is not a notification's to `share.cpp` (`onNewIntent` too: the activity
is `singleTask`).

- **Share.** `ACTION_SEND` and `ACTION_SEND_MULTIPLE` of any type (the manifest's filter): the text (`EXTRA_TEXT`) and
  the streams (the intent's `ClipData`, else `EXTRA_STREAM`), opened at once while the sender's grant holds. A direct
  share names its conversation (the shortcut id is the notifications' tag, `share_route.hpp`); otherwise the quick
  switcher opens once the account is ready and the user picks a conversation (a person's DM counts once it opens).
  The text goes into that conversation's composer and the files into its attachment tray through the paste; the user
  sends. Closing the switcher without a pick drops the share.
- **Links.** Discord's links (`https://discord.gg/…`, `discord.com/invite|channels/…` and `discord://`) open in MaiCord
  through the desktop link route (`application_desktop_open_link`), whether another app sends them (`ACTION_VIEW`) or a
  message holds them; any other link opens in a Custom Tab, or in the default browser when Settings › Web Browser is
  External Browser. Only Discord can verify its domains, so Android gives
  `https` links of them to MaiCord only after the user adds them in the app's "Open by default" settings (on Android 12+
  an unverified app is not offered in a chooser for web links); `discord://` links come at once.
- **Login links.** `https://discord.com/ra/<fingerprint>` (and its subdomains', the manifest's own filter), from
  another app or a message, opens the login confirmation (below) once the account is connected, as Discord's app does.

## Scan QR Code (`qr_scanner.cpp`)

Settings' "Scan QR Code" (last in Account Settings, as in Discord's app) logs another device in with this account
(https://docs.discord.food/remote-authentication/mobile). The page is Discord's scanner: the back camera's picture
filling the window, a viewfinder (a square of three quarters of the smaller side under a 0x77 black mask, brand
brackets at its corners: `ui/media/qr_scanner.hpp`) and a close button; back closes it. The renderer draws it alone over
everything while it shows.

- **Camera.** Camera2 (`platform/capture/android/camera.cpp`) with the CAMERA permission asked for at the first use: the
  self-view reader's newest picture is presented into the preview atlas each frame, as the call's camera tile is, and a
  second, CPU-read YUV reader (1280x720, else 640x480) hands each luma plane to the QR reader
  (`media/image/qr_decode.hpp`) on that reader's own thread, one at a time; pictures that come meanwhile are dropped.
  The page commits its memory (the reader's 50 KB among it) when it opens and releases it when it closes.
- **A code read** stops the camera at the next turn and closes the page. A login link opens the confirmation
  (`app/account/remote_auth_login.cpp`); a Discord link (an invite, a channel or message link, `discord://`) opens in
  MaiCord through the desktop link route, as one from another app does; anything else (another site, a store link,
  plain text) shows that the code has no Discord login or link (`scanned_code_read`, `share_route.hpp`). As in
  Discord's app, whose scanner routes a code with external apps disallowed, a code never opens a browser or another
  app. A refused camera shows why; a camera that fails asks to try again.
- **The confirmation** is a dialog page (the settings dialogs' touch page) on the details lane, one question or result
  at a time: a round glyph tile over a centred title, its text and a warning, its buttons across the page's bottom. A
  spinner shows while Create Remote Auth Session runs, then the question with Log in (ready a second after it shows,
  as in Discord's app) and Cancel, then the result. A session Discord refuses shows that the device was not found. Log
  in sends Finish (no temporary token, as Discord's app sends it), Cancel sends Cancel and closes; leaving the page
  otherwise sends nothing. The handshake token is erased when the page no longer needs it and never logged.

## Text fields (`touch_text.cpp`)

Before the shell's routes, the focused field (the one whose store holds the text input: the composer, Settings' search
and editors, the search fields, the forms, a forum post's fields, the sign-in name) takes what is its own, through the
store's geometry and edits (`secure_text_store_ime_*`); every store gives an empty range's rectangle (the caret's
line), on which the caret's handle stands (`text_store_range_geometry` for the forms). The handles and the toolbar draw
over every surface, Settings' pages and their dialogs included, as Android's float over the window:

- **Tap.** A tap or a long press first ends the keyboard's composition (it keeps its text): a composition refuses a
  pointer's caret and Send. The tap is then the shell's click, which places the caret; in a field with text the caret's
  handle shows under it for 4 s, or until the next keystroke. A click that opens another view (a page pushed or popped,
  a sheet opened or closed: `touch_stack_tap_view_kept`) took the tap: a field that now lies under the finger (the
  search page's, which the details' search button pushes) gets focus without a handle. On a touch screen Send, the
  reply's mention toggle and a tap on the messages keep the composer's focus, so the keyboard stays up, as in Discord's
  app (the button that a press focuses gives the focus back to the field before it acts).
- **Long press, double tap.** In the field (or on the composer's edit, which a click focuses first) they place the
  caret as the field's double click does and select the word there (the composer's own double click selects its word
  with its mentions and emoji whole; in any other field the store's text gives it, `ui_touch_text_word`, the desktop's
  word policy), with the `LONG_PRESS` haptic, and show the two teardrop handles and the edit
  toolbar (`ui/text/touch_selection.hpp`): Cut, Copy, Paste and Select all, each only when it applies, as icons on a
  pill above the selection. MaiCord draws its own toolbar: Android's floating one (`ActionMode.TYPE_FLOATING`) needs a
  `Callback2` class in the dex and a view that hosts the text, and the APK's dex has to fit before the library's page.
- **Handles.** A finger that goes down on a handle drags it: the other end stays, and the selection keeps at least one
  unit. The caret's handle moves the caret. Letting go brings the toolbar back.
- **Window size.** A new window size (a rotation, the split screen's divider) ends the handles and the toolbar, as a
  configuration change ends Android's own selection mode; the next tap or long press places them again.

## Autofill (`autofill.cpp`, `autofill.hpp`)

The sign-in page's fields are virtual children of the `Editor` view for Android's Autofill framework, so a password
manager (Google Password Manager, Samsung Pass, Bitwarden, 1Password) offers its saved sign-ins and offers to save a new
one. `Editor.onProvideAutofillVirtualStructure` and `Editor.autofill` are natives of `autofill.cpp`, registered on the
class when the activity starts.

- **Fields.** The sign-in form gives the name (virtual id 1, hints `username` and `emailAddress`) and the password (2,
  `password`); the multi-factor step gives the code (3, `smsOTPCode` for a text message, `2faAppOTPCode` for an
  authenticator app). Each child has its EditorInfo's input type, the class name of an `EditText` and the field's box.
  Only the name's text goes into the structure. The other modes (browser, recovery, reset, phone verification, a
  backup code, a security key) give no fields.
- **Focus and text.** Once a field takes the text focus while autofill is on, the `Editor` becomes important for
  autofill and each loop turn tells `AutofillManager` of the focused field (`notifyViewEntered` with its bounds on the
  screen, `notifyViewExited`) and of the focused field's new text (`notifyValueChanged`). A keyboard with inline
  suggestions (Gboard) shows them: the framework matches its request by the `Editor`'s own autofill id.
- **Fill.** A filled value replaces the field's text (a masked sign-in link in the name is shown again, unless the new
  value is a link too); the keyboard's connection restarts for the new text.
- **Save.** The session commits when the account starts after a sign-in that the form sent (the manager then offers to
  save it), and cancels when the account starts another way (a QR code, the browser) or the page goes without one.

## Pages (`touch_shell.cpp`)

The touch shell's host keeps the navigation stack (`ui/shell/touch_stack.hpp`) and opens what its pages show: the inbox
while Notifications is laid out (at the page's width, rows a touch target high), the account's own profile card on You
(the DM profile panel's card, drawn with the shell), and Settings while one of its pages is in the stack. On a compact
screen Settings is two pages, the list of sections (under a page header with its back button, then the search field; a
query's results take that page) and the section, in the settings scene's own pane spaces; at 600 dp and wider the list
stays beside the section. Every settings surface uses these touch pages at every width: Settings, the profile editor
(the Profiles section), a server's and a channel's settings, and dialogs (one page). The Android build has no desktop
settings layout (sidebar, desktop section host, Ctrl F hint). The list is Discord's mobile one (Account Settings, App
Settings, What's New, Log Out, Developer Settings) with MaiCord's pages behind its rows and their values at the rows'
ends (`settings_catalog_navigation_touch`); it shows no System, Plugins, Registered Games or Keybinds page. Each row
opens a page of its own: What's New the Updates page, App Version (Developer Settings) the Developer page. A tap on a
row pushes the section only when the tap selected that row's page, so a row whose page did not open never shows the
page selected before. Its Chat
page is Discord's (`kTouchChat` in `catalog.cpp`): Appearance's rows for inline media, spoilers, embeds, reactions
and the chat input move there, and the page adds Discord's mobile Gestures (Swipe right to left, Double tap to react)
and Data Consumption (Data Saving Mode). Its Web Browser page is Discord's choice of the In-App Browser (a Custom Tab,
the default) and the External Browser, a preference of the device. Appearance's Customize theme opens the Customize
Theme page in the section's place (`kTouchCustomizeTheme`, `application_theme_page_*` in `theme_editor.cpp`), not the
desktop's theme editor: the base (Dark or Light), the colours (a tap opens the colour picker on one, Add makes
another, up to five), the gradient's angle and intensity, the background effect and its speed, strength and density,
and Surprise me, Remove color and Reset. Each change applies at once, as the editor's do, a slider's drag included
from its first move. Back and a rightward swipe return to Appearance (`settings_swipe`), not to the list.
Avatar and Profile Banner open the documents picker. The editor reads the chosen file through its upload source, as
the composer's attachments do (Android gives no path), and opens Edit Image on it. Add a Server's icon and Server
Settings' images and files read their choice the same way (`application_image_source_read`). Import theme imports
its choice from the source on the theme worker (`client_theme_io_submit_import_source`), and the installed copy takes
its display name. The store's Open file reads its package from the source (`application_packages_begin_source`).
The store's dialogs (Install from link and its install card, Remove) centre in the section's pane, and the install
card's facts go under its picture.
The profile editor's dialogs (Edit Image, Change Avatar Decoration, Change Profile Effect, Change Nameplate) are pages
of their own (`UiProfileDialogContent::page`): the window clear of the system bars, with no scrim or corner, 48 dp
buttons, a 48 dp close and zoom slider band. Each takes every gesture while it shows (`form_gesture`): a tap is its
click, the picture and the zoom slider drag under a finger, a pan elsewhere scrolls the picker, and back closes it.
In the
Profiles editor a tap on the list's search field opens Settings with its search. Beside the section the list header's
cross closes the surface, and back closes it too. From 840 dp
(the desktop shell) an open settings surface takes the taps, the drags of its two lists and back, outside the stack.
The touch layout has no header search (search is a page of its own on a phone). From 840 dp the desktop shell is laid
out instead and taps are plain clicks; the stack keeps its pages for the fold back. A tap on a channel of Home's list
(or on a mention or unread channel of Notifications) pushes the chat; You's smiley opens the account menu as a sheet
(the status rows); a long press on the You Bar opens its Switch accounts panel as a sheet.

A server's Notifications (the rail card's row, the server sheet's tile) open Discord's Notification Settings page
(`notifications/guild_page.cpp`, a dialog): the server's mute, its level, the switches Suppress @everyone and @here,
Suppress All Role @mentions, Suppress Highlights, Mute New Events and Mobile Push Notifications, and its notification
overrides. It rises from the bottom as Discord's modal, and each change is written at once. A mute row opens the
durations' sheet. An override row pushes the channel's page (its mute and level) and "Add a Channel or Category" pushes
New Override (a search over the server's categories and channels, whose pick shows its channel's page in its place)
as the stack's section: the page changes panes once the slide holds its copy of the page at rest
(`touch_stack_dialog_pane`).

A forum or media channel of Home's list pushes the chat with the channel's posts in its place (the thread browser in
its touch layout, `UiThreadBrowserScene::touch`), as Discord's forum: a header row of Sort & View, Tags and Older Posts
(the archived posts), cards of the pinned and tagged posts' pills, the author and age, the title, two lines of the
starter message beside its thumbnail and the reply count, and the New Post button at the page's foot. Sort & View and
Tags open sheets (sort, list or gallery, tag matching; a check row per tag and Clear); a row applies at once and closes
its sheet. A channel's thread list is a card of rows under Active and Archived. New Post is a page of its own under
the status bar, with Discord's inputs (a 48 dp title field and the message field in the card colour, no border),
round tag chips and 48 dp buttons. The list leaves with the chat when the stack pops back to Home.

Pins (the details page's tab) opens Discord's Pinned Messages page over the chat's page, its header included
(`UiPinnedMessagesScene::touch`): back, "Pinned Messages" over the channel's name and refresh in a 56 dp header, the
pins as cards 16 dp from the sides, and Newer and Older at its foot only while other pages exist. Back closes it, and
a card jumps to its message in the chat.

A text form that asks for text (Create Thread, Create Channel, a name, a colour) is a page of its own under the status
bar and above the keyboard (`TextFormContent::page`), as Discord's Create Thread: its parts from the top, a 48 dp field
and 48 dp buttons; a confirmation stays a centred alert. Create Channel (not a category) picks its type under the name:
Text, Voice and Forum, and on a community server Announcement and Stage. An open form takes every gesture: a tap is
its click, and nothing reaches the pages, the stack or the lists under it (`form_gesture`). The colour picker (a
theme's colours, the profile's colours, a role's) is such a page, as Discord's mobile colour sheet: a 220 dp
saturation and brightness square and a 28 dp hue slider that a finger drags (a pan from them drags as a mouse; any
other pan scrolls the page), the hex field, the suggested swatches, and Cancel and Apply. It opens on the square
without the keyboard (a tap on the field brings it) and has no eyedropper (Android has no screen to pick from).

A thread's chat has no bar of thread actions under its header, as Discord's thread page: a long press on the header's
name opens the thread's sheet (Join, Leave, Unarchive and the channel rows), and a message sent joins the thread.

A server channel's chat header shows its glyph, name and a chevron to the details, and under them a green dot and "N
Online" once the Gateway counted the channel's member list (`chat_header.hpp`: the list the subscription asks for, found
through the channel's visibility identity, as the details page's). The subscription asks for the list's first 100 rows
whenever a server channel is selected, with the details page closed too (`synchronize_member_subscription`). A channel
that @everyone cannot view wears a small lock at its glyph's corner.

A profile is the profile sheet at every touch width (500 dp wide and centred on a tablet), View Full Profile too.

## Messages and sheets (`touch_messages.cpp`)

Before the shell's routes take a gesture, the messages' host (`shell/touch_messages.hpp`, motion and rules in
`ui/chat/messages/touch.hpp`) takes what is its own:

- **Sheets.** A menu that opens as a sheet (a long press on a message, a channel, a server, a DM or a member; the account
  menus) and a desktop popout (a profile, an emoji, a names or a stream card: `renderer_sheet_popout`,
  its card centred in a sheet's panel under the drag handle, `touch_popout_sheet`) slide in from below on the fast
  spatial spring over a scrim that darkens as they rise (up to the page transition's 0.3); a long press that opens one
  plays `LONG_PRESS`. A finger drags a sheet from its handle band, or downward while its list is at the top (a card
  has no list); a release past 30% of the way down or a fling faster than 1000 dp/s closes it. A tap above a sheet and
  back slide it out; a popout then closes as Escape closes it. A popout's taps go to the card at its laid-out place.
  Over Notifications the inbox stays with its page under the sheet. The expression picker is not this host's: it
  poses itself, so the host poses the renderer only while it shows a sheet.
- **Server tag sheet.** A tap on a server tag (a message's author line, a profile) opens Discord's guild profile sheet,
  not the desktop card (`UiGuildCardContent::tag_sheet`, `ui/guild/card_scene.cpp`, `ui/guild/sheet_scene.hpp`): the
  server's banner under the drag handle, its 86 dp icon over the banner's foot, the name with its badge, the counts,
  "Est." and the description, a game, the trait pills and a button across the sheet (Adopt Tag for a member who does
  not wear the tag, else Go to Server or Join). The sheet is at most 500 dp wide, centred, and as high as the screen
  allows: a low screen (a phone on its side) scrolls the content by finger while the banner and the handle stay under
  the sheet's top; a profile that cannot be read says "Tap to try again". A tag in a profile sheet closes the profile
  for the tag sheet and dismissing the tag sheet opens the profile again.
- **Emoji and sticker sheets.** A tap on an emoji or a sticker in a message opens Discord's own sheet, not the desktop card
  (`UiExpressionCardContent::wide`, `ui/media/expression_card_scene.cpp`; the card has no surface, border or entrance:
  the sheet's panel is its surface). A sticker sheet is a 48 dp sticker with the name (body-md, bold) and the source
  sentence (body-sm) beside it, then under a rule the source server (heading, 40 dp icon, name, "Invite-Only Server");
  a standard sticker's is its pack's sentence, the pack's stickers and View More Stickers. An emoji sheet is the 40 dp
  emoji (a Unicode one in a 48 dp cell) with `:name:` and its sentence beside it, the source server for a custom emoji
  of a joined server, and a favorite button (Add to or Remove from Favorites, the account's synced favorite emoji:
  `application_emoji_preferences_toggle_favorite`) for an emoji the account can use. Sizes follow the phone client's
  sheets: 16 dp sides, 16 dp rules, 40 dp buttons with a 44 dp touch target. Get Nitro and Join have nothing behind
  them here (the source data of other servers is not fetched), so they are left out.
- **Messages.** The message sheet follows Discord's mobile order (reactions, Reply, Edit, Forward, Copy Text, Select
  text, Pin, Mark Unread, Copy Link, ..., Delete and Report last). A leftward swipe on a message moves its row with the
  finger, the reply icon fading in at its right end, and replies past 64 dp (`GESTURE_THRESHOLD_ACTIVATE`; a context
  click on Android 13); a double tap reacts with the saved double tap emoji (Settings › Chat, "Double tap to react to
  messages"; `CONFIRM`); a long press on a reaction shows who reacted; a tap on one toggles it (a click).
- **Select text.** The sheet's Select text selects the long-pressed word with the timeline's own selection and offers
  Copy as a sheet. In that mode a long press on text selects its word and the finger's drag after it extends the
  selection; a tap elsewhere ends the mode.
- **Forward To.** The message sheet's Forward (and the media viewer's) opens Discord's Forward To sheet, not the desktop
  dialog (`UiMessageForwardScene::touch`): a full-height sheet under the status bar and a 56 dp header, 500 dp wide at
  most, with the close button and "Forward To" at its top, the round search field, the destinations as 64 dp rows (a
  40 dp server icon or avatar, the name over its server or kind, a check box at the end; a finger scrolls them), and
  at its foot the message's preview, the optional message field and Send (N). The scrim above it and back close it.
- **Who reacted.** A long press on a reaction opens Discord's reactions sheet (`ReactionViewer::touch`), not the desktop
  dialog: at the 60% start detent, 500 dp wide at most, a strip of tabs (the emoji and its count, the selected one
  filled) that a sideways drag scrolls where they overrun it, and the users as 48 dp rows (a 32 dp avatar, the name
  over the username) that a finger scrolls. A tab shows its reaction's users; the scrim above the sheet and back close
  it.

Haptics go through the activity's view (`View.performHapticFeedback`, so the system's touch feedback switch governs).

## Media viewer (`touch_viewer.cpp`)

A tap on an attachment or embed (a video too, a provider embed such as YouTube included: the message shows its poster
under a round play button and plays it only in the viewer, as Discord's mobile client does; a provider's thumbnail
spans the embed's media width at its own aspect, at most 300 dp high, cropped to cover it
(`message_rich_embed_media_size`), and the viewer's More opens its page; audio and music previews play in the
message) opens the
shared media viewer (`app/media/image_viewer.cpp`: the message's items,
their requests, video playback with the device's decoder, Save), which the host (`shell/touch_viewer.hpp`, motion and
rules in `ui/media/touch_viewer.hpp`) shows in its touch presentation, as Discord's mobile viewer does: the picture on
black, under a top bar with Close at its start and More at its end (clear of the system bars) and the item counter
between them, above the message strip. A picture never shows larger than one source pixel per dp. The strip shows the
author's avatar, the name (the server nickname, else the user's name), the server tag and the time (today's time of
day, else the calendar date), one or two lines of the message's text (its Markdown as plain text, spoilers hidden) and
the React pill. While the viewer shows, it takes every gesture:

- A pinch zooms about the fingers and moves the picture with them; a double tap zooms in at the tap, or back to fit; a
  zoomed picture pans under one finger.
- A vertical drag moves a fitted picture (and a video) and fades the black under it; a release past a fifth of the
  screen's height or a fling faster than 1000 dp/s closes the viewer from there, else it springs back.
- A horizontal drag pages between the message's items: past a third of the width or on a fling the neighbour slides
  in from that side; past the first or the last item the picture resists and springs back.
- A tap on a video's picture shows or hides its controls together with the bar and the strip; a playing video hides
  them by itself after three seconds. The controls are a finger's (`ui_video_touch_styles`): a large play or pause
  button in the middle, and a row of 48 dp targets: play/pause, the times, the seek bar with its thumb always shown,
  mute (no volume slider: the volume keys set the volume) and Full screen, which stays in the row at every width and
  state. A tap on a shown control works it, and a drag that starts on the seek bar scrubs it (the thumb grows and the
  time under it shows above the row; a drag from elsewhere on the picture still closes or pages the viewer). Full
  screen hides the system bars (a swipe from an edge shows them for a moment) and holds a wide video in landscape; its
  button again, Back, or closing the viewer, gives both back. Closing the viewer stops the video. A tap on the strip
  does nothing; any other tap hides or shows the bar and the strip. Back closes an open menu, then leaves full screen,
  then closes the viewer, before any page; predictive back's progress moves the picture down as a drag to close does
  (not in full screen), and a cancel springs it back.

More opens Discord's menu under it over the dimmed viewer; an open menu takes every gesture, a tap on a row picks it
and any other tap closes it. Its rows are the item's actions:

- **Save**: the viewer's Save (the shared Download folder, indexed in MediaStore, so the gallery lists a picture).
- **Forward**: the forward dialog for the message, after the viewer closes.
- **Share**: the picture's decoded pixels as a PNG file in `<cache>/maicord/share/`, which the adapter's provider
  (`Files.java`, `content://io.github.maj113.MaiCord.files/<name>`) serves read only to the app the share grants it
  to (`ACTION_SEND` with `EXTRA_STREAM` in a chooser). A video, or a picture not held decoded, shares its link as text.
- **Open in Browser**: the item's original link (the viewer's Open original).
- **Jump to Message**: the message in its channel, after the viewer closes.

React closes the viewer and opens the reaction picker on the message.

A GIF (the items the message list stars on hover: a `.gif` or animated `.webp`/`.avif` attachment or image embed, a
GIFV) also shows a star left of More: hollow, or filled in the accent colour while the GIF is a favourite, dimmed while
a change is in flight, and hidden while the account is offline. A tap saves it as a favourite GIF or removes it with
the request the desktop's hover star makes (`media/gif_favorite_star.cpp`, which loads the favourites in user settings
as a hover does).

## Accessibility (`accessibility.cpp`, `system_settings.cpp`)

- **TalkBack.** The Editor view hosts the client's virtual accessibility nodes (`Access.java`, an
  `AccessibilityNodeProvider` whose calls are natives). Each node is a node of the shared snapshot
  (`src/app/accessibility`, which UI Automation and AT-SPI serve on the desktops) as `platform/nodeinfo` projects it:
  its class, flags and actions, its bounds on the screen, and an id that stays with the node across snapshots. A page
  laid out beside the screen is not shown, and neither is what a sheet, the media viewer, a form or the quick switcher
  covers while it shows.
- **Actions.** A double tap is the finger's tap at the node's middle, a double tap and hold its long press (the sheet of
  a channel, a message or a member; the You Bar's accounts). A message also offers Reply, View Profile and Add Reaction
  in TalkBack's Actions menu, as Discord's app does (the shared message actions, which AT-SPI offers by name too).
  Scrolling, sliders, expanding, the input focus and the composer's text and selection go through the shared actions
  (`accessibility_actions.cpp`).
  The composer is an edit whose text and selection are the draft's: the keyboard types into it through the input
  connection, and each change is told as a text change (TalkBack's typing echo). The password's text never leaves.
- **Events.** Nothing runs while no accessibility service is on (AccessibilityManager's listeners on the activity): a
  frame costs a flag test. While TalkBack explores by touch, or once a service has asked for a node, a presented frame
  publishes the snapshot's changes, coalesced as on the desktop (`ui_access_throttle`): a changed subtree or node, the
  input focus, the focused edit's text and selection, and the shared announcements (a new message, a failed send, ...)
  through `announceForAccessibility`.
- **Touch exploration.** The system turns the finger into hover events, which the window backend hands to the server: the
  node under the finger is entered and the last one left, as `ExploreByTouchHelper` does, and TalkBack puts its focus
  there.
- **Focus ring.** The system draws no accessibility focus on a window whose surface the app takes, so the renderer draws
  it (`renderer_set_access_focus`): 4 dp wide just outside the node, in the theme's text colour, over everything.
- **Font size.** The device's font size scales the theme's body size and Text size in chat by what `TypedValue` makes of
  16 sp (Android's curve for large fonts included), within 12 to 24 DIPs (`system_settings.hpp`). It is read before the
  start and at each configuration change, which publishes the theme again.
- **Remove animations.** A transition or animator scale of 0 (Remove animations sets both) turns the window's animations
  off (`client_area_animation`), which Reduced motion's "Sync with device setting" follows. The scales are read at the
  start and at each `onStart`, and when `ValueAnimator` tells the activity of a new animator scale (on a binder thread:
  the next loop turn reads them).

## Stay connected (`stay_connected.cpp`)

Discord pushes only to its own app, so MaiCord keeps the active account's gateway session open while the activity is
stopped (Settings, Notifications, "Stay connected", in the row taskbar flashing has on the desktop; on unless the user
turns it off; the choice is the file `stay-connected` in the data directory). Gateway events drive it
(`application_pop_account_gateway`):

- `StayService.java` (foreground service, `specialUse`) holds the process in the foreground state, so the cached-app
  freezer leaves it alone and its network stays up in Doze. It starts at READY (and later events) while the activity is
  visible or MaiCord is exempt from battery optimization (Android refuses other background starts), with the ongoing
  "MaiCord is connected" notification on its own silent channel "Connection" (minimum importance), and stops when the
  account stops or the setting is turned off.
- **After the process ends.** While the service runs, the file `stay-service` in the data directory says so. When the
  process ends without the service's stop (the system ended it, the phone restarted, MaiCord was updated), the service
  comes back: by itself (`START_STICKY`: the system starts it again without an intent), or through `Broadcasts` at
  `BOOT_COMPLETED` and `MY_PACKAGE_REPLACED` (the receiver is not exported; the system's broadcasts reach it). Either
  way the Java side looks for the file first and loads nothing without it. The service then loads the library
  (`System.loadLibrary`, whose `JNI_OnLoad` registers `onStartClient`) and starts the client without an activity
  (`entry.cpp` `on_start_client`: the data paths, the display's size and the asset configuration from the
  application's context; then `application_start`, as `onCreate` runs it): the windowless state an activity's
  `onDestroy` leaves, with no surface and no frames; the renderer's idle trims shrink its atlases and caches. The
  client connects from its saved session, and the first activity takes it over (`activity_adopted`) without a second
  connection. With nothing to keep (no account, the setting off) the service stops once it is in the foreground.
  Android refuses the background start of a service that is not exempt from battery optimization: the client then
  ends with the process. The byte in `stay-service` counts the starts without an activity that have not reached
  READY or RESUMED since; at the third the file goes (log `restart_given_up`), so a client that cannot start never
  loops, and the next session the user opens brings it back. No periodic job watches the service: the system's own
  restart covers the ended process, and a job could not start a foreground service in the cases the system refuses.
  A user's stop from the Task Manager (or Force stop) is final until MaiCord is opened.
- The stopped activity is the user away: the window service's idle watch (`window_wayland_watch_idle`) reports it, so the
  presence turns idle with `afk` and the user's other devices keep getting Discord's pushes; the frames stop as for any
  minimized window.
- Away, the gateway drops the guild subscriptions nothing shows (`gateway_client_set_background`, told each loop turn
  while the activity is not shown, with Stay connected or not): op 37 frames (up to 24 guilds each) empty every guild
  the session subscribed to since its READY, a RESUME included (no typing, threads, activities, followed members,
  member updates, member list ranges or thread member lists; the shape Discord's client sends for the guilds it leaves
  when the user goes idle), and the desired frames
  wait. Messages, mentions, DMs, read states and voice states do not depend on them and still arrive. Shown again, the
  desired frames go with the guild's features, and the server syncs the member list. Measured on the S24U before: about
  one dispatch a second from the guild left open (member list updates, typing, presences), 2.45 wakeups/s and 219 ms
  of processor time a minute in the background.
- READY with the activity visible asks once for the battery-optimization exemption (the system's dialog, the documented
  case of a chat app whose service offers it no push). While the activity is away and MaiCord was exempt at its stop,
  each heartbeat and reconnect sets an exact alarm (`ELAPSED_REALTIME_WAKEUP`, the gateway's CLOCK_BOOTTIME deadline).
  It is a listener's alarm (`AlarmManager.setExact` with `Broadcasts.onAlarm`): exact with no permission, unrestricted
  in Doze for an exempt app (`AlarmManagerService.setImpl` adds `FLAG_ALLOW_WHILE_IDLE_UNRESTRICTED`), and delivered
  by one call into the process, not a broadcast. The alarm takes a wake lock and wakes the gateway's worker, whose wait
  does not count the time the processor slept. The lock goes as soon as the heartbeat
  is on the wire (`stay_schedule.hpp`: the worker makes the send call before it publishes `heartbeat_sent`), not at its
  ACK, which would hold the processor through the radio's wake-up (more than 2 s on cellular); in a handshake it stays
  until READY or RESUMED, at most 3 s. The ACK, like every message, wakes the processor itself when it comes, and a
  connection that never answers is found at the next deadline. Without the exemption the session sleeps with the phone
  and resumes when it wakes.
- **The radio.** A heartbeat that finds the cellular radio idle wakes it, and it stays up for its tail (about 10 s), the
  larger part of Stay connected's battery use. So while the activity is stopped, a heartbeat at least half an interval
  old goes whenever the radio is up anyway, and the next one is due an interval after it
  (`gateway_lifecycle_beat_early`; Discord allows an early heartbeat, never a late one): when the default network
  becomes active (`ConnectivityManager.addDefaultNetworkActiveListener`; a `Broadcasts` instance is the listener while
  the service runs and calls the native on a binder thread, and the loop's turn takes it), and with each frame that
  comes in without the window's focus (the gateway worker). The alarm then fires only when nothing else woke the radio
  for half an interval. A host simulation of an hour in the background (`tests/app/android/stay_schedule.cpp`) prints
  the alarms, heartbeats, radio wakes, wake-lock time and bytes before and after.
- `Broadcasts.java` brings the alarm, the default network's activity and a notification's Reply and Mark as Read; the
  natives are registered at the first gateway event, which then sets `Broadcasts.registered`. Before that (a process
  started for the broadcast, or an update's or the boot's broadcast at the activity's start) the broadcast cancels the
  stale notifications and starts Stay connected's service when it ran, without calling the native.
- **What the gateway delivers.** A user session gets every message of its direct messages, its group DMs and the servers
  of at most 250 members (Identify's `large_threshold`). In a larger server it gets every message only while it
  subscribes to the server (the server shown on the screen); otherwise the server sends passive updates (the channels'
  last message ids, no message), so a server channel set to "All messages" notifies only from servers of 250 members
  or fewer and from the open one. Discord does not document whether a mention in a larger server comes without the
  subscription; every mention and direct message the gateway delivers notifies, by the desktop's rules, which do not
  look at the server's size.
- **Other signed-in accounts.** Only the active account has a session (no second client, for memory and battery), and
  MaiCord has no push of its own: an account the user switched away from gets no notifications until it is active
  again. Discord's app gets them through FCM and keeps the account left connected in the background; MaiCord does
  neither.
- **What notifies besides messages.** What Discord pushes and the Gateway also tells (`src/app/notifications`):
  another user's reaction to the user's own message (`MESSAGE_REACTION_ADD`'s `message_author_id`) as the account's
  Reaction Notifications allow (all, direct messages only, never), and a friend request or the accept of the user's own
  (`RELATIONSHIP_ADD` with `should_notify`); both follow Do Not Disturb, quiet mode and Streamer Mode, and a reaction
  also the server's, channel's and category's mute and the user's blocks. Discord's pushes of its own making (stage and
  event starts, digests, friend suggestions, reminders) have no Gateway event and do not show.

## Account switching (`account/application_account_switch.cpp`)

As in Discord's mobile app, with no confirmation:

- **A tap on another account's notification** (its tag names the account) switches to that saved account, then opens
  the message once that account's session is up (READY, or RESUMED from its image). An account not saved here, or one
  that has to sign in again, is left alone, as Discord's app does without that account's token.
- **A direct share to another account's conversation** switches to that account first, then delivers into the
  conversation (`share.cpp`). A plain share always goes to the active account (Discord's share has no account picker).
- **A switch** shows "Switched to {username}" once the account's session names the user, or "Switch failed, sorry :("
  (Discord's toasts). The account left keeps its shown notifications; a tap on one switches back. A sign-out removes
  them.
- **Back within 3 minutes.** The account left saves its image (its stores and Gateway session) and closes its Gateway
  with 4000, which keeps the session resumable (an empty close frame, a sign-out's, ends it). Switching back within the
  image's 180 s sends RESUME with that session instead of IDENTIFY. The server still holds the old member list ranges,
  so the session counts as inherited and each server's first member list request withdraws them first.

## In-app notification (`in_app_notice.cpp`, `ui/widgets/in_app_notice`)

With the window in front, a message that would notify and is not in the open conversation shows Discord's in-app
notification (the card at the top of the window) instead of the system's; in the background, or for a notification
that waited for the permission's answer, the system's shows. The card has the author's avatar, the author, the
conversation ("Server #channel"; a direct message names the author only) and two lines of the message, over a bar that
empties in 5 s. A reaction to the user's message shows the same way; a friend request always shows the system's. A
tap opens the message; a swipe up (25 DIP, or 100 DIP/s) throws the card out, a shorter one springs it back, and a
drag holds the countdown. One card shows; two more wait, and a fourth drops the oldest waiting one.
Sizes, curves and times are Discord's; the fill is the theme's popover material, not Discord's alert colour. The
renderer draws the card in its own layer above the toast (opacity, scale and shift without a layout), and the countdown
narrows the bar's clip in the built stream (`renderer_set_in_app_notice_bar`).

## Calls (`call.cpp`, `call_state.hpp`)

The voice session (each turn of `application_voice_pump`) and the incoming DM call (`application_private_call_ringing`)
drive a calling app's integration; `call_state.hpp` decides the steps and the audio route, `call.cpp` carries them out
through JNI on the main thread. The framework's callbacks reach it through one `java.lang.reflect.Proxy` whose handler
is `MainActivity` (`onProxy`): no class of its own in the dex.

- **Telecom** (Android 14+ with `android.software.telecom`): a self-managed phone account with transactional calls
  (`TelecomManager.addCall`, the API androidx core-telecom wraps) and one call per session, outgoing at a join,
  incoming at a ring. Telecom then sets `MODE_IN_COMMUNICATION`, takes the audio focus, routes the audio (its
  endpoints), shows the call to Bluetooth hands-free, cars and watches (their answer, hang up and mute come back as
  callbacks) and holds it for a cellular call: the session goes deaf until the user undeafens it, which resumes it.
  The user's own mute is Telecom's mute. Without Telecom (Android 13, a device without it, a refused call) `call.cpp`
  sets the mode, takes the focus (a phone call's transient loss holds the call) and the communication device, and a
  plugged headset arrives as `HEADSET_PLUG` through `Broadcasts`.
- **Route**: a headset that comes takes the call; else the user's pick on the call page's route sheet, else the
  headset in use; without one, a video call (a camera in the call) uses the speaker and a voice call the speaker until
  the proximity sensor is covered, the earpiece then (Discord's mobile behaviour). The sensor is watched only while a
  voice call plays on the phone's own speaker or earpiece, and a proximity wake lock turns the screen off at the ear
  while the activity is visible.
- **Foreground service**: the call takes `StayService` over with its ongoing `CallStyle` notification (the
  conversation or channel, a DM's avatar, "Voice Connected"/"Connecting…"/"On hold", the time in the call, Hang up,
  Mute or Unmute, Deafen or Undeafen) and the types its
  permissions allow (microphone, camera; media projection while sharing the screen, `application_android_call_share`),
  started while visible; a type the background refuses falls back to `specialUse` in the service and is asked for again
  when the activity is back in front. At the end Stay connected gets the service back, or it stops. The microphone's
  permission is asked for at a call's start (request code 4).
- **Incoming call**: `CallStyle.forIncomingCall` on the "Incoming calls" channel (the ringtone, insistent) with a
  full-screen intent, which Android 14+ grants to calling apps by default (source.android.com fsi-limits); the activity
  shows over the lock screen while it rings. Answer opens the activity, which joins; Decline and a headset's or car's
  answer go through `application_private_call_answer`. A ring that stops without an answer here, a decline here or the
  user in the call from another device (a voice state of theirs there) becomes, as Discord's does, a silent "Missed
  call" with the call's name and picture in the ring's place; its tap opens the conversation.
- **Picture-in-picture**: while the call page shows video, the activity enters it by itself when the user leaves
  (`setAutoEnterEnabled`, 16:9, Mute and Hang up as its actions); the call view then fills the small window with the
  focused camera (`UiCallContent::picture_in_picture`).
- **Voice panel** (`UiCallPhone`, `app/voice/call_phone.hpp`), Discord's on a phone: a voice channel's row previews
  it in a sheet along Home's bottom (`application_call_preview`; its participants or the empty state, a mic that sets
  the join's mute, Join Voice, the chat and invite; dragged down or back closes it). Joined, the call page is the
  call view on the chat page (`application_touch_shell_open_chat`), inside the system bars: the header (chevron back
  to Home, the title opening the channel's details sheet, the route, invite and chat), the tiles and the drawer
  (camera, mic, share, soundboard, hang-up; its handle opens the controls sheet). A tap on the stage or 3 s hide the
  header and drawer. While you share your screen, your stream's tile is Discord's card ("You’re sharing your
  screen!"), not the picture: the capture goes straight into the encoder, and a mirror would show itself.

## Updates (`src/app/update/android`)

The shared updater (`src/app/update`) runs as on the desktop: the signed manifest of `updates/p2/android/`
(architecture `android-arm64`) offers `MaiCord-<version>-android-arm64.apk.zst`, the release's signed APK as one zstd
frame (the transfer is compressed; the APK inside keeps its library stored). The worker downloads it into the cache,
checks its size and SHA-256, and unpacks it to `<cache>/maicord/updates/MaiCord.apk.update` (`package.cpp`). At start
the updater removes from the cache what it cannot use: an old stage, a download it cannot write, and a file or a link
where one of its directories belongs (`[update] cleanup` and `[update] cache_repair` in the log). Else the updater stays
stuck until the app's cache is cleared. A toast
and a quiet notification (channel Updates) say when it is ready. Install update on the Updates page (Settings), or a tap
on the notification (an `INSTALL_UPDATE` intent to MainActivity, signed out too), hands it to the package installer
(`install.cpp`, all through JNI): Android's "Install unknown apps" page first when MaiCord may not install apps
(request 6), then a PackageInstaller session that receives the APK through the verified descriptor and is committed with
MainActivity as its status receiver (`INSTALL_STATUS` intents through `onOpen` and `share.cpp`'s route); the system's
confirmation starts from the status, a cancel or a refusal returns to Install update with the reason
(`install.hpp`'s steps). Only an APK signed by the release certificate (`MAICORD_UPDATE_ANDROID_CERTIFICATE`,
the build identity of `rules/client.txt`) checks for updates: Android refuses an update from another signer, so a debug
build says on the page that it does not update itself. The page's status card is stacked for a phone: the tile with the
whole title beside it, the status lines and the chips across the card, then a full-width Install update (or Check now)
button with its caption under it.

## Not yet

The keyboard's cursor anchor info (floating keyboards place their candidates without it); handles in the message list
(Select text shows a Copy sheet).
