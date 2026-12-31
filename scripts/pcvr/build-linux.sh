#!/usr/bin/env bash
# PC VR build for Linux x86_64 on the machine itself (no container):
#   scripts/pcvr/build-linux.sh [build dir] [-- extra cmake args]
# Needs a C++23 compiler, CMake, Ninja, Qt 6 (Widgets, Svg) and the X11/Wayland/udev/evdev
# development files; every other library comes from Externals (USE_SYSTEM_LIBS=OFF), so the
# result does not depend on the distribution's fmt, zstd and so on.
# The program reads Sys/ beside itself when it is there. The build links
# Sys/ there, so it runs straight from the build folder (and tarball/AppImage packaging copies it).
# BOTO_N64_LIB names a libboto-n64.so (scripts/build-n64.sh x86_64) to put beside the program, and
# BOTO_WIIU_LIB a libboto-wiiu.so (scripts/build-wiiu.sh x86_64).
# JOBS (default 4) and NICE=0 to build at normal priority.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-$ROOT/state/build-pcvr-x86_64}"
. "$ROOT/scripts/n64-lib.sh"
BOTO_N64_LIB="${BOTO_N64_LIB:-}"
[[ -z "$BOTO_N64_LIB" ]] || n64_check "$BOTO_N64_LIB" x86_64
BOTO_WIIU_LIB="${BOTO_WIIU_LIB:-}"
[[ -z "$BOTO_WIIU_LIB" ]] || wiiu_check "$BOTO_WIIU_LIB" x86_64
shift || true
[[ "${1:-}" == "--" ]] && shift
JOBS="${JOBS:-4}"
RUN=()
if [[ "${NICE:-1}" != 0 ]]; then
  RUN=(nice -n 19)
  command -v ionice > /dev/null && RUN+=(ionice -c3)
fi
LAUNCHER=()
command -v ccache > /dev/null && LAUNCHER=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)

"${RUN[@]}" cmake -S "$ROOT" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
  "${LAUNCHER[@]}" \
  -DENABLE_VR=ON \
  -DENABLE_VULKAN=ON \
  -DBOTOVR_PC=ON \
  -DUSE_SYSTEM_LIBS=OFF \
  -DENABLE_LTO=OFF \
  -DENABLE_ANALYTICS=OFF \
  -DENABLE_AUTOUPDATE=OFF \
  -DUSE_DISCORD_PRESENCE=OFF \
  -DDISTRIBUTOR=BotoVR \
  "$@"
"${RUN[@]}" cmake --build "$BUILD" --target dolphin-emu dolphin-nogui dolphin-tool -j"$JOBS"

# Sys/ beside the binaries (the unit tests read it too).
ln -sfn "$ROOT/Data/Sys" "$BUILD/Binaries/Sys"
[[ -z "$BOTO_N64_LIB" ]] || n64_take "$BOTO_N64_LIB" "$BUILD/Binaries" x86_64
[[ -z "$BOTO_WIIU_LIB" ]] || wiiu_take "$BOTO_WIIU_LIB" "$BUILD/Binaries" x86_64
echo "$BUILD/Binaries/botovr"
