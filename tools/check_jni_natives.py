#!/usr/bin/env python3
"""Checks that every Android native method wakes the application's loop.

    check_jni_natives.py      (tools/check_source_rules.py runs it and its self-test with each Windows or Linux build)

Java calls a registered native outside the loop's turn (src/app/android/entry.cpp), so whatever it changes is drawn
only when the loop wakes. Each entry of a JNINativeMethod table under src/ must name its function through
jni_native<function>() (include/maicord/core/android/jni.hpp), which wakes the loop after the call, or through
jni_native_quiet<function>(), whose function wakes the loop itself when it changes something.

Exit status: nonzero when an entry does not.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TABLE = re.compile(r"JNINativeMethod\s+\w+\[\]\s*=?\s*\{(.*?)\};", re.S)
ENTRY = re.compile(r'\{\s*"(\w+)"\s*,\s*"[^"]*"\s*,\s*([^{}]*?)\s*\}')
WAKING = re.compile(r"^jni_native(?:_quiet)?<[\w:]+>\(\)$")


def failures(text):
    """The names of the table entries in `text` that do not go through jni_native."""
    return [name for table in TABLE.findall(text) for name, function in ENTRY.findall(table)
            if not WAKING.match(function)]


def sources():
    return sorted(path for path in (ROOT / "src").rglob("*.cpp") if b"JNINativeMethod" in path.read_bytes())


def self_test():
    sample = ('const JNINativeMethod natives[] = {\n    {"onBack", "(IF)V", jni_native<on_back>()},\n'
              '    {"text", "(II)V", jni_native_quiet<text>()},\n'
              '    {"onInsets", "(IIII)V", reinterpret_cast<void*>(on_insets)},\n};\n'
              'const JNINativeMethod more[]{{"onOpen", "(I)V", reinterpret_cast<void*>(on_open)}};\n')
    if failures(sample) == ["onInsets", "onOpen"]:
        return 0
    print("check_jni_natives: the self-test did not find the entry that skips jni_native")
    return 1


def main():
    status = 0
    for path in sources():
        for name in failures(path.read_text("utf-8")):
            print("%s: the native %s does not go through jni_native<>(), which wakes the loop"
                  % (path.relative_to(ROOT).as_posix(), name))
            status = 1
    return status


if __name__ == "__main__":
    sys.exit(main())
