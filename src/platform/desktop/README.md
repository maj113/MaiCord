# Desktop integration on Linux

`linux/` holds the Linux implementations of the interfaces in `include/maicord/platform/desktop`. Notifications, the tray, single
instance, the file chooser and startup/scheme registration are over D-Bus: see `../dbus/README.md`. Game detection reads
`/proc/<pid>/exe` and `/proc/<pid>/cmdline` (`argv[0]` for Wine and Proton: `src/app/account/game_detection_system.cpp`).

## Android (`android/`)

The services a framework class provides are JNI calls on the application context or the activity
(`maicord/core/android/jni.hpp`; each call runs in a `maicord/core/android/jni_scope.hpp` local reference frame, and
`framework.hpp` holds the string and intent helpers): the
clipboard's text (`ClipboardManager`), links (an `ACTION_VIEW` intent; while Settings › Web Browser is the In-App
Browser, a web link asks for a Custom Tab through the plain intent extra, so it opens in MaiCord's task, and a browser
without Custom Tabs opens it as usual; the External Browser gives it to the app the system names, in its own task,
`android/link_open.hpp`; a file path cannot be
handed to another app without the adapter's FileProvider), the app's notification settings page, and notifications
(`NotificationManager`). Each conversation is one
MessagingStyle notification (tag `<profile>:<channel>` in hexadecimal, id 1): a new message is added to the messages its
notification already shows (`Notification.Builder.recoverBuilder`), with the author as a Person whose icon is the cached
avatar (decoded here: SystemUI cannot read the app's files) and, as Discord's reads, "Server #channel" or the group's
name as the title. The conversation's picture is the server's icon (written beside the avatars,
`application_notification_picture_uri`), else its acronym drawn in white on blurple as Discord's placeholder, a group's
own icon (a group without one shows its members), or in a direct message the author's avatar: the large icon and the
shortcut's icon, which SystemUI draws as the conversation's picture. The small icon is the mark alone
(`android/res/drawable/notification.xml`; the launcher icon's opaque tile would show as a plain disc), on MaiCord's
colour (`setColor`), the badge on that picture. A reaction to the user's message and a friend request (or its accept)
each show alone (id 3, tag `<profile>:<channel>:<message>`, a friend request's channel and message being its user): the
person's name and avatar over the text; a tap opens the message, or the friends list. The channel follows the kind the
application gives (`DesktopNotificationKind`), as Discord's channels: "Direct messages", "Mentions" and "Friend
requests" (importance high: heads-up, sound, vibration) or "Server messages" and "Reactions" (importance default). The
channel alerts as the user sets it in the system; the application plays no message sound of its own on Android
(`kNotificationMessageAlerts`). A long-lived
dynamic shortcut per conversation (`ShortcutManager.pushDynamicShortcut`, `setShortcutId`) puts it in the system's
Conversations section and, with its share category (`android/res/xml/shortcuts.xml`), in the share sheet (direct share).
Each conversation's notification carries the count of the messages it shows (`setNumber`, as Discord's app sets it: a
launcher that counts sums them in its badge), and an account's notifications are one group (key `<profile>:`) with a
silent summary while two or more show; the summary goes with the last one, since cancelling a summary withdraws its
group. The channel and DM menus (`src/app/notifications/controls.cpp`) open a conversation's page of the
system's notification settings (`ACTION_CHANNEL_NOTIFICATION_SETTINGS` with the conversation's id): its sound,
vibration, priority and bubble. The conversation's own channel (`setConversationId`) is made first from its kind's
channel, so the page and the conversation's later notifications are its alone.
Reply (RemoteInput) and Mark as read are broadcasts to `Broadcasts.java`, which
`src/app/android/stay_connected.cpp` answers through `application_notifications_answer`; the tap (and the shortcut) is
an intent to `MainActivity` naming the message, whose `onOpen` (registered here) queues it as an activation; any other
intent `onOpen` brings (a share, a link) goes to the application's route (`src/app/android/share.cpp`). The
channels are made and `POST_NOTIFICATIONS` asked for once at the first notification, never over the first frame and
only with the activity in focus, and that notification is deferred until `MainActivity.onRequestPermissionsResult`
answers (in the background it waits for the focus, which wakes the owner; then it asks); while the permission is
refused, notifications are dropped quietly.

Files (`file_picker.cpp`, `content.hpp`, `clipboard.cpp`, `download.cpp`) need no storage permission. The pickers are the
system's, started for a result (`onActivityResult`, request 2, dispatched by `src/app/android/entry.cpp`): the Photo
Picker (`ACTION_PICK_IMAGES`, `native_file_picker_start_media`) and the documents picker (`ACTION_OPEN_DOCUMENT`). Each
chosen content URI is opened at once with `ContentResolver.openFileDescriptor`; the descriptor is detached from Java and
read by native code (`pread`) as an upload source named by its `OpenableColumns` display name (or after its type,
`content_name.hpp`), never a path, so no copy is made. A paste takes the clipboard's content URIs the same way, and what a
share or the keyboard (`commitContent`) hands over is offered as the next paste (`clipboard_android_offer`). Saving writes
into the shared Download folder by path (Android 11+ lets an app create files there): `native_file_picker_save_start`
shows no dialog and names the file, " (1)" added when the name is taken; when the downloader commits it, `DownloadManager`
records it as a completed download, which indexes it in MediaStore's Downloads and posts the system's notification.
Photos convert before they are published as Discord mobile converts them (`upload_image.cpp`, `upload_image_plan.hpp`),
on a thread of the picker: a JPEG, HEIC, HEIF or DNG goes again as a JPEG at a quality by its pixel count (80 to 40),
and a JPEG that does not get smaller goes as it was. With Data Saving Mode on a cellular network (the active network's
transports, Bluetooth and Wi-Fi first), a PNG converts too, at quality 30 (a PNG at 100), after a power-of-2 sample of
the stored size. The NDK's `AImageDecoder` decodes and `AndroidBitmap_compress` encodes, into a memory file. Videos
transcode on the same thread (`upload_video.cpp`, `upload_video_plan.hpp`): Video Uploads (Standard 480p at 1.8 Mb/s,
Best Quality 720p at 2.25 Mb/s, Data Saver 360p at 1.2 Mb/s; with Nitro 720p and 1080p at 7 Mb/s; Data Saving Mode on
cellular 360p) gives the short side and the bit rate. A video within them, in H.264 or HEVC and within the channel's
allowance goes as it is; any other becomes H.264 in an MP4, its audio copied and its rotation kept. The extractor reads
it, each picture is decoded into a byte buffer, sampled to the new size into the encoder's NV12 (or I420) input with
its own time, and the muxer writes the file. A 10-bit picture or a codec that refuses sends the original, as Discord
does. The composer's preparing tile shows the share done; removing it stops the transcode and attaches nothing.
The callers that read a path (avatar and banner, server icon, theme and plugin import) find none on Android and show
their read error. What answers in a Java callback waits for the Java adapter and reports unavailable meanwhile
(`unavailable.cpp`): the eyedropper and security keys. Android has no session bus:
`../dbus/android/absent.cpp` gives the shared code the answers of a Linux session without one (no notification-area item,
launcher entry, single-instance guard or AT-SPI server). Startup registration is absent and the link classes are the
manifest's (`android/integration.cpp`). The spell checker finds no Enchant (the keyboard checks spelling).

## Spell checker (`linux/spell_checker.cpp`)

Enchant 2 (`libenchant-2.so.2`, `dlopen`ed; it finds the dictionaries) for the locale of `LC_ALL`/`LC_MESSAGES`/`LANG` (else
`en-US`; `de_AT.UTF-8` is "de-AT": that dictionary, else the base language's (`de`, else `de_DE`, else the shortest `de_*` Enchant lists), else en-US, the choice of
`spell_checker_choose_language`). A missing library is "unavailable". "Add" is Enchant's personal list; "Ignore" lasts for the
checker.

## Security keys (`linux/fido2.cpp`, `linux/webauthn_ceremony.cpp`)

WebAuthn is the security-key ceremony over libfido2 (`libfido2.so.1`, `dlopen`ed with the table of
`include/maicord/platform/desktop/fido2/abi.hpp`, checked by `tools/check_dlopen_abi.py fido2`). The library is optional: without it
`webauthn_platform_available()` is false and the sign-in says so at once, choosing another second factor first when the account has
one. No software authenticator exists and the WSL kernel has no `/dev/uhid` or `hidraw`, so real-key behaviour (hidraw access, PIN
and user-verification flows, `ACTION_TIMEOUT` pacing, platform authenticators) is not validated on hardware.

- `application_login_run_webauthn` is split in `auth.cpp` into `webauthn_begin` (guards, decoded challenge, credential buffer,
  captured screen) and `webauthn_finish` (screen checked again, credential to the server). On Windows the call between them is the
  blocking `windows_webauthn_authenticate`; on Linux it is `webauthn_ceremony_start`, and the end of the ceremony arrives as a wake
  (`wake_begin_webauthn`, `b` 0 begin, 1 PIN, 2 done, into `application_login_webauthn_progress`).
- The ceremony is one worker thread (a static `Ceremony`): it hashes the client data (SHA-256 of `webauthn_mfa_write_client_data`),
  then `fido2::run` lists keys with `fido_dev_info_manifest` (hidraw; it looks again every 250 ms while none is plugged in, until the
  request's timeout, 60 s when the server gives none), opens each and calls `fido_dev_get_assert` with the relying party, the client data
  hash, every allowed credential and user verification as asked (required: true, discouraged: false, preferred: left to the key).
- Outcomes (`fido2::Outcome`): a PIN request (`FIDO_ERR_PIN_REQUIRED`, or `FIDO_ERR_PIN_INVALID` with the attempts
  `fido_dev_get_retry_count` reports) is asked through the hook, which posts a wake with `b = kWebAuthnWakePin` and waits for
  `webauthn_ceremony_submit_pin`; `FIDO_ERR_ACTION_TIMEOUT` repeats until the deadline; no credential on any key is `not_registered`;
  keys that cannot be opened (the udev rules for hidraw, from `libfido2` or `libu2f-udev`) are `cannot_open`.
- The credential id, authenticator data (`fido_assert_authdata_ptr`, its CBOR byte-string header stripped: the raw accessor is
  libfido2 1.14, newer than Ubuntu 22.04's 1.10 and Debian 12's 1.12),
  signature and user handle go into `webauthn_mfa_write_assertion` (attachment `cross-platform`), the same JSON as Windows.
- Screens: `LoginSecurityKey` (Linux-only, with `LoginRuntime::security_key` and `security_key_pin`): the wait for the touch is the
  `submitting` screen ("Touch your security key."; Back and Esc work through `invalidate_auth()`, which cancels the ceremony with
  `fido_dev_cancel`, as does a switch of method or account); the PIN is typed in the MFA code field on the `mfa_required` screen,
  masked, labelled "SECURITY KEY PIN", sent with "Verify" at four characters or more (a wrong one asks again, with the attempts
  left). A late answer from a screen that is gone is joined and dropped.
- Registering a key (Settings > My Account > Security Keys > Add a Security Key, and verifying with a key there) uses the same
  ceremony: `webauthn_ceremony_start_creation` decodes Discord's creation challenge (`webauthn_mfa_decode_creation`: relying
  party discord.com, user, algorithms, excluded credentials, resident key, verification, attestation), hashes the client data of
  `webauthn.create` and runs `fido2::make`, which asks the first key that answers for `fido_dev_make_cred` with the first
  algorithm of the server's list the key accepts (ES256, EdDSA or RS256; `FIDO_ERR_UNSUPPORTED_ALGORITHM` tries the next),
  the same PIN steps, and `FIDO_ERR_CREDENTIAL_EXCLUDED` from every key present as `excluded`. `webauthn_ceremony_finish` builds
  the attestation object (the key's `fmt`, `attStmt` and `authData`; a "none" attestation, Discord's default, sends `none`, an
  empty statement and the AAGUID zeroed, as a browser does) and the credential JSON of the second POST. Only a resident key
  that the server *requires* is asked for as one, and hidraw keys are reported as `usb`. The account pages route the wakes by a
  token with its top bit set (`application_account_settings_webauthn_progress`, tried before the sign-in's); a dialog closed
  while the key waits cancels the ceremony. `windows_webauthn_register` is the Windows path (`WebAuthNAuthenticatorMakeCredential`).
- Tests: `maicord_linux_fido2` (a fake libfido2 table: success, PIN required, wrong PIN, blocked PIN, no device, no credential,
  never touched, cannot open, cancel while waiting, through `fido2::run` and the worker-thread ceremony; and registration:
  the algorithm fallback, exclusion, a full key, a refusal on the key and the attestation object through `fido2::make`),
  `maicord_webauthn_registration` (the creation challenge, client data, attestation object and credential JSON; Windows'
  MakeCredential needs a key, so only its request building and response parsing are tested),
  `maicord_linux_fido2_no_library` and `maicord_linux_webauthn_flow` (the sign-in over a fake ceremony on the headless window).

## Launch line

`src/app/linux/entry.cpp` answers `--version` first after the processor check (the build's number on standard output, exit 0;
it needs no display and no io_uring), and reads every other `argv` with `desktop_launch_arguments`, with the Windows command
line's option rules: `--startup`, `--url -- <link>`, a bare `discord://` argument and single-instance forwarding are the Windows
startup's.
