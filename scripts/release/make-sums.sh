#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Writes the release's one SHA256SUMS, of every file of it in the folder: the Frame's tarball and FrameDrop zip,
# botovr.framedrop.json, the Quest APK, the Windows zip, the Linux AppImage and tarball. Boto VR's update check
# (Core/SelfUpdate) takes nothing that is not in it.
#   scripts/release/make-sums.sh VERSION [dir]      (dir: make-release.sh's output folder)
# Put the other files in that folder first, under the names the README lists (the APK signed and renamed to
# botovr-VERSION-quest.apk). It refuses a VERSION that is not the one in CMakeLists.txt (one ending in -test is
# test-release.sh's), and lists the files that are not there.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
VERSION=${1:-}
[ -n "$VERSION" ] || { sed -n '3,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 2; }
DIR=${2:-${BOTOVR_OUT:-$HOME/Documents/Projects/BotoVR/builds/release-out}}

SOURCE_VERSION=$(sed -n 's/^set(BOTOVR_VERSION "\(.*\)")$/\1/p' "$REPO/CMakeLists.txt")
if [ "$VERSION" != "$SOURCE_VERSION" ] && [ "${VERSION%-test}" = "$VERSION" ]; then
  echo "version $VERSION is not the one in CMakeLists.txt ($SOURCE_VERSION)" >&2
  exit 1
fi
[ -d "$DIR" ] || { echo "no folder $DIR" >&2; exit 1; }

FILES=(
  "botovr-$VERSION-linux-arm64.tar.gz"
  "botovr-$VERSION-framedrop-linux-arm64.zip"
  botovr.framedrop.json
  "botovr-$VERSION-quest.apk"
  "botovr-$VERSION-windows-x64.zip"
  "botovr-$VERSION-linux-x86_64.AppImage"
  "botovr-$VERSION-linux-x86_64.tar.gz"
)
FOUND=()
for f in "${FILES[@]}"; do
  if [ -f "$DIR/$f" ]; then FOUND+=("$f"); else echo "not there yet: $f" >&2; fi
done
# Any other file of this version (a name that is not on the list) is a mistake.
for p in "$DIR"/botovr-"$VERSION"-*; do
  [ -e "$p" ] || continue
  n=$(basename "$p")
  case " ${FILES[*]} " in *" $n "*) ;; *) echo "not a release file: $n" >&2; exit 1 ;; esac
done
[ ${#FOUND[@]} -gt 0 ] || { echo "no release files in $DIR" >&2; exit 1; }
(cd "$DIR" && sha256sum "${FOUND[@]}" > SHA256SUMS.new && mv SHA256SUMS.new SHA256SUMS && cat SHA256SUMS)
