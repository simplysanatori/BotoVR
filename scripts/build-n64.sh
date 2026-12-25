#!/usr/bin/env bash
# Builds Boto VR's N64 library (Externals/N64) on its own:
#   BOTO_N64_DXC=FOLDER scripts/build-n64.sh TARGET OUT
# TARGET  x86_64   Linux, for the machine that builds
#         android  arm64-v8a for the standalone headsets; BOTO_N64_NDK names the Android NDK (r28c)
#         aarch64  the Steam Frame; BOTO_N64_SYSROOT names an arm64 Linux (usr/include, usr/lib)
#         windows  Windows x64 with clang-cl, from an MSVC prompt
# OUT     gets libboto-n64.so (boto-n64.dll), unstripped; the CMake tree is in OUT/build.
# FOLDER  is RT64's prebuilt shader compiler, with bin/ and lib/ (Externals/N64/README.md).
# JOBS (default 4). Downloads nothing. The N64 code and its shader compiler are other people's: on my
# desktop, run this inside the sandbox.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE="$ROOT/Externals/N64"
usage() { sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//' >&2; exit 2; }
fail() { echo "build-n64.sh: $*" >&2; exit 1; }
[[ $# == 2 ]] || usage
TARGET=$1
mkdir -p "$2"
OUT="$(cd "$2" && pwd)"
DXC="${BOTO_N64_DXC:-}"
[[ -n "$DXC" ]] || fail "BOTO_N64_DXC is not set: the folder of RT64's shader compiler, with bin/ and lib/"
[[ -d "$DXC" ]] || fail "BOTO_N64_DXC: no folder $DXC"
DXC="$(cd "$DXC" && pwd)"
case "$(uname -m)" in
  x86_64) HOST_DIR=x64 ;;
  aarch64) HOST_DIR=arm64 ;;
  *) fail "no shader compiler for a $(uname -m) machine" ;;
esac

LIBRARY=libboto-n64.so
ARGS=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DBOTO_N64_TESTS=OFF)
NEEDED=("bin/$HOST_DIR/dxc-linux" "lib/$HOST_DIR/libdxcompiler.so")
case "$TARGET" in
  x86_64)
    [[ "$(uname -m)" == x86_64 ]] || fail "x86_64 is built on an x86_64 machine"
    ARGS+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)
    ;;
  aarch64)
    SYSROOT="${BOTO_N64_SYSROOT:-}"
    [[ -n "$SYSROOT" && -d "$SYSROOT/usr/include" ]] ||
      fail "BOTO_N64_SYSROOT must name an arm64 Linux with usr/include and usr/lib"
    ARGS+=("-DCMAKE_TOOLCHAIN_FILE=$SOURCE/toolchain-aarch64.cmake"
      "-DBOTO_N64_SYSROOT=$(cd "$SYSROOT" && pwd)")
    ;;
  android)
    NDK="${BOTO_N64_NDK:-}"
    [[ -n "$NDK" && -f "$NDK/build/cmake/android.toolchain.cmake" ]] ||
      fail "BOTO_N64_NDK must name an Android NDK with build/cmake/android.toolchain.cmake"
    ARGS+=("-DCMAKE_TOOLCHAIN_FILE=$(cd "$NDK" && pwd)/build/cmake/android.toolchain.cmake"
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static
      -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON)
    ;;
  windows)
    LIBRARY=boto-n64.dll
    NEEDED=(bin/x64/dxc.exe bin/x64/dxcompiler.dll bin/x64/dxil.dll lib/x64/dxcompiler.lib inc/dxcapi.h)
    ARGS+=(-DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl)
    ;;
  *) usage ;;
esac
for f in "${NEEDED[@]}"; do
  [[ -f "$DXC/$f" ]] || fail "BOTO_N64_DXC: $DXC/$f is missing"
done
ARGS+=("-DBOTO_N64_DXC=$DXC")

# No paths of this machine inside the library.
if [[ "$TARGET" != windows ]]; then
  export CFLAGS="${CFLAGS:-} -ffile-prefix-map=$ROOT=."
  export CXXFLAGS="${CXXFLAGS:-} -ffile-prefix-map=$ROOT=."
  # The NDK's toolchain file doesn't read them.
  [[ "$TARGET" != android ]] || ARGS+=("-DCMAKE_C_FLAGS=$CFLAGS" "-DCMAKE_CXX_FLAGS=$CXXFLAGS")
else
  # Windows has no zlib of its own: Dolphin's zlib-ng, static.
  ZLIB="$OUT/zlib"
  cmake -S "$ROOT/Externals/zlib-ng/zlib-ng" -B "$OUT/zlib-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang-cl -DZLIB_COMPAT=ON -DZLIB_ENABLE_TESTS=OFF -DBUILD_SHARED_LIBS=OFF \
    "-DCMAKE_INSTALL_PREFIX=$ZLIB"
  cmake --build "$OUT/zlib-build" -j"${JOBS:-4}"
  cmake --install "$OUT/zlib-build"
  ARGS+=("-DZLIB_ROOT=$ZLIB")
fi

cmake -S "$SOURCE" -B "$OUT/build" "${ARGS[@]}"
cmake --build "$OUT/build" --target boto-n64 -j"${JOBS:-4}"
cp "$OUT/build/$LIBRARY" "$OUT/$LIBRARY"
if [[ "$TARGET" == windows ]]; then
  # RT64 looks for its shader compiler beside the library.
  cp "$DXC/bin/x64/dxcompiler.dll" "$DXC/bin/x64/dxil.dll" "$OUT/"
fi
echo "$OUT/$LIBRARY"
