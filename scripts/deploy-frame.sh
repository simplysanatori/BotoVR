#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
FRAME="${1:-frame}"
STAGE="state/stage-frame/home/steamos/botovr"

for file in botovr botovr-nogui botovr-tool boto-vr boto-vr-uninstall boto-vr-move-data; do
  if [[ ! -f "$STAGE/bin/$file" ]]; then
    echo "Missing staged file: $STAGE/bin/$file (run compile-cross-sdk.sh first)" >&2
    exit 1
  fi
done

ssh "$FRAME" 'mkdir -p ~/botovr/bin ~/botovr/lib/botovr ~/botovr/share'
ssh "$FRAME" 'rm -f ~/botovr/lib/botovr/libmvec.so.1 ~/botovr/lib/botovr/libgpg-error.so.0'
scp "$STAGE/bin/botovr" "$STAGE/bin/botovr-nogui" "$STAGE/bin/botovr-tool" \
  "$STAGE/bin/boto-vr" "$STAGE/bin/boto-vr-uninstall" "$STAGE/bin/boto-vr-move-data" "$FRAME:botovr/bin/"

tar -C "$STAGE" -cf - \
  lib/botovr \
  share/botovr \
  share/applications/io.github.simplysanatori.BotoVR.desktop \
  share/icons/hicolor/256x256/apps/botovr.png \
  share/man/man6/botovr.6 \
  share/man/man6/botovr-nogui.6 |
  ssh "$FRAME" 'tar -xf - -C "$HOME/botovr"'

echo "Boto VR files deployed under $FRAME:~/botovr (no existing binaries removed)."
