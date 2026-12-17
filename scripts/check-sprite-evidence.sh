#!/bin/sh
# Focused sprite-suite evidence commands with attributable wall time.
#
# Each suite is built and verified once, then captured from fresh tier-A state
# on independently witnessed Lynx I and II. The strict verdict compares only
# the video and collision CRC columns; the pinned 16-bit timing windows and the
# actual measured values are recorded as observe-only observations.
set -eu
umask 077

ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SCRATCH_ROOT=$ROOT/build/check/scratch/suites/sprite-evidence
TEST_BINARY=$ROOT/build/check/tests/lynx-test-suites
SUITES='sprites1 sprites2 sprites3 sprites4 sprites5'
MODE=
SUITE=
TRANSPORT=0

usage() {
  printf 'usage: sh scripts/check-sprite-evidence.sh --suite spritesN [--transport-only]\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --all [--transport-only]\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --controls\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --suite)
      if [ "$#" -lt 2 ] || [ -n "$SUITE" ] || [ -n "$MODE" ]; then usage; fi
      SUITE=$2; shift 2
      if ! printf '%s\n' "$SUITE" | grep -Eq '^sprites[1-5]$'; then
        printf 'sprite evidence: unsupported suite\n' >&2
        exit 2
      fi
      MODE=single
      ;;
    --all)
      if [ -n "$MODE" ]; then usage; fi
      MODE=all; shift
      ;;
    --controls)
      if [ -n "$MODE" ]; then usage; fi
      MODE=controls; shift
      ;;
    --transport-only)
      if [ "$TRANSPORT" -eq 1 ]; then usage; fi
      TRANSPORT=1; shift
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ]; then usage; fi
if [ "$MODE" = controls ] && [ "$TRANSPORT" -eq 1 ]; then
  printf 'sprite evidence: --controls has no transport-only variant\n' >&2
  exit 2
fi

if [ ! -x "$TEST_BINARY" ]; then
  printf 'sprite evidence: %s is missing; run cmake --preset check && cmake --build --preset check\n' \
    "$TEST_BINARY" >&2
  exit 1
fi
if [ ! -d "$SCRATCH_ROOT" ]; then
  mkdir -p -- "$SCRATCH_ROOT"
fi
SCRATCH_ROOT=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)

# run_driver MODE SUITE [extra] : one run.cmake invocation in owned scratch.
run_driver() {
  driver_mode=$1
  driver_suite=$2
  driver_extra=${3:-}
  if [ -n "$driver_suite" ]; then
    driver_work=$SCRATCH_ROOT/${driver_mode}-${driver_suite}
  else
    driver_work=$SCRATCH_ROOT/${driver_mode}
  fi
  # shellcheck disable=SC2086 # driver_extra is a fixed optional -D flag.
  cmake -DMODE="$driver_mode" -DSUITE="$driver_suite" -DPROFILE= \
    -DROOT="$ROOT" -DWORK="$driver_work" -DSCRATCH_ROOT="$SCRATCH_ROOT" \
    -DTEST_BINARY="$TEST_BINARY" -DC_COMPILER=cc -DENV_EXECUTABLE=/usr/bin/env \
    $driver_extra -P "$ROOT/tests/suites/run.cmake"
}

run_suite() {
  suite=$1
  extra=
  if [ "$TRANSPORT" -eq 1 ]; then
    extra=-DSPRITE_TRANSPORT_ONLY=1
  fi
  start=$(date +%s)
  if [ "$TRANSPORT" -eq 1 ]; then
    printf 'sprite evidence: %s transport-only capture\n' "$suite"
  else
    printf 'sprite evidence: %s strict capture\n' "$suite"
  fi
  rc=0
  run_driver sprite_pair "$suite" "$extra" || rc=1
  end=$(date +%s)
  printf 'sprite evidence: %s wall=%ss\n' "$suite" "$((end - start))"
  return "$rc"
}

if [ "$MODE" = controls ]; then
  start=$(date +%s)
  run_driver sprite_controls ""
  end=$(date +%s)
  printf 'sprite evidence: controls wall=%ss\n' "$((end - start))"
  exit 0
fi

status=0
started=$(date +%s)
if [ "$MODE" = single ]; then
  if ! run_suite "$SUITE"; then status=1; fi
else
  for suite in $SUITES; do
    if ! run_suite "$suite"; then status=1; fi
  done
fi
finished=$(date +%s)
printf 'sprite evidence: %s total=%ss status=%s\n' \
  "$MODE" "$((finished - started))" "$([ "$status" -eq 0 ] && printf pass || printf fail)"
exit "$status"
