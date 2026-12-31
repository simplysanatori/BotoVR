# The N64 and Wii U libraries in a package: sourced by the build and packaging scripts.

# lib_check NAME FILE ARCH: FILE is an ELF library for ARCH (x86_64 or aarch64) that names no home folder.
lib_check() {
  local name=$1 machine want paths
  shift
  [ -f "$1" ] || { echo "$name library: no file $1" >&2; return 1; }
  case "$2" in
    x86_64) want="3e00" ;;
    aarch64) want="b700" ;;
  esac
  machine=$(od -An -tx1 -j18 -N2 "$1" | tr -d ' \n')
  [ "$(head -c 4 "$1")" = "$(printf '\177ELF')" ] && [ "$machine" = "$want" ] ||
    { echo "$name library: $1 is not an $2 library" >&2; return 1; }
  # Taken whole first: with pipefail, a head that stops early would read as "none found".
  paths=$(strings -a "$1" | grep -F '/home/' | grep -v '/home/steamos' | sort -u || true)
  if [ -n "$paths" ]; then
    printf '%s\n' "$paths" | sed -n '1,8p' | cut -c1-140 >&2
    echo "$name library: $1 names the /home/ paths above" >&2
    return 1
  fi
}

# lib_take NAME FILE DIR ARCH SO: FILE, checked and stripped, as DIR/SO.
lib_take() {
  local name=$1 so=$5 strip
  shift
  lib_check "$name" "$1" "$3" || return 1
  mkdir -p "$2"
  if [ "$3" = aarch64 ]; then
    strip=$(command -v aarch64-linux-gnu-strip || command -v llvm-strip || true)
  else
    strip=$(command -v strip || command -v llvm-strip || true)
  fi
  [ "$1" -ef "$2/$so" ] || cp "$1" "$2/$so"
  chmod 755 "$2/$so"
  if [ -n "$strip" ]; then
    "$strip" --strip-unneeded "$2/$so"
  else
    echo "warning: no $3 strip found; the $name library is packaged as it is" >&2
  fi
}

n64_check() { lib_check N64 "$@"; }
n64_take() { lib_take N64 "$@" libboto-n64.so; }
wiiu_check() { lib_check "Wii U" "$@"; }
wiiu_take() { lib_take "Wii U" "$@" libboto-wiiu.so; }

# dll_check NAME FILE MAP: FILE, a DLL for Windows, exports the names of MAP (an exports.map) and nothing else,
# and needs no DLL that isn't Windows' own. With dumpbin, from Visual Studio's prompt.
dll_check() {
  local want has needs
  [ -f "$2" ] || { echo "$1 library: no file $2" >&2; return 1; }
  want=$(grep -oE 'boto_[a-z0-9_]+' "$3" | sort)
  has=$(dumpbin -nologo -exports "$2" | tr -d '\r' |
    awk '$1 ~ /^[0-9]+$/ && $3 ~ /^[0-9A-F]+$/ && NF >= 4 { print $4 }' | sort)
  [ "$has" = "$want" ] ||
    { printf '%s library: %s exports\n%s\n' "$1" "$2" "$has" >&2; return 1; }
  needs=$(dumpbin -nologo -dependents "$2" | tr -d '\r')
  if printf '%s\n' "$needs" | grep -iE '(msvcp|vcruntime|concrt|vulkan|api-ms-win-crt|ucrtbase)[^ ]*\.dll' >&2; then
    echo "$1 library: $2 needs the DLLs above" >&2
    return 1
  fi
}

# wiiu_data SYS: the Sys folder has what the Wii U library reads.
wiiu_data() {
  local f
  for f in gameProfiles resources; do
    [ -d "$1/WiiU/$f" ] || { echo "no $1/WiiU/$f, which the Wii U library needs" >&2; return 1; }
  done
}

# n64_missing WHERE: what to say when there is no library. Fails unless BOTO_NO_N64=1.
n64_missing() {
  {
    echo "=================================================================="
    echo "NO N64 LIBRARY: $1 will not run N64 games."
    echo "Build it with scripts/build-n64.sh and set BOTO_N64_LIB to the file,"
    echo "or set BOTO_NO_N64=1 to package without N64."
    echo "=================================================================="
  } >&2
  [ "${BOTO_NO_N64:-0}" = 1 ]
}

# wiiu_missing WHERE: the same for Wii U. Fails unless BOTO_NO_WIIU=1.
wiiu_missing() {
  {
    echo "=================================================================="
    echo "NO WII U LIBRARY: $1 will not run Wii U games."
    echo "Build it (Externals/WiiU/README.md) and set BOTO_WIIU_LIB to the file,"
    echo "or set BOTO_NO_WIIU=1 to package without Wii U."
    echo "=================================================================="
  } >&2
  [ "${BOTO_NO_WIIU:-0}" = 1 ]
}
