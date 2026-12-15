#!/usr/bin/env python3
"""Package, describe and sign MaiCord update artifacts.

The formats here mirror the client's verifiers exactly:
  * src/app/update/package.cpp - a ZIP of exactly one stored member, MaiCord.exe,
    with no flags/extra fields/comments.
  * src/app/update/manifest.cpp - a compact JSON document with ten fields,
    signed as SHA-256("MaiCord update manifest v1\\n" || document) with
    ECDSA P-256, stored as a raw 64-byte P1363 (r || s) signature.
  * src/app/update/changelog.cpp - the channel changelog, signed the same way
    under "MaiCord update changelog v1\\n".
  * src/app/update/linux/package.cpp and fetch.cpp - the Linux package: the release tarball of
    packaging/build_tarball.py (one gzip member of a tar), named by manifests of their own (arch linux-x64) in the
    site's linux/ directory and signed with the same key.
  * the Android package: the signed APK of tools/release/sign_android.ps1 as one zstd frame (the .apk.zst), named by
    manifests of their own (arch android-arm64) in the site's android/ directory and signed with the same key.

Run `python tools/release/maicord_release.py --help` for the subcommands.
Only the Python standard library and Windows CNG are used, and for `android` the zstd program.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
import zlib
from collections import namedtuple
from datetime import datetime
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import cng_p256  # noqa: E402

SIGNATURE_DOMAIN = b"MaiCord update manifest v1\n"
CHANGELOG_DOMAIN = b"MaiCord update changelog v1\n"
MANIFEST_MAXIMUM_BYTES = 4096
PACKAGE_MAXIMUM_BYTES = 0xFFFFFFFE
# The client refuses larger packages (kUpdateDefaultArtifactCap).
PACKAGE_CLIENT_MAXIMUM_BYTES = 64 * 1024 * 1024
# The update protocol (kUpdateProtocol in app/update/manifest.hpp): the package
# layout and manifest schema. A client reads only updates/p<protocol>/ on the
# Pages site and accepts manifests whose format is its protocol.
PROTOCOL = 2
ARTIFACT_PREFIX = f"MaiCord-x64-p{PROTOCOL}-"
# The one package member, the executable the client swaps in place of itself.
PACKAGE_EXECUTABLE = "MaiCord.exe"
CHANNELS = ("stable", "preview")
DEFAULT_VALIDITY_DAYS = 90
SITE_DIRECTORY = f"updates/p{PROTOCOL}"
PREVIEW_DIRECTORY = "preview"
# Preview packages kept on Pages: the current build and the one before it.
PREVIEW_PACKAGES_KEPT = 2
CLOCK_SKEW_SECONDS = 600
TAG_PATTERN = re.compile(r"^v(0|[1-9]\d{0,2})\.(0|[1-9]\d{0,2})\.(0|[1-9]\d{0,2})$")
MANIFEST_FIELDS = ("format", "product", "arch", "channel", "version", "issued", "expires", "bytes", "sha256",
                   "artifact")
STABLE_SEQUENCE = 999
DEV_SEQUENCE_MAXIMUM = 998
# Matches include/maicord/app/update/changelog.hpp.
CHANGELOG_MAXIMUM_BYTES = 65536
CHANGELOG_MAXIMUM_ENTRIES = 100
CHANGELOG_TEXT_MAXIMUM_BYTES = 8192
CHANGELOG_FIELDS = ("format", "product", "channel", "version", "base", "entries")
CHANGELOG_ENTRY_FIELDS = ("version", "date", "commit", "text")
# Publisher-side limits, tighter than the client's.
CHANGELOG_STABLE_RELEASES = 10
CHANGELOG_SUBJECT_BYTES = 200
CHANGELOG_NOTES_BYTES = 6000


class ReleaseError(RuntimeError):
    pass


# --------------------------------------------------------------------------- versions

def version_number(major: int, minor: int, patch: int, sequence: int) -> int:
    """Monotonic u64 compared by the updater's rollback floor.

    ((major * 1000 + minor) * 1000 + patch) * 1000 + sequence: 999 for a stable
    release, 1-998 for the master build that many commits after the last
    stable tag, so 1.2.3 = 1002003999 < 1.2.4-dev.5 = 1002004005 < 1.2.4.
    """
    return ((major * 1000 + minor) * 1000 + patch) * 1000 + sequence


def version_text(number: int) -> str:
    sequence, base = number % 1000, number // 1000
    text = f"{base // 1000000}.{base // 1000 % 1000}.{base % 1000}"
    return text if sequence == STABLE_SEQUENCE else f"{text}-dev.{sequence}"


def is_stable(number: int) -> bool:
    return number % 1000 == STABLE_SEQUENCE


def artifact_name(number: int) -> str:
    return f"{ARTIFACT_PREFIX}{number}.zip"


class ReleaseVersion(namedtuple("ReleaseVersion", "tag semver major minor patch")):
    __slots__ = ()

    @property
    def number(self) -> int:
        return version_number(self.major, self.minor, self.patch, STABLE_SEQUENCE)

    @property
    def artifact_name(self) -> str:
        return artifact_name(self.number)


class BuildIdentity(namedtuple("BuildIdentity", "major minor patch sequence commit")):
    """What a commit's build calls itself: a stable release or a dev build."""
    __slots__ = ()

    @property
    def number(self) -> int:
        return version_number(self.major, self.minor, self.patch, self.sequence)

    @property
    def semver(self) -> str:
        return version_text(self.number)

    @property
    def label(self) -> str:
        return self.semver if is_stable(self.number) else f"{self.semver}+{self.commit[:7]}"

    @property
    def artifact_name(self) -> str:
        return artifact_name(self.number)


def parse_tag(tag: str) -> ReleaseVersion:
    match = TAG_PATTERN.match(tag.strip())
    if not match:
        raise ReleaseError(f"Tag {tag!r} is not vMAJOR.MINOR.PATCH (components 0-999). Preview builds come "
                           "from master, not from tags.")
    major, minor, patch = (int(match.group(i)) for i in (1, 2, 3))
    return ReleaseVersion(tag.strip(), tag.strip()[1:], major, minor, patch)


def parse_project_version(text: str) -> tuple[int, int, int]:
    """rules/build.txt's `set project_version x.y.z`, or the project(MaiCord VERSION x.y.z) of the CMakeLists.txt that
    commits from before the build tool carry."""
    match = (re.search(r"^set project_version (\d+)\.(\d+)\.(\d+)$", text, re.M)
             or re.search(r"project\(\s*MaiCord\s+VERSION\s+(\d+)\.(\d+)\.(\d+)", text))
    if not match:
        raise ReleaseError("rules/build.txt has no set project_version x.y.z.")
    return tuple(int(match.group(i)) for i in (1, 2, 3))


def checkout_project_version(repository: Path) -> str:
    parts = parse_project_version((repository / "rules/build.txt").read_text(encoding="utf-8", errors="replace"))
    return ".".join(str(part) for part in parts)


def commit_project_version(commit: str, repository: Path | str) -> tuple[int, int, int]:
    for name in ("rules/build.txt", "CMakeLists.txt"):
        try:
            return parse_project_version(git("show", f"{commit}:{name}", repository=repository))
        except (subprocess.CalledProcessError, ReleaseError):
            continue
    raise ReleaseError(f"{commit} has no project version in rules/build.txt or CMakeLists.txt.")


def git(*command: str, repository: Path | str = ".") -> str:
    return subprocess.run(["git", "-C", str(repository), *command], check=True, capture_output=True,
                          encoding="utf-8", errors="replace").stdout.strip()


def stable_tags(repository: Path | str, ref: str) -> list[ReleaseVersion]:
    """Stable release tags reachable from ref, newest version first."""
    tags = [parse_tag(tag) for tag in git("tag", "--list", "v*", "--merged", ref, repository=repository).splitlines()
            if TAG_PATTERN.match(tag)]
    return sorted(tags, key=lambda tag: tag.number, reverse=True)


def next_base(release: ReleaseVersion, project: tuple[int, int, int]) -> tuple[int, int, int]:
    """Version a dev build after `release` is numbered under: the next patch,
    or the project version when it was already bumped further."""
    following = (release.major, release.minor, release.patch + 1)
    if following[2] > 999:
        following = (release.major, release.minor + 1, 0)
    if following[1] > 999:
        following = (release.major + 1, 0, 0)
    return max(following, project)


def build_identity(repository: Path | str) -> BuildIdentity:
    """The identity of the checkout's HEAD."""
    tags = stable_tags(repository, "HEAD")
    if not tags:
        raise ReleaseError("No stable release tag is reachable; dev builds are numbered after one.")
    latest = tags[0]
    # The commits since the release, HEAD's own commit first (one tip: topological order lists it first).
    since = git("rev-list", "--topo-order", "HEAD", f"^{latest.tag}", repository=repository).split()
    if not since:
        commit = git("rev-parse", "HEAD^{commit}", repository=repository)
        return BuildIdentity(latest.major, latest.minor, latest.patch, STABLE_SEQUENCE, commit)
    commit, sequence = since[0], len(since)
    if sequence > DEV_SEQUENCE_MAXIMUM:
        raise ReleaseError(f"{sequence} commits since {latest.tag}: dev builds stop at {DEV_SEQUENCE_MAXIMUM}. "
                           "Publish a stable release.")
    project = commit_project_version(commit, repository)
    major, minor, patch = next_base(latest, project)
    return BuildIdentity(major, minor, patch, sequence, commit)


# --------------------------------------------------------------------------- PE sanity

def check_pe(data: bytes, name: str) -> None:
    """Cheap publisher-side subset of the client's offline PE checks."""
    def fail(reason: str):
        raise ReleaseError(f"{name}: {reason}")
    if len(data) < 64 or data[:2] != b"MZ":
        fail("missing MZ header")
    pe = struct.unpack_from("<I", data, 60)[0]
    if pe < 64 or pe + 24 + 240 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        fail("missing PE header")
    machine, = struct.unpack_from("<H", data, pe + 4)
    optional_size, characteristics = struct.unpack_from("<HH", data, pe + 20)
    magic, = struct.unpack_from("<H", data, pe + 24)
    if machine != 0x8664 or optional_size != 240 or magic != 0x20B:
        fail("not an AMD64 PE32+ image")
    if not characteristics & 0x0002:
        fail("not marked executable")
    if characteristics & 0x2000:
        fail("expected an EXE, not a DLL")


# --------------------------------------------------------------------------- update ZIP

DOS_TIME = 0
DOS_DATE = (0 << 9) | (1 << 5) | 1  # 1980-01-01, fixed for reproducible packages
VERSION_NEEDED = 20
VERSION_MADE_BY = 20  # host 0 (MS-DOS/FAT), spec 2.0
EXTERNAL_ATTRIBUTES = 0x20  # FILE_ATTRIBUTE_ARCHIVE


def build_update_zip(binaries: Path) -> bytes:
    name, data = PACKAGE_EXECUTABLE.encode("ascii"), (binaries / PACKAGE_EXECUTABLE).read_bytes()
    check_pe(data, PACKAGE_EXECUTABLE)
    crc = zlib.crc32(data) & 0xFFFFFFFF
    body = struct.pack("<IHHHHHIIIHH", 0x04034B50, VERSION_NEEDED, 0, 0, DOS_TIME, DOS_DATE, crc,
                       len(data), len(data), len(name), 0) + name + data
    central = struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, VERSION_MADE_BY, VERSION_NEEDED, 0, 0,
                          DOS_TIME, DOS_DATE, crc, len(data), len(data), len(name), 0, 0, 0, 0,
                          EXTERNAL_ATTRIBUTES, 0) + name
    end = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, 1, 1, len(central), len(body), 0)
    return body + central + end


def validate_update_zip(package: bytes) -> list[str]:
    """Mirror of app/update/package.cpp's structural ZIP and name checks (not PE);
    returns the member names."""
    def fail(reason: str):
        raise ReleaseError(f"Update ZIP rejected: {reason}.")
    if len(package) < 22 or len(package) > PACKAGE_MAXIMUM_BYTES:
        fail("size")
    signature, disk, disk_cd, count_disk, count, cd_bytes, cd_offset, comment = struct.unpack_from(
        "<IHHHHIIH", package, len(package) - 22)
    if (signature != 0x06054B50 or disk or disk_cd or count != 1 or
            count_disk != count or comment or cd_offset > len(package) - 22 or cd_bytes != len(package) - 22 - cd_offset):
        fail("end of central directory")
    next_local, next_central = 0, cd_offset
    names = []
    for index in range(count):
        if next_local + 30 > cd_offset or next_central + 46 > len(package) - 22:
            fail("member bounds")
        name_bytes = struct.unpack_from("<H", package, next_local + 26)[0]
        raw_name = package[next_local + 30:next_local + 30 + name_bytes]
        name = raw_name.decode("ascii", "replace")
        if name != PACKAGE_EXECUTABLE:
            fail(f"member name {name!r}")
        local = struct.unpack_from("<IHHHHHIIIHH", package, next_local)
        record = struct.unpack_from("<IHHHHHHIIIHHHHHII", package, next_central)
        (l_sig, l_version, l_flags, l_method, l_time, l_date, l_crc, l_packed, l_bytes, l_name, l_extra) = local
        (c_sig, made, c_version, c_flags, c_method, c_time, c_date, c_crc, c_packed, c_bytes, c_name, c_extra,
         c_comment, c_disk, c_internal, c_external, c_offset) = record
        if (l_sig != 0x04034B50 or l_version not in (10, 20) or l_flags or l_method or not l_bytes or
                l_bytes == 0xFFFFFFFF or l_packed != l_bytes or l_name != len(raw_name) or l_extra or
                c_sig != 0x02014B50 or (made >> 8) not in (0, 10) or (made & 0xFF) > 20 or
                c_version != l_version or c_flags or c_method or c_time != l_time or c_date != l_date or
                c_crc != l_crc or c_packed != l_bytes or c_bytes != l_bytes or c_name != len(raw_name) or
                c_extra or c_comment or c_disk or c_internal or c_external & ~(0x20 | 0x80) or
                c_offset != next_local):
            fail(f"{name} header")
        data = next_local + 30 + len(raw_name)
        if data > cd_offset or l_bytes > cd_offset - data:
            fail(f"{name} bounds")
        if (package[next_local + 30:data] != raw_name or
                package[next_central + 46:next_central + 46 + len(raw_name)] != raw_name):
            fail(f"{name} name/order")
        if zlib.crc32(package[data:data + l_bytes]) & 0xFFFFFFFF != l_crc:
            fail(f"{name} CRC")
        next_local = data + l_bytes
        next_central += 46 + len(raw_name)
        names.append(name)
    if next_local != cd_offset or next_central != len(package) - 22:
        fail("trailing or overlapping data")
    return names


# --------------------------------------------------------------------------- Linux tarball

# The Linux client reads the release tarball (packaging/build_tarball.py), not a zip. Its manifests sit in their own
# directory of the Pages site and say linux-x64; the artifact is named for the version.
LINUX_ARCH = "linux-x64"
LINUX_SITE_DIRECTORY = f"{SITE_DIRECTORY}/linux"
APPIMAGE_ARCH = "linux-x64-appimage"
APPIMAGE_SITE_DIRECTORY = f"{LINUX_SITE_DIRECTORY}/appimage"
LINUX_PROGRAM = "MaiCord"
LINUX_DIRECTORIES = ("fonts", "licenses")
LINUX_TAR_MAXIMUM_BYTES = 192 * 1024 * 1024
LINUX_ENTRIES_MAXIMUM = 512
LINUX_FILES_MAXIMUM = 128
LINUX_FILE_MAXIMUM_BYTES = 64 * 1024 * 1024
LINUX_NAME_MAXIMUM = 64
LINUX_FLAT_NAME = re.compile(r"[A-Za-z0-9_+-][A-Za-z0-9._+-]*")
LINUX_SEGMENTS_MAXIMUM = 32

def appimage_artifact_name(number: int) -> str:
    """MaiCord-<X.Y.Z>-x86_64.AppImage (X.Y.Z-dev.N for a dev build), as packaging/appimage/build_appimage.py names it and
    update_artifact_name in fetch.cpp does for an AppImage."""
    if number % 1000 == 0 or number // 1000000000 >= 1000:
        raise ReleaseError(f"Version {number} has no AppImage name.")
    return f"MaiCord-{version_text(number)}-x86_64.AppImage"


def validate_appimage(package: bytes, name: str) -> None:
    """Mirror of app/update/linux/package.cpp's check of an AppImage (the runtime's identification bytes) and of the layout
    the runtime itself relies on: the SquashFS starts where the runtime's ELF ends."""
    def fail(reason: str):
        raise ReleaseError(f"AppImage rejected: {reason}.")
    if not name.endswith(".AppImage"):
        fail(f"{name} is not an .AppImage")
    if not 4096 <= len(package) <= PACKAGE_CLIENT_MAXIMUM_BYTES:
        fail("size")
    if package[:4] != b"\x7fELF" or package[4] != 2 or package[5] != 1 or package[8:11] != b"AI\x02":
        fail("not a type 2 AppImage runtime")
    section_table, = struct.unpack_from("<Q", package, 0x28)
    entry_size, count = struct.unpack_from("<HH", package, 0x3A)
    end = section_table + entry_size * count
    if end + 4 > len(package) or package[end:end + 4] != b"hsqs":
        fail("no SquashFS image behind the runtime")


def linux_artifact_name(number: int) -> str:
    """maicord-<X.Y.Z>-linux-x86_64.tar.gz (X.Y.Z-dev.N for a dev build), as update_artifact_name in fetch.cpp."""
    if number % 1000 == 0 or number // 1000000000 >= 1000:
        raise ReleaseError(f"Version {number} has no Linux package name.")
    return f"maicord-{version_text(number)}-linux-x86_64.tar.gz"


def validate_linux_elf(data: bytes) -> None:
    """Mirror of the structural ELF checks in app/update/linux/package.cpp: an x86-64 position-independent executable
    whose loadable segments fit the file without overlapping and hold the entry point in an executable one."""
    def fail(reason: str):
        raise ReleaseError(f"{LINUX_PROGRAM} is not a usable x86-64 ELF executable: {reason}.")
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1 or data[6] != 1 or data[7] not in (0, 3):
        fail("the identification")
    (kind, machine, version, entry, table, _, _, header_bytes, segment_bytes, count) = struct.unpack_from(
        "<HHIQQQIHHH", data, 16)
    if kind != 3 or machine != 62 or version != 1 or header_bytes != 64 or segment_bytes != 56:
        fail("the header")
    if not 0 < count <= LINUX_SEGMENTS_MAXIMUM or table < 64 or table > len(data) or count * 56 > len(data) - table:
        fail("the program headers")
    loads = []
    executable = False
    for index in range(count):
        kind, flags, offset, address, _, in_file, in_memory, align = struct.unpack_from("<IIQQQQQQ", data,
                                                                                         table + index * 56)
        if kind != 1:
            continue
        limit = 1 << 47
        if (in_file > in_memory or offset > len(data) or in_file > len(data) - offset or address >= limit or
                in_memory >= limit or (align > 1 and (align & (align - 1) or offset % align != address % align))):
            fail("a loadable segment")
        for other_address, other_memory in loads:
            if in_memory and other_memory and address < other_address + other_memory and other_address < address + in_memory:
                fail("overlapping segments")
        loads.append((address, in_memory))
        if flags & 1 and address <= entry < address + in_file:
            executable = True
    if not loads or not executable:
        fail("the entry point")


def validate_linux_tarball(package: bytes, name: str) -> list[str]:
    """Mirror of app/update/linux/package.cpp's layout checks (not the ELF's); returns the names that would be
    unpacked: one gzip member of one tar whose directory holds the program and the flat fonts/ and licenses/."""
    def fail(reason: str):
        raise ReleaseError(f"Linux package rejected: {reason}.")
    if not name.endswith(".tar.gz"):
        fail(f"{name} is not a .tar.gz")
    top = name[:-len(".tar.gz")]
    if not 18 <= len(package) <= PACKAGE_CLIENT_MAXIMUM_BYTES:
        fail("size")
    inflater = zlib.decompressobj(wbits=31)
    try:
        tar = inflater.decompress(package, LINUX_TAR_MAXIMUM_BYTES + 1)
    except zlib.error as error:
        fail(f"gzip stream: {error}")
    if not inflater.eof or inflater.unused_data or len(tar) > LINUX_TAR_MAXIMUM_BYTES or len(tar) < 1024:
        fail("the gzip stream must be one member of at most 192 MiB")
    if struct.unpack_from("<I", package, len(package) - 4)[0] != len(tar) & 0xFFFFFFFF:
        fail("gzip length")

    def octal(field: bytes) -> int:
        text = field.rstrip(b"\0 ").lstrip(b" ")
        if not text or field[0] & 0x80 or any(c not in b"01234567" for c in text):
            fail("a tar number")
        return int(text, 8)
    at, headers, long_name, program, unpacked = 0, 0, None, None, []
    while True:
        if len(tar) - at < 512:
            fail("no end marker")
        header = tar[at:at + 512]
        if not any(header):
            if long_name is not None or any(tar[at:]):
                fail("data after the end marker")
            break
        headers += 1
        if headers > LINUX_ENTRIES_MAXIMUM:
            fail("too many members")
        if octal(header[148:156]) != sum(header) - sum(header[148:156]) + 8 * 32 or header[257:262] != b"ustar":
            fail("a tar header")
        size, mode, kind = octal(header[124:136]), octal(header[100:108]), header[156:157]
        at += 512
        padded = (size + 511) // 512 * 512
        if padded > len(tar) - at:
            fail("a member runs past the archive")
        data = tar[at:at + size]
        at += padded
        if kind == b"L":
            if long_name is not None or not 0 < size <= 1024 or data[-1:] != b"\0" or b"\0" in data[:-1]:
                fail("a GNU long name")
            long_name = data[:-1]
            continue
        directory = kind == b"5"
        if not directory and kind not in (b"0", b"\0"):
            fail("a member that is neither a file nor a directory")
        if long_name is not None:
            path, long_name = long_name, None
        else:
            path = header[:100].split(b"\0")[0]
            prefix = header[345:500].split(b"\0")[0] if header[262] == 0 else b""
            path = prefix + b"/" + path if prefix else path
        text = path.decode("utf-8", "replace")
        if directory and text.endswith("/"):
            text = text[:-1]
        parts = text.split("/")
        if not text or text.startswith("/") or any(p in ("", ".", "..") for p in parts) or any(ord(c) < 32 for c in text):
            fail(f"the member name {text!r}")
        if parts[0] != top:
            fail(f"{text!r} is outside {top}/")
        relative = parts[1:]
        if not relative:
            if not directory:
                fail("the package's directory is not a directory")
            continue
        leaf = None
        if relative == [LINUX_PROGRAM]:
            if directory or not mode & 0o100 or not size:
                fail(f"{LINUX_PROGRAM} must be an executable file")
            leaf = LINUX_PROGRAM
        elif relative[0] == LINUX_PROGRAM:
            fail(f"{LINUX_PROGRAM} is not a directory")
        elif relative[0] in LINUX_DIRECTORIES:
            if len(relative) == 1:
                if not directory:
                    fail(f"{relative[0]} must be a directory")
            elif (directory or len(relative) != 2 or len(relative[1]) > LINUX_NAME_MAXIMUM or
                  not LINUX_FLAT_NAME.fullmatch(relative[1])):
                fail(f"{text!r} is not a plain file of {relative[0]}/")
            else:
                leaf = "/".join(relative)
        if leaf is not None:
            if size > LINUX_FILE_MAXIMUM_BYTES or leaf in unpacked or len(unpacked) >= LINUX_FILES_MAXIMUM:
                fail(f"{leaf!r} repeats or is too large, or there are too many files")
            unpacked.append(leaf)
            if leaf == LINUX_PROGRAM:
                program = data
    if program is None:
        fail(f"no {LINUX_PROGRAM}")
    validate_linux_elf(program)
    return unpacked


# --------------------------------------------------------------------------- Android APK

# The Android client installs the release's signed APK, MaiCord-<v>-android-arm64.apk, through the package installer. It
# downloads the APK as one zstd frame (the .apk.zst its manifests name), which its decoder
# (include/maicord/media/compression/zstd.hpp) reads only with the content size in the header, the content checksum, no
# dictionary and a window of at most 8 MiB. The manifests sit in their own directory of the Pages site and say
# android-arm64.
ANDROID_ARCH = "android-arm64"
ANDROID_SITE_DIRECTORY = f"{SITE_DIRECTORY}/android"
ANDROID_WINDOW_LOG = 23
ANDROID_LIBRARY = "lib/arm64-v8a/libmaicord.so"
ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"
APK_SIGNING_BLOCK_MAGIC = b"APK Sig Block 42"


def android_apk_name(number: int) -> str:
    """MaiCord-<X.Y.Z>-android-arm64.apk (X.Y.Z-dev.N for a dev build): the APK of the release and of the site."""
    if number % 1000 == 0 or number // 1000000000 >= 1000:
        raise ReleaseError(f"Version {number} has no Android package name.")
    return f"MaiCord-{version_text(number)}-android-arm64.apk"


def android_artifact_name(number: int) -> str:
    """The update's artifact: the APK as one zstd frame."""
    return f"{android_apk_name(number)}.zst"


def validate_apk(package: bytes, name: str) -> None:
    """A signed MaiCord APK: a ZIP with the manifest, the dex and the stored library, and an APK Signing Block before its
    central directory. The package installer checks the signature; sign_android.ps1 checked the certificate."""
    import zipfile

    def fail(reason: str):
        raise ReleaseError(f"APK rejected: {reason}.")
    if not name.endswith(".apk"):
        fail(f"{name} is not an .apk")
    end = package.rfind(b"PK\x05\x06", max(0, len(package) - 65557))
    if end < 0 or end + 22 > len(package):
        fail("no ZIP end record")
    directory, = struct.unpack_from("<I", package, end + 16)
    if directory < 16 or package[directory - 16:directory] != APK_SIGNING_BLOCK_MAGIC:
        fail("no APK Signing Block before the central directory: the APK is not signed")
    try:
        with zipfile.ZipFile(io.BytesIO(package)) as archive:
            entries = {entry.filename: entry for entry in archive.infolist()}
    except zipfile.BadZipFile as error:
        fail(f"not a ZIP: {error}")
    for required in ("AndroidManifest.xml", "classes.dex", ANDROID_LIBRARY):
        if required not in entries:
            fail(f"no {required}")
    if entries[ANDROID_LIBRARY].compress_type != zipfile.ZIP_STORED:
        fail(f"{ANDROID_LIBRARY} is compressed: the system maps it only when it is stored")


def zstd_frame_header(package: bytes) -> int:
    """The content size of the zstd frame that starts package, under the rules of the client's decoder. Only the header
    is read here: command_android decompresses the whole frame when it makes the package."""
    def fail(reason: str):
        raise ReleaseError(f"Android package rejected: {reason}.")
    if len(package) < 6 or package[:4] != ZSTD_MAGIC:
        fail("not a zstd frame")
    descriptor = package[4]
    size_flag, single_segment = descriptor >> 6, descriptor >> 5 & 1
    if descriptor & 0x08 or descriptor & 0x03:
        fail("a reserved bit or a dictionary in the frame header")
    if not descriptor & 0x04:
        fail("no content checksum")
    at, window = 5, 0
    if not single_segment:
        base = 1 << 10 + (package[at] >> 3)
        window = base + (base >> 3) * (package[at] & 7)
        at += 1
    size_bytes = (single_segment, 2, 4, 8)[size_flag]
    if not size_bytes:
        fail("no content size in the frame header")
    if at + size_bytes > len(package):
        fail("a short frame header")
    content = int.from_bytes(package[at:at + size_bytes], "little") + (256 if size_bytes == 2 else 0)
    if (content if single_segment else window) > 1 << ANDROID_WINDOW_LOG:
        fail(f"a window above {1 << ANDROID_WINDOW_LOG} bytes")
    return content


def validate_android_package(package: bytes, name: str) -> None:
    if not name.endswith(".apk.zst"):
        raise ReleaseError(f"Android package rejected: {name} is not an .apk.zst.")
    if not 0 < zstd_frame_header(package) <= PACKAGE_CLIENT_MAXIMUM_BYTES:
        raise ReleaseError("Android package rejected: the APK's size.")


# What differs between the system's update packages: the manifests' architecture and artifact, their file names in a
# publish directory, how a package is checked, and the version number a package file name carries (None for a file
# that is not one of this system's packages).
Flavor = namedtuple("Flavor", "arch publish_stem artifact_name validate_package package_number")


def windows_package_number(name: str) -> int | None:
    found = re.fullmatch(re.escape(ARTIFACT_PREFIX) + r"(\d+)\.zip", name)
    return int(found[1]) if found else None


def release_package_number(prefix: str, suffix: str):
    """The package_number of packages named <prefix>MAJOR.MINOR.PATCH[-dev.N]<suffix>."""
    pattern = re.compile(re.escape(prefix) + r"(\d+)\.(\d+)\.(\d+)(?:-dev\.(\d+))?" + re.escape(suffix))

    def number(name: str) -> int | None:
        found = pattern.fullmatch(name)
        if not found:
            return None
        return version_number(int(found[1]), int(found[2]), int(found[3]), int(found[4]) if found[4] else STABLE_SEQUENCE)
    return number


WINDOWS = Flavor("x64", "maicord", artifact_name, lambda package, name: validate_update_zip(package), windows_package_number)
LINUX = Flavor(LINUX_ARCH, "maicord-linux", linux_artifact_name, validate_linux_tarball,
               release_package_number("maicord-", "-linux-x86_64.tar.gz"))
APPIMAGE = Flavor(APPIMAGE_ARCH, "maicord-appimage", appimage_artifact_name, validate_appimage,
                  release_package_number("MaiCord-", "-x86_64.AppImage"))
ANDROID = Flavor(ANDROID_ARCH, "maicord-android", android_artifact_name, validate_android_package,
                 release_package_number("MaiCord-", "-android-arm64.apk.zst"))


# --------------------------------------------------------------------------- manifest

def render_manifest(version: int, channel: str, issued: int, expires: int, artifact_bytes: int,
                    artifact_sha256: str, name: str, flavor: Flavor = WINDOWS) -> bytes:
    if channel not in CHANNELS:
        raise ReleaseError(f"Unknown channel {channel!r}.")
    if not re.fullmatch(r"[0-9a-f]{64}", artifact_sha256):
        raise ReleaseError("The artifact digest must be 64 lowercase hex digits.")
    if not (0 < issued < expires) or not (0 < version < 2 ** 64) or not (0 < artifact_bytes <= PACKAGE_MAXIMUM_BYTES):
        raise ReleaseError("Manifest numbers are out of range.")
    if name != flavor.artifact_name(version):
        raise ReleaseError(f"The artifact name must be {flavor.artifact_name(version)}.")
    # Field order and compact separators are fixed; strings never need escapes.
    document = (f'{{"format":{PROTOCOL},"product":"MaiCord","arch":"{flavor.arch}","channel":"{channel}","version":{version},'
                f'"issued":{issued},"expires":{expires},"bytes":{artifact_bytes},"sha256":"{artifact_sha256}",'
                f'"artifact":"{name}"}}').encode("ascii")
    if len(document) > MANIFEST_MAXIMUM_BYTES:
        raise ReleaseError("The manifest exceeds 4096 bytes.")
    return document


def parse_manifest(document: bytes, flavor: Flavor = WINDOWS) -> dict:
    """Strict reading equivalent to app/update/manifest.cpp's field rules."""
    if not document or len(document) > MANIFEST_MAXIMUM_BYTES:
        raise ReleaseError("Manifest size is invalid.")
    if b"\\" in document:
        raise ReleaseError("Manifest strings must not contain escapes.")

    def pairs(items):
        names = [name for name, _ in items]
        if len(names) != len(set(names)):
            raise ReleaseError("Manifest has duplicate fields.")
        return dict(items)
    try:
        fields = json.loads(document.decode("utf-8"), object_pairs_hook=pairs)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ReleaseError(f"Manifest is not valid JSON: {error}.") from None
    if not isinstance(fields, dict) or set(fields) != set(MANIFEST_FIELDS):
        raise ReleaseError(f"Manifest fields must be exactly {', '.join(MANIFEST_FIELDS)}.")
    integers = ("format", "version", "issued", "expires", "bytes")
    if any(type(fields[name]) is not int or not 0 <= fields[name] < 2 ** 64 for name in integers):
        raise ReleaseError("Manifest numeric fields must be unsigned 64-bit integers.")
    if (fields["format"] != PROTOCOL or fields["product"] != "MaiCord" or fields["arch"] != flavor.arch or
            fields["channel"] not in CHANNELS or not isinstance(fields["sha256"], str) or
            not re.fullmatch(r"[0-9a-f]{64}", fields["sha256"]) or not fields["version"] or
            not fields["issued"] or fields["expires"] <= fields["issued"] or not fields["bytes"] or
            fields["artifact"] != flavor.artifact_name(fields["version"])):
        raise ReleaseError("Manifest field values are invalid.")
    return fields


def manifest_digest(document: bytes) -> bytes:
    return hashlib.sha256(SIGNATURE_DOMAIN + document).digest()


def signing_key(arguments) -> cng_p256.PrivateKey:
    """The private JWK of --key-file or MAICORD_UPDATE_SIGNING_KEY; with --public-key, only that point's key."""
    if arguments.key_file:
        text = Path(arguments.key_file).read_text(encoding="utf-8")
    else:
        text = os.environ.get("MAICORD_UPDATE_SIGNING_KEY", "")
        if not text.strip():
            raise ReleaseError("Set the MAICORD_UPDATE_SIGNING_KEY environment variable or pass --key-file.")
    key = cng_p256.PrivateKey.from_jwk(text)
    if arguments.public_key and key.public_point != cng_p256.parse_public_point(arguments.public_key):
        raise ReleaseError("The signing key does not match the expected public key "
                           "(MAICORD_UPDATE_PUBLIC_KEY). Refusing to sign.")
    return key


def check_artifact(fields: dict, artifact: bytes, flavor: Flavor) -> None:
    if len(artifact) != fields["bytes"] or hashlib.sha256(artifact).hexdigest() != fields["sha256"]:
        raise ReleaseError("Artifact size or SHA-256 does not match the manifest.")
    flavor.validate_package(artifact, fields["artifact"])


def verify_offer(document: bytes, signature: bytes, public_point: bytes, artifact: bytes | None = None,
                 now: int | None = None, flavor: Flavor = WINDOWS) -> dict:
    if not cng_p256.verify_digest(public_point, manifest_digest(document), signature):
        raise ReleaseError("Manifest signature does not verify with the given public key.")
    fields = parse_manifest(document, flavor)
    if now is not None and not fields["issued"] <= now < fields["expires"]:
        raise ReleaseError("Manifest is not currently valid (issued/expires).")
    if artifact is not None:
        check_artifact(fields, artifact, flavor)
    return fields


# --------------------------------------------------------------------------- changelog

def changelog_digest(document: bytes) -> bytes:
    return hashlib.sha256(CHANGELOG_DOMAIN + document).digest()


def render_changelog(channel: str, version: int, base: int, entries: list[dict]) -> bytes:
    document = {"format": 1, "product": "MaiCord", "channel": channel, "version": version, "base": base,
                "entries": [{name: entry[name] for name in CHANGELOG_ENTRY_FIELDS} for entry in entries]}
    rendered = json.dumps(document, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    parse_changelog(rendered)
    return rendered


def parse_changelog(document: bytes) -> dict:
    """Strict reading equivalent to app/update/changelog.cpp."""
    if not document or len(document) > CHANGELOG_MAXIMUM_BYTES:
        raise ReleaseError("Changelog size is invalid.")

    def pairs(items):
        names = [name for name, _ in items]
        if len(names) != len(set(names)):
            raise ReleaseError("Changelog has duplicate fields.")
        return dict(items)
    try:
        fields = json.loads(document.decode("utf-8"), object_pairs_hook=pairs)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ReleaseError(f"Changelog is not valid JSON: {error}.") from None

    def unsigned(value) -> bool:
        return type(value) is int and 0 <= value < 2 ** 64
    if not isinstance(fields, dict) or set(fields) != set(CHANGELOG_FIELDS):
        raise ReleaseError(f"Changelog fields must be exactly {', '.join(CHANGELOG_FIELDS)}.")
    if (fields["format"] != 1 or fields["product"] != "MaiCord" or fields["channel"] not in CHANNELS or
            not unsigned(fields["version"]) or not fields["version"] or not unsigned(fields["base"]) or
            fields["base"] >= fields["version"] or not isinstance(fields["entries"], list) or
            len(fields["entries"]) > CHANGELOG_MAXIMUM_ENTRIES):
        raise ReleaseError("Changelog header values are invalid.")
    previous = fields["version"]
    for entry in fields["entries"]:
        if not isinstance(entry, dict) or set(entry) != set(CHANGELOG_ENTRY_FIELDS):
            raise ReleaseError(f"Changelog entries must have exactly {', '.join(CHANGELOG_ENTRY_FIELDS)}.")
        text = entry["text"]
        if (not unsigned(entry["version"]) or not fields["base"] < entry["version"] <= previous or
                not unsigned(entry["date"]) or not isinstance(entry["commit"], str) or
                not re.fullmatch(r"(?:[0-9a-f]{40})?", entry["commit"]) or not isinstance(text, str) or not text or
                len(text.encode("utf-8")) > CHANGELOG_TEXT_MAXIMUM_BYTES):
            raise ReleaseError("Changelog entry values are invalid.")
        previous = entry["version"]
    return fields


def verify_changelog(document: bytes, signature: bytes, public_point: bytes) -> dict:
    if not cng_p256.verify_digest(public_point, changelog_digest(document), signature):
        raise ReleaseError("Changelog signature does not verify with the given public key.")
    return parse_changelog(document)


def truncate_utf8(text: str, limit: int) -> str:
    if len(text.encode("utf-8")) <= limit:
        return text
    return text.encode("utf-8")[:limit - 3].decode("utf-8", errors="ignore").rstrip() + "…"


def clean_subject(subject: str) -> str:
    text = " ".join("".join(c if c >= " " and c != "\x7f" else " " for c in subject).split())
    return truncate_utf8(text, CHANGELOG_SUBJECT_BYTES)


COMMIT_REFERENCE = re.compile(r"\s*\(\[`[0-9a-f]{7,40}`\]\([^)]*\)\)")
MARKDOWN_LINK = re.compile(r"\[([^\]]*)\]\([^)]*\)")


def release_notes_text(body: str) -> str:
    """The changes part of a release body (see render_notes), without links."""
    lines: list[str] = []
    for raw in body.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        line = raw.rstrip()
        if line.startswith("### Download"):
            break
        if re.match(r"^#{1,2}\s", line) or line.startswith(">") or line.startswith("**Full changelog:**"):
            continue
        line = MARKDOWN_LINK.sub(r"\1", COMMIT_REFERENCE.sub("", line))
        line = "".join(c for c in line.replace("\t", " ") if c >= " " and c != "\x7f").rstrip()
        if line or (lines and lines[-1]):
            lines.append(line)
    while lines and not lines[-1]:
        lines.pop()
    text = "\n".join(lines) or "No user-visible changes."
    while len(text.encode("utf-8")) > CHANGELOG_NOTES_BYTES and "\n" in text:
        text = text.rsplit("\n", 1)[0]
        if len((text + "\n…").encode("utf-8")) <= CHANGELOG_NOTES_BYTES:
            return text + "\n…"
    return truncate_utf8(text, CHANGELOG_NOTES_BYTES)


def fit_changelog(channel: str, version: int, base: int, entries: list[dict]) -> bytes:
    """Drops the oldest versions until the document fits the client's bounds."""
    entries = list(entries)
    while True:
        try:
            return render_changelog(channel, version, base, entries)
        except ReleaseError:
            if not entries:
                raise
        oldest = entries[-1]["version"]
        entries = [entry for entry in entries if entry["version"] != oldest]
        base = oldest


def iso_seconds(text: str | None) -> int:
    if not text:
        return 0
    return int(datetime.fromisoformat(text.replace("Z", "+00:00")).timestamp())


def tag_commit(repository: Path | str, tag: str) -> str:
    try:
        return git("rev-list", "-n", "1", tag, repository=repository)
    except subprocess.CalledProcessError:
        return ""


def stable_changelog(releases: list[dict], version: int, repository: Path | str | None) -> bytes:
    """Release notes of the newest published stable releases up to version."""
    listed: dict[int, tuple[ReleaseVersion, dict]] = {}
    for release in releases:
        tag = str(release.get("tag_name", ""))
        if release.get("draft") or release.get("prerelease") or not TAG_PATTERN.match(tag):
            continue
        parsed = parse_tag(tag)
        if parsed.number <= version:
            listed[parsed.number] = (parsed, release)
    ordered = sorted(listed.items(), key=lambda item: item[0], reverse=True)
    if not ordered or ordered[0][0] != version:
        raise ReleaseError(f"The release list has no published {version_text(version)}.")
    entries = [{"version": number, "date": iso_seconds(release.get("published_at")),
                "commit": tag_commit(repository, parsed.tag) if repository else "",
                "text": release_notes_text(release.get("body") or "")}
               for number, (parsed, release) in ordered[:CHANGELOG_STABLE_RELEASES]]
    base = ordered[CHANGELOG_STABLE_RELEASES][0] if len(ordered) > CHANGELOG_STABLE_RELEASES else 0
    return fit_changelog("stable", version, base, entries)


def preview_changelog(repository: Path | str, target: str, version: int) -> bytes:
    """Commit subjects after the previous stable release up to target, newest
    first, each numbered as the master build that first contained it."""
    target = git("rev-parse", f"{target}^{{commit}}", repository=repository)
    previous = next((tag for tag in stable_tags(repository, target) if tag.number < version), None)
    span = f"{previous.tag}..{target}" if previous else target
    log = {}
    for line in git("log", "--format=%H%x1f%ct%x1f%s", span, repository=repository).splitlines():
        sha, date, subject = line.split("", 2)
        log[sha] = (int(date), subject)
    count = len(log)
    entries: list[dict] = []
    base = previous.number if previous else 0
    for line in git("rev-list", "--first-parent", "--parents", span, repository=repository).splitlines():
        commit, *parents = line.split()
        if len(parents) > 1:
            side = git("rev-list", f"{parents[0]}..{commit}", repository=repository).splitlines()
            merged = [sha for sha in side if sha != commit]
        else:
            side = merged = [commit]
        number = version
        if previous:
            project = commit_project_version(commit, repository)
            major, minor, patch = next_base(previous, project)
            number = min(version, version_number(major, minor, patch, min(count, DEV_SEQUENCE_MAXIMUM)))
        group = [{"version": number, "date": log[sha][0], "commit": sha, "text": clean_subject(log[sha][1])}
                 for sha in merged if sha in log and classify_commit(log[sha][1])]
        if len(entries) + len(group) > CHANGELOG_MAXIMUM_ENTRIES:
            base = number
            break
        entries += group
        count -= len(side)
    return fit_changelog("preview", version, base, entries)


# --------------------------------------------------------------------------- commands

def write_outputs(values: dict) -> None:
    target = os.environ.get("GITHUB_OUTPUT")
    lines = "".join(f"{name}={value}\n" for name, value in values.items())
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(lines)
    sys.stdout.write(lines)


def command_version(arguments) -> None:
    version = parse_tag(arguments.tag)
    if arguments.check_project:
        project = checkout_project_version(Path(arguments.check_project))
        if project != version.semver:
            raise ReleaseError(f"Tag {version.tag} does not match set project_version {project} in "
                               "rules/build.txt. Bump the project version before tagging.")
    write_outputs({"tag": version.tag, "semver": version.semver, "number": version.number,
                   "artifact": version.artifact_name})


def command_build_identity(arguments) -> None:
    identity = build_identity(arguments.repository)
    write_outputs({"version": identity.semver, "label": identity.label, "number": identity.number,
                   "commit": identity.commit, "artifact": identity.artifact_name,
                   "dev": str(not is_stable(identity.number)).lower()})


def signed_manifest(arguments, key, version: int, channel: str, artifact_bytes: int, digest: str, output_dir: Path,
                    issued: int, flavor: Flavor = WINDOWS, name: str | None = None) -> None:
    """Writes <name> (default <flavor stem>-<channel>.manifest.json) and its .sig into output_dir."""
    expires = issued + arguments.validity_days * 86400
    document = render_manifest(version, channel, issued, expires, artifact_bytes, digest, flavor.artifact_name(version),
                               flavor)
    name = name or f"{flavor.publish_stem}-{channel}.manifest.json"
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / name).write_bytes(document)
    (output_dir / f"{name}.sig").write_bytes(key.sign_digest(manifest_digest(document)))


def write_changelog(key, channel: str, document: bytes, output_dir: Path) -> None:
    name = f"maicord-{channel}.changelog.json"
    (output_dir / name).write_bytes(document)
    (output_dir / f"{name}.sig").write_bytes(key.sign_digest(changelog_digest(document)))
    print(f"{name}: {len(document)} bytes")


def package_binaries(binaries: Path, output_dir: Path, name: str) -> tuple[bytes, str]:
    artifact = build_update_zip(binaries)
    if len(artifact) > PACKAGE_CLIENT_MAXIMUM_BYTES:
        raise ReleaseError(f"{name} exceeds the client's {PACKAGE_CLIENT_MAXIMUM_BYTES} byte limit.")
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / name).write_bytes(artifact)
    return artifact, hashlib.sha256(artifact).hexdigest()


def command_release(arguments) -> None:
    """Build the update ZIP and sign the stable and preview manifests (a stable release also advances preview)."""
    version = parse_tag(arguments.tag)
    key = signing_key(arguments)
    output_dir = Path(arguments.output_dir)
    artifact, digest = package_binaries(Path(arguments.binaries), output_dir, version.artifact_name)
    issued = int(time.time()) - CLOCK_SKEW_SECONDS
    for channel in CHANNELS:
        signed_manifest(arguments, key, version.number, channel, len(artifact), digest, output_dir, issued)
    print(f"{version.artifact_name}: {len(artifact)} bytes, sha256 {digest}")


def command_linux(arguments) -> None:
    """Sign the manifests of a Linux package, the file packaging/build_tarball.py made (the tarball) or, with --appimage,
    packaging/appimage/build_appimage.py (the AppImage, which has its own manifests), so they name exactly the package.
    For a tag (a stable release, whose package the release carries) both the stable and the preview manifest, as `release`
    advances the preview channel too. With --preview, HEAD's master build: the preview manifest only, and the package is
    copied beside it for the site's preview feed, as `preview` packages the Windows build."""
    number, label, channels = signing_target(arguments, "tarball")
    flavor = APPIMAGE if arguments.appimage else LINUX
    tarball = Path(arguments.tarball)
    name = flavor.artifact_name(number)
    if tarball.name != name:
        raise ReleaseError(f"The {'AppImage' if arguments.appimage else 'tarball'} of {label} must be named {name}, not {tarball.name}.")
    artifact = tarball.read_bytes()
    flavor.validate_package(artifact, name)
    digest = hashlib.sha256(artifact).hexdigest()
    sidecar = tarball.with_name(f"{name}.sha256")
    if sidecar.exists() and sidecar.read_text(encoding="ascii").split()[:1] != [digest]:
        raise ReleaseError(f"{sidecar.name} does not hold the SHA-256 of {name}.")
    key = signing_key(arguments)
    issued = int(time.time()) - CLOCK_SKEW_SECONDS
    output_dir = Path(arguments.output_dir)
    for channel in channels:
        signed_manifest(arguments, key, number, channel, len(artifact), digest, output_dir, issued, flavor)
    if arguments.preview and tarball.resolve() != (output_dir / name).resolve():
        (output_dir / name).write_bytes(artifact)
    print(f"{name}: {len(artifact)} bytes, sha256 {digest}")


def preview_identity(arguments, package: str) -> BuildIdentity:
    """HEAD's master build, which the package must have been built as (--expect-version)."""
    identity = build_identity(Path(arguments.repository))
    if is_stable(identity.number):
        raise ReleaseError(f"HEAD is the {identity.semver} release; release.yml publishes it.")
    if arguments.expect_version and arguments.expect_version != identity.semver:
        raise ReleaseError(f"The {package} was built as {arguments.expect_version}, HEAD is {identity.semver}.")
    return identity


def signing_target(arguments, package: str) -> tuple[int, str, tuple[str, ...]]:
    """(version number, label, channels) for `linux` and `android`: the release of --tag, or HEAD's master build."""
    if arguments.preview:
        identity = preview_identity(arguments, package)
        return identity.number, identity.label, ("preview",)
    version = parse_tag(arguments.tag)
    return version.number, version.tag, CHANNELS


def command_android(arguments) -> None:
    """Compress the signed APK (tools/release/sign_android.ps1) into the update's artifact, MaiCord-<v>-android-arm64.apk.zst
    in output_dir, and sign its manifests: for a tag the stable and the preview one, with --preview the preview one of
    HEAD's master build, as `linux` does. The zstd program on PATH compresses (the runner images have it); the frame is
    decompressed again and must give the APK."""
    number, label, channels = signing_target(arguments, "APK")
    path = Path(arguments.apk)
    name = android_apk_name(number)
    if path.name != name:
        raise ReleaseError(f"The APK of {label} must be named {name}, not {path.name}.")
    apk = path.read_bytes()
    validate_apk(apk, name)
    if not shutil.which("zstd"):
        raise ReleaseError("The android command needs the zstd program on PATH.")
    artifact = subprocess.run(["zstd", "-q", "-c", "-19", f"--zstd=wlog={ANDROID_WINDOW_LOG}", "--content-size", "--check",
                               str(path)], check=True, capture_output=True).stdout
    artifact_name = ANDROID.artifact_name(number)
    ANDROID.validate_package(artifact, artifact_name)
    unpacked = subprocess.run(["zstd", "-q", "-d", "-c"], input=artifact, check=True, capture_output=True).stdout
    if zstd_frame_header(artifact) != len(apk) or unpacked != apk:
        raise ReleaseError(f"{artifact_name} does not decompress to {name}.")
    if len(artifact) > PACKAGE_CLIENT_MAXIMUM_BYTES:
        raise ReleaseError(f"{artifact_name} exceeds the client's {PACKAGE_CLIENT_MAXIMUM_BYTES} byte limit.")
    key = signing_key(arguments)
    output_dir = Path(arguments.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / artifact_name).write_bytes(artifact)
    digest = hashlib.sha256(artifact).hexdigest()
    issued = int(time.time()) - CLOCK_SKEW_SECONDS
    for channel in channels:
        signed_manifest(arguments, key, number, channel, len(artifact), digest, output_dir, issued, ANDROID)
    print(f"{artifact_name}: {len(artifact)} bytes ({name}: {len(apk)}), sha256 {digest}")


def command_preview(arguments) -> None:
    """Package and sign a master build for the preview channel, with its changelog."""
    identity = preview_identity(arguments, "client")
    key = signing_key(arguments)
    output_dir = Path(arguments.output_dir)
    artifact, digest = package_binaries(Path(arguments.binaries), output_dir, identity.artifact_name)
    issued = int(time.time()) - CLOCK_SKEW_SECONDS
    signed_manifest(arguments, key, identity.number, "preview", len(artifact), digest, output_dir, issued)
    write_changelog(key, "preview", preview_changelog(Path(arguments.repository), identity.commit, identity.number),
                    output_dir)
    print(f"{identity.label}: {identity.artifact_name}, {len(artifact)} bytes, sha256 {digest}")
    write_outputs({"version": identity.semver, "label": identity.label, "artifact": identity.artifact_name})


def command_changelogs(arguments) -> None:
    """Signed stable and preview changelogs for a published stable release."""
    version = parse_tag(arguments.tag)
    if arguments.releases:
        releases = json.loads(Path(arguments.releases).read_text(encoding="utf-8-sig"))
    else:
        listing = subprocess.run(["gh", "api", f"repos/{arguments.github}/releases?per_page=30"], check=True,
                                 capture_output=True).stdout
        releases = json.loads(listing.decode("utf-8"))
    if not isinstance(releases, list):
        raise ReleaseError("The release list must be the JSON array GET /repos/{owner}/{repo}/releases returns.")
    key = signing_key(arguments)
    output_dir = Path(arguments.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    repository = Path(arguments.repository)
    write_changelog(key, "stable", stable_changelog(releases, version.number, repository), output_dir)
    write_changelog(key, "preview", preview_changelog(repository, version.tag, version.number), output_dir)


# A channel feed on the site; dev_builds: the feed carries master builds, whose packages sit beside the manifest.
Slot = namedtuple("Slot", "name channel manifest changelog flavor dev_builds", defaults=(WINDOWS, False))


# The Pages site: this protocol's files under updates/p<protocol>/, with the
# preview feed's master builds served beside its manifest. Other directories
# are left as published, so clients of an earlier protocol keep the newest
# release published for them.
SLOTS = (
    Slot("stable", "stable", f"{SITE_DIRECTORY}/maicord-stable.manifest.json",
         f"{SITE_DIRECTORY}/maicord-stable.changelog.json"),
    Slot("preview", "preview", f"{SITE_DIRECTORY}/{PREVIEW_DIRECTORY}/maicord-preview.manifest.json",
         f"{SITE_DIRECTORY}/{PREVIEW_DIRECTORY}/maicord-preview.changelog.json", dev_builds=True),
)
# The Linux client's manifests: the same channels and layout, in their own directory, naming tarballs. The preview feed
# carries master builds with their tarballs beside the manifest; the changelogs are SLOTS', which describe versions.
LINUX_SLOTS = (
    Slot("linux-stable", "stable", f"{LINUX_SITE_DIRECTORY}/maicord-stable.manifest.json", None, LINUX),
    Slot("linux-preview", "preview", f"{LINUX_SITE_DIRECTORY}/{PREVIEW_DIRECTORY}/maicord-preview.manifest.json", None,
         LINUX, dev_builds=True),
)
# The AppImage's manifests: another directory below the Linux one, the same layout. The AppImage the client replaces is the
# file build_appimage.py made.
APPIMAGE_SLOTS = (
    Slot("appimage-stable", "stable", f"{APPIMAGE_SITE_DIRECTORY}/maicord-stable.manifest.json", None, APPIMAGE),
    Slot("appimage-preview", "preview", f"{APPIMAGE_SITE_DIRECTORY}/{PREVIEW_DIRECTORY}/maicord-preview.manifest.json", None,
         APPIMAGE, dev_builds=True),
)
# The Android client's manifests: their own directory, the same layout, naming the .apk.zst.
ANDROID_SLOTS = (
    Slot("android-stable", "stable", f"{ANDROID_SITE_DIRECTORY}/maicord-stable.manifest.json", None, ANDROID),
    Slot("android-preview", "preview", f"{ANDROID_SITE_DIRECTORY}/{PREVIEW_DIRECTORY}/maicord-preview.manifest.json", None,
         ANDROID, dev_builds=True),
)


def read_offer(site: Path, slot: Slot, public: bytes, now: int | None = None) -> dict:
    document = site / slot.manifest
    fields = verify_offer(document.read_bytes(), Path(f"{document}.sig").read_bytes(), public, now=now, flavor=slot.flavor)
    if fields["channel"] != slot.channel:
        raise ReleaseError(f"The {slot.name} manifest carries the {fields['channel']} channel.")
    if not slot.dev_builds and not is_stable(fields["version"]):
        raise ReleaseError(f"The {slot.name} manifest offers dev build {fields['version']}.")
    return fields


def preview_package(site: Path, slot: Slot, number: int) -> Path:
    return (site / slot.manifest).parent / slot.flavor.artifact_name(number)


def command_channels(arguments) -> None:
    """Maintain the Pages site that serves the channel manifests and changelogs.

    The site directory is the root of the update-channels branch and of the
    GitHub Pages deployment (see SLOTS). --publish installs the signed files of
    a release or master build (a channel never moves to a lower version);
    --refresh-within-days re-signs manifests close to expiry. Every manifest
    left must verify and be currently valid, every changelog must match its
    manifest's version, and a preview dev build's package must be present.
    --linux adds the Linux manifests (LINUX_SLOTS) to all of that: those found
    in --publish are installed, and those on the site are verified and re-signed.
    Without it the Linux files on the site are left as they are. --android does
    the same for the Android manifests (ANDROID_SLOTS).
    """
    site = Path(arguments.site)
    flavors = (WINDOWS,) + ((LINUX, APPIMAGE) if arguments.linux else ()) + ((ANDROID,) if arguments.android else ())
    slots = SLOTS + (LINUX_SLOTS + APPIMAGE_SLOTS if arguments.linux else ()) + (ANDROID_SLOTS if arguments.android else ())
    expected = cng_p256.parse_public_point(arguments.public_key)
    now = int(time.time())
    changed = []
    current = {}
    for slot in slots:
        document = site / slot.manifest
        if document.exists() or Path(f"{document}.sig").exists():
            try:
                current[slot.name] = read_offer(site, slot, expected)
            except (ReleaseError, OSError) as error:
                raise ReleaseError(f"The site's {slot.name} manifest is invalid: {error}") from None
    if arguments.publish:
        source = Path(arguments.publish)
        offers = []
        # The Windows files of the channels, and with --linux and --android the Linux and Android ones.
        for flavor in flavors:
            for channel in CHANNELS:
                document = source / f"{flavor.publish_stem}-{channel}.manifest.json"
                if not document.exists():
                    continue
                payload, signature = document.read_bytes(), Path(f"{document}.sig").read_bytes()
                fields = verify_offer(payload, signature, expected, now=now, flavor=flavor)
                if fields["channel"] != channel:
                    raise ReleaseError(f"{document.name} carries the {fields['channel']} channel.")
                targets = [slot for slot in slots if slot.channel == channel and slot.flavor is flavor]
                if is_stable(fields["version"]):
                    offers += [(slot, payload, signature, fields, None) for slot in targets]
                elif channel == "stable":
                    raise ReleaseError(f"{document.name} offers dev build {fields['version']} on the stable channel.")
                else:
                    package = (source / fields["artifact"]).read_bytes()
                    check_artifact(fields, package, flavor)
                    if fields["bytes"] > PACKAGE_CLIENT_MAXIMUM_BYTES:
                        raise ReleaseError(f"{fields['artifact']} exceeds the client's package limit.")
                    offers += [(slot, payload, signature, fields, package) for slot in targets if slot.dev_builds]
        for slot, payload, signature, fields, package in offers:
            previous = current.get(slot.name)
            # An equal version keeps the site's copy, which may be re-signed.
            if previous and fields["version"] <= previous["version"]:
                if fields["version"] < previous["version"]:
                    print(f"{slot.name}: keeps version {previous['version']}; not moving back to {fields['version']}.")
                continue
            target = site / slot.manifest
            target.parent.mkdir(parents=True, exist_ok=True)
            if package is not None:
                preview_package(site, slot, fields["version"]).write_bytes(package)
            target.write_bytes(payload)
            Path(f"{target}.sig").write_bytes(signature)
            current[slot.name] = fields
            changed.append(f"{slot.name} -> {fields['version']}")
        for slot in slots:
            document = source / f"maicord-{slot.channel}.changelog.json"
            if not slot.changelog or not document.exists():
                continue
            payload, signature = document.read_bytes(), Path(f"{document}.sig").read_bytes()
            fields = verify_changelog(payload, signature, expected)
            offer = current.get(slot.name)
            if fields["channel"] != slot.channel or not offer or fields["version"] != offer["version"]:
                print(f"{slot.name}: {document.name} is for version {fields['version']}; not installed.")
                continue
            target = site / slot.changelog
            if target.exists() and target.read_bytes() == payload:
                continue
            target.write_bytes(payload)
            Path(f"{target}.sig").write_bytes(signature)
            changed.append(f"{slot.name} changelog -> {fields['version']}")
    if arguments.refresh_within_days is not None:
        key = None
        for slot in slots:
            fields = current.get(slot.name)
            if not fields or fields["expires"] - now > arguments.refresh_within_days * 86400:
                continue
            key = key or signing_key(arguments)
            signed_manifest(arguments, key, fields["version"], slot.channel, fields["bytes"], fields["sha256"],
                            (site / slot.manifest).parent, now - CLOCK_SKEW_SECONDS, slot.flavor, Path(slot.manifest).name)
            changed.append(f"{slot.name} re-signed")
    for slot in slots:
        if not slot.changelog or not (site / slot.changelog).exists():
            continue
        target = site / slot.changelog
        fields = verify_changelog(target.read_bytes(), Path(f"{target}.sig").read_bytes(), expected)
        offer = current.get(slot.name)
        if fields["channel"] != slot.channel or not offer or fields["version"] != offer["version"]:
            target.unlink()
            Path(f"{target}.sig").unlink(missing_ok=True)
            changed.append(f"{slot.name} changelog removed")
    # Each master-build feed keeps the package of its current build and the one before it; a stable release retires them.
    for slot in slots:
        if not slot.dev_builds:
            continue
        feed = current.get(slot.name)
        keep = []
        if feed and not is_stable(feed["version"]):
            package = preview_package(site, slot, feed["version"])
            if not package.exists():
                raise ReleaseError(f"The {slot.name} package {package.name} is missing from the site.")
            keep.append(package)
        directory = (site / slot.manifest).parent
        found = sorted(((slot.flavor.package_number(path.name), path)
                        for path in (directory.iterdir() if directory.is_dir() else ())
                        if path.is_file() and slot.flavor.package_number(path.name) is not None), reverse=True)
        for number, path in found:
            if path in keep:
                continue
            if keep and len(keep) < PREVIEW_PACKAGES_KEPT and number < feed["version"]:
                keep.append(path)
                continue
            path.unlink()
            changed.append(f"removed {path.name}")
    for slot in slots:
        if slot.name not in current:
            continue
        fields = read_offer(site, slot, expected, now)
        if slot.dev_builds and not is_stable(fields["version"]):
            check_artifact(fields, preview_package(site, slot, fields["version"]).read_bytes(), slot.flavor)
        print(f"{slot.name}: {version_text(fields['version'])}, expires in {(fields['expires'] - now) // 86400} days")
    print("changed: " + (", ".join(changed) if changed else "nothing"))
    write_outputs({"changed": str(bool(changed)).lower()})


def command_verify(arguments) -> None:
    public = cng_p256.parse_public_point(arguments.public_key)
    fields = verify_offer(Path(arguments.manifest).read_bytes(), Path(arguments.signature).read_bytes(), public,
                          Path(arguments.artifact).read_bytes() if arguments.artifact else None,
                          now=int(time.time()) if arguments.check_time else None,
                          flavor=APPIMAGE if arguments.appimage else LINUX if arguments.linux else
                          ANDROID if arguments.android else WINDOWS)
    print(json.dumps(fields, indent=2))


def command_portable(arguments) -> None:
    """Full portable ZIP for first installs: the executable plus fonts/ and licenses/."""
    import zipfile
    binaries = Path(arguments.binaries)
    output = Path(arguments.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    files = [binaries / PACKAGE_EXECUTABLE]
    for folder in ("fonts", "licenses"):
        directory = binaries / folder
        if not directory.is_dir():
            raise ReleaseError(f"Missing runtime asset directory {directory}.")
        files += sorted(path for path in directory.rglob("*") if path.is_file())
    repository = Path(arguments.repository)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in files:
            info = zipfile.ZipInfo("MaiCord/" + path.relative_to(binaries).as_posix(), (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0x20
            archive.writestr(info, path.read_bytes())
        for extra in ("README.md", "LICENSE"):
            info = zipfile.ZipInfo(f"MaiCord/{extra}", (1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, (repository / extra).read_bytes())
    print(f"{output.name}: {output.stat().st_size} bytes")


NOTE_GROUPS = ("Features", "Fixes", "Performance", "Other")
CONVENTIONAL = re.compile(r"^(?P<type>[a-z]+)(?:\([^)]*\))?!?:\s*(?P<text>.+)$", re.IGNORECASE)
CONVENTIONAL_GROUPS = {"feat": "Features", "feature": "Features", "fix": "Fixes", "bugfix": "Fixes", "perf": "Performance"}
FIX_WORDS = re.compile(r"\b(fix\w*|crash\w*|bug\w*|broken|regression\w*|prevent\w*|restore\w*|repair\w*|never fail\w*|"
                       r"correct\w*|wrong)\b", re.IGNORECASE)
PERFORMANCE_WORDS = re.compile(r"\b(perf|performance|faster|speed\w*|latency|throughput|cpu|memory use|compile time|"
                               r"code size|startup time|optimi[sz]\w*)\b", re.IGNORECASE)
FEATURE_WORDS = re.compile(r"^(add|adds|added|support|supports|introduce\w*|implement\w*|enable\w*|allow\w*|new|show)\b",
                           re.IGNORECASE)
RELEASE_BUMP = re.compile(r"^(maicord|release|bump( version)?( to)?|version)\s+v?\d+\.\d+\.\d+\S*\s*$", re.IGNORECASE)


def classify_commit(subject: str) -> tuple[str, str] | None:
    """Returns (group, text) for a commit subject, or None for version bumps."""
    subject = subject.strip()
    if not subject or RELEASE_BUMP.match(subject):
        return None
    match = CONVENTIONAL.match(subject)
    if match:
        text = match.group("text").strip()
        return CONVENTIONAL_GROUPS.get(match.group("type").lower(), "Other"), text[:1].upper() + text[1:]
    for group, pattern in (("Fixes", FIX_WORDS), ("Performance", PERFORMANCE_WORDS), ("Features", FEATURE_WORDS)):
        if pattern.search(subject):
            return group, subject
    return "Other", subject


# Hand-written notes for a release: <directory>/<tag>.md in the tagged commit.
RELEASE_NOTES_DIRECTORY = ".github/release-notes"


def handwritten_notes(repository: Path | str, tag: str) -> str:
    """The tagged commit's `.github/release-notes/<tag>.md`, or "" when it has none."""
    path = f"{RELEASE_NOTES_DIRECTORY}/{tag}.md"
    if not git("ls-tree", "--name-only", tag, "--", path, repository=repository):
        return ""
    return git("show", f"{tag}:{path}", repository=repository)


# GitHub refuses a release body above 125,000 characters. The body is kept under 120,000 bytes, and the part after the
# commit list (the compare link and the download section) under RELEASE_BODY_TAIL_BYTES.
RELEASE_BODY_BUDGET_BYTES = 120_000
RELEASE_BODY_TAIL_BYTES = 4_096


def render_notes(version: ReleaseVersion, previous: str | None, commits: list[tuple[str, str]], repository: str,
                 preface: str = "") -> str:
    """Markdown release notes from (sha, subject) pairs, newest first, after
    the hand-written preface."""
    base = f"https://github.com/{repository}" if repository else ""
    groups: dict[str, list[str]] = {name: [] for name in NOTE_GROUPS}
    for sha, subject in commits:
        classified = classify_commit(subject)
        if not classified:
            continue
        group, text = classified
        reference = f"[`{sha[:7]}`]({base}/commit/{sha})" if base else f"`{sha[:7]}`"
        groups[group].append(f"- {text} ({reference})")
    lines = [f"## MaiCord {version.semver}", ""]
    if preface.strip():
        lines += [preface.strip(), ""]
    if not any(groups.values()):
        lines += ["No user-visible changes.", ""]
    # GitHub refuses a release body above 125,000 characters with an HTTP error. The commit list gets what the rest of the
    # body leaves of 120,000 bytes (bytes, so that no character count can pass it); the commits that don't fit are counted
    # and the compare link below lists them.
    budget = RELEASE_BODY_BUDGET_BYTES - len("\n".join(lines).encode("utf-8")) - RELEASE_BODY_TAIL_BYTES
    omitted = 0
    for name in NOTE_GROUPS:
        if not groups[name]:
            continue
        section = [f"### {name}", ""]
        for entry in groups[name]:
            cost = len(entry.encode("utf-8")) + 1
            if omitted or cost + 64 > budget:
                omitted += 1
                continue
            section.append(entry)
            budget -= cost
        if len(section) > 2:
            lines += [*section, ""]
            budget -= len(name) + 7
    if omitted:
        lines += [f"{omitted} more commits are in the full changelog.", ""]
    if previous and base:
        lines += [f"**Full changelog:** {base}/compare/{previous}...{version.tag}", ""]
    verify = f"gh attestation verify <file> -R {repository}" if repository else "gh attestation verify <file>"
    lines += ["### Download", "",
              f"New install: download `MaiCord-{version.semver}-windows-x64.zip`, extract it anywhere and run "
              "`MaiCord.exe`. Existing installs update themselves from Settings > Updates.",
              "",
              f"Linux: see the README's Install section (one-line installer, AppImage, tarball, apt/dnf/pacman repositories); "
              f"`maicord-{version.semver}-linux-SHA256SUMS.txt` lists the Linux files' checksums. The AppImage and the tarball "
              "install update themselves from Settings > Updates.",
              "",
              f"Android (experimental): install `MaiCord-{version.semver}-android-arm64.apk` on a 64-bit phone with "
              "Android 13 or later; it then updates itself from Settings > Updates.",
              "",
              f"`SHA256SUMS.txt` lists the Windows assets' checksums, and `{verify}` checks any asset's build provenance.",
              "",
              "MaiCord is an unofficial client. It is not affiliated with or endorsed by Discord, and using "
              "third-party clients may violate Discord's Terms of Service.", ""]
    return "\n".join(lines)


def command_notes(arguments) -> None:
    version = parse_tag(arguments.tag)
    tags = [tag.tag for tag in stable_tags(".", version.tag) if tag.number < version.number]
    previous = tags[0] if tags else None
    span = f"{previous}..{version.tag}" if previous else version.tag
    log = git("log", "--no-merges", "--pretty=format:%H%x1f%s", span)
    commits = [tuple(line.split(chr(0x1f), 1)) for line in log.splitlines() if chr(0x1f) in line]
    repository = arguments.repository or os.environ.get("GITHUB_REPOSITORY", "")
    notes = render_notes(version, previous, commits, repository, handwritten_notes(".", version.tag))
    Path(arguments.output).write_text(notes, encoding="utf-8", newline="\n")


def command_checksums(arguments) -> None:
    directory = Path(arguments.directory)
    # Release assets are immutable, including the attached channel manifests
    # (manifest-refresh.yml re-signs only the copies on the Pages site).
    lines = [f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}"
             for path in sorted(directory.iterdir())
             if path.is_file() and path.name != "SHA256SUMS.txt"]
    (directory / "SHA256SUMS.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)

    def key_options(command):
        command.add_argument("--key-file", help="read the private JWK from a file, not MAICORD_UPDATE_SIGNING_KEY (local testing)")
        command.add_argument("--validity-days", type=int, default=DEFAULT_VALIDITY_DAYS)

    command = sub.add_parser("version", help="map a release tag to the updater's version number")
    command.add_argument("tag")
    command.add_argument("--check-project", metavar="REPOSITORY",
                         help="require rules/build.txt's project_version to match")
    command.set_defaults(run=command_version)

    command = sub.add_parser("identity", help="the version HEAD builds as (a release or a dev build)")
    command.add_argument("--repository", default=".")
    command.set_defaults(run=command_build_identity)

    command = sub.add_parser("release", help="build the update ZIP and signed channel manifests")
    command.add_argument("--tag", required=True)
    command.add_argument("--binaries", required=True, help="directory containing MaiCord.exe")
    command.add_argument("--output-dir", required=True)
    command.add_argument("--public-key", help="expected public point (hex); signing fails on mismatch")
    key_options(command)
    command.set_defaults(run=command_release)

    command = sub.add_parser("linux", help="sign the Linux package's manifests (the tarball's, or the AppImage's with --appimage): a "
                                           "release's, or HEAD's master build (--preview)")
    which = command.add_mutually_exclusive_group(required=True)
    which.add_argument("--tag", help="a stable release: the stable and preview manifests")
    which.add_argument("--preview", action="store_true", help="HEAD's master build: the preview manifest, tarball beside it")
    command.add_argument("--repository", default=".", help="with --preview: the checkout whose HEAD names the build")
    command.add_argument("--expect-version", help="with --preview: the version the tarball was built as")
    command.add_argument("--tarball", required=True, help="the package: maicord-X.Y.Z-linux-x86_64.tar.gz (packaging/build_tarball.py), "
                         "or with --appimage MaiCord-X.Y.Z-x86_64.AppImage (packaging/appimage/build_appimage.py)")
    command.add_argument("--appimage", action="store_true", help="the package is an AppImage: its own manifests")
    command.add_argument("--output-dir", required=True)
    command.add_argument("--public-key", help="expected public point (hex); signing fails on mismatch")
    key_options(command)
    command.set_defaults(run=command_linux)

    command = sub.add_parser("android", help="compress the signed APK and sign its manifests: a release's, or HEAD's master "
                                             "build (--preview)")
    which = command.add_mutually_exclusive_group(required=True)
    which.add_argument("--tag", help="a stable release: the stable and preview manifests")
    which.add_argument("--preview", action="store_true", help="HEAD's master build: the preview manifest")
    command.add_argument("--repository", default=".", help="with --preview: the checkout whose HEAD names the build")
    command.add_argument("--expect-version", help="with --preview: the version the APK was built as")
    command.add_argument("--apk", required=True, help="the signed APK: MaiCord-X.Y.Z-android-arm64.apk (sign_android.ps1)")
    command.add_argument("--output-dir", required=True, help="where the .apk.zst and the manifests go")
    command.add_argument("--public-key", help="expected public point (hex); signing fails on mismatch")
    key_options(command)
    command.set_defaults(run=command_android)

    command = sub.add_parser("preview", help="package and sign HEAD's master build for the preview channel")
    command.add_argument("--binaries", required=True)
    command.add_argument("--output-dir", required=True)
    command.add_argument("--repository", default=".")
    command.add_argument("--expect-version", help="the version the binaries were built as")
    command.add_argument("--public-key")
    key_options(command)
    command.set_defaults(run=command_preview)

    command = sub.add_parser("changelogs", help="signed stable and preview changelogs for a published release")
    command.add_argument("--tag", required=True)
    source = command.add_mutually_exclusive_group(required=True)
    source.add_argument("--releases", help="JSON from GET /repos/{owner}/{repo}/releases")
    source.add_argument("--github", metavar="OWNER/REPO", help="list the releases with the GitHub CLI")
    command.add_argument("--output-dir", required=True)
    command.add_argument("--repository", default=".")
    command.add_argument("--public-key")
    key_options(command)
    command.set_defaults(run=command_changelogs)

    command = sub.add_parser("channels", help="publish or re-sign the update files of the Pages site")
    command.add_argument("--site", required=True, help="site root (the update-channels branch)")
    command.add_argument("--public-key", required=True)
    command.add_argument("--publish", metavar="DIRECTORY", help="install the signed files found here")
    command.add_argument("--refresh-within-days", type=int, help="re-sign manifests expiring within this many days")
    command.add_argument("--linux", action="store_true",
                         help="also publish, verify and re-sign the Linux manifests (MAICORD_LINUX_RELEASES)")
    command.add_argument("--android", action="store_true",
                         help="also publish, verify and re-sign the Android manifests (MAICORD_ANDROID_RELEASES)")
    key_options(command)
    command.set_defaults(run=command_channels)

    command = sub.add_parser("verify", help="verify a manifest, its signature and optionally its artifact")
    command.add_argument("--manifest", required=True)
    command.add_argument("--signature", required=True)
    command.add_argument("--public-key", required=True)
    command.add_argument("--artifact")
    command.add_argument("--check-time", action="store_true")
    command.add_argument("--linux", action="store_true", help="a manifest of the Linux package (linux-x64, a tarball)")
    command.add_argument("--appimage", action="store_true", help="a manifest of the AppImage (linux-x64-appimage)")
    command.add_argument("--android", action="store_true", help="a manifest of the Android package (android-arm64)")
    command.set_defaults(run=command_verify)

    command = sub.add_parser("portable", help="build the portable first-install ZIP")
    command.add_argument("--binaries", required=True)
    command.add_argument("--output", required=True)
    command.add_argument("--repository", required=True, help="repository root, for README.md and LICENSE")
    command.set_defaults(run=command_portable)

    command = sub.add_parser("notes", help="write release notes: the tag's .github/release-notes/<tag>.md, "
                                           "then the commits since the previous tag")
    command.add_argument("--tag", required=True)
    command.add_argument("--output", required=True)
    command.add_argument("--repository", help="owner/repo for commit and compare links (default: $GITHUB_REPOSITORY)")
    command.set_defaults(run=command_notes)

    command = sub.add_parser("checksums", help="write SHA256SUMS.txt for every file in a directory")
    command.add_argument("directory")
    command.set_defaults(run=command_checksums)

    arguments = parser.parse_args(argv)
    try:
        arguments.run(arguments)
    except (ReleaseError, cng_p256.CngError, OSError, subprocess.CalledProcessError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
