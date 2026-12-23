# The N64 library in a package: sourced by the build and packaging scripts.

# n64_check FILE ARCH: FILE is an ELF library for ARCH (x86_64 or aarch64) that names no home folder.
n64_check() {
  local machine want paths
  [ -f "$1" ] || { echo "N64 library: no file $1" >&2; return 1; }
  case "$2" in
    x86_64) want="3e00" ;;
    aarch64) want="b700" ;;
  esac
  machine=$(od -An -tx1 -j18 -N2 "$1" | tr -d ' \n')
  [ "$(head -c 4 "$1")" = "$(printf '\177ELF')" ] && [ "$machine" = "$want" ] ||
    { echo "N64 library: $1 is not an $2 library" >&2; return 1; }
  # Taken whole first: with pipefail, a head that stops early would read as "none found".
  paths=$(strings -a "$1" | grep -F '/home/' | grep -v '/home/steamos' | sort -u || true)
  if [ -n "$paths" ]; then
    printf '%s\n' "$paths" | sed -n '1,8p' | cut -c1-140 >&2
    echo "N64 library: $1 names the /home/ paths above" >&2
    return 1
  fi
}

# n64_take FILE DIR ARCH: FILE, checked and stripped, as DIR/libboto-n64.so.
n64_take() {
  local strip
  n64_check "$1" "$3" || return 1
  mkdir -p "$2"
  if [ "$3" = aarch64 ]; then
    strip=$(command -v aarch64-linux-gnu-strip || command -v llvm-strip || true)
  else
    strip=$(command -v strip || command -v llvm-strip || true)
  fi
  [ "$1" -ef "$2/libboto-n64.so" ] || cp "$1" "$2/libboto-n64.so"
  chmod 755 "$2/libboto-n64.so"
  if [ -n "$strip" ]; then
    "$strip" --strip-unneeded "$2/libboto-n64.so"
  else
    echo "warning: no $3 strip found; the N64 library is packaged as it is" >&2
  fi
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
