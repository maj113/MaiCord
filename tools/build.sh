#!/bin/sh
# The build on Linux, as tools/build.cmd on Windows: the build tool zap-build of the pinned Zap toolchain, with the rules
# in rules/, builds the Linux client into ${MAICORD_LINUX_BUILD:-~/mc-build}. The options are the tool's (AGENTS.md:
# --test, --test-names a,b, --keep-intermediates, ...). The script fetches the pinned toolchain when it is missing; a
# toolchain in MAICORD_LLVM_BIN that ships zap-build (a Zap toolchain) also supplies the tool.
#
#   --install [tests|integration]   first installs with apt-get (Debian, Ubuntu; through sudo when not root) what the
#                                   build needs beside the toolchain: python3, git, rsync, curl, xz-utils, and binutils,
#                                   libc6-dev and the default GCC's libgcc and libstdc++ (the toolchain's clang links the
#                                   ABI checkers' probe programs with them); "tests" adds the libraries, fonts and headers
#                                   of the test suite and the ABI checks, "integration" also the tools of the integration
#                                   scripts (tools/test_linux_distros.sh lists the Fedora, Arch and NixOS names). Then it
#                                   fetches the toolchain; in GitHub Actions its bin directory goes on PATH and into
#                                   MAICORD_LLVM_BIN. Without other options the script stops there.
#
# The toolchain: MAICORD_LLVM_BIN (or --llvm-bin DIR), else the Linux asset of the release pinned in
# tools/llvm_toolchain.json, fetched once into ${MAICORD_TOOLCHAIN_CACHE:-${XDG_CACHE_HOME:-~/.cache}/maicord-toolchain}/TAG
# (curl, sha256sum, tar, xz) and SHA-256 checked. Its binaries need glibc 2.34 (Ubuntu 22.04, Debian 12 or newer); an
# older system builds with a stock LLVM in MAICORD_LLVM_BIN. A checkout on a Windows or network mount is built from its
# copy in ${MAICORD_LINUX_SOURCE:-~/mc} on the Linux file system; CI never copies.
set -e
checkout=$(cd "$(dirname "$0")/.." && pwd -P)
cache=${MAICORD_TOOLCHAIN_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/maicord-toolchain}
previous=
for argument in "$@"; do
    [ "$previous" != --llvm-bin ] || export MAICORD_LLVM_BIN="$argument"
    previous=$argument
done

# Sets pinned to the pinned release's bin directory, fetching the release when it is missing (one fetch at a time per
# cache).
fetch_pin() {
    pin=$(tr -d '\n' < "$checkout/tools/llvm_toolchain.json")
    # the last value of a key: the "linux" object's "asset" and "sha256" follow the Windows ones
    value() { printf '%s' "$pin" | sed -n "s/.*\"$1\": *\"\([^\"]*\)\".*/\1/p"; }
    tag=$(value tag)
    pinned=$cache/$tag/bin
    mkdir -p "$cache"
    exec 8> "$cache/.lock"
    flock 8
    if [ ! -x "$pinned/clang" ]; then
        asset=$(value asset)
        staging=$(mktemp -d "$cache/.$tag.XXXXXX")
        trap 'rm -rf "$staging"' EXIT
        echo "Fetching the pinned LLVM toolchain $tag..." >&2
        curl --fail --silent --show-error --location --retry 5 \
            "https://github.com/$(value repository)/releases/download/$tag/$asset" -o "$staging/$asset"
        echo "$(value sha256)  $staging/$asset" | sha256sum --check --status ||
            { echo "$asset of $tag does not have the pinned SHA-256." >&2 && exit 1; }
        mkdir "$staging/toolchain"
        tar -xJf "$staging/$asset" -C "$staging/toolchain"
        rm -rf "${pinned%/bin}"
        mv "$staging/toolchain" "${pinned%/bin}"
        rm -rf "$staging"
        trap - EXIT
    fi
    exec 8>&-
}

# Sets llvm to the toolchain's bin directory: MAICORD_LLVM_BIN, else the pinned release.
toolchain() {
    llvm=${MAICORD_LLVM_BIN:-}
    if [ -z "$llvm" ]; then
        fetch_pin
        llvm=$pinned
    fi
    "$llvm/clang" --version > /dev/null 2>&1 || {
        echo "$llvm/clang does not run here (the pinned release needs glibc 2.34 or newer): set MAICORD_LLVM_BIN to a stock LLVM." >&2
        exit 1
    }
}

if [ "${1:-}" = --install ]; then
    shift
    install=build
    case ${1:-} in tests | integration) install=$1 && shift ;; esac
    command -v apt-get > /dev/null || { echo "--install needs apt-get (Debian, Ubuntu)." >&2 && exit 1; }
    root=
    [ "$(id -u)" = 0 ] || root=sudo
    export DEBIAN_FRONTEND=noninteractive
    $root apt-get update -o Acquire::Retries=5
    gcc=$(apt-cache depends gcc | sed -n 's/^ *Depends: gcc-\([0-9][0-9]*\)$/\1/p' | head -n 1)
    # --no-upgrade: on an ubuntu-24.04 runner libc6-dev would else pull a newer libc6, which the build does not need.
    $root apt-get install -y --no-install-recommends --no-upgrade -o Acquire::Retries=5 python3 git rsync \
        ca-certificates curl xz-utils binutils libc6-dev "libgcc-$gcc-dev" "libstdc++-$gcc-dev"
    if [ "$install" != build ]; then
        libssl=libssl3t64 # libssl3 before Ubuntu 24.04
        apt-cache show "$libssl" > /dev/null 2>&1 || libssl=libssl3
        packages="$libssl openssl libfontconfig1 fonts-dejavu-core fonts-noto-core fonts-noto-cjk fonts-noto-color-emoji
            fonts-liberation libpulse0 libegl1 libgles2 libegl-mesa0 libgl1-mesa-dri libwayland-client0 libwayland-egl1
            libwayland-cursor0 libxkbcommon0 libssl-dev libpulse-dev libspeechd-dev libspeechd2 libfido2-dev libfido2-1
            libva-dev libdav1d-dev libopenh264-dev libpipewire-0.3-dev libspa-0.2-dev"
        [ "$install" != integration ] || packages="$packages sway grim dbus-daemon python3-dbus python3-gi python3-pil
            pulseaudio speech-dispatcher at-spi2-core gir1.2-atspi-2.0 appstream desktop-file-utils squashfs-tools zsync
            rpm pipewire pipewire-bin"
        # shellcheck disable=SC2086 # one word per package
        $root apt-get install -y --no-install-recommends -o Acquire::Retries=5 $packages
    fi
    toolchain
    "$llvm/clang" --version | head -n 1
    [ -z "${GITHUB_PATH:-}" ] || echo "$llvm" >> "$GITHUB_PATH"
    [ -z "${GITHUB_ENV:-}" ] || echo "MAICORD_LLVM_BIN=$llvm" >> "$GITHUB_ENV"
    [ "$#" -gt 0 ] || exit 0
fi

if [ -n "${MAICORD_LINUX_SOURCE:-}" ] || { [ -z "${CI:-}" ] &&
    case $(stat -f -c %T "$checkout" 2>/dev/null) in 9p|v9fs|drvfs|fuse*|cifs|smb*|nfs*|virtiofs|vboxsf) true ;; *) false ;; esac; }
then
    copy=${MAICORD_LINUX_SOURCE:-$HOME/mc}
    if [ "$copy" != "$checkout" ]; then
        flock "${copy%/}.lock" rsync -a --delete --exclude .git --exclude Analysis --exclude docs --exclude .claude \
            --exclude '*.log' "$checkout/" "$copy/"
        checkout=$copy
    fi
fi
# The build directory (the tool's own default would be ~/maicord-build)
export MAICORD_LINUX_BUILD="${MAICORD_LINUX_BUILD:-$HOME/mc-build}"
toolchain
tool=$llvm/zap-build
if [ ! -x "$tool" ]; then
    # A stock LLVM in MAICORD_LLVM_BIN: the pinned release's build tool
    fetch_pin
    tool=$pinned/zap-build
fi
exec "$tool" --checkout "$checkout" --pin "$checkout/tools/llvm_toolchain.json" "$@"
