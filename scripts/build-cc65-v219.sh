#!/bin/sh
# Build the commit-pinned cc65 V2.19 toolchain in the compat lane.
#
#   sh scripts/build-cc65-v219.sh
#
# The row in fixtures/pins/cc65-v219.pins names a commit-SHA archive URL and its
# SHA-256. scripts/fetch-pin.sh verifies the archive before it is unpacked; the
# toolchain is then built with "make bin" and "make lib TARGETS=lynx" inside
# build/pins/cc65-v219. A complete, matching build is cached and reported.
#
# A fetch or make failure is a named blocker, never an unrecorded nonzero exit:
# build/pins/cc65-v219/.lynx-blocker records the failing command, the exit
# status and the last 20 output lines. A make failure also writes
# .lynx-build-files so every partial pin-zone output is listed for the artifact
# scan. Every run removes a stale .lynx-blocker first, so a later successful or
# cached build leaves no blocker behind.
#
# Exit status: 0 on success, cache hit or a recorded blocker; 1 on a malformed
# pin row or a missing fetch script.
set -eu
set -f

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
pins=$root/fixtures/pins/cc65-v219.pins
dir=$root/build/pins/cc65-v219
blocker=$dir/.lynx-blocker
build_stamp=$dir/.lynx-build
build_list=$dir/.lynx-build-files

finding() {
  printf 'build-cc65-v219: %s\n' "$1" >&2
  exit 1
}

[ -f "$pins" ] || finding "the pin file $pins is missing"
[ -f "$root/scripts/fetch-pin.sh" ] || finding "scripts/fetch-pin.sh is missing"

row=$(awk '$1 == "cc65-v219" { print $2 " " $4; exit }' "$pins")
[ -n "$row" ] || finding "the pin file has no cc65-v219 row"
# shellcheck disable=SC2086 # split the row into commit and digest
set -- $row
commit=$1
digest=$2
[ "${#commit}" -eq 40 ] || finding "the cc65-v219 commit is not 40 hex digits"
[ "${#digest}" -eq 64 ] || finding "the cc65-v219 digest is not 64 hex digits"
case $commit in *[!0-9a-f]*) finding "the cc65-v219 commit is not lowercase hex" ;; esac
case $digest in *[!0-9a-f]*) finding "the cc65-v219 digest is not lowercase hex" ;; esac
commit_short=$(printf '%s\n' "$commit" | cut -c1-7)

if command -v sha256sum >/dev/null 2>&1; then
  hasher="sha256sum"
else
  hasher="shasum -a 256"
fi

# The V2.19 library work directory holds a 512-byte object
# (libwrk/lynx/decaxy.o) that the artifact scan refuses in every zone, listed
# or not. It is a build intermediate, not a deliverable, so remove it before the
# pin-zone list is written; the cache only needs bin/ and lib/lynx.lib.
remove_work_dirs() {
  rm -rf "$dir/libwrk"
}

# List every regular file of the pin zone except the four records, in the
# pinned cc65 shape. The artifact scan honours the list only when its header
# digest equals .lynx-pin, which is the case after a verified fetch.
write_build_list() {
  [ -d "$dir" ] || return 0
  wl_raw=$(mktemp "${TMPDIR:-/tmp}/cc65-v219-list.XXXXXX")
  wl_sorted=$(mktemp "${TMPDIR:-/tmp}/cc65-v219-sorted.XXXXXX")
  # shellcheck disable=SC2086 # $hasher is a command and its fixed option
  (cd "$dir" && find . -type f ! -name .lynx-pin ! -name .lynx-pin-files \
    ! -name .lynx-build ! -name .lynx-build-files -exec $hasher {} +) >"$wl_raw"
  sed 's|^\([0-9a-f]\{64\}\)  \./|\1 |' "$wl_raw" | LC_ALL=C sort -t ' ' -k2 >"$wl_sorted"
  {
    printf '# pin_sha256 = %s\n' "$digest"
    printf '# recipe = 1\n'
    cat "$wl_sorted"
  } >"$build_list"
  rm -f "$wl_raw" "$wl_sorted"
}

# A successful or cached run never leaves a blocker record behind.
rm -f "$blocker"

cached=0
if [ -f "$dir/.lynx-pin" ] && [ -f "$dir/.lynx-pin-files" ] &&
  [ -f "$build_stamp" ] && [ -f "$build_list" ] &&
  [ -x "$dir/bin/cl65" ] && [ -x "$dir/bin/ca65" ] &&
  [ -x "$dir/bin/ld65" ] && [ -x "$dir/bin/cc65" ] &&
  [ -f "$dir/lib/lynx.lib" ]; then
  stamp=$(sed -n 's/^pin_sha256 = //p' "$build_stamp" | head -n 1)
  [ "$stamp" = "$digest" ] && cached=1
fi
if [ "$cached" -eq 1 ]; then
  printf 'cc65-v219: cached\n'
  exit 0
fi

log=$(mktemp "${TMPDIR:-/tmp}/cc65-v219-log.XXXXXX")
trap 'rm -f "$log"' EXIT

if PINS="$pins" sh "$root/scripts/fetch-pin.sh" cc65-v219 "$dir" >"$log" 2>&1; then
  fetch_rc=0
else
  fetch_rc=$?
fi
if [ "$fetch_rc" -ne 0 ]; then
  mkdir -p "$dir"
  {
    printf 'cc65-v219: BLOCKER fetch\n'
    printf 'exit status: %s\n' "$fetch_rc"
    printf 'command: PINS=%s sh scripts/fetch-pin.sh cc65-v219 build/pins/cc65-v219\n' "$pins"
    tail -n 20 "$log"
  } >"$blocker"
  printf 'cc65-v219: BLOCKER fetch\n'
  exit 0
fi

export CC65_HOME="$dir"
# A rebuild invalidates any prior cache stamp first: if a make step fails while
# lynx.lib survives, a later run must not pass the cache check and report the
# failed attempt as cached.
rm -f "$build_stamp" "$build_list"
build_start=$(date +%s)

run_make() {
  rm_label=$1
  shift
  if "$@" >"$log" 2>&1; then
    return 0
  else
    rm_rc=$?
  fi
  {
    printf 'cc65-v219: BLOCKER %s\n' "$rm_label"
    printf 'exit status: %s\n' "$rm_rc"
    printf 'command: %s\n' "$*"
    tail -n 20 "$log"
  } >"$blocker"
  remove_work_dirs
  write_build_list
  printf 'cc65-v219: BLOCKER %s\n' "$rm_label"
  exit 0
}

run_make "make bin" make -C "$dir" BUILD_ID="Git $commit_short" bin
run_make "make lib TARGETS=lynx" make -C "$dir" lib TARGETS=lynx

build_end=$(date +%s)
remove_work_dirs
{
  printf 'pin_sha256 = %s\n' "$digest"
  printf 'recipe = 1\n'
  printf 'build_seconds = %s\n' "$((build_end - build_start))"
} >"$build_stamp"
write_build_list
printf 'cc65-v219: built %ss\n' "$((build_end - build_start))"
