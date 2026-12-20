#!/bin/sh
# Controls for scripts/compare-release-outputs.sh, run as
#   tests/gates/release_controls.sh REPO_ROOT WORK parity|controls
#
# Fault prevented: an output-parity comparator that accepts a changed stream
# byte, a changed non-build_id manifest line, a missing or extra stream, or a
# missing build_id line, or one that refuses two bundles which differ only in
# the compiler-specific build_id. Every fixture is a synthetic 13-stream bundle
# under WORK (replaced on each run); each reject case asserts a non-zero exit
# and the comparator's named diagnostic.
set -eu

if [ "$#" -ne 3 ]; then
  printf 'usage: release_controls.sh REPO_ROOT WORK parity|controls\n' >&2
  exit 2
fi
repo=$(cd "$1" && pwd -P)
work=$2
mode=$3
case $mode in
  parity | controls) ;;
  *)
    printf 'release_controls: mode must be parity or controls\n' >&2
    exit 2
    ;;
esac

refuse_work() {
  printf 'release_controls: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. The caller-supplied path must
# resolve to a scratch directory that is not the repository, a checked
# directory, the home directory or the filesystem root, and must not be an
# ancestor of the repository. The parent must exist so aliases and symlinks
# cannot hide the real target.
case $work in
  '' | / | . | .. | */ | *//* | ./* | ../* | */./* | */../* | */. | */..)
    refuse_work "path is empty, aliased, or contains traversal"
    ;;
esac
case $work in
  /*) work_abs=$work ;;
  *) work_abs=$(pwd -P)/$work ;;
esac
work_parent=${work_abs%/*}
work_leaf=${work_abs##*/}
if [ -z "$work_parent" ] || [ -z "$work_leaf" ]; then
  refuse_work "path has no final directory name"
fi
[ -d "$work_parent" ] || refuse_work "parent directory does not exist"
canonical_parent=$(CDPATH='' cd -P "$work_parent" 2>/dev/null && pwd -P) ||
  refuse_work "parent cannot be resolved"
work=$canonical_parent/$work_leaf
case $work/ in
  "$repo"/) refuse_work "the repository root is not scratch" ;;
  "$repo"/docs/* | "$repo"/scripts/* | "$repo"/tests/inventory/*)
    refuse_work "path is inside a checked directory"
    ;;
esac
if [ -n "${HOME:-}" ] && [ "$work" = "$HOME" ]; then
  refuse_work "the home directory is not scratch"
fi
case $repo/ in
  "$work"/*) refuse_work "path is an ancestor of the repository" ;;
esac

rm -rf "$work"
mkdir -p "$work"
work=$(cd "$work" && pwd -P)

comparator=$repo/scripts/compare-release-outputs.sh
if [ ! -f "$comparator" ]; then
  printf 'release_controls: comparator is missing: %s\n' "$comparator" >&2
  exit 1
fi

streams='released.raw released.ppm pressed.raw pressed.ppm frames.raw frames.ppm
input.timeline input.applied guest.progress audio.pcm audio.wav audio.events'

fail() {
  printf 'release_controls: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'release_controls: %s: ok\n' "$1"
}

# make_bundle DIR BUILD_ID: two bundles built this way differ only in the
# av.manifest build_id line.
make_bundle() {
  dir=$1
  build_id=$2
  mkdir -p "$dir"
  for name in $streams; do
    printf 'synthetic stream %s\n' "$name" >"$dir/$name"
  done
  {
    printf 'schema_version = 1\n'
    printf 'build_id = %s\n' "$build_id"
    printf 'content_sha256 = 79cf9d23aec06364f9a9704f90c8bdb72ae89e3aea6ac99a311a906a55802774\n'
    printf 'input_sha256 = 24220e8011cf154c552ae2eee954e2f22c8f18d27697c66a7df689093c0de83b\n'
    printf 'frame_count = 22\n'
  } >"$dir/av.manifest"
}

run_pass() {
  label=$1
  left=$2
  right=$3
  out=$work/$label.log
  if sh "$comparator" "$left" "$right" >"$out" 2>&1; then
    ok "$label"
  else
    fail "$label" "comparator rejected bundles differing only in build_id: $(cat "$out")"
  fi
}

# run_fail LABEL LEFT RIGHT EXPECTED_DIAGNOSTIC
run_fail() {
  label=$1
  left=$2
  right=$3
  expect=$4
  out=$work/$label.log
  if sh "$comparator" "$left" "$right" >"$out" 2>&1; then
    fail "$label" "comparator accepted a mutated bundle"
  fi
  if ! grep -Fq -- "$expect" "$out"; then
    fail "$label" "expected '$expect'; got: $(cat "$out")"
  fi
  ok "$label"
}

# replace_line FILE BEFORE AFTER: replace exactly one whole-line match in place.
replace_line() {
  file=$1
  before=$2
  after=$3
  if ! grep -Fxq -- "$before" "$file"; then
    fail fixture "line '$before' is absent from $file"
  fi
  awk -v before="$before" -v after="$after" '
    $0 == before { print after; next }
    { print }
  ' "$file" >"$file.tmp"
  mv "$file.tmp" "$file"
}

make_bundle "$work/base-left" 'cc=clang-21.0.0 lazy'
make_bundle "$work/base-right" 'cc=gcc-16.1.0 lazy'

if [ "$mode" = parity ]; then
  run_pass parity "$work/base-left" "$work/base-right"
  printf 'release_controls: parity passed\n'
  exit 0
fi

# The pass case is asserted before any mutation is derived from the baseline.
run_pass baseline "$work/base-left" "$work/base-right"

cp -R "$work/base-left" "$work/left-stream"
cp -R "$work/base-right" "$work/right-stream"
printf 'Z' | dd of="$work/right-stream/frames.ppm" bs=1 seek=0 conv=notrunc >/dev/null 2>&1
run_fail changed-stream "$work/left-stream" "$work/right-stream" "frames.ppm differs"

cp -R "$work/base-left" "$work/left-manifest"
cp -R "$work/base-right" "$work/right-manifest"
replace_line "$work/right-manifest/av.manifest" 'frame_count = 22' 'frame_count = 23'
run_fail changed-manifest-line "$work/left-manifest" "$work/right-manifest" "av.manifest differs at line"

cp -R "$work/base-left" "$work/left-missing"
cp -R "$work/base-right" "$work/right-missing"
rm "$work/right-missing/audio.events"
run_fail missing-stream "$work/left-missing" "$work/right-missing" "missing stream(s): audio.events"

cp -R "$work/base-left" "$work/left-extra"
cp -R "$work/base-right" "$work/right-extra"
printf 'extra\n' >"$work/right-extra/unexpected.txt"
run_fail extra-stream "$work/left-extra" "$work/right-extra" "unexpected entry(ies): unexpected.txt"

cp -R "$work/base-left" "$work/left-no-build-id"
cp -R "$work/base-right" "$work/right-no-build-id"
awk '!/^build_id = /' "$work/right-no-build-id/av.manifest" >"$work/right-no-build-id/av.manifest.tmp"
mv "$work/right-no-build-id/av.manifest.tmp" "$work/right-no-build-id/av.manifest"
run_fail absent-build-id "$work/left-no-build-id" "$work/right-no-build-id" "exactly one build_id line"

printf 'release_controls: all planted controls failed at their named diagnostics\n'
