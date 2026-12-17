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
BUILD_DIR=$ROOT/build/check
TEST_BINARY=$BUILD_DIR/tests/lynx-test-suites
SUZY_TEST_BINARY=$BUILD_DIR/tests/lynx-test-suzy
SUITES='sprites1 sprites2 sprites3 sprites4 sprites5'
PAINTER_CONTROLS='painter_scale:painter_control_scale:sprite.literal.scale-step
painter_clip:painter_control_clip:sprite.literal.clip-edge
painter_collision_write:painter_control_collision:sprite.collision.write
painter_bounds:painter_control_bounds:sprite.bounds.chain-stops'
MODE=
SUITE=
TRANSPORT=0

usage() {
  printf 'usage: sh scripts/check-sprite-evidence.sh --suite spritesN [--transport-only]\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --all [--transport-only]\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --controls\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --painter-controls\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --seeded\n' >&2
  printf '       sh scripts/check-sprite-evidence.sh --qualification\n' >&2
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
    --painter-controls)
      if [ -n "$MODE" ]; then usage; fi
      MODE=painter-controls; shift
      ;;
    --seeded)
      if [ -n "$MODE" ]; then usage; fi
      MODE=seeded; shift
      ;;
    --qualification)
      if [ -n "$MODE" ]; then usage; fi
      MODE=qualification; shift
      ;;
    --transport-only)
      if [ "$TRANSPORT" -eq 1 ]; then usage; fi
      TRANSPORT=1; shift
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ]; then usage; fi
if [ "$TRANSPORT" -eq 1 ] && [ "$MODE" != single ] && [ "$MODE" != all ]; then
  printf 'sprite evidence: --transport-only applies only to suite captures\n' >&2
  exit 2
fi

if [ ! -x "$TEST_BINARY" ] || [ ! -x "$SUZY_TEST_BINARY" ]; then
  printf 'sprite evidence: test binaries are missing; run cmake --preset check && cmake --build --preset check\n' >&2
  exit 1
fi
if [ ! -d "$SCRATCH_ROOT" ]; then
  mkdir -p -- "$SCRATCH_ROOT"
fi
SCRATCH_ROOT=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
if [ ! -d "$SCRATCH_ROOT/painter-controls" ]; then
  mkdir -p -- "$SCRATCH_ROOT/painter-controls"
fi
CONTROL_LOGS=$(CDPATH='' cd -P -- "$SCRATCH_ROOT/painter-controls" && pwd -P)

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

# run_painter_control FAULT ASSERTION: one copied-source mutant in private
# scratch, requiring the exact paired assertion proof from fault_controls.cmake.
run_painter_control() {
  control_fault=$1
  control_assertion=$2
  control_log=$CONTROL_LOGS/${control_fault}.log
  printf 'sprite evidence: painter control %s\n' "$control_fault"
  if ! cmake "-DSOURCE_DIR=$ROOT" "-DBUILD_DIR=$BUILD_DIR" \
      "-DSUZY_TEST_BINARY=$SUZY_TEST_BINARY" "-DC_COMPILER=cc" \
      "-DFAULT_ID=$control_fault" \
      -P "$ROOT/tests/suzy/fault_controls.cmake" >"$control_log" 2>&1; then
    cat "$control_log" >&2
    return 1
  fi
  if ! grep -F "Suzy fault proof: ${control_fault} assertion=${control_assertion} " \
      "$control_log" >/dev/null; then
    printf 'sprite evidence: %s did not report assertion %s\n' \
      "$control_fault" "$control_assertion" >&2
    return 1
  fi
  return 0
}

# run_seeded: the painter_seeded selector covers two explicit nonzero seeds on
# both named profiles inside one invocation.
run_seeded() {
  printf 'sprite evidence: seeded painter isolation\n'
  "$SUZY_TEST_BINARY" painter_seeded
}

# cleanup_retained LOG: remove an intentionally rejected self-test scratch
# tree after its rejection is recorded in the log. Only owner-marked trees
# under this build's scratch directory are eligible.
cleanup_retained() {
  cleanup_log=$1
  grep -o "$BUILD_DIR/scratch/suzy-fault-[A-Za-z0-9_-]*" "$cleanup_log" 2>/dev/null |
    sort -u |
    while IFS= read -r cleanup_dir; do
      case "$cleanup_dir" in
        "$BUILD_DIR"/scratch/suzy-fault-*)
          if [ -f "$cleanup_dir/.lynx-fault-owner" ]; then
            rm -rf -- "$cleanup_dir"
          fi
          ;;
      esac
    done
}

# run_painter_control_sanity: prove the control runner rejects a missing setup
# argument, a stale needle, a wrong paired assertion and a timeout instead of
# scoring any of them as semantic detection.
run_painter_control_sanity() {
  sanity_status=0
  sanity_log=$CONTROL_LOGS/sanity.log

  if cmake "-DSOURCE_DIR=$ROOT" "-DBUILD_DIR=$BUILD_DIR" "-DC_COMPILER=cc" \
      "-DFAULT_ID=painter_scale" \
      -P "$ROOT/tests/suzy/fault_controls.cmake" >"$sanity_log" 2>&1; then
    printf 'sprite evidence: sanity setup error was not rejected\n' >&2
    sanity_status=1
  elif ! grep -F "SUZY_TEST_BINARY is required" "$sanity_log" >/dev/null; then
    printf 'sprite evidence: sanity setup error reported the wrong rejection\n' >&2
    sanity_status=1
  fi
  cleanup_retained "$sanity_log"

  if cmake "-DSOURCE_DIR=$ROOT" "-DBUILD_DIR=$BUILD_DIR" \
      "-DSUZY_TEST_BINARY=$SUZY_TEST_BINARY" "-DC_COMPILER=cc" \
      "-DSELFTEST=1" "-DSELFTEST_ANCHOR=STALE_NEEDLE_NOT_IN_SOURCE" \
      "-DFAULT_ID=painter_scale" \
      -P "$ROOT/tests/suzy/fault_controls.cmake" >"$sanity_log" 2>&1; then
    printf 'sprite evidence: sanity stale needle was not rejected\n' >&2
    sanity_status=1
  elif ! grep -F "anchor count is 0" "$sanity_log" >/dev/null; then
    printf 'sprite evidence: sanity stale needle reported the wrong rejection\n' >&2
    sanity_status=1
  fi
  cleanup_retained "$sanity_log"

  if cmake "-DSOURCE_DIR=$ROOT" "-DBUILD_DIR=$BUILD_DIR" \
      "-DSUZY_TEST_BINARY=$SUZY_TEST_BINARY" "-DC_COMPILER=cc" \
      "-DSELFTEST=1" \
      "-DSELFTEST_ASSERTION_PATTERN=sprite\\.literal\\.not-the-paired-assertion.*" \
      "-DFAULT_ID=painter_clip" \
      -P "$ROOT/tests/suzy/fault_controls.cmake" >"$sanity_log" 2>&1; then
    printf 'sprite evidence: sanity wrong assertion was not rejected\n' >&2
    sanity_status=1
  elif ! grep -F "did not fail only" "$sanity_log" >/dev/null; then
    printf 'sprite evidence: sanity wrong assertion reported the wrong rejection\n' >&2
    sanity_status=1
  fi
  cleanup_retained "$sanity_log"

  if cmake "-DSOURCE_DIR=$ROOT" "-DBUILD_DIR=$BUILD_DIR" \
      "-DSUZY_TEST_BINARY=/bin/sleep" "-DC_COMPILER=cc" \
      "-DSELFTEST=1" "-DSELFTEST_TEST_CASE=2" "-DSELFTEST_TIMEOUT=1" \
      "-DFAULT_ID=painter_scale" \
      -P "$ROOT/tests/suzy/fault_controls.cmake" >"$sanity_log" 2>&1; then
    printf 'sprite evidence: sanity timeout was not rejected\n' >&2
    sanity_status=1
  elif ! grep -F "terminated due to timeout" "$sanity_log" >/dev/null; then
    printf 'sprite evidence: sanity timeout reported the wrong rejection\n' >&2
    sanity_status=1
  fi
  cleanup_retained "$sanity_log"

  printf 'sprite evidence: painter-control sanity status=%s\n' \
    "$([ "$sanity_status" -eq 0 ] && printf pass || printf fail)"
  return "$sanity_status"
}

failed_cases=0
case_count=0
qualification_start=$(date +%s)

run_case() {
  case_name=$1
  case_start=$(date +%s)
  case_status=pass
  shift
  if ! "$@"; then case_status=fail; failed_cases=$((failed_cases + 1)); fi
  case_end=$(date +%s)
  case_count=$((case_count + 1))
  printf 'sprite evidence: case %s wall=%ss status=%s\n' \
    "$case_name" "$((case_end - case_start))" "$case_status"
}

if [ "$MODE" = painter-controls ]; then
  status=0
  if ! run_painter_control_sanity; then status=1; fi
  for control_row in $PAINTER_CONTROLS; do
    control_fault=${control_row%%:*}
    control_rest=${control_row#*:}
    control_case=${control_rest%%:*}
    control_assertion=${control_rest#*:}
    case_start=$(date +%s)
    control_status=pass
    if ! run_painter_control "$control_fault" "$control_assertion"; then
      control_status=fail
      status=1
    fi
    case_end=$(date +%s)
    printf 'sprite evidence: case %s (selector %s) wall=%ss status=%s\n' \
      "$control_fault" "$control_case" "$((case_end - case_start))" "$control_status"
  done
  printf 'sprite evidence: painter-controls status=%s\n' \
    "$([ "$status" -eq 0 ] && printf pass || printf fail)"
  exit "$status"
fi

if [ "$MODE" = seeded ]; then
  if run_seeded; then
    printf 'sprite evidence: seeded status=pass\n'
    exit 0
  fi
  printf 'sprite evidence: seeded status=fail\n' >&2
  exit 1
fi

if [ "$MODE" = qualification ]; then
  run_case painter-control-sanity run_painter_control_sanity
  for suite in $SUITES; do
    run_case "sprite-pair-${suite}" run_suite "$suite"
  done
  run_case sprite-controls run_driver sprite_controls ""
  for control_row in $PAINTER_CONTROLS; do
    control_fault=${control_row%%:*}
    control_rest=${control_row#*:}
    control_assertion=${control_rest#*:}
    run_case "$control_fault" run_painter_control "$control_fault" "$control_assertion"
  done
  run_case painter-seeded run_seeded
  qualification_end=$(date +%s)
  printf 'sprite evidence: qualification cases=%s failed=%s total=%ss status=%s\n' \
    "$case_count" "$failed_cases" "$((qualification_end - qualification_start))" \
    "$([ "$failed_cases" -eq 0 ] && printf pass || printf fail)"
  [ "$failed_cases" -eq 0 ]
  exit "$?"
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
