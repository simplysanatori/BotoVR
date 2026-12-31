#!/usr/bin/env bash
# Builds Boto VR's Wii U library (Externals/WiiU) for a PC, on the system it is for:
#   scripts/build-wiiu.sh TARGET libs LIBS   the static libraries it needs, with vcpkg. Downloads.
#   scripts/build-wiiu.sh TARGET lib LIBS OUT
# TARGET  x86_64   Linux
#         windows  Windows x64, as Cemu's own: Visual Studio's x64 prompt, in Git Bash
# VCPKG_ROOT       vcpkg at 9849e070ad, bootstrapped. "lib" for Linux does without.
# LIBS    gets, or has, the libraries. Its build folder can go afterwards.
# OUT     gets libboto-wiiu.so (boto-wiiu.dll), unstripped; the CMake tree is in OUT/build.
# BOTO_WIIU_TEST=ON builds boto-wiiu-test in it too.
# JOBS (default 4). "lib" downloads nothing. The Wii U code is other people's: on my desktop, run
# that one inside the sandbox.
set -euo pipefail

usage() { sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//' >&2; exit 2; }
fail() { echo "build-wiiu.sh: $*" >&2; exit 1; }
# A folder's whole path. In Git Bash as Windows' programs have it, D:/...
whole() { (cd "$1" && { pwd -W 2> /dev/null || pwd; }); }
ROOT="$(whole "$(dirname "$0")/..")"
SOURCE="$ROOT/Externals/WiiU"
[[ $# -ge 3 ]] || usage
TARGET=$1
STEP=$2
mkdir -p "$3"
LIBS="$(whole "$3")"
[[ -z "${VCPKG_ROOT:-}" ]] || VCPKG_ROOT="$(whole "$VCPKG_ROOT")"
export VCPKG_ROOT="${VCPKG_ROOT:-}"
case "$TARGET" in
  x86_64)
    TRIPLET=x64-linux-boto
    LIBRARY=libboto-wiiu.so
    PORTS=(--host-triplet=x64-linux "--overlay-triplets=$SOURCE/triplets" "--overlay-ports=$SOURCE/ports")
    ARGS=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_LINKER_TYPE=LLD)
    ;;
  windows)
    TRIPLET=x64-windows-static
    LIBRARY=boto-wiiu.dll
    PORTS=(--host-triplet=x64-windows)
    [[ -f "$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" ]] || fail "VCPKG_ROOT must name vcpkg"
    ARGS=(-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DBOTO_WIIU_LTO=ON
      "-DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" "-DVCPKG_TARGET_TRIPLET=$TRIPLET"
      -DVCPKG_MANIFEST_MODE=OFF "-DVCPKG_INSTALLED_DIR=$LIBS" -DVCPKG_APPLOCAL_DEPS=OFF)
    ;;
  *) usage ;;
esac

case "$STEP" in
  libs)
    [[ $# == 3 ]] || usage
    [[ -x "$VCPKG_ROOT/vcpkg" ]] || fail "VCPKG_ROOT must name a bootstrapped vcpkg"
    export VCPKG_MAX_CONCURRENCY="${JOBS:-4}" VCPKG_DISABLE_METRICS=1
    cd "$VCPKG_ROOT"
    exec ./vcpkg install "--x-manifest-root=$SOURCE" "--x-install-root=$LIBS" \
      --triplet=$TRIPLET "${PORTS[@]}" \
      "--x-buildtrees-root=$LIBS/build/trees" "--x-packages-root=$LIBS/build/packages" \
      --clean-after-build --binarysource=clear
    ;;
  lib)
    [[ $# == 4 ]] || usage
    mkdir -p "$4"
    OUT="$(whole "$4")"
    cmake -S "$SOURCE" -B "$OUT/build" -G Ninja -DCMAKE_BUILD_TYPE=Release "${ARGS[@]}" \
      "-DBOTO_WIIU_LIBS=$LIBS/$TRIPLET" "-DBOTO_WIIU_TEST=${BOTO_WIIU_TEST:-OFF}"
    cmake --build "$OUT/build" -j"${JOBS:-4}"
    cp "$OUT/build/$LIBRARY" "$OUT/$LIBRARY"
    echo "$OUT/$LIBRARY"
    ;;
  *) usage ;;
esac
