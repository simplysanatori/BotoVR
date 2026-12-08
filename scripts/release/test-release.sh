#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Packages a stage with make-release.sh and checks the result the way Frametanium and FrameDrop use it, in a
# private HOME with BAIJI_VR_TEST=1 and a stand-in steamos-add-to-steam that records its calls.  It never starts
# the emulator and touches nothing outside its scratch folder.
#   scripts/release/test-release.sh [stage]
# The stage defaults to <repo>/state/stage-games/home/steamos/botovr.  BAIJI_TEST_DIR=DIR keeps the scratch
# folder there (the release is in DIR/out); otherwise it is removed.  Prints PASS / FAIL lines; exit 1 on any FAIL.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
STAGE=${1:-$REPO/state/stage-games/home/steamos/botovr}
case "${1:-}" in -h | --help) sed -n '3,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;; esac
if [ -n "${BAIJI_TEST_DIR:-}" ]; then T=$BAIJI_TEST_DIR; rm -rf "$T"; mkdir -p "$T"; else T=$(mktemp -d "${TMPDIR:-/tmp}/botovr-release-test.XXXXXX"); fi
T=$(readlink -f "$T")
trap '[ -n "${BAIJI_TEST_DIR:-}" ] || rm -rf "$T"; kill $SLEEPER 2> /dev/null' EXIT
SLEEPER=
fails=0
ok() { echo "PASS $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
check() { local what=$1; shift; if "$@"; then ok "$what"; else bad "$what"; fi; }
no() { ! "$@"; }
cond() { local what=$1; shift; if eval "$*"; then ok "$what"; else bad "$what"; fi; }

# The art: the release's own (BAIJI_TEST_ART names another folder).
ART_IN=${BAIJI_TEST_ART:-$HERE/art}
mkdir -p "$T/art"
for f in portrait wide hero logo icon icon-64 icon-128 icon-256; do cp "$ART_IN/$f.png" "$T/art/$f.png"; done
export BAIJI_VR_ART=$T/art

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
check "tarball has no saves or settings" no grep -E '(^|/)(User|Config|\.config|\.local)/' "$T/tarlist.txt"

# ---- a scratch home, a stand-in steamos-add-to-steam
H=$T/home
mkdir -p "$H" "$T/bin"
printf '#!/bin/bash\necho "$@" >> "%s/steam.log"\n[ -z "$FAKE_STEAM_FAIL" ]\n' "$T" > "$T/bin/steamos-add-to-steam"
chmod +x "$T/bin/steamos-add-to-steam"
REALPATH=$PATH
export HOME=$H BAIJI_VR_TEST=1 PATH=$T/bin:$REALPATH BAIJI_VR_CEF_PORT=1   # port 1: Steam is not reachable
unset BAIJI_VR_SKIP_STEAM XDG_STATE_HOME XDG_DATA_HOME XDG_CONFIG_HOME FAKE_STEAM_FAIL FRAMEDROP_RUN_DRY
APP=$H/botovr
steamcalls() { cat "$T/steam.log" 2> /dev/null | wc -l; }
mkdir -p "$T/unpacked"
tar -xzf "$TAR" -C "$T/unpacked"
U=$T/unpacked

# 1. not the Frame's HOME
out=$(HOME=$H BAIJI_VR_TEST= bash "$U/install.sh" 2>&1); rc=$?
check "refuses a HOME other than /home/steamos without BAIJI_VR_TEST" test "$rc" = 1 -a ! -e "$APP"

# 2. fresh install (as Frametanium: the unpacked folder)
mkdir -p "$H/.config/baiji" "$H/.local/share/baiji/GC"
echo cfg > "$H/.config/baiji/Dolphin.ini"; echo save > "$H/.local/share/baiji/GC/card.raw"
bash "$U/install.sh" > "$T/i1.log" 2>&1; rc=$?
check "fresh install exits 0" test "$rc" = 0
for f in bin/botovr bin/boto-vr bin/boto-vr-uninstall lib/botovr share/botovr/sys art/icon.png VERSION COPYING; do check "installed $f" test -e "$APP/$f"; done
check "bin/botovr is executable" test -x "$APP/bin/botovr"
check "one steamos-add-to-steam call, for boto-vr" test "$(cat "$T/steam.log")" = "$APP/bin/boto-vr"
check "no install.sh left in ~/botovr" test ! -e "$APP/install.sh"
check "no .new or .old left" test -z "$(ls -d "$APP"/*.new "$APP"/*.old 2> /dev/null)"
check "config untouched" test "$(cat "$H/.config/baiji/Dolphin.ini")" = cfg
check "saves untouched" test "$(cat "$H/.local/share/baiji/GC/card.raw")" = save

# 3. update over an install with an extra old library and a known-good
: > "$APP/lib/botovr/libold-extra.so.1"; : > "$APP/share/botovr/old-extra"
echo known > "$APP/bin/botovr-known-good"; chmod +x "$APP/bin/botovr-known-good"
: > "$H/.local/share/baiji/GC/other.raw"
bash "$U/install.sh" > "$T/i2.log" 2>&1; rc=$?
check "update exits 0" test "$rc" = 0
check "the old library is gone" test ! -e "$APP/lib/botovr/libold-extra.so.1"
check "old share file is gone" test ! -e "$APP/share/botovr/old-extra"
check "botovr-known-good kept" test "$(cat "$APP/bin/botovr-known-good")" = known
check "update keeps config and saves" test -f "$H/.config/baiji/Dolphin.ini" -a -f "$H/.local/share/baiji/GC/card.raw" -a -f "$H/.local/share/baiji/GC/other.raw"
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
check "an existing Baiji VR entry is not duplicated" test "$(steamcalls)" = 0
rm -rf "$H/.local/share/Steam"

# 6. tool missing, and failing
rm -rf "$APP"; : > "$T/steam.log"
out=$(PATH=$REALPATH bash "$U/install.sh" 2>&1); rc=$?
if PATH=$REALPATH command -v steamos-add-to-steam > /dev/null; then echo "skip: a real steamos-add-to-steam is on this PATH"; else
  cond "tool missing: exit 0 and the command in a note" 'test "$rc" = 0 && echo "$out" | grep -q "steamos-add-to-steam $APP/bin/boto-vr" && test -x "$APP/bin/botovr"'
fi
out=$(FAKE_STEAM_FAIL=1 bash "$U/install.sh" 2>&1); rc=$?
cond "tool failing: exit 0 and a note" 'test "$rc" = 0 && echo "$out" | grep -q '\''not added'\'''
out=$(BAIJI_VR_SKIP_STEAM=1 bash "$U/install.sh" 2>&1)
check "BAIJI_VR_SKIP_STEAM skips the call" test "$(steamcalls)" = 1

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
check "uninstall.sh removes the program and keeps saves and settings" test "$rc" = 0 -a ! -e "$APP" -a -f "$H/.local/share/baiji/GC/card.raw" -a -f "$H/.config/baiji/Dolphin.ini"
bash "$F/uninstall.sh" > "$T/u2.log" 2>&1; rc=$?
check "uninstall.sh works when ~/botovr is already gone" test "$rc" = 0
check "uninstall.sh --purge passes its arguments on" bash -c "bash '$F/install.sh' > /dev/null 2>&1 && bash '$F/uninstall.sh' --purge > /dev/null 2>&1 && [ ! -e '$H/.local/share/baiji' ] && [ ! -e '$H/.config/baiji' ]"

# 11. Steam's DevTools port (a stand-in): add, update by program, update by old name, two entries, odd HOME, art bytes
python3 -I "$HERE/mock-steam-cef.py" 0 "$T/st.json" "$T/mock.log" &
MOCK=$!
for _ in $(seq 50); do [ -s "$T/st.json.port" ] && break; sleep 0.1; done
export BAIJI_VR_CEF_PORT=$(cat "$T/st.json.port")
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
# an old entry named Baiji with another program is renamed and pointed here
printf '{"shortcuts": {"2147500000": {"name": "Baiji", "exe": "\\"/elsewhere/baiji-vr\\"", "start": "", "icon": "", "art": {}}}}' > "$T/st.json"
bash "$U/install.sh" > "$T/s3.log" 2>&1
check "update by old name: appid kept, renamed, program set" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500000 -a "$(sj 'list(d["shortcuts"].values())[0]["name"]')" = "Boto VR" -a "$(sj 'list(d["shortcuts"].values())[0]["exe"]')" = "\"$APP/bin/boto-vr\""
# two entries: left alone, said so
printf '{"shortcuts": {"2147500001": {"name": "Baiji", "exe": "\\"/a/x\\"", "start": "", "icon": "", "art": {}}, "2147500002": {"name": "Baiji VR", "exe": "\\"/b/y\\"", "start": "", "icon": "", "art": {}}}}' > "$T/st.json"
: > "$T/steam.log"
out=$(bash "$U/install.sh" 2>&1)
cond "two entries: none changed, said so, no fallback call" 'test "$(sj "len(d[\"shortcuts\"])")" = 2 -a "$(sj "d[\"shortcuts\"][\"2147500001\"][\"exe\"]")" = "\"/a/x\"" -a "$(steamcalls)" = 0 && echo "$out" | grep -q "more than one Boto VR or Baiji VR entry"'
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
export BAIJI_VR_CEF_PORT=1
rm -rf "$APP"; : > "$T/steam.log"
out=$(bash "$U/install.sh" 2>&1); rc=$?
cond "Steam unreachable: exit 0, steamos-add-to-steam, a note to run again" 'test "$rc" = 0 -a "$(steamcalls)" = 1 && echo "$out" | grep -q "again with Steam open"'

# 12. upgrade from Baiji VR 0.9.x: a fake ~/baiji, its Steam entry, its saves and settings
OLD=$H/baiji
make_old() {
  rm -rf "$OLD" "$APP"
  mkdir -p "$OLD/bin" "$OLD/lib/baiji" "$OLD/share/baiji/sys" "$OLD/art"
  printf '#!/bin/sh\necho old\n' > "$OLD/bin/baiji-vr"; printf '#!/bin/sh\n' > "$OLD/bin/baiji-uninstall"
  cp "$(type -P true)" "$OLD/bin/baiji"; echo known-old > "$OLD/bin/baiji-known-good"
  chmod +x "$OLD/bin/"*; : > "$OLD/lib/baiji/libold.so.1"; echo 0.9.2 > "$OLD/VERSION"
}
mkdir -p "$H/.config/baiji" "$H/.local/share/baiji/GC" "$H/.cache/baiji"
echo cfg > "$H/.config/baiji/Dolphin.ini"; echo save > "$H/.local/share/baiji/GC/card.raw"
datakept() { test "$(cat "$H/.config/baiji/Dolphin.ini")" = cfg -a "$(cat "$H/.local/share/baiji/GC/card.raw")" = save; }
OLDENTRY='{"shortcuts": {"2147500100": {"name": "Baiji VR", "exe": "\"'$OLD'/bin/baiji-vr\"", "start": "\"'$OLD'/bin\"", "icon": "'$OLD'/art/icon.png", "art": {}}}}'
python3 -I "$HERE/mock-steam-cef.py" 0 "$T/st.json" "$T/mock.log" &
MOCK=$!
rm -f "$T/st.json.port"
for _ in $(seq 50); do [ -s "$T/st.json.port" ] && break; sleep 0.1; done
export BAIJI_VR_CEF_PORT=$(cat "$T/st.json.port")
# a: Steam up, the old entry is renamed in place
make_old; echo "$OLDENTRY" > "$T/st.json"; : > "$T/steam.log"
bash "$U/install.sh" > "$T/m1.log" 2>&1; rc=$?
check "upgrade from ~/baiji exits 0" test "$rc" = 0
check "upgrade installs ~/botovr with the release's VERSION" test -x "$APP/bin/botovr" -a -x "$APP/bin/boto-vr" -a "$(cat "$APP/VERSION")" = 0.0.0-test
check "upgrade removes ~/baiji" test ! -e "$OLD"
check "upgrade keeps baiji-known-good as botovr-known-good" test "$(cat "$APP/bin/botovr-known-good" 2> /dev/null)" = known-old
check "upgrade keeps config and saves" datakept
check "upgrade: one Steam entry, same appid, no steamos-add-to-steam" test "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500100 -a "$(steamcalls)" = 0
check "upgrade: the entry is Boto VR with the new program, start folder and icon" test "$(sj 'd["shortcuts"]["2147500100"]["name"]')" = "Boto VR" -a "$(sj 'd["shortcuts"]["2147500100"]["exe"]')" = "\"$APP/bin/boto-vr\"" -a "$(sj 'd["shortcuts"]["2147500100"]["start"]')" = "\"$APP/bin\"" -a "$(sj 'd["shortcuts"]["2147500100"]["icon"]')" = "$APP/art/icon.png"
# b: the same again changes nothing more
bash "$U/install.sh" > "$T/m2.log" 2>&1; rc=$?
check "second run: exit 0, one entry, same appid, still Boto VR" test "$rc" = 0 -a "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'list(d["shortcuts"])[0]')" = 2147500100 -a "$(sj 'd["shortcuts"]["2147500100"]["name"]')" = "Boto VR"
check "second run: no ~/baiji, known-good and saves kept" bash -c "[ ! -e '$OLD' ] && [ \"\$(cat '$APP/bin/botovr-known-good')\" = known-old ] && [ -f '$H/.local/share/baiji/GC/card.raw' ]"
# c: a release that is not whole, and Baiji VR running: ~/baiji stays as it is
make_old; rm -rf "$T/broken"; cp -a "$U" "$T/broken"; rm -rf "$T/broken/lib/botovr"
out=$(bash "$T/broken/install.sh" 2>&1); rc=$?
check "an incomplete release leaves ~/baiji whole" test "$rc" = 1 -a "$(cat "$OLD/bin/baiji-known-good")" = known-old -a -e "$OLD/lib/baiji/libold.so.1" -a ! -e "$APP"
cp "$(type -P sleep)" "$OLD/bin/baiji.run" && mv "$OLD/bin/baiji.run" "$OLD/bin/baiji"
"$OLD/bin/baiji" 120 & SLEEPER=$!
sleep 0.3
out=$(bash "$U/install.sh" 2>&1); rc=$?
check "refuses while Baiji VR's ~/baiji/bin/baiji runs" test "$rc" = 1 -a -e "$OLD/lib/baiji/libold.so.1" -a ! -e "$APP"
kill $SLEEPER; wait $SLEEPER 2> /dev/null; SLEEPER=
kill $MOCK 2> /dev/null
# d: Steam not reachable and its shortcuts.vdf names ~/baiji/bin/baiji-vr: no second entry, that file starts Boto VR
export BAIJI_VR_CEF_PORT=1
make_old; : > "$T/steam.log"
mkdir -p "$H/.local/share/Steam/userdata/1234/config"
printf '\x00shortcuts\x00\x00Exe\x00"%s/bin/baiji-vr"\x00' "$OLD" > "$H/.local/share/Steam/userdata/1234/config/shortcuts.vdf"
out=$(bash "$U/install.sh" 2>&1); rc=$?
check "Steam unreachable, old entry: exit 0, no steamos-add-to-steam, a note" bash -c "[ '$rc' = 0 ] && [ \"\$(wc -l < '$T/steam.log')\" = 0 ] && grep -q 'left as it is' <<< \"\$1\"" _ "$out"
check "Steam unreachable, old entry: ~/baiji holds only bin/baiji-vr, which starts Boto VR" test "$(cd "$OLD" && find . -mindepth 1 | sort | tr '\n' ' ')" = "./bin ./bin/baiji-vr " -a -x "$OLD/bin/baiji-vr"
cond "the kept bin/baiji-vr runs ~/botovr/bin/boto-vr" 'grep -q "exec \"\$HOME/botovr/bin/boto-vr\"" "$OLD/bin/baiji-vr" && sh -n "$OLD/bin/baiji-vr"'
check "Steam unreachable, old entry: known-good carried, saves kept" test "$(cat "$APP/bin/botovr-known-good")" = known-old -a -f "$H/.local/share/baiji/GC/card.raw"
python3 -I "$HERE/mock-steam-cef.py" 0 "$T/st.json" "$T/mock.log" &
MOCK=$!
rm -f "$T/st.json.port"
for _ in $(seq 50); do [ -s "$T/st.json.port" ] && break; sleep 0.1; done
export BAIJI_VR_CEF_PORT=$(cat "$T/st.json.port")
echo "$OLDENTRY" > "$T/st.json"
bash "$U/install.sh" > "$T/m3.log" 2>&1; rc=$?
check "then with Steam up: the entry is renamed in place and the old file goes" test "$rc" = 0 -a "$(sj 'len(d["shortcuts"])')" = 1 -a "$(sj 'd["shortcuts"]["2147500100"]["exe"]')" = "\"$APP/bin/boto-vr\"" -a ! -e "$OLD"
kill $MOCK 2> /dev/null
export BAIJI_VR_CEF_PORT=1
rm -rf "$H/.local/share/Steam"
# e: Steam not reachable and no old entry: ~/baiji goes, one entry is added the old way
make_old; : > "$T/steam.log"
bash "$U/install.sh" > "$T/m4.log" 2>&1; rc=$?
check "Steam unreachable, no old entry: ~/baiji removed, one steamos-add-to-steam call" test "$rc" = 0 -a ! -e "$OLD" -a "$(cat "$T/steam.log")" = "$APP/bin/boto-vr"
# f: the uninstaller takes a leftover ~/baiji too, and keeps saves and settings
make_old; bash "$U/install.sh" > /dev/null 2>&1
mkdir -p "$OLD/bin"; printf '#!/bin/sh\n' > "$OLD/bin/baiji-vr"
bash "$U/uninstall.sh" > "$T/u3.log" 2>&1; rc=$?
cond "uninstall.sh removes ~/botovr and a leftover ~/baiji, keeps saves and settings" 'test "$rc" = 0 -a ! -e "$APP" -a ! -e "$OLD" && datakept'
# g: FrameDrop's run.sh moves an old install too, and drops Baiji VR's run.sh state
make_old; : > "$T/steam.log"; rm -rf "$H/.local/state"
mkdir -p "$H/.local/state/framedrop-baijivr"; echo 0.9.2 > "$H/.local/state/framedrop-baijivr/installed-version"
out=$(FRAMEDROP_RUN_DRY=1 sh "$T/fd/run.sh" 2>&1); rc=$?
check "run.sh over ~/baiji: installed, ~/baiji gone, known-good kept, no Steam call" test "$rc" = 0 -a -x "$APP/bin/boto-vr" -a ! -e "$OLD" -a "$(cat "$APP/bin/botovr-known-good")" = known-old -a "$(steamcalls)" = 0
check "run.sh over ~/baiji: Baiji VR's state folder removed, its own written" test ! -e "$H/.local/state/framedrop-baijivr" -a -s "$H/.local/state/framedrop-botovr/installed-version"
check "run.sh over ~/baiji: saves and settings kept" datakept

# 13. the packaged program, only with qemu
if command -v qemu-aarch64 > /dev/null; then
  qemu-aarch64 -L / "$U/bin/botovr-tool" --help > /dev/null 2>&1 && ok "botovr-tool --help under qemu" || echo "note: botovr-tool --help did not run under qemu (no aarch64 sysroot is expected here)"
else
  echo "skip: qemu-aarch64 is not installed; the program was not run"
fi

echo
if [ "$fails" = 0 ]; then echo "all passed"; else echo "$fails FAILED"; exit 1; fi
