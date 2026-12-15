"""Writes rules/android_startup.order from a startup trace of the Android image.

1. Build the trace image, which keeps its symbol table: tools\build.cmd -Android --option startup_trace
2. Install its APK, start it cold (signed in, as a user starts it) and wait 30 s.
3. python tools/android_startup_order.py ..\MaiCord-build\Android\libmaicord.so [--serial S] [--logcat FILE]
   reads the maicord-order lines (adb logcat, or FILE), maps each offset to the function holding it and writes the
   functions in the order of their first call. Then build without the option again.

Local names that the link numbered (name.123) change from build to build and are left out; so are the functions the
machine outliner makes, which the trace never sees.
"""

import argparse
import bisect
import pathlib
import re
import struct
import subprocess
import sys


def functions(image: pathlib.Path) -> list[tuple[int, int, str]]:
    data = image.read_bytes()
    if data[:4] != b'\x7fELF' or data[4] != 2:
        sys.exit(f'{image}: not an ELF64 image')
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum = struct.unpack_from('<HH', data, 0x3a)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    symtab = next((s for s in sections if s[1] == 2), None)
    if symtab is None:
        sys.exit(f'{image}: no symbol table (build with -SizeReport)')
    strtab = sections[symtab[6]]
    found = []
    for at in range(symtab[4], symtab[4] + symtab[5], 24):
        name, info, _, _, value, size = struct.unpack_from('<IBBHQQ', data, at)
        if info & 15 != 2 or not size:
            continue
        start = strtab[4] + name
        found.append((value, size, data[start:data.index(b'\0', start)].decode()))
    found.sort()
    return found


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('image', type=pathlib.Path)
    parser.add_argument('--serial')
    parser.add_argument('--logcat', type=pathlib.Path)
    arguments = parser.parse_args()
    if arguments.logcat:
        text = arguments.logcat.read_text(encoding='utf-8', errors='replace')
    else:
        command = ['adb'] + (['-s', arguments.serial] if arguments.serial else []) + \
            ['logcat', '-d', '-s', 'maicord-order:I']
        text = subprocess.run(command, check=True, capture_output=True, text=True, errors='replace').stdout
    passes: dict[str, dict[int, list[str]]] = {}
    for match in re.finditer(r'maicord-order: P(\d) ([0-9a-f]{8}):(.*)$', text, re.M):
        passes.setdefault(match.group(1), {})[int(match.group(2), 16)] = match.group(3).split()
    if not passes:
        sys.exit('no maicord-order lines: is the trace build running, and 30 s past its start?')
    last = passes[max(passes)]
    offsets = [int(value, 16) for start in sorted(last) for value in last[start]]
    table = functions(arguments.image)
    starts = [entry[0] for entry in table]
    names: list[str] = []
    seen: set[str] = set()
    for offset in offsets:
        index = bisect.bisect_right(starts, offset) - 1
        if index < 0 or offset >= table[index][0] + table[index][1]:
            continue
        name = table[index][2]
        if name not in seen and not re.search(r'\.\d+$', name):
            seen.add(name)
            names.append(name)
    output = pathlib.Path(__file__).resolve().parent.parent / 'rules' / 'android_startup.order'
    output.write_text(''.join(name + '\n' for name in names), encoding='utf-8', newline='\n')
    print(f'{output}: {len(names)} functions from {len(offsets)} traced')


if __name__ == '__main__':
    main()
