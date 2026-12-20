#!/bin/sh
# Negative controls for scripts/check-gate-ratchet.sh, run as
#   tests/gates/ratchet_controls.sh REPO_ROOT WORK
#
# Fault prevented: a ratchet that accepts a dropped inventory row or gate step,
# that compares the wrong range (the base directly instead of the merge base, or
# HEAD instead of the pull request's head), that fails open on a missing or
# malformed sha, or that misreads a deletion. Every case builds a temporary git
# repository under WORK from the real script, plants one direction, and asserts
# the exact exit code and messages. WORK is removed on success so no fixture
# object database reaches the artifacts scan, and kept on failure for diagnosis.
#
# This control never reaches the network: every repository is local and no
# remote is configured.
set -eu
LC_ALL=C
export LC_ALL

if [ "$#" -ne 2 ]; then
  printf 'usage: ratchet_controls.sh REPO_ROOT WORK\n' >&2
  exit 2
fi
repo=$(cd "$1" && pwd -P)
requested_work=$2

refuse_work() {
  printf 'ratchet_controls: refusing unsafe WORK %s: %s\n' "$requested_work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. The caller-supplied path must
# resolve to a scratch directory that is not the repository root, a checked
# directory, the home directory or the filesystem root, and must not be an
# ancestor of the repository. The parent must exist so aliases and symlinks
# cannot hide the real target.
case $requested_work in
  '' | / | . | .. | */ | *//* | ./* | ../* | */./* | */../* | */. | */..)
    refuse_work "path is empty, aliased, or contains traversal"
    ;;
esac
case $requested_work in
  /*) work_abs=$requested_work ;;
  *) work_abs=$(pwd -P)/$requested_work ;;
esac
work_parent=${work_abs%/*}
work_leaf=${work_abs##*/}
if [ -z "$work_parent" ] || [ -z "$work_leaf" ]; then
  refuse_work 'path has no final directory name'
fi
[ -d "$work_parent" ] || refuse_work 'parent directory does not exist'
canonical_parent=$(CDPATH='' cd -P "$work_parent" 2>/dev/null && pwd -P) ||
  refuse_work 'parent cannot be resolved'
work=$canonical_parent/$work_leaf
case $work/ in
  "$repo"/) refuse_work 'the repository root is not scratch' ;;
  "$repo"/docs/* | "$repo"/scripts/* | "$repo"/tests/inventory/*)
    refuse_work "path is inside a checked directory"
    ;;
esac
if [ -n "${HOME:-}" ] && [ "$work" = "$HOME" ]; then
  refuse_work 'the home directory is not scratch'
fi
case $repo/ in
  "$work"/*) refuse_work 'path is an ancestor of the repository' ;;
esac

rm -rf "$work"
mkdir -p "$work"
work=$(cd "$work" && pwd -P)
trap 'exit 1' INT TERM

ratchet=$repo/scripts/check-gate-ratchet.sh
if [ ! -f "$ratchet" ]; then
  printf 'ratchet_controls: the ratchet is missing: %s\n' "$ratchet" >&2
  exit 1
fi

fail() {
  printf 'ratchet_controls: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'ratchet_controls: %s: ok\n' "$1"
}

zeros40=0000000000000000000000000000000000000000

# commit_all DIR MESSAGE: stage every change (including deletions), commit with
# a fixed identity and print the new commit sha.
commit_all() {
  (
    cd "$1" &&
      git add -A &&
      git -c user.name=control -c user.email=control@example.com \
        -c commit.gpgsign=false commit -q -m "$2" &&
      git rev-parse HEAD
  )
}

# make_base DIR: a repository whose base commit has two inventory rows and two
# steps. Prints the base commit sha.
make_base() {
  base_dir=$1
  rm -rf "$base_dir"
  mkdir -p "$base_dir/tests/inventory" "$base_dir/scripts"
  git init -q -b main "$base_dir"
  printf 'a.one\ta\nb.two\tb\n' >"$base_dir/tests/inventory/fast.txt"
  printf 'step one x\nstep two y\n' >"$base_dir/scripts/check.sh"
  commit_all "$base_dir" base
}

# run_case NAME DIR BASE HEAD ALLOW: run the real ratchet from inside DIR and
# capture its exit status and output under WORK/NAME.{out,err}.
run_case() {
  run_rc=0
  (
    cd "$2" &&
      LYNX_RATCHET_BASE="$3" LYNX_RATCHET_HEAD="$4" LYNX_RATCHET_ALLOW="$5" \
        sh "$ratchet"
  ) >"$work/$1.out" 2>"$work/$1.err" || run_rc=$?
}

expect_rc() {
  [ "$2" -eq "$3" ] || fail "$1" "expected exit $3, got $2"
}
expect_line() { # CASE STREAM LINE
  grep -qxF -- "$3" "$work/$1.$2" || {
    cat "$work/$1.$2" >&2
    fail "$1" "missing $2 line: $3"
  }
}
expect_empty() { # CASE STREAM
  [ -s "$work/$1.$2" ] || return 0
  cat "$work/$1.$2" >&2
  fail "$1" "$2 is not empty"
}

# 1. A dropped inventory row is named and refused.
d=$work/drop_row
base=$(make_base "$d")
printf 'a.one\ta\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" drop-row)
run_case drop_row "$d" "$base" "$head" ""
expect_rc drop_row "$run_rc" 1
expect_empty drop_row out
expect_line drop_row err 'ratchet: tests/inventory/fast.txt: row missing at head: b.two'
expect_line drop_row err 'ratchet: 1 removal(s) at head; add the gate-change label to allow this'
ok drop_row

# 2. A dropped gate step is named and refused.
d=$work/drop_step
base=$(make_base "$d")
printf 'step one x\n' >"$d/scripts/check.sh"
head=$(commit_all "$d" drop-step)
run_case drop_step "$d" "$base" "$head" ""
expect_rc drop_step "$run_rc" 1
expect_empty drop_step out
expect_line drop_step err 'ratchet: scripts/check.sh: step missing at head: two'
expect_line drop_step err 'ratchet: 1 removal(s) at head; add the gate-change label to allow this'
ok drop_step

# 3. A rename reads as a removal of the old name.
d=$work/rename
make_base "$d" >/dev/null
printf 'a.one\ta\n' >"$d/tests/inventory/fast.txt"
base=$(commit_all "$d" one-row)
printf 'c.three\tc\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" renamed)
run_case rename "$d" "$base" "$head" ""
expect_rc rename "$run_rc" 1
expect_line rename err 'ratchet: tests/inventory/fast.txt: row missing at head: a.one'
expect_line rename err 'ratchet: 1 removal(s) at head; add the gate-change label to allow this'
ok rename

# 4. An added row passes.
d=$work/additions_pass
base=$(make_base "$d")
printf 'a.one\ta\nb.two\tb\nc.three\tc\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" added-row)
run_case additions_pass "$d" "$base" "$head" ""
expect_rc additions_pass "$run_rc" 0
expect_line additions_pass out 'ratchet: no removals at head'
expect_empty additions_pass err
ok additions_pass

# 5. Reordering the rows is not a removal.
d=$work/reorder_pass
base=$(make_base "$d")
printf 'b.two\tb\na.one\ta\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" reordered)
run_case reorder_pass "$d" "$base" "$head" ""
expect_rc reorder_pass "$run_rc" 0
expect_line reorder_pass out 'ratchet: no removals at head'
expect_empty reorder_pass err
ok reorder_pass

# 6. The gate-change label turns a removal into a visible allowance.
d=$work/labelled_pass
base=$(make_base "$d")
printf 'a.one\ta\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" drop-row)
run_case labelled_pass "$d" "$base" "$head" true
expect_rc labelled_pass "$run_rc" 0
expect_line labelled_pass out 'ratchet: gate-change label: 1 removal(s) allowed'
ok labelled_pass

# 7. With no base commit the ratchet skips visibly and passes.
d=$work/no_base_skip
make_base "$d" >/dev/null
no_base_rc=0
(
  cd "$d" &&
    env -u LYNX_RATCHET_BASE -u LYNX_RATCHET_HEAD sh "$ratchet"
) >"$work/no_base_skip.out" 2>"$work/no_base_skip.err" || no_base_rc=$?
expect_rc no_base_skip "$no_base_rc" 0
expect_line no_base_skip out 'ratchet: no base commit; skipped (pull-request only)'
expect_empty no_base_skip err
ok no_base_skip

# 8. An absent base sha fails closed with exit 2, naming the sha.
d=$work/bad_sha
base=$(make_base "$d")
run_case bad_sha "$d" "$zeros40" "$base" ""
expect_rc bad_sha "$run_rc" 2
expect_line bad_sha err \
  'ratchet: base commit 0000000000000000000000000000000000000000 is not present; fetch the pull-request base and head'
ok bad_sha

# 9. A row added to the base after the fork is outside the compared range: the
# merge base is the fork point, so it is not a removal at head.
d=$work/base_only_addition
fork=$(make_base "$d")
git -C "$d" checkout -q -b pr
printf 'a.one\ta\nb.two\tb\nc.three\tc\n' >"$d/tests/inventory/fast.txt"
head=$(commit_all "$d" pr-adds-row)
git -C "$d" checkout -q main
printf 'a.one\ta\nb.two\tb\nd.four\td\n' >"$d/tests/inventory/fast.txt"
advanced_base=$(commit_all "$d" base-adds-row)
run_case base_only_addition "$d" "$advanced_base" "$head" ""
expect_rc base_only_addition "$run_rc" 0
expect_line base_only_addition out 'ratchet: no removals at head'
expect_empty base_only_addition err
[ "$(git -C "$d" merge-base "$advanced_base" "$head")" = "$fork" ] ||
  fail base_only_addition "the fixture merge base is not the fork point"
ok base_only_addition

# 10. A deleted inventory at head fails closed: every base row is a removal.
d=$work/deleted_inventory
base=$(make_base "$d")
rm "$d/tests/inventory/fast.txt"
head=$(commit_all "$d" delete-inventory)
run_case deleted_inventory "$d" "$base" "$head" ""
expect_rc deleted_inventory "$run_rc" 1
expect_line deleted_inventory err 'ratchet: tests/inventory/fast.txt: row missing at head: a.one'
expect_line deleted_inventory err 'ratchet: tests/inventory/fast.txt: row missing at head: b.two'
expect_line deleted_inventory err 'ratchet: 2 removal(s) at head; add the gate-change label to allow this'
ok deleted_inventory

# 11. A deleted check.sh at head fails closed: every base step is a removal.
d=$work/deleted_check
base=$(make_base "$d")
rm "$d/scripts/check.sh"
head=$(commit_all "$d" delete-check)
run_case deleted_check "$d" "$base" "$head" ""
expect_rc deleted_check "$run_rc" 1
expect_line deleted_check err 'ratchet: scripts/check.sh: step missing at head: one'
expect_line deleted_check err 'ratchet: scripts/check.sh: step missing at head: two'
expect_line deleted_check err 'ratchet: 2 removal(s) at head; add the gate-change label to allow this'
ok deleted_check

printf 'ratchet_controls: all cases passed\n'
rm -rf "$work"
