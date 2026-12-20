#!/bin/sh
set -eu
umask 077

# Produce the only O7-authorized sprites2 assembly subset, in owned scratch.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SOURCE=$ROOT/build/pins/lynx-tests/sprites2/tests.s
PIN_FILES=$ROOT/build/pins/lynx-tests/.lynx-pin-files
ORIGINAL_SHA=1778bfde99c518078988ce9da390e31e1543a0c15d1fd4f58f6e26caefa7ada3
DERIVED_SHA=d5bf480480d0a27b4281c062addaf6ecba2fb1d537d623cb137cbff76f8f91e7
MODE=
PATH_ARG=
TEMP=
TEST_DIR=

usage() {
  printf 'usage: sh scripts/derive-sprites2.sh --out FILE | --verify FILE | --self-test DIR\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --out|--verify|--self-test)
      if [ "$#" -ne 2 ] || [ -n "$MODE" ]; then usage; fi
      MODE=${1#--}; PATH_ARG=$2; shift 2
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ] || [ -z "$PATH_ARG" ]; then usage; fi

cleanup() {
  result=$?
  if [ -n "$TEMP" ]; then rm -f -- "$TEMP"; fi
  if [ -n "$TEST_DIR" ]; then rm -rf -- "$TEST_DIR"; fi
  exit "$result"
}
trap cleanup EXIT HUP INT TERM

sha256_stream() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$@"
  else
    shasum -a 256 "$@"
  fi
}
sha256() { sha256_stream "$1" | awk '{print $1}'; }
allowed_root() {
  candidate=$1
  scratch=$ROOT/build/check/scratch
  temporary=${TMPDIR:-/tmp}
  if [ ! -d "$scratch" ] || [ ! -d "$temporary" ]; then return 1; fi
  scratch_real=$(CDPATH='' cd -P -- "$scratch" && pwd -P)
  temporary_real=$(CDPATH='' cd -P -- "$temporary" && pwd -P)
  case "$candidate" in
    "$scratch_real"|"$scratch_real"/*|"$temporary_real"|"$temporary_real"/*) return 0 ;;
    *) return 1 ;;
  esac
}
verify_original() {
  input=$1
  if [ ! -f "$input" ] || [ -L "$input" ] || [ ! -f "$PIN_FILES" ] || [ -L "$PIN_FILES" ]; then
    printf 'sprites2 derivation: original source or pin inventory missing or aliased\n' >&2
    return 1
  fi
  expected=$(awk '$2 == "sprites2/tests.s" { print $1; found++ } END { if (found != 1) exit 1 }' "$PIN_FILES") || {
    printf 'sprites2 derivation: original source pin missing or duplicated\n' >&2
    return 1
  }
  actual=$(sha256 "$input")
  if [ "$expected" != "$ORIGINAL_SHA" ] || [ "$actual" != "$ORIGINAL_SHA" ]; then
    printf 'sprites2 derivation: original source SHA-256 mismatch\n' >&2
    return 1
  fi
}
make_derivative() {
  input=$1
  destination=$2
  verify_original "$input"
  if ! awk '
    function removed(line) {
      return line == 7 || (line >= 31 && line <= 36) ||
        (line >= 50 && line <= 65) || line == 74 ||
        (line >= 81 && line <= 89) || (line >= 93 && line <= 103)
    }
    NR == 6 {
      if ($0 != "TEST_COUNT = 8") exit 1
      print "TEST_COUNT = 7"
      next
    }
    NR == 7 {
      if ($0 != "HAS_PREPARE_DRAW = 1") exit 1
      removed_count++
      next
    }
    removed(NR) { removed_count++; next }
    { print }
    END { if (NR != 104 || removed_count != 44) exit 1 }
  ' "$input" > "$destination"; then
    printf 'sprites2 derivation: source no longer matches the reviewed LF transform\n' >&2
    return 1
  fi
  verify_derivative "$destination"
}
verify_derivative() {
  output=$1
  if [ ! -f "$output" ] || [ -L "$output" ] || [ "$(sha256 "$output")" != "$DERIVED_SHA" ]; then
    printf 'sprites2 derivation: derivative SHA-256 mismatch\n' >&2
    return 1
  fi
  # shellcheck disable=SC2016 # These are literal source tokens and regular expressions.
  if grep -En 'Alpine|ALPINE|HAS_PREPARE_DRAW|cmp[[:space:]]+#7|\$7F|VIDEO_BASE[[:space:]]*\+[[:space:]]*\$4F|PrepareDraw' "$output" >/dev/null; then
    printf 'sprites2 derivation: withheld row source, descriptor hook or game-only branch remains\n' >&2
    return 1
  fi
  descriptors=$(awk '$1 == "TEST_DESCRIPTOR" { count++ } END { print count + 0 }' "$output")
  if [ "$descriptors" -ne 7 ] ||
     [ "$(awk '$1 == "TEST_COUNT" && $3 == 7 { count++ } END { print count + 0 }' "$output")" -ne 1 ]; then
    printf 'sprites2 derivation: expected exactly seven ordered descriptors and TEST_COUNT=7\n' >&2
    return 1
  fi
}

if [ "$MODE" = self-test ]; then
  if [ ! -d "$PATH_ARG" ] || [ -L "$PATH_ARG" ]; then
    printf 'sprites2 derivation self-test: scratch root missing or aliased\n' >&2
    exit 1
  fi
  TEST_ROOT=$(CDPATH='' cd -P -- "$PATH_ARG" && pwd -P)
  if ! allowed_root "$TEST_ROOT"; then
    printf 'sprites2 derivation self-test: scratch root is outside owned scratch and invocation TMPDIR\n' >&2
    exit 1
  fi
  TEST_DIR=$(mktemp -d "$TEST_ROOT/.sprites2-derive-selftest.XXXXXXXX")
  make_derivative "$SOURCE" "$TEST_DIR/valid.s"
  printf 'synthetic source drift sentinel\n' > "$TEST_DIR/drifted-source.s"
  if verify_original "$TEST_DIR/drifted-source.s" > "$TEST_DIR/source-drift.log" 2>&1; then
    printf 'sprites2 derivation self-test: changed original source was accepted\n' >&2
    exit 1
  fi
  cp "$TEST_DIR/valid.s" "$TEST_DIR/drifted-derivative.s"
  printf '\n' >> "$TEST_DIR/drifted-derivative.s"
  if verify_derivative "$TEST_DIR/drifted-derivative.s" > "$TEST_DIR/derivative-drift.log" 2>&1; then
    printf 'sprites2 derivation self-test: changed derivative was accepted\n' >&2
    exit 1
  fi
  printf 'sprites2 derivation: original identity, exact seven-row transform and drift controls verified\n'
  exit 0
fi

case "$PATH_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'sprites2 derivation: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUTPUT_PATH=$PATH_ARG ;;
  *) OUTPUT_PATH=$ROOT/$PATH_ARG ;;
esac
OUTPUT_PARENT=$(dirname -- "$OUTPUT_PATH")
OUTPUT_NAME=$(basename -- "$OUTPUT_PATH")
if [ -z "$OUTPUT_NAME" ] || [ "$OUTPUT_NAME" = . ] || [ "$OUTPUT_NAME" = .. ] ||
   [ ! -d "$OUTPUT_PARENT" ] || [ -L "$OUTPUT_PARENT" ]; then
  printf 'sprites2 derivation: output parent missing or aliased\n' >&2
  exit 1
fi
OUTPUT_PARENT=$(CDPATH='' cd -P -- "$OUTPUT_PARENT" && pwd -P)
if ! allowed_root "$OUTPUT_PARENT"; then
  printf 'sprites2 derivation: output must be inside owned scratch or invocation TMPDIR\n' >&2
  exit 1
fi
OUTPUT=$OUTPUT_PARENT/$OUTPUT_NAME
if [ -L "$OUTPUT" ] || { [ "$MODE" = out ] && [ -e "$OUTPUT" ]; } ||
   { [ "$MODE" = verify ] && [ ! -f "$OUTPUT" ]; }; then
  printf 'sprites2 derivation: output missing, aliased or already exists\n' >&2
  exit 1
fi
TEMP=$(mktemp "$OUTPUT_PARENT/.sprites2-derive.XXXXXXXX")
make_derivative "$SOURCE" "$TEMP"
if [ "$MODE" = verify ]; then
  if ! cmp -s "$TEMP" "$OUTPUT"; then
    printf 'sprites2 derivation: output does not reproduce from the pinned source\n' >&2
    exit 1
  fi
else
  mv -- "$TEMP" "$OUTPUT"
  TEMP=
fi
printf 'sprites2 derivation: verified exact seven-row source subset (%s)\n' "$DERIVED_SHA"
