#!/bin/sh
# Build Rock Blaster reproducibly from the pinned source archives.
#
#   sh scripts/build-rock-blaster.sh [--cc65 DIR] [--work DIR] [--out DIR]
#
# The two sources are pinned in fixtures/pins/rock-blaster.pins and fetched by
# scripts/fetch-pin.sh, which verifies each archive SHA-256 before unpacking.
# The upstream Makefile is then driven with the pinned cc65 and RELEASE=1; the
# build script verifies the exact .lnx (24,801 bytes), the .lbl and the upstream
# LICENSE hashes, copies only the .lnx and .lbl into --out, and prints two
# evidence lines on standard output:
#
#   rock-blaster: lnx <sha256> <bytes>
#   rock-blaster: lbl <sha256> <bytes>
#
# fetch-pin.sh and make write to standard error, so the two-run comparison in
# the plan compares the built identity, never a temporary path or build noise.
#
# --cc65 defaults to build/pins/cc65 and --out to build/toolchain, both under
# the repository root. --work defaults to a fresh temporary directory; a caller
# may pass one to reuse an existing scratch root. The work tree is removed on
# success (an explicit --work loses only the pins/ and build/ subtrees this
# script created) and retained on failure for diagnosis.
#
# The pins are fetched outside build/ on purpose: the lynx_games archive holds
# 512-byte files that the repository binary scan refuses in every zone. Only the
# built .lnx and .lbl cross into --out.
#
# Exit status: 0 on a verified build, 1 on any finding, 2 on misuse.
set -eu

usage() {
  printf 'usage: build-rock-blaster.sh [--cc65 DIR] [--work DIR] [--out DIR]\n' >&2
  exit 2
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cc65=$root/build/pins/cc65
work=
out=$root/build/toolchain

while [ "$#" -gt 0 ]; do
  case "$1" in
    --cc65)
      [ "$#" -ge 2 ] || usage
      cc65=$2
      shift 2
      ;;
    --work)
      [ "$#" -ge 2 ] || usage
      work=$2
      shift 2
      ;;
    --out)
      [ "$#" -ge 2 ] || usage
      out=$2
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

finding() {
  printf 'build-rock-blaster: %s\n' "$1" >&2
  exit 1
}

# make runs with -C into the work tree, so a relative --cc65 would be resolved
# against that directory and cl65 would not be found. Resolve it here instead.
case "$cc65" in
  /*) ;;
  *)
    cc65=$(CDPATH='' cd -- "$cc65" 2>/dev/null && pwd -P) ||
      finding "the cc65 directory $cc65 does not exist"
    ;;
esac

sha_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha_out=$(sha256sum "$1")
  else
    sha_out=$(shasum -a 256 "$1")
  fi
  printf '%s\n' "${sha_out%% *}"
}

[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65/bin/cl65"

pins=$root/fixtures/pins/rock-blaster.pins
[ -f "$pins" ] || finding "the pin file $pins is missing"

created_work=0
if [ -z "$work" ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-rock-blaster.XXXXXX") || finding "mktemp failed"
  created_work=1
else
  mkdir -p "$work" || finding "cannot create --work $work"
fi

cleanup() {
  cleanup_rc=$?
  trap - EXIT INT TERM
  if [ "$cleanup_rc" -eq 0 ]; then
    if [ "$created_work" -eq 1 ]; then
      rm -rf "$work"
    else
      rm -rf "$work/pins" "$work/build"
    fi
  fi
  exit "$cleanup_rc"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

PINS=$pins sh "$root/scripts/fetch-pin.sh" lynxdev "$work/pins/lynxdev" >&2 ||
  finding "fetching the lynxdev pin failed"
PINS=$pins sh "$root/scripts/fetch-pin.sh" lynx_games "$work/pins/lynx_games" >&2 ||
  finding "fetching the lynx_games pin failed"

want_license=2de4e47e7d765cb87e91d32a228999b2c902c2ae1afeaf46151a57a6a64c641d
got_license=$(sha_of "$work/pins/lynx_games/LICENSE") ||
  finding "cannot hash the upstream lynx_games LICENSE"
[ "$got_license" = "$want_license" ] ||
  finding "the upstream lynx_games LICENSE sha256 is $got_license, expected $want_license"

mkdir -p "$work/build" || finding "cannot create $work/build"
env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$work" CC65_HOME="$cc65" \
  make -C "$work/pins/lynx_games/rock_blaster" RELEASE=1 \
  BUILD="$work/build" LYNX_SDK="$work/pins/lynxdev/sdk" >&2 ||
  finding "the upstream make RELEASE=1 build failed"

lnx=$work/build/rock_blaster.lnx
lbl=$work/build/rock_blaster.lbl
[ -f "$lnx" ] || finding "the build produced no rock_blaster.lnx"
[ -f "$lbl" ] || finding "the build produced no rock_blaster.lbl"

want_lnx=8a5357efc66bddf12f558145516341b77f69e95e8c9fd25c517f42b84281b541
want_lbl=e353cd38a76f77af734b750365f398dbe7bca4696b516c2ea8993fd6fa97c414
lnx_sha=$(sha_of "$lnx") || finding "cannot hash the built .lnx"
lbl_sha=$(sha_of "$lbl") || finding "cannot hash the built .lbl"
lnx_bytes=$(wc -c <"$lnx" | tr -d ' ')
lbl_bytes=$(wc -c <"$lbl" | tr -d ' ')
[ "$lnx_sha" = "$want_lnx" ] ||
  finding "the built .lnx sha256 is $lnx_sha, expected $want_lnx"
[ "$lnx_bytes" = "24801" ] ||
  finding "the built .lnx is $lnx_bytes bytes, expected 24801 (was RELEASE=1 passed?)"
[ "$lbl_sha" = "$want_lbl" ] ||
  finding "the built .lbl sha256 is $lbl_sha, expected $want_lbl"

mkdir -p "$out" || finding "cannot create --out $out"
cp "$lnx" "$out/rock_blaster.lnx" || finding "cannot copy the built .lnx to $out"
cp "$lbl" "$out/rock_blaster.lbl" || finding "cannot copy the built .lbl to $out"

printf 'rock-blaster: lnx %s %s\n' "$lnx_sha" "$lnx_bytes"
printf 'rock-blaster: lbl %s %s\n' "$lbl_sha" "$lbl_bytes"
