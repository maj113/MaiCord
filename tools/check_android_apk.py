#!/usr/bin/env python3
"""Checks a packed MaiCord APK (tools\build.cmd -Android) against the budgets of the Android release:

    check_android_apk.py APK

  * the APK is at most 8,000,000 bytes;
  * the data of lib/arm64-v8a/libmaicord.so starts at 16 KiB: the manifest, the resources and classes.dex all fit in
    the alignment gap before it, so they make the APK no larger (tools/pack_apk.java writes the library stored, last
    and 16 KiB-aligned, and the scheme v2 signing block alone after it);
  * the library has exactly one initializer, the DT_INIT_ARRAY entry of record_startup (src/core/android/process.cpp):
    a C++ global that needs a dynamic initializer is a build error (-Wglobal-constructors), and this catches one from
    a C source, which nothing diagnoses.

CI runs it on the APK it builds (.github/workflows/ci.yml). Exit status: nonzero when a rule fails; each failure is
printed.
"""

import struct
import sys
import zipfile

APK_MAXIMUM_BYTES = 8_000_000
LIBRARY = "lib/arm64-v8a/libmaicord.so"
PAGE = 16384
PT_DYNAMIC = 2
DT_INIT, DT_INIT_ARRAYSZ, DT_PREINIT_ARRAYSZ = 12, 27, 33


def initializer_failures(image):
    """The library's one initializer is record_startup (the environment and the page size, which the loader's
    auxiliary vector holds before any code runs). Every other global is constant-initialized."""
    program_table = struct.unpack_from("<Q", image, 32)[0]
    program_entry, program_count = struct.unpack_from("<HH", image, 54)
    for index in range(program_count):
        kind, _, offset, _, _, in_file, _, _ = struct.unpack_from(
            "<IIQQQQQQ", image, program_table + index * program_entry)
        if kind != PT_DYNAMIC:
            continue
        tags = {}
        for at in range(offset, offset + in_file, 16):
            tag, value = struct.unpack_from("<qQ", image, at)
            if tag == 0:
                break
            tags.setdefault(tag, value)
        if tags.get(DT_INIT_ARRAYSZ, 0) != 8 or DT_INIT in tags or tags.get(DT_PREINIT_ARRAYSZ, 0):
            return [f"the library has {tags.get(DT_INIT_ARRAYSZ, 0) // 8} initializers in DT_INIT_ARRAY (one is "
                    "expected: record_startup), DT_INIT or DT_PREINIT_ARRAY"]
    return []


def main(argv):
    if len(argv) != 2:
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    with open(argv[1], "rb") as handle:
        apk = handle.read()
    failures = []
    if len(apk) > APK_MAXIMUM_BYTES:
        failures.append(f"the APK is {len(apk)} bytes, above the budget of {APK_MAXIMUM_BYTES}")
    with zipfile.ZipFile(argv[1]) as archive:
        library = archive.getinfo(LIBRARY)
    name_bytes, extra_bytes = struct.unpack_from("<HH", apk, library.header_offset + 26)
    data = library.header_offset + 30 + name_bytes + extra_bytes
    if data != PAGE:
        failures.append(f"{LIBRARY} starts at byte {data}, not {PAGE}: the entries before it must fill exactly the "
                        "first 16 KiB")
    failures += initializer_failures(memoryview(apk)[data:data + library.compress_size])
    for failure in failures:
        print(f"check_android_apk: {failure}")
    if not failures:
        print("check_android_apk: the APK meets its budget and layout")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
