# **ON HOLIDAYS TILL JAN 4TH!!!**

<div align="center">

<img src=".github/assets/banner.svg" alt="MaiCord, a lightweight native Discord client for Windows, Linux and Android" width="100%">

**A lightweight, native Discord client for Windows, Linux and Android (experimental).**<br>
Written from scratch in C++ and drawn on the GPU. No Electron and no browser engine: each client is one program of
about 6 MB.

[![Latest release](https://img.shields.io/github/v/release/maj113/MaiCord?sort=semver&display_name=tag)](https://github.com/maj113/MaiCord/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/maj113/MaiCord/total)](https://github.com/maj113/MaiCord/releases)
[![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20Android-informational)](#requirements)
[![License](https://img.shields.io/badge/license-MPL--2.0-brightgreen)](LICENSE)
[![CI](https://github.com/maj113/MaiCord/actions/workflows/ci.yml/badge.svg?branch=master)](https://github.com/maj113/MaiCord/actions/workflows/ci.yml)

**[Download](https://maicord.com/#download)** · [Website](https://maicord.com/) ·
[Themes, effects and plugins](https://maicord.com/plugins/) · [Changelog](https://maicord.com/#changelog)

<br>

<picture><source srcset=".github/assets/hero.avif" type="image/avif"><img src=".github/assets/hero.webp" alt="MaiCord in the Silk Waves theme on a September night, its violet ribbon drifting behind a busy #general channel. Channel tabs fill the title bar (#general open, three more channels and a media tab playing a trailer), with the server's name beside the window buttons. Juniper finishes typing and posts, reactions land and Ada replies with a code block; Mai sends a party GIF with /gif, then runs /release and a bot answers with a release card and link buttons. Around the chat: the server list, a channel list led by the Server Hub and Channels &amp; Roles, and a member list with role gradients on names, name styles, activities and server tags." width="100%"></picture>

<sub>Every name, message and image on screen is made-up demo content.</sub>

</div>

> [!WARNING]
> MaiCord is an **unofficial** third-party client. It is not affiliated with, endorsed by or supported by Discord Inc.
> Using third-party clients may violate [Discord's Terms of Service](https://discord.com/terms) and could put your
> account at risk. Use it at your own discretion. See the [FAQ](#faq).

## About

MaiCord is an unofficial Discord desktop and mobile client written in freestanding C++23 (no STL, CRT, exceptions or
RTTI). It shapes and rasterizes its own text and draws its own interface with Direct3D 11 on Windows and OpenGL ES on
Linux (Wayland) and Android. It redraws only what changes, so an idle window uses no measurable CPU time.

It has text chat, voice and video with Discord's end-to-end encryption, Go Live screen sharing, and themes, GPU
background effects and native plugins from a reviewed catalog or your own files.

## Status

The latest release is **[0.9.1](https://github.com/maj113/MaiCord/releases/tag/v0.9.1)** (16 December 2026).

| System | State | Downloads of 0.9.1 | Program |
| --- | --- | --- | --- |
| Windows 10 1809+ and 11, x64 | stable | portable zip, 5.0 MB | `MaiCord.exe`, 6,176,768 bytes |
| Linux x86-64, Wayland, glibc or musl | stable | tarball 5.0 MB, AppImage 5.6 MB, `.deb` 4.7 MB, `.rpm` 4.8 MB, Arch package 5.3 MB; apt, dnf and pacman repositories | `maicord`, 6,236,312 bytes |
| Android 13+, 64-bit ARM | experimental (since 0.9.0) | APK, 5.3 MB | |

- **Update channels.** *Stable* gets the tagged releases. *Preview* gets a build of every change to `master` that
  passes CI. Choose the channel in *Settings > Updates*. Both channels are signed, and the client checks every
  update against a key built into it before it installs the update.
- **Android** follows the layout of Discord's mobile app. Not on Android yet: plugins, security keys, push-to-talk and
  custom keybinds, title bar tabs, Registered Games, Streamer Mode and spoken notifications. Expect faults from some
  phones' GPU drivers.
- **Open work** is in the [issues](https://github.com/maj113/MaiCord/issues): missing Discord features have the
  [parity](https://github.com/maj113/MaiCord/issues?q=is%3Aopen+label%3Aparity) label (for example the decorations
  toggle, middle-click autoscroll and text file previews), and requests such as
  [proxy support](https://github.com/maj113/MaiCord/issues/38) have the
  [enhancement](https://github.com/maj113/MaiCord/issues?q=is%3Aopen+label%3Aenhancement) label.

<details>
<summary><b>Measured numbers</b></summary>

| | Windows | Linux |
| --- | --- | --- |
| Download | 5.0 MB zip, portable | 5.0 MB tarball or 5.6 MB AppImage |
| Executable | one 6,176,768-byte EXE | one 6,236,312-byte program |
| On disk | the EXE plus its profile fonts and license notices, ~9 MB together | the same, ~9 MB together |
| Dependencies | only DLLs that ship with Windows | the C library, and what a desktop has: OpenSSL, Wayland, EGL and GLES |
| First frame | ~0.1 s | ~0.6 s (Mesa d3d12) to ~0.9 s (llvmpipe, software) |
| Idle | no CPU time measured over 20 s | the same: 0.00% CPU, under one wakeup a second |
| Memory at the login screen | 54 MB working set | ~165 MB resident, mostly the GPU driver's libraries; the program's own image and heap are ~13 MB |

Measured on one machine (Ryzen 7 5800X, Radeon RX 9070 XT): a Release build on Windows, and the Linux build in WSL2
under headless sway, each on a fresh profile at the signed-out screen, with the idle figures over 20 seconds. The
executable and download sizes are 0.9.1's (downloads in binary megabytes, as GitHub shows them), the Linux figures
0.7.0's, and the Windows startup, idle and memory figures 0.6.6's. Other machines and drivers differ, Linux memory most
of all.

</details>

## Features

<table>
  <tr>
    <td width="50%" valign="top">
      <picture>
        <source media="(prefers-color-scheme: light)" srcset=".github/assets/screens/chat-light.webp">
        <img src=".github/assets/screens/chat.webp" alt="A server channel: an image and a link preview with reactions, a reply, a role mention, names in their role gradients and name styles, server tags, the typing line and the member list by role" width="100%">
      </picture><br>
      <b>Chat.</b> Markdown, embeds, replies, reactions and role mentions; names in role gradients and name styles.
    </td>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/profile.webp" alt="A profile popout open beside the chat, with a banner, bio, server tag, role and a game activity card, over the member list grouped by role" width="100%"><br>
      <b>Profiles.</b> Profile cards with banners, bios and roles; member lists with activities.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/servers.webp" alt="An art server's gallery channel with two pixel-art night scenes, reactions, and members by role with name styles and activities" width="100%"><br>
      <b>Servers and media.</b> Image posts, reactions, member activities, server tags and unread badges.
    </td>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/themes.webp" alt="Settings, Appearance in the Aurora theme: Light, Dark and AMOLED bases, gradient colour themes, buttons to customize the theme and browse effects, and the MaiCord version under the sidebar" width="100%"><br>
      <b>Appearance.</b> Light, dark and AMOLED bases, gradient themes and a theme editor.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/hub.webp" alt="The Server Hub page: the server's banner with its online, member and boost counts, a Most Game Time leaderboard with medals, play times and game icons, Popular Games with covers, and a text widget" width="100%"><br>
      <b>Server Hub.</b> A server's hub as a page: its banner, Most Game Time and Popular Games.
    </td>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/channels-roles.webp" alt="Channels &amp; Roles on its Browse Channels tab: each category with a Follow Category box over its channels, and a follow box and the last activity for each channel" width="100%"><br>
      <b>Channels &amp; Roles.</b> Answer the server's questions, and follow the channels and categories you want.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/themes-store.webp" alt="Settings, Themes: catalog themes such as Deep Ocean, Fjord, High Contrast, Neon Grid, Obsidian and Rose Dusk with previews, swatches and Install buttons" width="100%"><br>
      <b>Themes.</b> Colours, type, spacing and motion; themes can follow the time of day.
    </td>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/effects.webp" alt="Settings, Effects: animated backgrounds such as ASCII rain, Aurora, Film grain, Plasma, Silk Waves and Soft bokeh with previews and Install buttons" width="100%"><br>
      <b>Background effects.</b> Animated GPU backgrounds behind the whole window.
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <img src=".github/assets/screens/plugins.webp" alt="Settings, Plugins: catalog plugins with descriptions, an access level for each, filter chips and Install buttons" width="100%"><br>
      <b>Plugins.</b> Native plugins from a signed, reviewed catalog; permissions you approve.
    </td>
    <td width="50%" valign="top">
      <b>Tabs.</b> Pin channels and DMs in the title bar, and open pictures, videos and audio as pages of their own that keep playing in the background.
      <br><br>
      <b>Voice.</b> End-to-end encrypted voice (DAVE), push-to-talk, soundboard, Go Live screen sharing, and watching streams and cameras.
      <br><br>
      <b>Accounts.</b> Two-factor and QR sign-in, up to five saved accounts, and account settings as in Discord.
      <br><br>
      <b>Desktop.</b> Notifications, tray, spellcheck and screen readers on both systems.
      <br><br>
      More under <i>Everything else</i> below.
    </td>
  </tr>
  <tr>
    <td colspan="2" valign="top">
      <img src=".github/assets/screens/linux-windows.webp" alt="The same MaiCord channel side by side, labelled Windows, Direct3D 11 and Linux, Wayland, OpenGL ES" width="100%"><br>
      <b>Windows and Linux.</b> The same client on both: Direct3D 11 on Windows, Wayland and OpenGL ES on Linux.
    </td>
  </tr>
</table>

<details>
<summary><b>Everything else</b></summary>

**Chat**
- Discord markdown, syntax-highlighted code blocks and
  [ANSI colored text](https://gist.github.com/kkrypt0nn/a02506f3712ff2d1c8ca7c9e0aed7c06)
- Rich embeds with image galleries, link previews, stickers and custom emoji
- Replies (with timestamps on the preview), forwards, pins, reactions, threads, forum posts and polls (create and vote)
- Role colors on mentions and in voice participant lists; display name styles (name fonts, effects and role gradients)
  where Discord shows them, with a switch in Settings > Accessibility
- Game mentions: type `@game` to search Discord's game catalogue; mentions show as chips with the game's icon and open
  its game profile (details, links and the friends playing it)
- Slash commands, including Discord's built-in ones, and app buttons, select menus, modals and Components V2 layouts
- Record and send voice messages
- Emoji, GIF and sticker picker that syncs your Discord favorites
- Paste screenshots straight from the clipboard; drag and drop files
- Image zoom: hold <kbd>Ctrl</kbd> over an image in chat, or hold the mouse button on an image in the viewer; scroll for
  the zoom, <kbd>Shift</kbd>+scroll for the lens size
- Search with `from:`, `in:`, `has:`, `mentions:` and `pinned:` filters, an inbox for mentions, and a Quick Switcher on
  <kbd>Ctrl</kbd>+<kbd>K</kbd>
- Tabs in the title bar (Settings > Appearance > Layout, off by default): pin channels and DMs, or choose *Open in new
  tab* on a picture, video, audio file or voice message (its context menu, an embed's, or the image viewer's toolbar) to
  give it a page of its own with a player. A video or track keeps playing, with sound, while you work in another tab;
  unread channels show a dot. <kbd>Ctrl</kbd>+<kbd>T</kbd> pins, <kbd>Ctrl</kbd>+<kbd>W</kbd> closes,
  <kbd>Ctrl</kbd>+<kbd>Tab</kbd> and <kbd>Ctrl</kbd>+<kbd>1</kbd> to <kbd>9</kbd> switch. Channel tabs come back after a
  restart; a version without tabs cannot read that file and starts with its last-channel memory empty
- Pinned DMs: right-click a DM or group DM and choose *Pin to top* to keep it at the top of the list, above a divider.
  Drag the pinned DMs, or use *Move up* and *Move down*, to change their order. The list stays on this computer and
  comes back after a restart. A version without pinned DMs cannot read that file and starts with its last-channel
  memory and tabs empty
- Connection status in the title bar: *Connecting…* with a spinner while MaiCord connects or reconnects, *Connected*
  for a moment when the connection comes back, and *Disconnected* with the countdown to the next try, or *Connection
  failed* once the retries stop. A short drop shows nothing, and screen readers hear each change

**Voice and video**
- Voice channels with Discord's end-to-end encryption (DAVE)
- Push-to-talk, per-user volume, soundboard and stage channels; voice channel user limits, and Disconnect in the voice
  member menu with Move Members
- Sounds when you join or leave a voice channel, and a different one when the connection drops (Settings > Voice &
  Video > Sounds: on or off, and their volume)
- Watch Go Live streams and cameras, decoded on the GPU
- Go Live: share a screen or window (with its sound), encoded on the GPU and end-to-end encrypted, at Discord's
  resolutions and frame rates up to your Nitro's or the server's boost tier, or at any of them with "Unlock all
  qualities" (off by default); stream mode and quality settings, your own tile with its viewers. On Linux the
  desktop's share dialog picks the source (PipeWire and xdg-desktop-portal)

**Servers**
- Server settings: profile with banner upload, Server Tag, roles and permissions, members, bans, audit log, emoji,
  stickers, soundboard and invites; join access (rules screening, join applications, Server Discovery), Community setup
  and overview, server templates, and integrations (command permissions, AutoMod, webhooks)
- Scheduled events, per-server profiles and privacy, and community onboarding: Channels & Roles with its questions and
  Browse Channels to follow channels and categories
- The Server Hub as a page: the server's banner, Most Game Time and Popular Games
- Server folders: opening one closes the others
- Hidden channels are listed with a lock and a summary of who can see them; nothing is fetched from them
- Announcement channels you cannot post in offer *Follow*: pick a channel of a server where you can manage webhooks,
  and the announcements post there too

**Accounts**
- Password sign-in with two-factor authentication (security keys, Windows Hello on Windows, authenticator apps, backup
  codes, SMS), QR login and CAPTCHA support
- Up to five saved accounts with quick switching
- Full profile editor: avatar cropping, banner, decorations, effects and profile colors
- Profiles laid out like Discord's: Board, Activity, Mutual Friends and Mutual Servers, connected accounts and one
  activity card everywhere
- Account settings: username, e-mail, phone, password, authenticator app, SMS, security keys and backup codes,
  disable and delete; Devices, Data and Privacy, Connected Apps, and blocked and ignored lists
- Home: a "Find or start a conversation" bar; Friends: Online, All and Pending (with its badge) in the header with
  search, activity lines and usernames on hover, Add Friend by username with an optional note, friend nicknames that
  name your DMs, a voice call from a friend's menu, and Active Now with your friends' games and voice channels; a
  Message Requests page (Requests and Spam) to accept or ignore DMs from people you may not know

**System integration**
- Native notifications, a tray icon and an unread badge: Windows toasts, the taskbar and the Win32 tray; on Linux the
  desktop portal or D-Bus, a StatusNotifier tray icon and the launcher badge
- Spellcheck and IME input through the Windows text services; Enchant and the Wayland text-input protocol
  on Linux
- Screen reader support through UI Automation on Windows and AT-SPI (Orca) on Linux
- Accessibility settings as in Discord: a live preview, UI density, text size in chat (messages, replies, embeds and the
  draft; the interface keeps its size), zoom level
  (<kbd>Ctrl</kbd>+<kbd>+</kbd>/<kbd>-</kbd>/<kbd>0</kbd>), saturation, role colour styles, always-underlined links,
  reduced motion that can follow the system, image descriptions (ALT) and the text-to-speech rate; `/tts` messages
  and "Speak all messages out loud" read through the system voice
- Streamer Mode: hides invite links and personal information, silences sounds and notifications, has its own keybind,
  can turn itself on while OBS or XSplit runs (opt-in), and on Windows keeps the window out of screen captures
- Custom keybinds in Settings > Keybinds, on keys or the middle and side mouse buttons
- The window opens where you closed it: size, place and maximized state (on Linux the size and maximized state)
- Signed automatic updates from GitHub releases (see [Install](#install) for what updates itself on Linux)

**Android (experimental)**
- The layout of Discord's mobile app, on phones and tablets
- Sign-in with a password, an authenticator app, SMS, a backup code or a QR code; *Scan QR Code* in Settings signs a
  computer in; several accounts
- Servers, DMs, threads, forums, search, notifications, For Later, Server and Channel Settings, themes and background
  effects
- Voice and video calls with your camera, screen sharing, picture-in-picture, Bluetooth and headset buttons
- Shares from other apps, Discord links, TalkBack and the system font size
- Notifications while the app is closed come from the optional *Stay connected* background service, because Discord
  gives third-party clients no push channel

</details>

## Themes, effects and plugins

Browse and install them in **Settings > Themes**, **Settings > Effects** and **Settings > Plugins**, from a
`maicord://` link, or from a file. The catalog is also on the web:
[themes](https://maicord.com/themes/) · [effects](https://maicord.com/effects/) · [plugins](https://maicord.com/plugins/),
with entries from the [MaiCord-plugins](https://github.com/maj113/MaiCord-plugins) repository.

<table>
  <tr>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/silk-waves.avif" type="image/avif"><img src=".github/assets/effects/silk-waves.webp" alt="MaiCord with Silk Waves behind the chat: a glowing cloth ribbon folding over a night sky, with glinting flakes" width="100%"></picture><br><b>Silk Waves</b></td>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/aurora.avif" type="image/avif"><img src=".github/assets/effects/aurora.webp" alt="MaiCord with Aurora behind the chat: soft curtains of light drifting across the top of the window" width="100%"></picture><br><b>Aurora</b></td>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/bokeh.avif" type="image/avif"><img src=".github/assets/effects/bokeh.webp" alt="MaiCord with Soft bokeh behind the chat: out-of-focus discs drifting upward in three depth layers" width="100%"></picture><br><b>Soft bokeh</b></td>
  </tr>
  <tr>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/plasma.avif" type="image/avif"><img src=".github/assets/effects/plasma.webp" alt="MaiCord with Plasma behind the chat: flowing bands of colour tinted toward the theme" width="100%"></picture><br><b>Plasma</b></td>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/starfield.avif" type="image/avif"><img src=".github/assets/effects/starfield.webp" alt="MaiCord with Starfield behind the chat: layers of twinkling stars drifting sideways" width="100%"></picture><br><b>Starfield</b></td>
    <td width="33%" align="center"><picture><source srcset=".github/assets/effects/wave-lines.avif" type="image/avif"><img src=".github/assets/effects/wave-lines.webp" alt="MaiCord with Wave lines behind the chat: thin horizontal lines rippling down the window" width="100%"></picture><br><b>Wave lines</b></td>
  </tr>
</table>

- **Themes** are JSON files that start from the Dark, Light or AMOLED base and can override any design token, name an
  animated background, and change with the time of day.
- **Background effects** are `.mcfx` packages of shaders and textures: data, not code. MaiCord validates them and caps
  the GPU time an effect may use. One file serves every system.
- **Plugins** run on Windows and Linux. They are native code (a DLL on Windows, a shared object on Linux) with a stable
  C ABI and a header-only C++ SDK. Catalog plugins are built by CI from reviewed source and listed in a signed index;
  you approve each plugin's permissions and network hosts before any of its code runs, and they install, update, roll
  back and toggle without a restart. Plugins are native code, so only install ones you trust.
- Anything not from the catalog is marked *not reviewed*, shown with a live preview first, and never updates on its own.

**Make your own:** the [plugin SDK](include/maicord/sdk/README.md), [sample plugins](samples/plugins) and
[sample effects](samples/effects), the [`maicord-plugin`](tools/maicord-plugin) tool (create, build, check and pack;
Developer Mode hot-reloads as you rebuild), and the guides at [maicord.com/plugins/develop](https://maicord.com/plugins/develop/)
and [maicord.com/effects/develop](https://maicord.com/effects/develop/). The theme format is described in
[assets/themes/README.md](assets/themes/README.md) and the effect format in
[samples/effects/README.md](samples/effects/README.md#the-mcfx-package).

## Install

The [download section of maicord.com](https://maicord.com/#download) picks the right file for your system. Every file
is also on the [latest release](https://github.com/maj113/MaiCord/releases/latest) page.

<details open>
<summary><b>Windows</b></summary>

1. Download `MaiCord-<version>-windows-x64.zip` from the [latest release](https://github.com/maj113/MaiCord/releases/latest).
2. Extract it anywhere you can write to, for example `%LOCALAPPDATA%\Programs\MaiCord`.
3. Run `MaiCord.exe`. No installer or admin rights are needed.

MaiCord keeps its settings and saved sign-ins in `%LOCALAPPDATA%\MaiCord` and updates itself. Every update is checked
against a signature built into the client before it is installed, and it replaces `MaiCord.exe` in place when you
choose *Restart to update*, so the folder must stay writable.

</details>

<details open>
<summary><b>Linux</b></summary>

| You | Do |
| --- | --- |
| Any distribution, one command | `curl -fsSL https://github.com/maj113/MaiCord/releases/latest/download/install.sh \| sh` installs under `~/.local` without root, checks a signature and a SHA-256 before it unpacks anything, and updates itself |
| Any distribution, one file | Download `MaiCord-<version>-x86_64.AppImage` from the [latest release](https://github.com/maj113/MaiCord/releases/latest), `chmod +x` it and run it. `./MaiCord-<version>-x86_64.AppImage --integrate` adds the menu entry and the `discord://` handler |
| Debian, Ubuntu, Mint | `sudo curl -fsSLo /etc/apt/sources.list.d/maicord.sources https://maj113.github.io/MaiCord/repo/maicord.sources && sudo apt update && sudo apt install maicord` |
| Fedora, openSUSE, RHEL-likes | `sudo curl -fsSLo /etc/yum.repos.d/maicord.repo https://maj113.github.io/MaiCord/repo/maicord.repo && sudo dnf install maicord` (openSUSE: `zypper addrepo` the same file) |
| Arch, Manjaro, EndeavourOS | the signed pacman repository below, then `sudo pacman -Syu maicord` |
| NixOS, Nix | `nix run 'github:maj113/MaiCord?dir=packaging/nix'` |
| Alpine, Void (musl) | the `-musl` tarball or AppImage of the release |

```sh
curl -fsSL https://maj113.github.io/MaiCord/repo/maicord.asc | sudo pacman-key --add -
sudo pacman-key --lsign-key 27EFAD9C252F3E39887CA28EACB877AA84964FC8
printf '\n[maicord]\nSigLevel = Required\nServer = https://maj113.github.io/MaiCord/repo/arch/$arch\n' | sudo tee -a /etc/pacman.conf >/dev/null
```

The release also has the `.deb`, `.rpm`, Arch package and tarballs (`maicord-<version>-linux-x86_64.tar.gz`, and
`-musl`) with their checksums. The one-command installer, the tarball install and the glibc AppImage update themselves
from *Settings > Updates*, from the same signed manifests as Windows; a package from a repository is updated by your
package manager, and the musl AppImage by AppImageUpdate. MaiCord keeps its data in `$XDG_DATA_HOME/maicord`
(`~/.local/share/maicord`) for every install. [`packaging/README.md`](packaging/README.md) has every format and its
details.

</details>

<details open>
<summary><b>Android (experimental)</b></summary>

1. Download `MaiCord-<version>-android-arm64.apk` from the [latest release](https://github.com/maj113/MaiCord/releases/latest)
   on the phone.
2. Open it and allow your browser or file manager to install apps when Android asks.

The APK from the release updates itself from *Settings > Updates*: Android asks once to allow MaiCord to install
apps, then asks you to confirm each update. An APK that you build yourself cannot use the updater. Keep Discord's own
app if you depend on it.

</details>

### Requirements

<details>
<summary><b>Windows</b>: Windows 10 version 1809 or later, or Windows 11, 64-bit, an Intel Haswell, AMD Excavator or Zen processor or newer, and a Direct3D 11 GPU with Tiled Resources Tier 1 and a WDDM 2.0 driver</summary>

- Windows 10 version 1809 or later, or Windows 11, 64-bit
- An Intel Haswell (2013) or AMD Excavator (2015) or Zen (2017) processor, or newer. On Intel that is a 4th generation
  Core i3, i5 or i7 (i3/i5/i7-4xxx) or newer; many Pentium, Celeron and Atom models, newer ones too, are not enough.
  MaiCord refuses to start on an older processor and says so
- A GPU with Direct3D 11 (feature level 11_0) and Tiled Resources Tier 1 (Direct3D 11.2)
- A graphics driver of WDDM 2.0 or newer, with Direct3D 11 fences: the GPU maker's current Windows 10 driver for every
  GPU above is one (NVIDIA Fermi and later, AMD GCN and later, Intel Broadwell and later)
- MaiCord refuses to start on a GPU or driver below these and says so

</details>

<details>
<summary><b>Android</b>: Android 13 or later on 64-bit ARM</summary>

- Android 13 (API 33) or later
- A 64-bit ARM processor with Armv8.0-A, NEON, CRC32, AES and PMULL; MaiCord checks for them when it starts
- A GPU driver with OpenGL ES. Drivers differ from phone to phone: the Adreno, Mali and PowerVR faults found so far are
  fixed, and a background effect that crashes on a phone is turned off there until the next update

</details>

<details>
<summary><b>Linux</b>: x86-64 (Intel Haswell, AMD Excavator or Zen, or newer), Linux 6.1+, a Wayland session, glibc 2.34+ or musl</summary>

- An x86-64 processor as on Windows (Intel Haswell, AMD Excavator or Zen, or newer), and Linux 6.1 or
  newer: the network loop runs on io_uring, so a system that disables it (`kernel.io_uring_disabled`, Docker's and
  Podman's default seccomp profile) is refused at startup with the cause named. Stock Ubuntu 22.04 and RHEL 9 kernels
  are older than 6.1
- glibc 2.34 or newer, or musl (Alpine, Void, Chimera). The release is checked in containers of Ubuntu 22.04, Debian 12,
  AlmaLinux 9, Fedora, Arch, NixOS, Alpine, Void and Chimera
- A Wayland compositor: there is no X11 backend. MaiCord draws its own title bar, so it needs no server-side
  decorations. It has been run on sway, Weston and KDE Plasma (KWin)
- A GPU driver with OpenGL ES 3.1 over EGL and image copies (Mesa, or NVIDIA)
- OpenSSL 3 or 4, libwayland, libxkbcommon and EGL/GLES; used when present: PulseAudio or PipeWire's Pulse server
  (sound), fontconfig, Enchant (spellcheck), libfido2 (security keys), VA-API, OpenH264 and dav1d (video),
  PipeWire (screen sharing), speech-dispatcher, and the desktop portals and a Secret Service (notifications, file
  dialogs, saved sign-ins)

</details>

## Building from source

MaiCord builds with [Zap](https://github.com/maj113/zap), an LLVM fork that also ships the build tool (`zap-build`).
`tools/llvm_toolchain.json` pins one Zap release; the first run of `tools\build.cmd` or `tools/build.sh` downloads
it, checks its SHA-256 and caches it. Another LLVM also builds MaiCord, with a bigger client. Each client has a size
budget of 6,500,000 bytes (the Linux program stripped).

**Windows** needs two Visual Studio 2026 Build Tools components, the MSVC x64 toolset and the Windows SDK (import
`.vsconfig` in the Visual Studio Installer; no IDE or developer shell) and Python 3.10+.

```bat
git clone https://github.com/maj113/MaiCord.git
cd MaiCord
tools\build.cmd
```

**Linux** needs Ubuntu 24.04+, Debian 13+ or similar (glibc 2.38; WSL2 works) with Python 3, git, curl and rsync;
`sh tools/build.sh --install` installs them on Debian and Ubuntu. Older systems build with a stock LLVM
([CONTRIBUTING.md](CONTRIBUTING.md#linux)).

```sh
git clone https://github.com/maj113/MaiCord.git
cd MaiCord
sh tools/build.sh
```

**Android**: `tools\build.cmd -Android` builds the APK on Windows; it needs the Android SDK and a JDK
([CONTRIBUTING.md](CONTRIBUTING.md#android)).

Add `-Test` (or `--test`) to build and run the test suite. Toolchain details, build outputs, tests and the project
layout are in [CONTRIBUTING.md](CONTRIBUTING.md#building-and-testing).

## Reporting bugs

Use the [issue forms](https://github.com/maj113/MaiCord/issues/new/choose): one each for Windows, Linux and Android
bugs, performance problems, missing Discord features and feature requests. A bug report needs the log:

- Windows: `maicord.log` in `%LOCALAPPDATA%\MaiCord\logs`
- Linux: `maicord.log` in `~/.local/state/maicord/logs` (`$XDG_STATE_HOME/maicord/logs`)
- Android: a logcat captured right after the fault (the Android form shows how)

MaiCord keeps passwords, tokens and message content out of its log. Report security problems privately, as
[SECURITY.md](SECURITY.md) describes.

## FAQ

<details>
<summary><b>Is this allowed by Discord?</b></summary>

MaiCord is not made, endorsed or supported by Discord. Discord's [Terms of Service](https://discord.com/terms) (section 9,
*Restrictions on your use of Discord's services*) forbid "using any unauthorized software designed to modify the
services", and Discord has not authorized MaiCord. Using it may violate those terms and could put your account at risk.
It is your choice to make; if your account matters to you, weigh that first.

</details>

<details>
<summary><b>Is my token safe?</b></summary>

Your sign-ins stay on your device. On Windows they are in `%LOCALAPPDATA%\MaiCord`, encrypted with Windows Data
Protection for your Windows account. On Linux they are in `~/.local/share/maicord`, encrypted with a key held by your
desktop's Secret Service keyring (or a private `0600` key file when there is none). On Android they are in the app's
private storage, encrypted with a key that the Android Keystore holds and never exports. MaiCord sends the token only to
Discord. Plugins get no function that exposes tokens, credentials or cookies, but they are native code, so only install
ones you trust. The code is all here to read, and updates are checked against a signature before they install.

</details>

<details>
<summary><b>Why not Electron?</b></summary>

The official desktop app is a web page running in a bundled browser. MaiCord draws its own interface on the GPU and
only redraws what changes, so it is one small program that starts in about 0.1 s on Windows and uses no measurable CPU
time when idle. See the [measured numbers](#status).

</details>

<details>
<summary><b>Which features are missing?</b></summary>

- Sending camera video on Windows and Linux (Android calls send your camera; on every system you can share your
  screen, join voice and watch streams and cameras)
- macOS, iOS, and X11 on Linux (it needs a Wayland session)
- On Android: plugins, security keys, push-to-talk and custom keybinds, title bar tabs, Registered Games, Streamer Mode
  and spoken notifications
- A Windows installer (the zip is portable)
- More plugin APIs: on-demand Discord fetches and the voice panel
- Other Discord features, tracked in [issues](https://github.com/maj113/MaiCord/issues?q=is%3Aopen+label%3Aparity)

</details>

## Contributing

Bug reports, ideas and pull requests are welcome; please read [CONTRIBUTING.md](CONTRIBUTING.md) first.

## License

MaiCord is licensed under the [Mozilla Public License 2.0](LICENSE). Changes to MaiCord's own files must be shared under
the MPL when you distribute them; plugins and themes that only use the public SDK and theme format can use any license.

<details>
<summary>Bundled third-party components</summary>

Release builds include their notices in the `licenses` and `fonts` folders.

| Component | License | Notice |
| --- | --- | --- |
| [Opus](https://opus-codec.org/) specification tables and libopus 1.6.1 encoder tuning data | BSD-3-Clause | [`assets/licenses/Opus-BSD.txt`](assets/licenses/Opus-BSD.txt) |
| [Lucide](https://lucide.dev/) icons | ISC | [`third_party/lucide/LICENSE`](third_party/lucide/LICENSE) |
| [Twemoji](https://github.com/jdecked/twemoji) flag artwork | CC BY 4.0 | [`assets/licenses/Twemoji-graphics.txt`](assets/licenses/Twemoji-graphics.txt) |
| Unicode data | Unicode License v3 | [`assets/licenses/Unicode-3.0.txt`](assets/licenses/Unicode-3.0.txt) |
| [gemoji](https://github.com/github/gemoji) emoji aliases | MIT | [`assets/licenses/gemoji-MIT.txt`](assets/licenses/gemoji-MIT.txt) |
| [Emojibase](https://emojibase.dev/) shortcodes (incl. JoyPixels and emoji-data presets) | MIT | [`assets/licenses/emojibase-MIT.txt`](assets/licenses/emojibase-MIT.txt) |
| [ICU](https://icu.unicode.org/) 78.3 Thai word list | Unicode License v3 and ICU 1.8.1–57.1 license | [`assets/licenses/ICU-Thai-dictionary.txt`](assets/licenses/ICU-Thai-dictionary.txt) |
| [PyThaiNLP](https://github.com/PyThaiNLP/pythainlp) 5.3.8 Thai word list | CC0 1.0 | [`assets/licenses/PyThaiNLP-corpus.txt`](assets/licenses/PyThaiNLP-corpus.txt) |
| Profile display fonts | SIL Open Font License 1.1 | [`assets/fonts/`](assets/fonts/README.md) |
| MaiCord notification sounds (original) | CC0 1.0 | [`assets/licenses/MaiCord-sounds.txt`](assets/licenses/MaiCord-sounds.txt) |

</details>

## Disclaimer

MaiCord is an independent project and is not affiliated with, authorized by or endorsed by Discord Inc. "Discord" and
related marks are trademarks of Discord Inc. MaiCord is provided "as is", without warranty of any kind.
