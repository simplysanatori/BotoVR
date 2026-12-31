#!/usr/bin/env bash
# Builds Boto VR's Wii U library (Externals/WiiU) for the standalone headsets, arm64-v8a:
#   scripts/build-wiiu-android.sh libs LIBS   the static libraries it needs, with vcpkg. Downloads.
#   scripts/build-wiiu-android.sh lib LIBS OUT
# BOTO_WIIU_NDK   names the Android NDK (r28c)
# VCPKG_ROOT      for libs: vcpkg at 9849e070ad, bootstrapped (Externals/WiiU/README.md)
# LIBS            gets, or has, the libraries. Its build folder can go afterwards.
# OUT             gets libboto-wiiu.so, unstripped; the CMake tree is in OUT/build.
# JOBS (default 4). "lib" downloads nothing. The Wii U code is other people's: on my desktop, run
# that one inside the sandbox.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE="$ROOT/Externals/WiiU"
TRIPLET=arm64-android29
usage() { sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//' >&2; exit 2; }
fail() { echo "build-wiiu-android.sh: $*" >&2; exit 1; }
[[ $# -ge 2 ]] || usage
NDK="${BOTO_WIIU_NDK:-}"
[[ -n "$NDK" && -f "$NDK/build/cmake/android.toolchain.cmake" ]] ||
  fail "BOTO_WIIU_NDK must name an Android NDK with build/cmake/android.toolchain.cmake"
NDK="$(cd "$NDK" && pwd)"
STEP=$1
mkdir -p "$2"
LIBS="$(cd "$2" && pwd)"

case "$STEP" in
  libs)
    [[ $# == 2 ]] || usage
    [[ -n "${VCPKG_ROOT:-}" && -x "$VCPKG_ROOT/vcpkg" ]] || fail "VCPKG_ROOT must name a bootstrapped vcpkg"
    export ANDROID_NDK_HOME="$NDK" VCPKG_MAX_CONCURRENCY="${JOBS:-4}" VCPKG_DISABLE_METRICS=1
    cd "$VCPKG_ROOT"
    exec ./vcpkg install "--x-manifest-root=$SOURCE" "--x-install-root=$LIBS" \
      --triplet=$TRIPLET --host-triplet=x64-linux \
      "--overlay-triplets=$SOURCE/triplets" "--overlay-ports=$SOURCE/ports" \
      "--x-buildtrees-root=$LIBS/build/trees" "--x-packages-root=$LIBS/build/packages" \
      --clean-after-build
    ;;
  lib)
    [[ $# == 3 ]] || usage
    mkdir -p "$3"
    OUT="$(cd "$3" && pwd)"
    MAP="-ffile-prefix-map=$ROOT=."
    cmake -S "$SOURCE" -B "$OUT/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      "-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake" \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
      -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON \
      "-DBOTO_WIIU_LIBS=$LIBS/$TRIPLET" "-DBOTO_WIIU_TEST=${BOTO_WIIU_TEST:-OFF}" \
      "-DCMAKE_C_FLAGS=$MAP" "-DCMAKE_CXX_FLAGS=$MAP"
    cmake --build "$OUT/build" -j"${JOBS:-4}"
    cp "$OUT/build/libboto-wiiu.so" "$OUT/libboto-wiiu.so"
    echo "$OUT/libboto-wiiu.so"
    ;;
  *) usage ;;
esac
