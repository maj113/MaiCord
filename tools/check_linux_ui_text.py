#!/usr/bin/env python3
"""Checks that the Linux or Android client names no other system in the text it shows.

Usage: check_linux_ui_text.py [--android] IMAGE

Shared code says "Windows" where the Windows build means the operating system; the Linux build picks another
wording at compile time (include/maicord/core/os_text.hpp, the Linux text of src/app/settings/catalog.cpp). This
reads the image's printable text and fails when a run of it names "Windows" as a word, so a string that was added
without a Linux wording is found by the build and not by a user. With --android (libmaicord.so, after each link:
rules/android.txt) a run also fails when it names Linux, the desktop or the computer, names a Linux-only
library or setup (libfido2, udev rules), or shows a path of another system: a Windows environment variable
(%LOCALAPPDATA%, %APPDATA%), a drive path (C:\\) or a home-relative Linux path (~/.local). The phone's wording is the
third text of MAICORD_OS_TEXT3 and the Android table of catalog.cpp. A run that is not valid UTF-8 is machine code or
binary data, not text (as code bytes that happen to read "\x80R:\\"), and is skipped.
"""
import re
import sys

RUN = re.compile(rb"[\x20-\x7e\xc2-\xf4\x80-\xbf]{6,}")
FORBIDDEN = re.compile(rb"\bWindows\b")
ANDROID_FORBIDDEN = re.compile(rb"\bWindows\b|\bLinux\b|\b[Dd]esktop\b|\b[Cc]omputer\b|\blibfido2\b|\budev\b|"
                               rb"%[A-Z][A-Z0-9_]{2,}%|\b[A-Z]:\\|~/\.")
ALLOWED = [
    re.compile(rb"Windows NT"),  # a user agent the client sends
]
ANDROID_ALLOWED = ALLOWED + [
    re.compile(rb"\.exe\b"),  # the names of the processes the game detection knows
    re.compile(rb"^[Dd]esktop$"),  # a game's platform (game_profile.cpp) and a log component
    re.compile(rb"Desktop Invite Modal"),  # the location an invite request reports to Discord
    re.compile(rb"[a-z_]\.desktop\b"),  # a settings catalog key (notifications.desktop)
]


def main(argv):
    android = len(argv) == 3 and argv[1] == "--android"
    if len(argv) != 2 and not android:
        print(__doc__)
        return 2
    forbidden, allowed = (ANDROID_FORBIDDEN, ANDROID_ALLOWED) if android else (FORBIDDEN, ALLOWED)
    with open(argv[-1], "rb") as image:
        data = image.read()
    found = []
    for run in RUN.finditer(data):
        text = run.group(0)
        try:
            text.decode("utf-8")
        except UnicodeDecodeError:
            continue
        if forbidden.search(text) and not any(rule.search(text) for rule in allowed):
            found.append(text.decode("utf-8", "replace"))
    for text in found:
        print("names another system: " + text)
    print("%s: %d text runs name another system" % (argv[-1], len(found)))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
