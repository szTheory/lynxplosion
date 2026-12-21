#!/bin/sh
# Build Jump Quest and Nova Defense reproducibly from the pinned source archive.
#
#   sh scripts/build-lynx-games.sh [--cc65 DIR] [--work DIR] [--out DIR]
#                                  [--only NAME]...
#
# NAME is jump_quest or nova_defense; the default builds both. The two titles
# come from the same pinned lynx_games tree and lynxdev SDK as Rock Blaster
# (fixtures/pins/rock-blaster.pins), fetched by scripts/fetch-pin.sh, which
# verifies each archive SHA-256 before unpacking. Each title is driven by its
# own upstream Makefile with RELEASE=1 and the pinned cc65, in its own build
# directory: the two games share source file names (art.c, main.c), so a shared
# object directory would let one title link the other's objects.
#
# For each title the script verifies the upstream lynx_games LICENSE hash, then
# asserts the built .lnx/.lbl against the title's manifest (sha256, game_bytes,
# lbl_sha256) when the manifest exists, and copies only the .lnx and .lbl into
# --out as <name>.lnx/<name>.lbl. When the manifest does not exist yet the
# measured identity is printed so the first run bootstraps the manifest values.
# On success it prints two evidence lines per title on standard output:
#
#   lynx-game: <name> lnx <sha256> <bytes>
#   lynx-game: <name> lbl <sha256> <bytes>
#
# A build or identity failure never aborts the run: it writes a per-title
# blocker record at --out/<name>.lynx-blocker whose first line is
# "lynx-game: <name> BLOCKER <command>", followed by the exit status and the
# last 20 lines of output, prints that first line, and continues. Any stale
# blocker for a title is removed before that title's build, so a failed-then-
# successful build leaves no blocker behind. The sweep reports such a title as
# refused(build-blocker).
#
# --cc65 defaults to build/pins/cc65 and --out to build/toolchain, both under
# the repository root. --work defaults to a fresh temporary directory; the
# work tree is removed on success (an explicit --work loses only the pins/ and
# build-* subtrees this script created) and retained on failure for diagnosis.
# The pins are fetched outside build/ on purpose: the lynx_games archive holds
# 512-byte files that the repository binary scan refuses in every zone.
#
# Exit status: 0 when every selected title built or recorded a named blocker,
# 1 on a global failure, 2 on misuse.
set -eu

usage() {
  printf 'usage: build-lynx-games.sh [--cc65 DIR] [--work DIR] [--out DIR]\n' >&2
  printf '                              [--only jump_quest|nova_defense]...\n' >&2
  exit 2
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cc65=$root/build/pins/cc65
work=
out=$root/build/toolchain
names=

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
    --only)
      [ "$#" -ge 2 ] || usage
      case $2 in
        jump_quest | nova_defense) names="$names $2" ;;
        *) usage ;;
      esac
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

finding() {
  printf 'build-lynx-games: %s\n' "$1" >&2
  exit 1
}

if [ -z "$names" ]; then
  names=" jump_quest nova_defense"
fi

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

# manifest_value FILE KEY: the value of one key, by name so order is free.
manifest_value() {
  awk -v k="$2" '
    { i = index($0, " = ") }
    i > 0 && substr($0, 1, i - 1) == k { print substr($0, i + 3); exit }
  ' "$1"
}

[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65/bin/cl65"

pins=$root/fixtures/pins/rock-blaster.pins
[ -f "$pins" ] || finding "the pin file $pins is missing"

created_work=0
if [ -z "$work" ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-lynx-games.XXXXXX") || finding "mktemp failed"
  created_work=1
else
  mkdir -p "$work" || finding "cannot create --work $work"
fi

# The exit cleanup, invoked indirectly through the EXIT trap.
# shellcheck disable=SC2317,SC2329
cleanup() {
  cleanup_rc=$?
  trap - EXIT INT TERM
  if [ "$cleanup_rc" -eq 0 ]; then
    if [ "$created_work" -eq 1 ]; then
      rm -rf "$work"
    else
      rm -rf "$work/pins"
      # shellcheck disable=SC2086 # names is a deliberate word list
      for cleanup_name in $names; do
        rm -rf "$work/build-$cleanup_name"
      done
    fi
  fi
  exit "$cleanup_rc"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

mkdir -p "$out" || finding "cannot create --out $out"

want_license=2de4e47e7d765cb87e91d32a228999b2c902c2ae1afeaf46151a57a6a64c641d

# build_one NAME LOG STEP EVIDENCE: build and verify one title in a subshell.
# The subshell writes the current step to STEP before each command and the
# evidence lines to EVIDENCE, so the caller can name the failing command and
# print only the measured identity on success.
build_one() {
  (
    set -eu
    name=$1
    printf 'fetch-pin.sh lynxdev' >"$3"
    PINS=$pins sh "$root/scripts/fetch-pin.sh" lynxdev "$work/pins/lynxdev"
    printf 'fetch-pin.sh lynx_games' >"$3"
    PINS=$pins sh "$root/scripts/fetch-pin.sh" lynx_games "$work/pins/lynx_games"
    printf 'sha256sum lynx_games/LICENSE' >"$3"
    got_license=$(sha_of "$work/pins/lynx_games/LICENSE")
    if [ "$got_license" != "$want_license" ]; then
      printf 'the upstream lynx_games LICENSE sha256 is %s, expected %s\n' \
        "$got_license" "$want_license"
      exit 1
    fi
    build_dir=$work/build-$name
    mkdir -p "$build_dir"
    printf 'make -C %s RELEASE=1' "$name" >"$3"
    env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$work" CC65_HOME="$cc65" \
      make -C "$work/pins/lynx_games/$name" RELEASE=1 \
      BUILD="$build_dir" LYNX_SDK="$work/pins/lynxdev/sdk"
    printf 'check the built %s.lnx and %s.lbl' "$name" "$name" >"$3"
    lnx=$build_dir/$name.lnx
    lbl=$build_dir/$name.lbl
    if [ ! -f "$lnx" ]; then
      printf 'the build produced no %s.lnx\n' "$name"
      exit 1
    fi
    if [ ! -f "$lbl" ]; then
      printf 'the build produced no %s.lbl\n' "$name"
      exit 1
    fi
    printf 'sha256sum the built .lnx and .lbl' >"$3"
    lnx_sha=$(sha_of "$lnx")
    lbl_sha=$(sha_of "$lbl")
    lnx_bytes=$(wc -c <"$lnx" | tr -d ' ')
    lbl_bytes=$(wc -c <"$lbl" | tr -d ' ')
    case $name in
      jump_quest) manifest=$root/fixtures/manifests/jump-quest.manifest ;;
      nova_defense) manifest=$root/fixtures/manifests/nova-defense.manifest ;;
      *) manifest= ;;
    esac
    if [ -f "$manifest" ]; then
      printf 'assert fixtures/manifests/%s.manifest' "$name" >"$3"
      want_lnx=$(manifest_value "$manifest" sha256)
      want_bytes=$(manifest_value "$manifest" game_bytes)
      want_lbl=$(manifest_value "$manifest" lbl_sha256)
      if [ "$lnx_sha" != "$want_lnx" ]; then
        printf 'the built .lnx sha256 is %s, expected %s\n' "$lnx_sha" "$want_lnx"
        exit 1
      fi
      if [ "$lnx_bytes" != "$want_bytes" ]; then
        printf 'the built .lnx is %s bytes, expected %s (was RELEASE=1 passed?)\n' \
          "$lnx_bytes" "$want_bytes"
        exit 1
      fi
      if [ "$lbl_sha" != "$want_lbl" ]; then
        printf 'the built .lbl sha256 is %s, expected %s\n' "$lbl_sha" "$want_lbl"
        exit 1
      fi
    fi
    printf 'cp the built files into --out' >"$3"
    cp "$lnx" "$out/$name.lnx"
    cp "$lbl" "$out/$name.lbl"
    printf 'lynx-game: %s lnx %s %s\n' "$name" "$lnx_sha" "$lnx_bytes" >>"$4"
    printf 'lynx-game: %s lbl %s %s\n' "$name" "$lbl_sha" "$lbl_bytes" >>"$4"
  ) >"$2" 2>&1
}

# shellcheck disable=SC2086 # names is a deliberate word list
for game_name in $names; do
  game_log=$work/lynx-game-$game_name.log
  game_step=$work/lynx-game-$game_name.step
  game_evidence=$work/lynx-game-$game_name.evidence
  rm -f "$out/$game_name.lynx-blocker"
  : >"$game_evidence"
  if build_one "$game_name" "$game_log" "$game_step" "$game_evidence"; then
    cat "$game_evidence"
    continue
  else
    game_rc=$?
  fi
  {
    printf 'lynx-game: %s BLOCKER %s\n' "$game_name" \
      "$(cat "$game_step" 2>/dev/null || printf 'the build')"
    printf 'exit status: %s\n' "$game_rc"
    tail -n 20 "$game_log" 2>/dev/null || true
  } >"$out/$game_name.lynx-blocker"
  head -n 1 "$out/$game_name.lynx-blocker"
done

exit 0
