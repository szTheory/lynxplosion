#!/bin/sh
# Compat lane: build the pinned Rock Blaster image, compile the standalone play
# harness, and run it on both named profiles twice.
#
#   sh scripts/check-compat.sh [--cc65 DIR] [--work DIR] [--out DIR] [--package]
#
# --cc65 defaults to build/pins/cc65 and --out to build/toolchain. --work
# defaults to a private mktemp -d outside build/; the game pins are fetched
# there because the lynx_games archive holds 512-byte files the repository
# binary scan refuses in every zone. The work tree is removed on success and
# retained on failure for diagnosis.
#
# --package adds the Deck package control: on Linux x86-64 it invokes the real
# `package-deck-preview.sh --with-game`, which itself runs the extracted-core
# verifier on the game. It requires a clean Git checkout and the built
# build/toolchain/rock_blaster.lnx and .lbl this lane produces; on any other
# host it prints a named Linux-only skip. The compat lane in CI has both.
#
# The lane proves, per profile: the shim identity, the game's own guest-symbol
# transitions (title, start, turn, fire, thrust, score and life change), a
# non-zero sample count and positive RMS on both Mikey channel pairs, and frame
# and PCM SHA-256 diagnostics. Each profile runs twice and the PLAY-EVIDENCE
# line set and the sequence, frame and PCM hashes must agree.
#
# The captured transcript is written to build/compat/rock-blaster-evidence.txt.
# This is not the PR gate: it needs network access for the two pinned game
# source archives and the pinned cc65 toolchain.
#
# Exit status: 0 on a verified run, 1 on any finding, 2 on misuse.
set -eu

usage() {
  printf 'usage: check-compat.sh [--cc65 DIR] [--work DIR] [--out DIR] [--package]\n' >&2
  exit 2
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
cc65=build/pins/cc65
work=
out=$root/build/toolchain
package=false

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
    --package)
      package=true
      shift
      ;;
    *)
      usage
      ;;
  esac
done

finding() {
  printf 'check-compat: %s\n' "$1" >&2
  exit 1
}

[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65/bin/cl65"
command -v cc >/dev/null 2>&1 || finding "cc is not available"
command -v cmake >/dev/null 2>&1 || finding "cmake is not available"
command -v ninja >/dev/null 2>&1 || finding "ninja is not available"

created_work=0
if [ -z "$work" ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-compat.XXXXXX") || finding "mktemp failed"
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
      rm -rf "$work/game" "$work/core" "$work/lynx-play-rock-blaster" \
        "$work/selftest.txt" "$work/evidence.txt" "$work/package-out" \
        "$work/lynx1-1.txt" "$work/lynx1-2.txt" \
        "$work/lynx2-1.txt" "$work/lynx2-2.txt"
    fi
  else
    printf 'check-compat: work tree retained at %s\n' "$work" >&2
  fi
  exit "$cleanup_rc"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

harness=$work/lynx-play-rock-blaster
script=$root/fixtures/rock-blaster/play-script.txt
lnx=$out/rock_blaster.lnx
lbl=$out/rock_blaster.lbl

printf '== build the pinned game\n'
sh "$root/scripts/build-rock-blaster.sh" --cc65 "$cc65" --work "$work/game" --out "$out" ||
  finding "the Rock Blaster build failed"

printf '== build the release core\n'
cmake -S "$root" -B "$work/core" -G Ninja -DCMAKE_BUILD_TYPE=Release >&2 ||
  finding "the core configure failed"
cmake --build "$work/core" --target lynx_core_release >&2 ||
  finding "the release core build failed"

printf '== compile the play harness\n'
cc -std=c17 -O2 -I "$root/include" -I "$root/core" \
  "$root/tests/compat/rock_blaster_play.c" \
  "$work/core/liblynx_core_release.a" \
  -o "$harness" -lm || finding "the play harness compile failed"

printf '== parser controls\n'
"$harness" --self-test >"$work/selftest.txt" 2>&1 ||
  finding "the parser self-test failed"
cat "$work/selftest.txt"
control_count=$(grep -c '^PARSER-CONTROL .* ok$' "$work/selftest.txt") ||
  control_count=0
[ "$control_count" -eq 10 ] ||
  finding "the parser self-test printed $control_count of 10 control lines"

: >"$work/evidence.txt"
{
  printf '== parser controls\n'
  cat "$work/selftest.txt"
} >>"$work/evidence.txt"

require_line() {
  require_file=$1
  require_pattern=$2
  grep -q -e "$require_pattern" "$require_file" ||
    finding "$require_file lacks the $require_pattern evidence line"
}

check_run() {
  check_file=$1
  check_profile=$2
  require_line "$check_file" '^IDENTITY '
  require_line "$check_file" '^PLAY-EVIDENCE '
  require_line "$check_file" '^PLAY-SEQUENCE-SHA256 '
  require_line "$check_file" '^AUDIO-PAIR 0/1 '
  require_line "$check_file" '^AUDIO-PAIR 2/3 '
  require_line "$check_file" '^FRAME-SHA256 '
  require_line "$check_file" '^PCM-SHA256 '
  if grep -E -q '^AUDIO-PAIR [0-9]/[0-9] .*nonzero=0( |$)' "$check_file"; then
    finding "$check_profile has an audio pair with nonzero=0"
  fi
  if grep -E -q '^AUDIO-PAIR [0-9]/[0-9] .*rms=0\.000000$' "$check_file"; then
    finding "$check_profile has an audio pair with rms=0"
  fi
  final_line=$(grep -e '^PLAY-EVIDENCE ' "$check_file" | tail -n 1) ||
    finding "$check_profile has no PLAY-EVIDENCE line"
  final_score=$(printf '%s\n' "$final_line" |
    sed -n 's/.*gs_score=\([0-9][0-9]*\).*/\1/p')
  final_lives=$(printf '%s\n' "$final_line" |
    sed -n 's/.*gs_lives=\(-\{0,1\}[0-9][0-9]*\).*/\1/p')
  [ -n "$final_score" ] || finding "$check_profile has no final gs_score"
  [ -n "$final_lives" ] || finding "$check_profile has no final gs_lives"
  [ "$final_score" -gt 0 ] ||
    finding "$check_profile final gs_score is 0"
  [ "$final_lives" -lt 3 ] ||
    finding "$check_profile final gs_lives is not below 3"
}

for profile in lynx1 lynx2; do
  for run in 1 2; do
    printf '== profile %s run %s\n' "$profile" "$run"
    if ! "$harness" --lnx "$lnx" --lbl "$lbl" --script "$script" \
      --profile "$profile" >"$work/$profile-$run.txt" 2>&1; then
      cat "$work/$profile-$run.txt" >&2
      finding "$profile run $run failed"
    fi
    check_run "$work/$profile-$run.txt" "$profile run $run"
  done

  for pattern in '^PLAY-EVIDENCE ' '^PLAY-SEQUENCE-SHA256 ' '^FRAME-SHA256 ' '^PCM-SHA256 '; do
    grep -e "$pattern" "$work/$profile-1.txt" >"$work/first.txt"
    grep -e "$pattern" "$work/$profile-2.txt" >"$work/second.txt"
    cmp -s "$work/first.txt" "$work/second.txt" ||
      finding "$profile runs disagree on $pattern"
  done
  printf 'DETERMINISM profile=%s ok\n' "$profile"

  {
    printf '== profile %s\n' "$profile"
    cat "$work/$profile-1.txt"
  } >>"$work/evidence.txt"
done

mkdir -p "$root/build/compat" || finding "cannot create build/compat"
cp "$work/evidence.txt" "$root/build/compat/rock-blaster-evidence.txt" ||
  finding "cannot write the evidence file"

if [ "$package" = true ]; then
  case $(uname -s):$(uname -m) in
    Linux:x86_64)
      printf '== package the Deck archive with the game\n'
      mkdir -p "$work/package-out" ||
        finding "cannot create the package output directory"
      sh "$root/scripts/package-deck-preview.sh" --with-game "$work/package-out" ||
        finding "the Deck package with the game failed"
      [ -f "$work/package-out/lynxplosion-linux-x86_64.tar.gz" ] ||
        finding "the Deck package did not produce an archive"
      printf 'PACKAGE-CONTROL ok\n'
      ;;
    *)
      printf 'PACKAGE-CONTROL skipped (Linux x86-64 only)\n'
      ;;
  esac
fi

printf 'check-compat: ok (evidence at build/compat/rock-blaster-evidence.txt)\n'
