#!/usr/bin/env bash
# Packs a PC VR Linux build (scripts/pcvr/build-linux.sh) as an AppImage and a tarball:
#   scripts/pcvr/package-linux.sh <build dir> [version] [out dir]
# Writes botovr[-<version>]-linux-x86_64.AppImage, botovr[-<version>]-linux-x86_64.tar.gz and
# SHA256SUMS-linux.txt. linuxdeploy and its Qt plugin bundle Qt and the other libraries the
# program needs (not glibc, GL or Vulkan drivers, or the OpenXR runtime: the loader is linked in
# and finds the runtime the system has made active). The tarball is the same AppDir: run its
# AppRun, or usr/bin/botovr. The N64 library goes to usr/lib/botovr: the file BOTO_N64_LIB names, else
# the one beside the built program; BOTO_NO_N64=1 packs without it. The Wii U library goes there in the
# same way: BOTO_WIIU_LIB, BOTO_NO_WIIU=1. Uses LINUXDEPLOY / LINUXDEPLOY_QT when set, else downloads them.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="$(cd "${1:?build dir}" && pwd)"
VERSION="${2:-}"
OUT="$(mkdir -p "${3:-$ROOT/dist}" && cd "${3:-$ROOT/dist}" && pwd)"
NAME="botovr${VERSION:+-$VERSION}-linux-x86_64"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/botovr-pack.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

BIN="$BUILD/Binaries"
[[ -x "$BIN/botovr" ]] || { echo "no $BIN/botovr: run scripts/pcvr/build-linux.sh first" >&2; exit 1; }

. "$ROOT/scripts/n64-lib.sh"
N64="${BOTO_N64_LIB:-}"
[[ -n "$N64" || ! -f "$BIN/libboto-n64.so" ]] || N64="$BIN/libboto-n64.so"
[[ -n "$N64" ]] || n64_missing "the Linux package" || exit 1
WIIU="${BOTO_WIIU_LIB:-}"
[[ -n "$WIIU" || ! -f "$BIN/libboto-wiiu.so" ]] || WIIU="$BIN/libboto-wiiu.so"
[[ -n "$WIIU" ]] || wiiu_missing "the Linux package" || exit 1

APPDIR="$WORK/AppDir"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/applications" \
  "$APPDIR/usr/share/icons/hicolor/256x256/apps" "$APPDIR/usr/share/doc/botovr"
for exe in botovr botovr-nogui botovr-tool; do
  if [[ -x "$BIN/$exe" ]]; then install -m755 "$BIN/$exe" "$APPDIR/usr/bin/"; fi
done
[[ -z "$N64" ]] || n64_take "$N64" "$APPDIR/usr/lib/botovr" x86_64
[[ -z "$WIIU" ]] || wiiu_take "$WIIU" "$APPDIR/usr/lib/botovr" x86_64
# Sys/ beside the program.
cp -rL "$ROOT/Data/Sys" "$APPDIR/usr/bin/Sys"
[[ -z "$WIIU" ]] || wiiu_data "$APPDIR/usr/bin/Sys"
cp "$ROOT/COPYING" "$APPDIR/usr/share/doc/botovr/"
cp -r "$ROOT/LICENSES" "$APPDIR/usr/share/doc/botovr/"
cp "$ROOT/Data/botovr.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/botovr.png"
cat > "$APPDIR/usr/share/applications/botovr.desktop" << 'EOF'
[Desktop Entry]
Version=1.0
Type=Application
Name=Boto VR
GenericName=VR GameCube/Wii Emulator
Comment=GameCube and Wii games in VR
Icon=botovr
Exec=botovr
Terminal=false
Categories=Game;Emulator;
EOF

fetch() {  # name url
  local file="$WORK/$1"
  curl -fsSL -o "$file" "$2"
  chmod +x "$file"
  echo "$file"
}
LINUXDEPLOY="${LINUXDEPLOY:-$(fetch linuxdeploy-x86_64.AppImage \
  https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage)}"
LINUXDEPLOY_QT="${LINUXDEPLOY_QT:-$(fetch linuxdeploy-plugin-qt-x86_64.AppImage \
  https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage)}"
# linuxdeploy finds its plugins on PATH, by name.
mkdir -p "$WORK/plugins"
ln -sf "$LINUXDEPLOY_QT" "$WORK/plugins/linuxdeploy-plugin-qt"
export PATH="$WORK/plugins:$PATH"
# Qt: the platform plugins for X11 and Wayland, and the SVG icons.
export EXTRA_QT_MODULES="svg"
export EXTRA_QT_PLUGINS="svg"  # the older name of the same setting
export EXTRA_PLATFORM_PLUGINS="libqwayland-generic.so;libqxcb.so"
export APPIMAGE_EXTRACT_AND_RUN=1  # no FUSE needed on CI runners

EXTRA=()
for exe in botovr-nogui botovr-tool; do
  if [[ -x "$APPDIR/usr/bin/$exe" ]]; then EXTRA+=(--executable "$APPDIR/usr/bin/$exe"); fi
done
(cd "$WORK" && LDAI_OUTPUT="$OUT/$NAME.AppImage" "$LINUXDEPLOY" --appdir "$APPDIR" \
  --executable "$APPDIR/usr/bin/botovr" "${EXTRA[@]}" \
  --desktop-file "$APPDIR/usr/share/applications/botovr.desktop" \
  --icon-file "$APPDIR/usr/share/icons/hicolor/256x256/apps/botovr.png" \
  --plugin qt --output appimage)

mv "$APPDIR" "$WORK/$NAME"
tar -C "$WORK" -czf "$OUT/$NAME.tar.gz" "$NAME"
(cd "$OUT" && sha256sum "$NAME.AppImage" "$NAME.tar.gz" > SHA256SUMS-linux.txt)
ls -l "$OUT/$NAME.AppImage" "$OUT/$NAME.tar.gz"
