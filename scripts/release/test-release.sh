#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Packages a stage with make-release.sh and checks the result the way Frametanium and FrameDrop use it, in a
# private HOME with BOTOVR_VR_TEST=1 and a stand-in steamos-add-to-steam that records its calls.  It never starts
# the emulator and touches nothing outside its scratch folder.
#   scripts/release/test-release.sh [stage]
# The stage defaults to <repo>/state/stage-games/home/steamos/botovr.  BOTOVR_TEST_DIR=DIR keeps the scratch
# folder there (the release is in DIR/out); otherwise it is removed.  Prints PASS / FAIL lines; exit 1 on any FAIL.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
STAGE=${1:-$REPO/state/stage-games/home/steamos/botovr}
case "${1:-}" in -h | --help) sed -n '3,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;; esac
if [ -n "${BOTOVR_TEST_DIR:-}" ]; then T=$BOTOVR_TEST_DIR; rm -rf "$T"; mkdir -p "$T"; else T=$(mktemp -d "${TMPDIR:-/tmp}/botovr-release-test.XXXXXX"); fi
T=$(readlink -f "$T")
trap '[ -n "${BOTOVR_TEST_DIR:-}" ] || rm -rf "$T"; kill $SLEEPER 2> /dev/null' EXIT
SLEEPER=
fails=0
ok() { echo "PASS $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
no() { ! "$@"; }
cond() { local what=$1; shift; if eval "$*"; then ok "$what"; else bad "$what"; fi; }

# The art: the release's own (BOTOVR_TEST_ART names another folder).
ART_IN=${BOTOVR_TEST_ART:-$HERE/art}
mkdir -p "$T/art"
for f in portrait wide hero logo icon icon-64 icon-128 icon-256; do cp "$ART_IN/$f.png" "$T/art/$f.png"; done
export BOTOVR_VR_ART=$T/art

OUT=$T/out
bash "$HERE/make-release.sh" 0.0.0-test "$STAGE" "$OUT" > "$T/make.log" 2>&1 || { cat "$T/make.log"; echo "FAIL make-release.sh"; exit 1; }
TAR=$OUT/botovr-0.0.0-test-linux-arm64.tar.gz
ZIP=$OUT/botovr-0.0.0-test-framedrop-linux-arm64.zip
MAN=$OUT/botovr.framedrop.json
ls -l "$TAR" "$ZIP" | awk '{print "size", $5, $9}'

# ---- the files
check "sha256 in SHA256SUMS" bash -c "cd '$OUT' && sha256sum -c --quiet SHA256SUMS"
check "manifest sha256 is the zip's" test "$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["files"][0]["sha256"])' "$MAN")" = "$(sha256sum "$ZIP" | cut -d' ' -f1)"
check "manifest names the release url" grep -q 'releases/download/v0.0.0-test/botovr-0.0.0-test-framedrop-linux-arm64.zip' "$MAN"
python3 -I - "$ZIP" << 'PY' > "$T/ziplist.txt"
import sys, zipfile, stat
for i in zipfile.ZipFile(sys.argv[1]).infolist():
    print(("L " if stat.S_ISLNK(i.external_attr >> 16) else "F ") + i.filename)
PY
check "zip holds no symbolic links" no grep -q '^L ' "$T/ziplist.txt"
for f in run.sh VERSION install.sh uninstall.sh; do check "zip has $f at the top" grep -qx "F $f" "$T/ziplist.txt"; done
check "zip has bin/botovr" grep -qx 'F bin/botovr' "$T/ziplist.txt"
tar -tzf "$TAR" > "$T/tarlist.txt"
for f in install.sh uninstall.sh steam-entry.py art/portrait.png art/icon-256.png VERSION COPYING LICENSES/GPL-3.0-or-later.txt LICENSES/Externals-licenses.md bin/botovr lib/botovr/; do
  check "tarball has $f" grep -qx "$f" "$T/tarlist.txt"
done
if [ "${BOTO_NO_N64:-0}" != 1 ]; then
  check "tarball has the N64 library" grep -qx lib/botovr/libboto-n64.so "$T/tarlist.txt"
  check "zip has the N64 library" grep -qx 'F lib/botovr/libboto-n64.so' "$T/ziplist.txt"
  check "tarball has the N64 licences" grep -qx LICENSES/N64-libraries.txt "$T/tarlist.txt"
fi
if [ "${BOTO_NO_WIIU:-0}" != 1 ]; then
  check "tarball has the Wii U library" grep -qx lib/botovr/libboto-wiiu.so "$T/tarlist.txt"
  check "zip has the Wii U library" grep -qx 'F lib/botovr/libboto-wiiu.so' "$T/ziplist.txt"
  check "tarball has the Wii U library's data" grep -q '^share/botovr/Sys/WiiU/resources/.' "$T/tarlist.txt"
  check "tarball has the Wii U licences" grep -qx LICENSES/WiiU-libraries.txt "$T/tarlist.txt"
fi
check "tarball has no saves or settings" no grep -E '(^|/)(User|Config|\.config|\.local)/' "$T/tarlist.txt"

# ---- a scratch home, a stand-in steamos-add-to-steam
H=$T/home
mkdir -p "$H" "$T/bin"
printf '#!/bin/bash\necho "$@" >> "%s/steam.log"\n[ -z "$FAKE_STEAM_FAIL" ]\n' "$T" > "$T/bin/steamos-add-to-steam"
chmod +x "$T/bin/steamos-add-to-steam"
REALPATH=$PATH
export HOME=$H BOTOVR_VR_TEST=1 PATH=$T/bin:$REALPATH BOTOVR_VR_CEF_PORT=1   # port 1: Steam is not reachable
unset BOTOVR_VR_SKIP_STEAM XDG_STATE_HOME XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME FAKE_STEAM_FAIL FRAMEDROP_RUN_DRY
APP=$H/botovr
steamcalls() { cat "$T/steam.log" 2> /dev/null | wc -l; }
mkdir -p "$T/unpacked"
tar -xzf "$TAR" -C "$T/unpacked"
U=$T/unpacked

# 1. not the Frame's HOME
out=$(HOME=$H BOTOVR_VR_TEST= bash "$U/install.sh" 2>&1); rc=$?
check "refuses a HOME other than /home/steamos without BOTOVR_VR_TEST" test "$rc" = 1 -a ! -e "$APP"

# 2. fresh install (as Frametanium: the unpacked folder)
mkdir -p "$H/.config/botovr" "$H/.local/share/botovr/GC"
echo cfg > "$H/.config/botovr/Dolphin.ini"; echo save > "$H/.local/share/botovr/GC/card.raw"
# Mod packs: the edition chosen, and Retro Rewind's files and version (Core/GameMods).
RR=$H/.local/share/botovr/Load/Riivolution/mkw-retro-rewind
mkdir -p "$H/.local/share/botovr/GameMods/Packs" "$RR/RetroRewind6" "$RR/riivolution"
echo '{"edition":"purple-lite"}' > "$H/.local/share/botovr/GameMods/Packs/deluxe-x.json"
echo 6.13.5 > "$RR/RetroRewind6/version.txt"; echo xml > "$RR/riivolution/RetroRewind6.xml"
echo '{"entries":{"mkw-retro-rewind":{}}}' > "$H/.local/share/botovr/GameMods/RMCP01.json"
packs_kept() { test "$(cat "$RR/RetroRewind6/version.txt")" = 6.13.5 -a -f "$RR/riivolution/RetroRewind6.xml" -a -f "$H/.local/share/botovr/GameMods/Packs/deluxe-x.json" -a -f "$H/.local/share/botovr/GameMods/RMCP01.json"; }
bash "$U/install.sh" > "$T/i1.log" 2>&1; rc=$?
check "fresh install exits 0" test "$rc" = 0
for f in bin/botovr bin/boto-vr bin/boto-vr-uninstall lib/botovr share/botovr/Sys art/icon.png VERSION COPYING; do check "installed $f" test -e "$APP/$f"; done
check "bin/botovr is executable" test -x "$APP/bin/botovr"
[ "${BOTO_NO_N64:-0}" = 1 ] || check "installed the N64 library" test -f "$APP/lib/botovr/libboto-n64.so"
[ "${BOTO_NO_WIIU:-0}" = 1 ] || check "installed the Wii U library" test -f "$APP/lib/botovr/libboto-wiiu.so"
check "one steamos-add-to-steam call, for boto-vr" test "$(cat "$T/steam.log")" = "$APP/bin/boto-vr"
check "no install.sh left in ~/botovr" test ! -e "$APP/install.sh"
check "no .new or .old left" test -z "$(ls -d "$APP"/*.new "$APP"/*.old 2> /dev/null)"
check "config untouched" test "$(cat "$H/.config/botovr/Dolphin.ini")" = cfg
check "saves untouched" test "$(cat "$H/.local/share/botovr/GC/card.raw")" = save

# 3. update over an install with an extra old library and a known-good
: > "$APP/lib/botovr/libold-extra.so.1"; : > "$APP/share/botovr/old-extra"
echo known > "$APP/bin/botovr-known-good"; chmod +x "$APP/bin/botovr-known-good"
: > "$H/.local/share/botovr/GC/other.raw"
bash "$U/install.sh" > "$T/i2.log" 2>&1; rc=$?
check "update exits 0" test "$rc" = 0
check "the old library is gone" test ! -e "$APP/lib/botovr/libold-extra.so.1"
check "old share file is gone" test ! -e "$APP/share/botovr/old-extra"
check "botovr-known-good kept" test "$(cat "$APP/bin/botovr-known-good")" = known
check "update keeps config and saves" test -f "$H/.config/botovr/Dolphin.ini" -a -f "$H/.local/share/botovr/GC/card.raw" -a -f "$H/.local/share/botovr/GC/other.raw"
check "install and update keep mod packs" packs_kept
check "the library is the stage's" cmp -s "$STAGE/lib/botovr/$(ls "$STAGE/lib/botovr" | head -1)" "$APP/lib/botovr/$(ls "$STAGE/lib/botovr" | head -1)"

# 4. refuse while running: a copy of sleep as the installed botovr
cp "$(type -P sleep)" "$APP/bin/botovr.run" && mv "$APP/bin/botovr.run" "$APP/bin/botovr"
"$APP/bin/botovr" 120 & SLEEPER=$!
sleep 0.3
echo marker > "$APP/lib/botovr/marker"
out=$(bash "$U/install.sh" 2>&1); rc=$?
check "refuses while botovr runs" test "$rc" = 1 -a -e "$APP/lib/botovr/marker"
kill $SLEEPER; wait $SLEEPER 2> /dev/null; SLEEPER=
bash "$U/install.sh" > "$T/i3.log" 2>&1
check "installs again once it stopped" test ! -e "$APP/lib/botovr/marker" -a "$(head -c 4 "$APP/bin/botovr" | od -An -c | tr -d ' ')" = '177ELF'

# 5. existing shortcut: not duplicated
: > "$T/steam.log"
mkdir -p "$H/.local/share/Steam/userdata/1234/config"
printf '\x00shortcuts\x00\x00Exe\x00"/home/steamos/botovr/bin/boto-vr"\x00' > "$H/.local/share/Steam/userdata/1234/config/shortcuts.vdf"
bash "$U/install.sh" > "$T/i4.log" 2>&1
check "an existing entry is left alone" test "$(steamcalls)" = 0
printf '\x00shortcuts\x00\x00Exe\x00"/home/steamos/baiji/bin/baiji-vr"\x00' > "$H/.local/share/Steam/userdata/1234/config/shortcuts.vdf"
bash "$U/install.sh" > "$T/i4b.log" 2>&1
check "an existing entry of 0.9.x is not duplicated" test "$(steamcalls)" = 0
rm -rf "$H/.local/share/Steam"

# 6. tool missing, and failing
rm -rf "$APP"; : > "$T/steam.log"
out=$(PATH=$REALPATH bash "$U/install.sh" 2>&1); rc=$?
if PATH=$REALPATH command -v steamos-add-to-steam > /dev/null; then echo "skip: a real steamos-add-to-steam is on this PATH"; else
  cond "tool missing: exit 0 and the command in a note" 'test "$rc" = 0 && echo "$out" | grep -q "steamos-add-to-steam $APP/bin/boto-vr" && test -x "$APP/bin/botovr"'
fi
out=$(FAKE_STEAM_FAIL=1 bash "$U/install.sh" 2>&1); rc=$?
cond "tool failing: exit 0 and a note" 'test "$rc" = 0 && echo "$out" | grep -q '\''not added'\'''
out=$(BOTOVR_VR_SKIP_STEAM=1 bash "$U/install.sh" 2>&1)
check "BOTOVR_VR_SKIP_STEAM skips the call" test "$(steamcalls)" = 1

# 7. dry run changes nothing
rm -rf "$APP"; : > "$T/steam.log"
out=$(bash "$U/install.sh" --dry-run 2>&1); rc=$?
check "dry run changes nothing" test "$rc" = 0 -a ! -e "$APP" -a "$(steamcalls)" = 0
cond "dry run says what it would do" 'echo "$out" | grep -q "would look for an entry"'
mkdir -p "$APP/bin"; echo old > "$APP/bin/boto-vr"
bash "$U/install.sh" --dry-run > /dev/null 2>&1
check "dry run leaves an install alone" test "$(cat "$APP/bin/boto-vr")" = old

# 8. a tarball argument (not from the unpacked folder)
rm -rf "$APP"
(cd "$T" && bash "$U/install.sh" "$TAR" > "$T/i5.log" 2>&1); rc=$?
check "tarball argument installs" test "$rc" = 0 -a -x "$APP/bin/boto-vr" -a "$(cat "$APP/VERSION")" = 0.0.0-test

# 9. FrameDrop: the zip unpacked
rm -rf "$APP" "$H/.local/state"; : > "$T/steam.log"
mkdir -p "$T/fd"
python3 -I -c 'import sys,zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$ZIP" "$T/fd"   # extractall drops exec bits: as FrameDrop may
check "the unpack lost the exec bits (as expected)" test ! -x "$T/fd/bin/boto-vr"
export FRAMEDROP_RUN_DRY=1
out=$(sh "$T/fd/run.sh" 2>&1); rc=$?
cond "run.sh first run installs and stops at the dry run" 'test "$rc" = 0 -a -x "$APP/bin/boto-vr" && echo "$out" | grep -q "would start: $APP/bin/boto-vr"'
check "run.sh restored exec bits and made no Steam call" test -x "$T/fd/install.sh" -a "$(steamcalls)" = 0
check "run.sh logged and noted the version" test -s "$H/.local/state/framedrop-botovr/install.log" -a "$(cat "$H/.local/state/framedrop-botovr/installed-version")" = 0.0.0-test
echo marker > "$APP/lib/botovr/marker"
out=$(sh "$T/fd/run.sh" 2>&1)
cond "run.sh second run does not reinstall" 'test -e "$APP/lib/botovr/marker" && ! echo "$out" | grep -q installing'
echo 0.0.1-test > "$T/fd/VERSION"
out=$(sh "$T/fd/run.sh" 2>&1)
check "run.sh with a new VERSION reinstalls" test ! -e "$APP/lib/botovr/marker" -a "$(cat "$H/.local/state/framedrop-botovr/installed-version")" = 0.0.1-test
chmod -x "$T/fd/install.sh" "$T/fd/bin/"*
echo marker > "$APP/lib/botovr/marker"; echo 0.0.2-test > "$T/fd/VERSION"
sh "$T/fd/run.sh" > /dev/null 2>&1
check "run.sh works after the exec bits are lost" test ! -e "$APP/lib/botovr/marker" -a -x "$APP/bin/botovr" -a -x "$T/fd/bin/botovr"
unset FRAMEDROP_RUN_DRY

# 10. Frametanium: unpack, install, uninstall
rm -rf "$APP" "$H/.local/state"
F=$H/.local/share/frametanium/apps/botovr
mkdir -p "$F" && tar -xzf "$TAR" -C "$F"
bash "$F/install.sh" > /dev/null 2>&1
check "Frametanium install.sh from the unpacked folder" test -x "$APP/bin/boto-vr"
bash "$F/uninstall.sh" > "$T/u1.log" 2>&1; rc=$?
check "uninstall.sh removes the program and keeps saves and settings" test "$rc" = 0 -a ! -e "$APP" -a -f "$H/.local/share/botovr/GC/card.raw" -a -f "$H/.config/botovr/Dolphin.ini"
bash "$F/uninstall.sh" > "$T/u2.log" 2>&1; rc=$?
check "uninstall.sh works when ~/botovr is already gone" test "$rc" = 0
check "uninstall.sh --purge passes its arguments on" bash -c "bash '$F/install.sh' > /dev/null 2>&1 && bash '$F/uninstall.sh' --purge > /dev/null 2>&1 && [ ! -e '$H/.local/share/botovr' ] && [ ! -e '$H/.config/botovr' ]"

# 11. Steam's DevTools port (a stand-in): add, update by program, update by old name, two entries, odd HOME, art bytes
python3 -I "$HERE/mock-steam-cef.py" 0 "$T/st.json" "$T/mock.log" &
MOCK=$!
for _ in $(seq 50); do [ -s "$T/st.json.port" ] && break; sleep 0.1; done
export BOTOVR_VR_CEF_PORT=$(cat "$T/st.json.port")
sj() { python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print(eval(sys.argv[2]))' "$T/st.json" "$1"; }
rm -rf "$APP"; : > "$T/steam.log"; : > "$T/mock.log"
bash "$U/install.sh" > "$T/s1.log" 2>&1
check "Steam up: one entry added, no steamos-add-to-steam" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(steamcalls)" = 0
check "entry is named Boto VR, program and start folder quoted" test "$(sj 'list(d["shortcuts"].values())[0]["name"]')" = "Boto VR" -a "$(sj 'list(d["shortcuts"].values())[0]["exe"]')" = "\"$APP/bin/boto-vr\"" -a "$(sj 'list(d["shortcuts"].values())[0]["start"]')" = "\"$APP/bin\""
check "icon is ~/botovr/art/icon.png" test "$(sj 'list(d["shortcuts"].values())[0]["icon"]')" = "$APP/art/icon.png"
ARTOK=1
for k in "0 portrait" "1 hero" "2 logo" "3 wide"; do
  set -- $k
  want=$(sha256sum "$T/art/$2.png" | cut -d' ' -f1)
  [ "$(sj "list(d['shortcuts'].values())[0]['art']['$1'][1]")" = "$want" ] || ARTOK=
done
check "the art bytes sent are the release's (portrait, hero, logo, wide)" test -n "$ARTOK"
check "art is installed in ~/botovr/art" cmp -s "$T/art/portrait.png" "$APP/art/portrait.png"
ID=$(sj 'list(d["shortcuts"])[0]')
bash "$U/install.sh" > "$T/s2.log" 2>&1
check "update by program: same appid, still one entry" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = "$ID"
# an old entry with the name of 0.9.x's and another program is renamed and pointed here
printf '{"shortcuts": {"2147500000": {"name": "Baiji", "exe": "\\"/elsewhere/baiji-vr\\"", "start": "", "icon": "", "art": {}}}}' > "$T/st.json"
bash "$U/install.sh" > "$T/s3.log" 2>&1
check "update by old name: appid kept, renamed, program set" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500000 -a "$(sj 'list(d["shortcuts"].values())[0]["name"]')" = "Boto VR" -a "$(sj 'list(d["shortcuts"].values())[0]["exe"]')" = "\"$APP/bin/boto-vr\""
# two entries: left alone, said so
printf '{"shortcuts": {"2147500001": {"name": "Baiji", "exe": "\\"/a/x\\"", "start": "", "icon": "", "art": {}}, "2147500002": {"name": "Baiji VR", "exe": "\\"/b/y\\"", "start": "", "icon": "", "art": {}}}}' > "$T/st.json"
: > "$T/steam.log"
out=$(bash "$U/install.sh" 2>&1)
cond "two entries: none changed, said so, no fallback call" 'test "$(sj "len(d[\"shortcuts\"])")" = 2 -a "$(sj "d[\"shortcuts\"][\"2147500001\"][\"exe\"]")" = "\"/a/x\"" -a "$(steamcalls)" = 0 && echo "$out" | grep -q "more than one entry for it"'
# an odd HOME: every string is JSON-encoded into the JavaScript
rm -f "$T/st.json"
OH="$T/ho\"me 'x\\ \$y é"
mkdir -p "$OH"
HOME=$OH bash "$U/install.sh" > "$T/s4.log" 2>&1
check "odd HOME characters reach Steam unchanged" test "$(sj 'list(d["shortcuts"].values())[0]["exe"]')" = "\"$OH/botovr/bin/boto-vr\"" -a -x "$OH/botovr/bin/boto-vr"
# a dry run lists the calls and does not connect
rm -f "$T/st.json"; : > "$T/mock.log"
out=$(bash "$U/install.sh" --dry-run 2>&1)
cond "dry run lists the Steam calls and sends none" 'test ! -s "$T/mock.log" && echo "$out" | grep -q "AddShortcut(" && echo "$out" | grep -q "SetCustomArtworkForApp("'
kill $MOCK 2> /dev/null
# unreachable (port closed): the old way, with a note to run again
export BOTOVR_VR_CEF_PORT=1
rm -rf "$APP"; : > "$T/steam.log"
out=$(bash "$U/install.sh" 2>&1); rc=$?
cond "Steam unreachable: exit 0, steamos-add-to-steam, a note to run again" 'test "$rc" = 0 -a "$(steamcalls)" = 1 && echo "$out" | grep -q "again with Steam open"'

# 12. upgrade from 0.9.x: a fake ~/baiji, its Steam entry, its settings, saves and cache in their old folders
OLD=$H/baiji
NC=$H/.config/botovr ND=$H/.local/share/botovr NK=$H/.cache/botovr
OC=$H/.config/baiji OD=$H/.local/share/baiji OK=$H/.cache/baiji
make_old() {
  rm -rf "$OLD" "$APP" "$NC" "$ND" "$NK" "$OC" "$OD" "$OK"
  mkdir -p "$OLD/bin" "$OLD/lib/baiji" "$OLD/share/baiji/sys" "$OLD/art"
  printf '#!/bin/sh\necho old\n' > "$OLD/bin/baiji-vr"; printf '#!/bin/sh\n' > "$OLD/bin/baiji-uninstall"
  cp "$(type -P true)" "$OLD/bin/baiji"; echo known-old > "$OLD/bin/baiji-known-good"
  chmod +x "$OLD/bin/"*; : > "$OLD/lib/baiji/libold.so.1"; echo 0.9.2 > "$OLD/VERSION"
  mkdir -p "$OC/Config" "$OD/GC" "$OD/Logs" "$OK/GameCovers"
  echo cfg > "$OC/Dolphin.ini"; echo pad > "$OC/Config/GCPadNew.ini"; echo save > "$OD/GC/card.raw"
  echo log > "$OD/Logs/perf.csv"; echo cover > "$OK/GameCovers/GM8E01.png"
}
# The old folders' files are in the new ones, and the old folders are gone.
moved() {
  test "$(cat "$NC/Dolphin.ini")" = cfg -a "$(cat "$NC/Config/GCPadNew.ini")" = pad -a "$(cat "$ND/GC/card.raw")" = save \
    -a "$(cat "$ND/Logs/perf.csv")" = log -a "$(cat "$NK/GameCovers/GM8E01.png")" = cover -a ! -e "$OC" -a ! -e "$OD" -a ! -e "$OK"
}
datakept() { test "$(cat "$NC/Dolphin.ini")" = cfg -a "$(cat "$ND/GC/card.raw")" = save; }
OLDENTRY='{"shortcuts": {"2147500100": {"name": "Baiji VR", "exe": "\"'$OLD'/bin/baiji-vr\"", "start": "\"'$OLD'/bin\"", "icon": "'$OLD'/art/icon.png", "art": {}}}}'
start_mock() {
  python3 -I "$HERE/mock-steam-cef.py" 0 "$T/st.json" "$T/mock.log" &
  MOCK=$!
  rm -f "$T/st.json.port"
  for _ in $(seq 50); do [ -s "$T/st.json.port" ] && break; sleep 0.1; done
  export BOTOVR_VR_CEF_PORT=$(cat "$T/st.json.port")
}
start_mock
# a: Steam up, the old entry is renamed in place, the user folders move
make_old; echo "$OLDENTRY" > "$T/st.json"; : > "$T/steam.log"
bash "$U/install.sh" > "$T/m1.log" 2>&1; rc=$?
check "upgrade from ~/baiji exits 0" test "$rc" = 0
check "upgrade installs ~/botovr with the release's VERSION" test -x "$APP/bin/botovr" -a -x "$APP/bin/boto-vr" -a "$(cat "$APP/VERSION")" = 0.0.0-test
check "upgrade removes ~/baiji" test ! -e "$OLD"
check "upgrade does not keep 0.9's known-good, and says so" test ! -e "$APP/bin/botovr-known-good" -a -n "$(grep "baiji-known-good is not kept" "$T/m1.log")"
check "upgrade moves settings, saves and cache to the botovr folders, same files" moved
check "upgrade: one Steam entry, same appid, no steamos-add-to-steam" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500100 -a "$(steamcalls)" = 0
check "upgrade: the entry is Boto VR with the new program, start folder and icon" test "$(sj 'd["shortcuts"]["2147500100"]["name"]')" = "Boto VR" -a "$(sj 'd["shortcuts"]["2147500100"]["exe"]')" = "\"$APP/bin/boto-vr\"" -a "$(sj 'd["shortcuts"]["2147500100"]["start"]')" = "\"$APP/bin\"" -a "$(sj 'd["shortcuts"]["2147500100"]["icon"]')" = "$APP/art/icon.png"
# b: the same again changes nothing more
bash "$U/install.sh" > "$T/m2.log" 2>&1; rc=$?
check "second run: exit 0, one entry, same appid, still Boto VR" test "$rc" = 0 -a "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500100 -a "$(sj 'd["shortcuts"]["2147500100"]["name"]')" = "Boto VR"
cond "second run: no ~/baiji, no known-good, the moved folders as they were" 'test ! -e "$OLD" -a ! -e "$APP/bin/botovr-known-good" && moved'
cond "second run: nothing left to move" '! grep -q "moved \|left as it is\|updated " "$T/m2.log" && moved'
# b2: the INI files of the moved folders get the new section names and paths; nothing else changes
make_old
mkdir -p "$OD/GameSettings"
printf '[General]\nISOPath0 = %s/Games\nDumpPath = %s/Dump/\nNear = %sX\nSD = %s/bin/x\n; %s\n[Core]\nMemcardAPath = %s\n' \
  "$H" "$OD" "$OD" "$OLD" "$OC" "$OC" > "$OC/Dolphin.ini"
printf '[BaijiSteamVR.VR]\nScreenDepth = 50\nCurve = 1\n[Gecko]\n$x\n[BotoVR.VR]\nScreenDepth = 80\n[BaijiSteamVR.Graphics]\nA = 1\n' > "$OD/GameSettings/GM8E01.ini"
echo "$OLDENTRY" > "$T/st.json"
bash "$U/install.sh" > "$T/m7.log" 2>&1; rc=$?
check "INI paths: exact prefixes of the old folders now point into the new ones" test "$rc" = 0 -a "$(cat "$NC/Dolphin.ini")" = "$(printf '[General]\nISOPath0 = %s/Games\nDumpPath = %s/Dump/\nNear = %sX\nSD = %s/bin/x\n; %s\n[Core]\nMemcardAPath = %s' "$H" "$ND" "$OD" "$APP" "$OC" "$NC")"
check "game INI: old sections renamed, merged without overwriting" test "$(cat "$ND/GameSettings/GM8E01.ini")" = "$(printf '[Gecko]\n$x\n[BotoVR.VR]\nScreenDepth = 80\nCurve = 1\n[BotoVR.Graphics]\nA = 1')"
bash "$U/install.sh" > "$T/m8.log" 2>&1
check "INI files: a second run changes nothing" test -z "$(grep 'updated ' "$T/m8.log")"
# c: new folders already there are never replaced; the old ones stay as they are, and it is said
make_old; mkdir -p "$NC" "$ND/GC"; echo newcfg > "$NC/Dolphin.ini"; echo newsave > "$ND/GC/card.raw"
bash "$U/install.sh" > "$T/m5.log" 2>&1; rc=$?
check "existing botovr folders: exit 0, not replaced" test "$rc" = 0 -a "$(cat "$NC/Dolphin.ini")" = newcfg -a "$(cat "$ND/GC/card.raw")" = newsave -a ! -e "$NC/Config/GCPadNew.ini"
check "existing botovr folders: the old ones untouched" test "$(cat "$OC/Dolphin.ini")" = cfg -a "$(cat "$OD/GC/card.raw")" = save
check "existing botovr folders: said so" grep -q "$OC was left as it is" "$T/m5.log"
check "existing botovr folders: a folder that was not there is moved" test "$(cat "$NK/GameCovers/GM8E01.png")" = cover -a ! -e "$OK"
# d: a release that is not whole, and 0.9.x running: nothing of 0.9.x is moved or removed
make_old; rm -rf "$T/broken"; cp -a "$U" "$T/broken"; rm -rf "$T/broken/lib/botovr"
out=$(bash "$T/broken/install.sh" 2>&1); rc=$?
check "an incomplete release leaves ~/baiji and its folders whole" test "$rc" = 1 -a "$(cat "$OLD/bin/baiji-known-good")" = known-old -a -e "$OLD/lib/baiji/libold.so.1" -a ! -e "$APP" -a -f "$OC/Dolphin.ini" -a ! -e "$NC"
cp "$(type -P sleep)" "$OLD/bin/baiji.run" && mv "$OLD/bin/baiji.run" "$OLD/bin/baiji"
"$OLD/bin/baiji" 120 & SLEEPER=$!
sleep 0.3
out=$(bash "$U/install.sh" 2>&1); rc=$?
check "refuses while 0.9.x's ~/baiji/bin/baiji runs" test "$rc" = 1 -a -e "$OLD/lib/baiji/libold.so.1" -a ! -e "$APP" -a -f "$OD/GC/card.raw"
kill $SLEEPER; wait $SLEEPER 2> /dev/null; SLEEPER=
# e: a dry run over 0.9.x changes nothing and says what it would move
out=$(bash "$U/install.sh" --dry-run 2>&1); rc=$?
cond "dry run over ~/baiji: nothing moved or removed, the moves listed" 'test "$rc" = 0 -a -e "$OLD/bin/baiji-known-good" -a -f "$OC/Dolphin.ini" -a ! -e "$NC" -a ! -e "$APP" && echo "$out" | grep -q "would move $OC to $NC"'
kill $MOCK 2> /dev/null
# f: Steam not reachable and its shortcuts.vdf names ~/baiji/bin/baiji-vr: no second entry, that file starts Boto VR
export BOTOVR_VR_CEF_PORT=1
make_old; : > "$T/steam.log"
mkdir -p "$H/.local/share/Steam/userdata/1234/config"
printf '\x00shortcuts\x00\x00Exe\x00"%s/bin/baiji-vr"\x00' "$OLD" > "$H/.local/share/Steam/userdata/1234/config/shortcuts.vdf"
out=$(bash "$U/install.sh" 2>&1); rc=$?
check "Steam unreachable, old entry: exit 0, no steamos-add-to-steam, a note" bash -c "[ '$rc' = 0 ] && [ \"\$(wc -l < '$T/steam.log')\" = 0 ] && grep -q 'left as it is' <<< \"\$1\"" _ "$out"
check "Steam unreachable, old entry: ~/baiji holds only bin/baiji-vr" test "$(cd "$OLD" && find . -mindepth 1 | sort | tr '\n' ' ')" = "./bin ./bin/baiji-vr " -a -x "$OLD/bin/baiji-vr"
cond "the kept bin/baiji-vr runs ~/botovr/bin/boto-vr" 'grep -q "exec \"\$HOME/botovr/bin/boto-vr\"" "$OLD/bin/baiji-vr" && sh -n "$OLD/bin/baiji-vr"'
check "Steam unreachable, old entry: no known-good carried, folders moved" test ! -e "$APP/bin/botovr-known-good" -a -n "$(moved && echo y)"
start_mock
echo "$OLDENTRY" > "$T/st.json"
bash "$U/install.sh" > "$T/m3.log" 2>&1; rc=$?
check "then with Steam up: the entry is renamed in place and the old file goes" test "$rc" = 0 -a "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'd["shortcuts"]["2147500100"]["exe"]')" = "\"$APP/bin/boto-vr\"" -a ! -e "$OLD"
# an entry steamos-add-to-steam made for 0.9.x is named after its launcher
make_old; printf '{"shortcuts": {"2147500200": {"name": "baiji-vr", "exe": "\\"/home/steamos/baiji/bin/baiji-vr\\"", "start": "", "icon": "", "art": {}}}}' > "$T/st.json"
bash "$U/install.sh" > "$T/m6.log" 2>&1; rc=$?
check "an entry named baiji-vr is renamed in place" test "$rc" = 0 -a "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'd["shortcuts"]["2147500200"]["name"]')" = "Boto VR"
kill $MOCK 2> /dev/null
export BOTOVR_VR_CEF_PORT=1
rm -rf "$H/.local/share/Steam"
# g: Steam not reachable and no old entry: ~/baiji goes, one entry is added the old way
make_old; : > "$T/steam.log"
bash "$U/install.sh" > "$T/m4.log" 2>&1; rc=$?
check "Steam unreachable, no old entry: ~/baiji removed, one steamos-add-to-steam call" test "$rc" = 0 -a ! -e "$OLD" -a "$(cat "$T/steam.log")" = "$APP/bin/boto-vr"
# h: the launcher moves the folders too (a new program over old data), never over a folder that is there
make_old; bash "$U/install.sh" > /dev/null 2>&1
rm -rf "$NC" "$ND" "$NK"; mkdir -p "$OC/Config" "$OD/GC" "$OK/GameCovers" "$OD/Logs"
echo cfg > "$OC/Dolphin.ini"; echo pad > "$OC/Config/GCPadNew.ini"
echo save > "$OD/GC/card.raw"; echo log > "$OD/Logs/perf.csv"; echo cover > "$OK/GameCovers/GM8E01.png"
cp "$APP/bin/botovr" "$T/botovr.real"; printf '#!/bin/sh\necho started\n' > "$APP/bin/botovr"; chmod +x "$APP/bin/botovr"
bash "$APP/bin/boto-vr" > /dev/null 2>&1; rc=$?
check "launcher: started, folders moved with the same files" test "$rc" = 0 -a -n "$(moved && echo y)"
cond "launcher: says what it moved in its log" 'grep -q "moved $OC to $NC" "$ND/Logs/boto-vr-launcher.log" && grep -q "^started" "$ND/Logs/boto-vr-launcher.log"'
mkdir -p "$OC"; echo stray > "$OC/Dolphin.ini"
bash "$APP/bin/boto-vr" > /dev/null 2>&1
cond "launcher: an old folder beside a new one stays, and it is said" 'test "$(cat "$OC/Dolphin.ini")" = stray -a "$(cat "$NC/Dolphin.ini")" = cfg && grep -q "$OC was left as it is" "$ND/Logs/boto-vr-launcher.log"'
mv "$T/botovr.real" "$APP/bin/botovr"; rm -rf "$OC"
# i: the uninstaller takes a leftover ~/baiji too, and keeps saves and settings; --purge takes old folders too
make_old; bash "$U/install.sh" > /dev/null 2>&1
mkdir -p "$OLD/bin"; printf '#!/bin/sh\n' > "$OLD/bin/baiji-vr"
bash "$U/uninstall.sh" > "$T/u3.log" 2>&1; rc=$?
cond "uninstall.sh removes ~/botovr and a leftover ~/baiji, keeps saves and settings" 'test "$rc" = 0 -a ! -e "$APP" -a ! -e "$OLD" && datakept'
bash "$U/install.sh" > /dev/null 2>&1; mkdir -p "$OC" "$OD"; : > "$OC/x"
bash "$U/uninstall.sh" --purge > "$T/u4.log" 2>&1; rc=$?
check "uninstall.sh --purge removes the botovr folders and old ones still there" test "$rc" = 0 -a ! -e "$NC" -a ! -e "$ND" -a ! -e "$NK" -a ! -e "$OC" -a ! -e "$OD"
# j: FrameDrop's run.sh moves an old install too, and drops 0.9.x's run.sh state
make_old; : > "$T/steam.log"; rm -rf "$H/.local/state"
mkdir -p "$H/.local/state/framedrop-baijivr"; echo 0.9.2 > "$H/.local/state/framedrop-baijivr/installed-version"
out=$(FRAMEDROP_RUN_DRY=1 sh "$T/fd/run.sh" 2>&1); rc=$?
check "run.sh over ~/baiji: installed, ~/baiji gone, no known-good, no Steam call" test "$rc" = 0 -a -x "$APP/bin/boto-vr" -a ! -e "$OLD" -a ! -e "$APP/bin/botovr-known-good" -a "$(steamcalls)" = 0
check "run.sh over ~/baiji: 0.9.x's state folder removed, its own written" test ! -e "$H/.local/state/framedrop-baijivr" -a -s "$H/.local/state/framedrop-botovr/installed-version"
check "run.sh over ~/baiji: settings, saves and cache moved" moved

# 13. the packaged program, only with qemu
if command -v qemu-aarch64 > /dev/null; then
  qemu-aarch64 -L / "$U/bin/botovr-tool" --help > /dev/null 2>&1 && ok "botovr-tool --help under qemu" || echo "note: botovr-tool --help did not run under qemu (no aarch64 sysroot is expected here)"
else
  echo "skip: qemu-aarch64 is not installed; the program was not run"
fi

echo
if [ "$fails" = 0 ]; then echo "all passed"; else echo "$fails FAILED"; exit 1; fi
