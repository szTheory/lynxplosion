#!/bin/sh
# Planted controls for scripts/check-public-tree.sh, run as
#   tests/gates/public_tree_control.sh REPO_ROOT WORK
#
# Fault prevented: a privacy gate that sees a private workspace segment only at
# the repository top level, only as a directory, or only in lower case, and a
# history scan that dies with an opaque git fatal when the published exclusion
# ref is absent. Each case builds a temporary git repository under WORK and
# requires the exact exit code and message. WORK is removed on success so no
# fixture object database reaches the artifact scan.
set -eu

if [ "$#" -ne 2 ]; then
  printf 'usage: public_tree_control.sh REPO_ROOT WORK\n' >&2
  exit 2
fi

repo=$(cd "$1" && pwd -P)
work=$2

refuse_work() {
  printf 'public_tree_control: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. The caller-supplied path must
# resolve to a scratch directory that is not the repository root, a checked
# directory, the home directory or the filesystem root, and must not be an
# ancestor of the repository. The parent must exist so aliases and symlinks
# cannot hide the real target.
case $work in
  '' | / | . | .. | */ | *//* | ./* | ../* | */./* | */../* | */. | */..)
    refuse_work 'path is empty, aliased, or contains traversal'
    ;;
esac
case $work in
  /*) work_abs=$work ;;
  *) work_abs=$(pwd -P)/$work ;;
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
    refuse_work 'path is inside a checked directory'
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

gate=$repo/scripts/check-public-tree.sh
if [ ! -f "$gate" ]; then
  printf 'public_tree_control: the privacy gate is missing: %s\n' "$gate" >&2
  exit 1
fi

fail() {
  printf 'public_tree_control: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'public_tree_control: %s: ok\n' "$1"
}

# make_repo DIR PATH...: a one-commit repository holding each fixture file.
make_repo() {
  dir=$1
  shift
  rm -rf "$dir"
  git init -q -b main "$dir"
  for path in "$@"; do
    case $path in
      */*) mkdir -p "$dir/${path%/*}" ;;
    esac
    printf 'control fixture\n' >"$dir/$path"
  done
  git -C "$dir" add -A
  git -C "$dir" -c user.name=control -c user.email=control@example.com \
    -c commit.gpgsign=false commit -q -m fixture
}

# run_gate CASE DIR EXPECTED_RC EXPECTED_MESSAGE ARGS...: run the gate inside
# DIR in a subshell so its exit does not end this control, then require the
# exact status and (when given) a message substring.
run_gate() {
  label=$1
  dir=$2
  expect_rc=$3
  expect_msg=$4
  shift 4
  rc=0
  (cd "$dir" && sh "$gate" "$@") >"$work/$label.log" 2>&1 || rc=$?
  if [ "$rc" -ne "$expect_rc" ]; then
    cat "$work/$label.log" >&2
    fail "$label" "expected exit $expect_rc, got $rc"
  fi
  if [ -n "$expect_msg" ]; then
    if ! grep -Fq -- "$expect_msg" "$work/$label.log"; then
      cat "$work/$label.log" >&2
      fail "$label" "output does not contain: $expect_msg"
    fi
  elif [ -s "$work/$label.log" ]; then
    cat "$work/$label.log" >&2
    fail "$label" "expected no output"
  fi
  ok "$label"
}

# run_gate_names LABEL DIR EXPECTED_RC EXPECTED_MESSAGE NAME...: feed raw
# NUL-separated path names to the gate's test-only predicate mode, which applies
# the same segment check the history scan uses. This exercises the detection
# path without weakening the published-ref requirement of --history.
run_gate_names() {
  label=$1
  dir=$2
  expect_rc=$3
  expect_msg=$4
  shift 4
  rc=0
  (cd "$dir" && printf '%s\0' "$@" | sh "$gate" --names) >"$work/$label.log" 2>&1 || rc=$?
  if [ "$rc" -ne "$expect_rc" ]; then
    cat "$work/$label.log" >&2
    fail "$label" "expected exit $expect_rc, got $rc"
  fi
  if [ -n "$expect_msg" ]; then
    if ! grep -Fq -- "$expect_msg" "$work/$label.log"; then
      cat "$work/$label.log" >&2
      fail "$label" "output does not contain: $expect_msg"
    fi
  elif [ -s "$work/$label.log" ]; then
    cat "$work/$label.log" >&2
    fail "$label" "expected no output"
  fi
  ok "$label"
}

private_index='public-tree: private workspace path in the public index'
private_path='public-tree: private workspace path'
missing_ref='public-tree: published exclusion ref a6d86f5fd73042a9f35e72eb9b44e83891ebbcc7 is missing; refusing to scan history'

t=$work/repo

# The near misses stay public: no segment is named .planning, .local or .gsd.
make_repo "$t" docs/planning.md src/.planning2/x notes/local.md
run_gate clean_index "$t" 0 '' --index

make_repo "$t" .planning/x
run_gate root_planning "$t" 1 "$private_index" --index

make_repo "$t" a/.planning/y
run_gate nested_planning "$t" 1 "$private_index" --index

make_repo "$t" deep/x/.local/z
run_gate nested_local "$t" 1 "$private_index" --index

make_repo "$t" sub/.GSD/up
run_gate nested_gsd_icase "$t" 1 "$private_index" --index

make_repo "$t" .local
run_gate file_local "$t" 1 "$private_index" --index

# A repository without the published ancestry must refuse by name, not die
# with an opaque git fatal.
make_repo "$t" README
run_gate missing_published_ref "$t" 1 "$missing_ref" --history HEAD

# The history scan applies the segment check to raw NUL-separated names, so a
# non-ASCII private path (which git would C-quote) is still refused. The
# near-miss public path is not a segment and stays public.
run_gate_names names_private_nonascii "$t" 1 "$private_path" '.planning/café.md'
run_gate_names names_public_near_miss "$t" 0 '' 'docs/planning.md'

printf 'public_tree_control: all cases passed\n'
rm -rf "$work"
