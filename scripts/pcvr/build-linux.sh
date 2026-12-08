#!/usr/bin/env bash
# PC VR build for Linux x86_64 on the machine itself (no container):
#   scripts/pcvr/build-linux.sh [build dir] [-- extra cmake args]
# Needs a C++23 compiler, CMake, Ninja, Qt 6 (Widgets, Svg) and the X11/Wayland/udev/evdev
# development files; every other library comes from Externals (USE_SYSTEM_LIBS=OFF), so the
# result does not depend on the distribution's fmt, zstd and so on.
# LINUX_LOCAL_DEV=ON makes the binary relocatable: it reads Sys/ beside itself. The build links
# Sys/ there, so it runs straight from the build folder (and tarball/AppImage packaging copies it).
# JOBS (default 4) and NICE=0 to build at normal priority.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${1:-$ROOT/state/build-pcvr-x86_64}"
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

# A CMake re-run on a used cache can pick up system libraries that sub-projects found on the
# first run (PkgConfig::ZSTD and friends), so each configure starts from a fresh cache.
rm -f "$BUILD/CMakeCache.txt"
"${RUN[@]}" cmake -S "$ROOT" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
  "${LAUNCHER[@]}" \
  -DENABLE_VR=ON \
  -DENABLE_VULKAN=ON \
  -DBOTOVR_PC=ON \
  -DLINUX_LOCAL_DEV=ON \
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
echo "$BUILD/Binaries/botovr"
