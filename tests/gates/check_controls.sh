#!/bin/sh
# Negative controls for the step machinery of scripts/check.sh, run as
#   tests/gates/check_controls.sh REPO_ROOT [order|order_self_test]
#
# Fault prevented: a gate step that fails in the middle and still passes. set -e
# is ignored inside a function whose status is tested, so a step run under
# `if !` could only fail through its last command. The machinery block of
# check.sh is run as written, against a step that fails before its last command,
# and the identities step is run with a tool that fails; both must stop the run
# with a non-zero status and the message naming the step. Everything is built
# under a temporary directory outside the repository.
#
# With the optional `order` mode, the exact ordered step list of check.sh is a
# contract: the cheap claims and manifests checks run before the long build, the
# gate steps keep their commands (a bare name does not pin what a step runs), and
# the run_* bodies invoke their scripts on a live line rather than mentioning
# them in a comment. `order_self_test` plants each mutation of that contract and
# requires its named failure. Only that mode's cases run.
set -eu
LC_ALL=C
export LC_ALL

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
  echo "usage: check_controls.sh REPO_ROOT [order|order_self_test]" >&2
  exit 2
fi
repo=$(cd "$1" && pwd -P)
mode=${2:-}

work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-checkctl.XXXXXX")
work=$(cd "$work" && pwd -P)
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM
case $work/ in
  "$repo"/*)
    echo "check_controls: the work directory $work is inside the repository" >&2
    exit 1
    ;;
esac

fail() {
  echo "check_controls: $1: FAILED: $2" >&2
  exit 1
}
ok() {
  echo "check_controls: $1: ok"
}

# check_order DIR: the ordered step list of DIR/scripts/check.sh is exactly the
# contract below, each gate step keeps its exact command, and the claims,
# manifests and shim-fixtures bodies invoke their scripts. A dropped or moved
# step, a swapped pair, a step whose command was replaced (for example
# `step ratchet true` or `step shim-fixtures true`), a gutted body or a comment
# that only mentions the script fails at its named message.
check_order() {
  order_dir=$1
  order_expected='identities version public-index notices claims manifests ratchet pins cc65 probe shim-fixtures cpu-fixtures diagnostic-fixtures shellcheck workflow junit artifacts history'
  order_actual=$(awk '$1 == "step" { print $2 }' "$order_dir/scripts/check.sh" | tr '\n' ' ')
  order_actual=${order_actual% }
  if [ "$order_actual" != "$order_expected" ]; then
    echo "check_controls: order: step list differs" >&2
    return 1
  fi
  # The step name alone does not pin what the step runs: `step ratchet true`
  # keeps the name and silently disables the gate. Require the exact command of
  # every step whose loss would otherwise pass unnoticed.
  for order_step_line in \
    'step version run_version' \
    'step claims run_claims' \
    'step manifests run_manifests' \
    'step ratchet sh scripts/check-gate-ratchet.sh' \
    'step shim-fixtures run_shim_fixtures' \
    'step shellcheck run_shellcheck' \
    'step workflow run_workflow' \
    'step artifacts run_artifacts' \
    'step history run_history'; do
    if ! grep -qxF -- "$order_step_line" "$order_dir/scripts/check.sh"; then
      echo "check_controls: order: step command differs: $order_step_line" >&2
      return 1
    fi
  done
  # Strip comment lines before matching: a comment that names the script does
  # not run it.
  order_version=$(sed -n '/^run_version() {/,/^}/p' "$order_dir/scripts/check.sh" |
    sed '/^[[:space:]]*#/d')
  case $order_version in
    *scripts/check-version.sh*) ;;
    *)
      echo "check_controls: order: run_version does not name scripts/check-version.sh" >&2
      return 1
      ;;
  esac
  order_claims=$(sed -n '/^run_claims() {/,/^}/p' "$order_dir/scripts/check.sh" |
    sed '/^[[:space:]]*#/d')
  case $order_claims in
    *scripts/check-claims.sh*) ;;
    *)
      echo "check_controls: order: run_claims does not name scripts/check-claims.sh" >&2
      return 1
      ;;
  esac
  order_manifests=$(sed -n '/^run_manifests() {/,/^}/p' "$order_dir/scripts/check.sh" |
    sed '/^[[:space:]]*#/d')
  case $order_manifests in
    *scripts/check-manifests.sh*) ;;
    *)
      echo "check_controls: order: run_manifests does not name scripts/check-manifests.sh" >&2
      return 1
      ;;
  esac
  order_shim_fixtures=$(sed -n '/^run_shim_fixtures() {/,/^}/p' "$order_dir/scripts/check.sh" |
    sed '/^[[:space:]]*#/d')
  case $order_shim_fixtures in
    *scripts/build-shim-image.sh*) ;;
    *)
      echo "check_controls: order: run_shim_fixtures does not name scripts/build-shim-image.sh" >&2
      return 1
      ;;
  esac
  case $order_shim_fixtures in
    *scripts/build-shim-cart.sh*) ;;
    *)
      echo "check_controls: order: run_shim_fixtures does not name scripts/build-shim-cart.sh" >&2
      return 1
      ;;
  esac
  case $order_shim_fixtures in
    *scripts/build-eeprom-guest.sh*) ;;
    *)
      echo "check_controls: order: run_shim_fixtures does not name scripts/build-eeprom-guest.sh" >&2
      return 1
      ;;
  esac
  echo "check_controls: order: ok"
}

# run_case NAME DIR EXPECTED_RC EXPECTED_STDOUT EXPECTED_STDERR: run check_order
# on DIR in a subshell so its exit does not end this control, and require the
# exact status and the exact output.
run_case() {
  run_case_name=$1
  run_case_dir=$2
  run_case_rc=$3
  run_case_stdout=$4
  run_case_stderr=$5
  run_case_got=0
  ( check_order "$run_case_dir" ) >"$selftest_work/$run_case_name.out" \
    2>"$selftest_work/$run_case_name.err" || run_case_got=$?
  if [ "$run_case_got" -ne "$run_case_rc" ]; then
    cat "$selftest_work/$run_case_name.out" >&2
    cat "$selftest_work/$run_case_name.err" >&2
    fail "order_self_test: $run_case_name" "expected exit $run_case_rc, got $run_case_got"
  fi
  if [ "$(cat "$selftest_work/$run_case_name.out")" != "$run_case_stdout" ]; then
    cat "$selftest_work/$run_case_name.out" >&2
    fail "order_self_test: $run_case_name" "stdout is not: $run_case_stdout"
  fi
  if [ "$(cat "$selftest_work/$run_case_name.err")" != "$run_case_stderr" ]; then
    cat "$selftest_work/$run_case_name.err" >&2
    fail "order_self_test: $run_case_name" "stderr is not: $run_case_stderr"
  fi
  echo "check_controls: order_self_test: $run_case_name: ok"
}

# order_case SOURCE NAME: a fresh copy of check.sh under $selftest_work/NAME.
order_case() {
  order_case_dir=$selftest_work/$2
  rm -rf "$order_case_dir"
  mkdir -p "$order_case_dir/scripts"
  cp "$1" "$order_case_dir/scripts/check.sh"
}

# check_order_self_test DIR: each planted mutation of DIR/scripts/check.sh fails
# the order check at its named message, and the unchanged copy passes.
check_order_self_test() {
  selftest_root=$1
  selftest_work=$work/order_self_test
  rm -rf "$selftest_work"
  mkdir -p "$selftest_work"
  selftest_source=$selftest_root/scripts/check.sh

  order_case "$selftest_source" drop_step
  grep -v '^step claims ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case drop_step "$order_case_dir" 1 '' \
    'check_controls: order: step list differs'

  order_case "$selftest_source" gut_claims
  awk '
    /^run_claims\(\) \{/ { print "run_claims() {"; print "  :"; print "}"; skip = 1; next }
    skip && /^\}/ { skip = 0; next }
    !skip { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case gut_claims "$order_case_dir" 1 '' \
    'check_controls: order: run_claims does not name scripts/check-claims.sh'

  order_case "$selftest_source" comment_claims
  awk '
    /^run_claims\(\) \{/ { print "run_claims() {"; print "  # scripts/check-claims.sh"; print "  :"; print "}"; skip = 1; next }
    skip && /^\}/ { skip = 0; next }
    !skip { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case comment_claims "$order_case_dir" 1 '' \
    'check_controls: order: run_claims does not name scripts/check-claims.sh'

  order_case "$selftest_source" swap_steps
  awk '
    $0 == "step claims run_claims" { held = $0; next }
    $0 == "step manifests run_manifests" { print; print held; next }
    { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case swap_steps "$order_case_dir" 1 '' \
    'check_controls: order: step list differs'

  order_case "$selftest_source" move_after_pins
  awk '
    /^step claims / { held = $0; next }
    { print }
    $0 == "step pins run_pins" && held != "" { print held; held = "" }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case move_after_pins "$order_case_dir" 1 '' \
    'check_controls: order: step list differs'

  order_case "$selftest_source" gut_manifests
  awk '
    /^run_manifests\(\) \{/ { print "run_manifests() {"; print "  :"; print "}"; skip = 1; next }
    skip && /^\}/ { skip = 0; next }
    !skip { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case gut_manifests "$order_case_dir" 1 '' \
    'check_controls: order: run_manifests does not name scripts/check-manifests.sh'

  order_case "$selftest_source" gut_shim_fixtures
  awk '
    /^run_shim_fixtures\(\) \{/ { print "run_shim_fixtures() {"; print "  :"; print "}"; skip = 1; next }
    skip && /^\}/ { skip = 0; next }
    !skip { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case gut_shim_fixtures "$order_case_dir" 1 '' \
    'check_controls: order: run_shim_fixtures does not name scripts/build-shim-image.sh'

  order_case "$selftest_source" change_shim_fixtures_command
  awk '
    $0 == "step shim-fixtures run_shim_fixtures" { print "step shim-fixtures true"; next }
    { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case change_shim_fixtures_command "$order_case_dir" 1 '' \
    'check_controls: order: step command differs: step shim-fixtures run_shim_fixtures'

  # The whole function is intact and the earlier body checks still pass; only
  # the EEPROM guest build line is gone, so the new body check must catch it on
  # its own (gut_shim_fixtures stops at the first missing script).
  order_case "$selftest_source" drop_eeprom_guest
  grep -v 'scripts/build-eeprom-guest.sh --root' "$selftest_source" \
    >"$order_case_dir/scripts/check.sh"
  run_case drop_eeprom_guest "$order_case_dir" 1 '' \
    'check_controls: order: run_shim_fixtures does not name scripts/build-eeprom-guest.sh'

  # The name stays; only the command changes. The ordered list still matches, so
  # only the command contract can catch a disabled gate.
  order_case "$selftest_source" change_ratchet_command
  awk '
    $0 == "step ratchet sh scripts/check-gate-ratchet.sh" { print "step ratchet true"; next }
    { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case change_ratchet_command "$order_case_dir" 1 '' \
    'check_controls: order: step command differs: step ratchet sh scripts/check-gate-ratchet.sh'

  order_case "$selftest_source" gut_version
  awk '
    /^run_version\(\) \{/ { print "run_version() {"; print "  :"; print "}"; skip = 1; next }
    skip && /^\}/ { skip = 0; next }
    !skip { print }
  ' "$selftest_source" >"$order_case_dir/scripts/check.sh"
  run_case gut_version "$order_case_dir" 1 '' \
    'check_controls: order: run_version does not name scripts/check-version.sh'

  order_case "$selftest_source" unchanged
  run_case unchanged "$order_case_dir" 0 'check_controls: order: ok' ''

  echo "check_controls: order_self_test: all cases passed"
}

case $mode in
  order)
    check_order "$repo"
    exit 0
    ;;
  order_self_test)
    check_order_self_test "$repo"
    exit 0
    ;;
  '') ;;
  *)
    echo "usage: check_controls.sh REPO_ROOT [order|order_self_test]" >&2
    exit 2
    ;;
esac

# 1. The machinery, run as written. A step whose first command fails must stop
# the run before its second command and before the next step.
sed -n '/^# --- step machinery/,/^# --- end of step machinery/p' "$repo/scripts/check.sh" >"$work/machinery.sh"
[ -s "$work/machinery.sh" ] || fail machinery_block "scripts/check.sh has no step machinery block"
{
  printf 'set -eu\n'
  cat "$work/machinery.sh"
  printf 'good() { echo good-ran; }\n'
  printf 'bad() { false; echo NOT-REACHED-IN-STEP; }\n'
  printf 'step first good\n'
  printf 'step second bad\n'
  printf 'echo NOT-REACHED-AFTER\n'
} >"$work/run.sh"
rc=0
sh "$work/run.sh" >"$work/out1" 2>"$work/err1" || rc=$?
[ "$rc" -ne 0 ] || fail mid_step_failure "a step that failed before its last command passed"
grep -q 'good-ran' "$work/out1" || fail mid_step_failure "the passing step did not run"
grep -q '^-- step first: ' "$work/out1" || fail mid_step_failure "no wall time for the passing step"
grep -q 'NOT-REACHED' "$work/out1" && fail mid_step_failure "a command ran after the failure"
grep -qx 'check: step second failed' "$work/err1" || fail mid_step_failure "no 'check: step second failed' in: $(cat "$work/err1")"
if grep -q 'check: step first failed' "$work/err1"; then
  fail mid_step_failure "the passing step was reported as failed"
fi
ok mid_step_failure

# 2. A tool that fails in the identities step fails the step; it never prints an
# empty identity and moves on. The real script runs in a tree of its own with a
# compiler stand-in that fails.
mkdir -p "$work/root/scripts" "$work/bin"
cp "$repo/scripts/check.sh" "$work/root/scripts/check.sh"
printf '#!/bin/sh\nexit 1\n' >"$work/bin/cc"
chmod +x "$work/bin/cc"
rc=0
PATH="$work/bin:$PATH" sh "$work/root/scripts/check.sh" >"$work/out2" 2>"$work/err2" || rc=$?
[ "$rc" -eq 1 ] || fail identities_tool_failure "expected exit 1, got $rc: $(cat "$work/out2")"
grep -qx 'check: step identities failed' "$work/err2" ||
  fail identities_tool_failure "no 'check: step identities failed' in: $(cat "$work/err2")"
if grep -q '^== step pins' "$work/out2"; then
  fail identities_tool_failure "the run went on past the failed identities step"
fi
ok identities_tool_failure

# 3. The version gate fails closed when the committed .info and CMake disagree.
# A copied tree is used, so the real checkout is never mutated; the unchanged
# copy passes first, then exactly one display_version is planted.
version_root=$work/version-root
mkdir -p "$version_root/scripts" "$version_root/frontend/libretro"
cp "$repo/scripts/check-version.sh" "$version_root/scripts/check-version.sh"
cp "$repo/CMakeLists.txt" "$version_root/CMakeLists.txt"
cp "$repo/frontend/libretro/lynxplosion_libretro.info" \
  "$version_root/frontend/libretro/lynxplosion_libretro.info"
version_rc=0
sh "$version_root/scripts/check-version.sh" --root "$version_root" \
  >"$work/version-ok.out" 2>"$work/version-ok.err" || version_rc=$?
[ "$version_rc" -eq 0 ] ||
  fail version_gate "the unchanged copied tree failed: $(cat "$work/version-ok.err")"
ok version_gate.clean

version_real=$(sed -n \
  's/^display_version[[:space:]]*=[[:space:]]*"\{0,1\}\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)"\{0,1\}[[:space:]]*$/\1/p' \
  "$version_root/frontend/libretro/lynxplosion_libretro.info" | head -n 1)
[ -n "$version_real" ] || fail version_gate "the copied .info has no display_version"
version_planted=0.0.0
[ "$version_planted" != "$version_real" ] || version_planted=0.0.1
sed "s/^display_version[[:space:]]*=.*/display_version = \"$version_planted\"/" \
  "$version_root/frontend/libretro/lynxplosion_libretro.info" >"$work/version-planted.info"
mv "$work/version-planted.info" \
  "$version_root/frontend/libretro/lynxplosion_libretro.info"
grep -qx "display_version = \"$version_planted\"" \
  "$version_root/frontend/libretro/lynxplosion_libretro.info" ||
  fail version_gate "the planted display_version did not change the file"
version_rc=0
sh "$version_root/scripts/check-version.sh" --root "$version_root" \
  >"$work/version-bad.out" 2>"$work/version-bad.err" || version_rc=$?
[ "$version_rc" -eq 1 ] ||
  fail version_gate "expected exit 1, got $version_rc: $(cat "$work/version-bad.err")"
grep -q 'check-version: version mismatch' "$work/version-bad.err" ||
  fail version_gate "no version-mismatch finding in: $(cat "$work/version-bad.err")"
ok version_gate.mismatch
