#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Installs Boto VR on the Steam Frame: copies the program, its libraries and its data to ~/botovr
# and adds a "Boto VR" entry to the Steam library.  Safe to run again: it replaces bin, lib, share
# and the rest of the release as a whole (an old library does not stay), keeps bin/botovr-known-good,
# and never deletes ~/.config/botovr, ~/.local/share/botovr or ~/.cache/botovr (your settings and saves).
#   install.sh [--dry-run] [botovr-*-linux-arm64.tar.gz]
# Without an argument it installs the folder it is in (the tarball carries this script at its top
# level, which is how Frametanium runs it).  It refuses while the program (or that of 0.9.x) runs.
# Version 0.9.x was installed in ~/baiji, with its settings, saves and cache in ~/.config/baiji,
# ~/.local/share/baiji and ~/.cache/baiji.  Once ~/botovr is complete (its files there and its VERSION
# the release's), each of those three folders is moved to its botovr name when that does not exist yet
# (else it is left as it is, and said so), and ~/baiji is removed; its bin/baiji-known-good is kept as
# bin/botovr-known-good.  When the Steam entry still starts ~/baiji/bin/baiji-vr and could not be
# changed, only that file stays, and it starts Boto VR.
# The Steam entry "Boto VR" and its art (art/ of the release, installed in ~/botovr/art) are set through
# Steam's local DevTools port by steam-entry.py: an entry for ~/botovr/bin/boto-vr or ~/baiji/bin/baiji-vr
# (or with the name of 0.9.x's entry) is updated in place, else one is added.  When Steam is not
# reachable it falls back to the old way: a shortcuts.vdf that already names one of those programs is
# left alone, else steamos-add-to-steam; when that is missing or fails it prints the command.  Still
# exit 0.  SteamVR's settings are not touched.
# --dry-run prints what it would do and changes nothing.  It never asks a question.
#
# Environment (all optional):
#   BOTOVR_VR_SKIP_STEAM=1   leave the Steam library alone (FrameDrop's run.sh sets it)
#   BOTOVR_VR_CEF_PORT=N     Steam's DevTools port (default 8080), for a stand-in Steam
#   BOTOVR_VR_TEST=1         allow a HOME other than /home/steamos (the program has that data path built in)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DEST=$HOME/botovr
OLD=$HOME/baiji
OLD_LAUNCHER=$OLD/bin/baiji-vr
DRY=
case "$1" in -h | --help) sed -n '3,/^set -e/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;; esac
if [ "$1" = --dry-run ]; then DRY=1; shift; fi

if [ "$HOME" != /home/steamos ] && [ "${BOTOVR_VR_TEST:-}" != 1 ]; then
  echo "Boto VR is built for the Steam Frame's /home/steamos (its data path is part of the program); HOME is $HOME. Nothing was installed." >&2
  exit 1
fi

act() { if [ -n "$DRY" ]; then echo "[dry run] would run: $*"; else "$@"; fi; }

# Refuse while a program of ~/botovr/bin (or of 0.9.x's ~/baiji/bin) runs: its executable is the file there.
for exe in /proc/[0-9]*/exe; do
  tgt=$(readlink "$exe" 2> /dev/null) || continue
  tgt=${tgt% (deleted)}
  case "$tgt" in "$DEST/bin/botovr" | "$DEST/bin/botovr-nogui" | "$OLD/bin/baiji" | "$OLD/bin/baiji-nogui")
    echo "Boto VR is running (pid $(basename "$(dirname "$exe")")). Quit it and run install.sh again." >&2
    exit 1 ;;
  esac
done

SRC=$HERE
if [ -n "$1" ]; then
  [ -f "$1" ] || { echo "no such file: $1" >&2; exit 1; }
  SRC=$(mktemp -d)
  trap 'rm -rf "$SRC"' EXIT
  tar -xzf "$1" -C "$SRC"
  echo "installing $1"
else
  echo "installing the unpacked release in $SRC"
fi
for f in bin/botovr bin/boto-vr bin/boto-vr-uninstall lib/botovr share/botovr art/portrait.png steam-entry.py VERSION; do
  [ -e "$SRC/$f" ] || { echo "not a Boto VR release: $SRC/$f is missing" >&2; exit 1; }
done
if [ "$(readlink -f "$SRC")" = "$(readlink -f "$DEST")" ]; then
  echo "this is the installed copy; run install.sh from the unpacked release" >&2
  exit 1
fi
VERSION=$(head -n 1 "$SRC/VERSION")

# The program folder of 0.9.x: only a real folder with its programs in it, and not where this release is.
MIGRATE=
if [ -d "$OLD" ] && [ ! -L "$OLD" ] && { [ -e "$OLD/bin/baiji-vr" ] || [ -e "$OLD/bin/baiji" ]; }; then
  case "$(readlink -f "$SRC")/" in
    "$(readlink -f "$OLD")"/*) echo "note: this release is inside $OLD, so $OLD is left as it is" ;;
    *) [ "$(readlink -f "$OLD")" = "$(readlink -f "$DEST")" ] || MIGRATE=1 ;;
  esac
fi

# Everything the release holds except these scripts goes in as whole folders and files.
ENTRIES=
for p in "$SRC"/*; do
  n=$(basename "$p")
  case "$n" in install.sh | uninstall.sh | run.sh | steam-entry.py) ;; *) ENTRIES="$ENTRIES $n" ;; esac
done

[ -z "$DRY" ] || echo "[dry run] nothing below is done; HOME=$HOME DEST=$DEST"
act mkdir -p "$DEST"
# All copies are made beside the old ones first, so a failed copy leaves the old install whole.
for n in $ENTRIES; do
  if [ -n "$DRY" ]; then echo "[dry run] would copy $SRC/$n -> $DEST/$n.new, then replace $DEST/$n"; continue; fi
  rm -rf "${DEST:?}/$n.new"
  cp -a "$SRC/$n" "$DEST/$n.new"
done
if [ -n "$DRY" ]; then
  [ -z "$MIGRATE" ] || echo "[dry run] 0.9.x is in $OLD: would keep its bin/baiji-known-good as bin/botovr-known-good, then remove $OLD once $DEST is complete"
else
  chmod +x "$DEST/bin.new/"* 2> /dev/null || true
  if [ -f "$DEST/bin/botovr-known-good" ]; then
    cp -a "$DEST/bin/botovr-known-good" "$DEST/bin.new/botovr-known-good"
    echo "kept $DEST/bin/botovr-known-good"
  elif [ -n "$MIGRATE" ] && [ -f "$OLD/bin/baiji-known-good" ]; then
    cp -a "$OLD/bin/baiji-known-good" "$DEST/bin.new/botovr-known-good"
    echo "kept $OLD/bin/baiji-known-good as $DEST/bin/botovr-known-good"
  fi
fi
for n in $ENTRIES; do
  [ -z "$DRY" ] || continue
  rm -rf "${DEST:?}/$n.old"
  if [ -e "$DEST/$n" ]; then mv "$DEST/$n" "$DEST/$n.old"; fi
  mv "$DEST/$n.new" "$DEST/$n"
  rm -rf "${DEST:?}/$n.old"
done
# The new install must be whole before anything of 0.9.x is moved or goes.
if [ -z "$DRY" ]; then
  for f in bin/botovr bin/boto-vr bin/boto-vr-uninstall lib/botovr share/botovr VERSION; do
    [ -e "$DEST/$f" ] || { echo "the install in $DEST is not complete ($f is missing); $OLD was left as it is" >&2; exit 1; }
  done
  [ "$(head -n 1 "$DEST/VERSION")" = "$VERSION" ] || { echo "$DEST/VERSION is not $VERSION; $OLD was left as it is" >&2; exit 1; }
fi

# Settings, saves and cache of 0.9.x move to the new folders, never over one that is there.
DATA_NOTE=
move_folder() {
  old=$1/baiji new=$1/botovr
  [ -d "$old" ] && [ ! -L "$old" ] || return 0
  if [ -e "$new" ]; then
    DATA_NOTE="$DATA_NOTE$old was left as it is: $new is already there.
"
  elif [ -n "$DRY" ]; then
    echo "[dry run] would move $old to $new"
  else
    mkdir -p "$1"
    mv -T "$old" "$new"
    DATA_NOTE="${DATA_NOTE}Moved $old to $new.
"
  fi
}
move_folder "${XDG_CONFIG_HOME:-$HOME/.config}"
move_folder "${XDG_DATA_HOME:-$HOME/.local/share}"
move_folder "${XDG_CACHE_HOME:-$HOME/.cache}"

# The Steam library entry: steam-entry.py through Steam's DevTools port (name, program, art), else the old ways.
STEAM_NOTE=
STEAM_DONE=
LAUNCHER=$DEST/bin/boto-vr
# Prints the first shortcuts.vdf that names $1.
vdf_names() {
  for vdf in "$HOME"/.local/share/Steam/userdata/*/config/shortcuts.vdf "$HOME"/.steam/steam/userdata/*/config/shortcuts.vdf; do
    if [ -f "$vdf" ] && grep -aq "$1" "$vdf"; then echo "$vdf"; return 0; fi
  done
  return 1
}
fallback() {
  AGAIN="Run install.sh again with Steam open to set its name and art."
  if HAVE=$(vdf_names 'botovr/bin/boto-vr') || HAVE=$(vdf_names 'baiji/bin/baiji-vr'); then
    STEAM_NOTE="Steam already has an entry for it ($HAVE); it was left as it is. $AGAIN"
  elif command -v steamos-add-to-steam > /dev/null 2>&1 && steamos-add-to-steam "$LAUNCHER" > /dev/null 2>&1; then
    STEAM_NOTE="Added $LAUNCHER to the Steam library (restart Steam if it does not show). $AGAIN"
  else
    STEAM_NOTE="Steam's library entry was not added. When you want one, run: steamos-add-to-steam $LAUNCHER
$AGAIN"
  fi
}
if [ -n "${BOTOVR_VR_SKIP_STEAM:-}" ]; then
  STEAM_NOTE="BOTOVR_VR_SKIP_STEAM is set: the Steam library was left alone."
elif [ -n "$DRY" ]; then
  python3 -I "$SRC/steam-entry.py" --exe "$LAUNCHER" --old-exe "$OLD_LAUNCHER" --art "$SRC/art" --icon "$DEST/art/icon.png" --dry-run
  echo "[dry run] if Steam is not reachable: look for botovr/bin/boto-vr or baiji/bin/baiji-vr in shortcuts.vdf, else run: steamos-add-to-steam $LAUNCHER"
else
  rc=0
  python3 -I "$SRC/steam-entry.py" --exe "$LAUNCHER" --old-exe "$OLD_LAUNCHER" --art "$DEST/art" --icon "$DEST/art/icon.png" || rc=$?
  case $rc in
    0) STEAM_DONE=1; STEAM_NOTE="Steam library entry \"Boto VR\" runs $LAUNCHER, with its art. Steam may need a restart to show the art everywhere." ;;
    11) STEAM_NOTE="Steam has more than one entry for it; they were left as they are." ;;
    *) fallback ;;
  esac
fi

# The program folder of 0.9.x goes.  If a Steam entry may still start its launcher, that one file stays and starts Boto VR.
OLD_NOTE=
if [ -n "$MIGRATE" ] && [ -z "$DRY" ]; then
  if [ -z "$STEAM_DONE" ] && vdf_names 'baiji/bin/baiji-vr' > /dev/null; then
    rm -rf "${OLD:?}.new"
    mkdir -p "$OLD.new/bin"
    cat > "$OLD.new/bin/baiji-vr" << 'FWD'
#!/bin/sh
# The program is now Boto VR, in ~/botovr.  This file is only here for a Steam entry that still starts
# ~/baiji/bin/baiji-vr; Boto VR's install.sh, run again with Steam open, updates the entry and removes it.
exec "$HOME/botovr/bin/boto-vr" "$@"
FWD
    chmod +x "$OLD.new/bin/baiji-vr"
    rm -rf "${OLD:?}"
    mv "$OLD.new" "$OLD"
    OLD_NOTE="$OLD was removed except bin/baiji-vr, which starts Boto VR for the Steam entry that still names it."
  else
    rm -rf "${OLD:?}"
    OLD_NOTE="The old program folder $OLD was removed."
  fi
fi

if [ -n "$DRY" ]; then
  [ -z "$STEAM_NOTE" ] || echo "[dry run] $STEAM_NOTE"
  echo "[dry run] done: nothing was changed."
  exit 0
fi
cat << MSG

Boto VR $VERSION installed in $DEST.
Your saves and settings are in ~/.local/share/botovr and ~/.config/botovr (kept on every update).
$DATA_NOTE${OLD_NOTE:+$OLD_NOTE
}$STEAM_NOTE
MSG
