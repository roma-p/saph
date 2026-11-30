#!/bin/sh
# Builds the Windows plugins from macOS or Linux, with zig (cmake/zig-windows.cmake), in the
# same layout as build.bat's: build/win/release/ofx/MillSaph.ofx.bundle, and
# build/win/release/ae/MillSaph.aex when the After Effects SDK is there (its PiPL resources
# by cmake/pipl_rc.py instead of Adobe's PiPLtool). The kernels come from this machine's
# generators, the presets' thumbnails from its bundle: builds for this machine first
# (./build.sh). MinGW-w64 instead of MSVC, without debug symbols.
set -e
cd "$(dirname "$0")/.."

# ---------------------------------------------------------------- dependencies
# What the cross build needs on top of ./build.sh's, checked before anything is built.
# zig: the version it was made with or newer (older ones: other clang, other `zig rc`).
zig_min=0.15.0

case "$(uname)" in
Darwin) zig_hint="brew install zig" ;;
*)      zig_hint="the archive for your processor from https://ziglang.org/download/ (unpacked, its folder in PATH); distributions' packages are often older" ;;
esac

missing=0
fail() {
    echo "cross_windows.sh: $1" >&2
    missing=1
}

# 1 if version $1 (x.y.z, maybe followed by -dev...) is at least $2
at_least() {
    printf '%s\n%s\n' "$2" "${1%%-*}" | sort -t. -k1,1n -k2,2n -k3,3n -C
}

if ! command -v zig > /dev/null; then
    fail "zig not found, $zig_min or newer needed: $zig_hint"
else
    zig_version=$(zig version)
    at_least "$zig_version" "$zig_min" ||
        fail "zig $zig_version found ($(command -v zig)), $zig_min or newer needed: $zig_hint"
fi
command -v cmake > /dev/null || fail "cmake not found"

# The After Effects plugin: with the SDK (unzipped, or its zip in third_party/, see
# cmake/deps.cmake), Python 3 writes its PiPL resources.
third_party="${MILLSAPH_THIRD_PARTY_DIR:-$PWD/third_party}"
if [ -e "$third_party/AfterEffectsSDK/Examples/Headers/AE_Effect.h" ] ||
    ls third_party/AfterEffectsSDK_*_mac.zip "$third_party"/AfterEffectsSDK_*_mac.zip > /dev/null 2>&1; then
    command -v python3 > /dev/null || fail "python3 not found (the After Effects plugin's resources)"
else
    echo "cross_windows.sh: no After Effects SDK (see cmake/deps.cmake): the OFX plugin only"
fi

[ "$missing" = 0 ] || exit 1

# ---------------------------------------------------------------- build

./build.sh
. tools/plugin_path.sh

export MILLSAPH_VERSION="${MILLSAPH_VERSION:-0.1.0}"
export MILLSAPH_THIRD_PARTY_DIR="$third_party"
export MILLSAPH_OFX_VERSION="${MILLSAPH_OFX_VERSION:-OFX_Release_1.5.1}"

cmake -S . -B build/win/cmake -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/zig-windows.cmake" \
    -DMILLSAPH_HOST_BUILD="$PWD/$build_dir/cmake"
cmake --build build/win/cmake --config Release
