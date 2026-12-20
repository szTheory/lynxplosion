#!/bin/sh
# Planted controls for scripts/check-platform-gate.sh, run as
#   tests/gates/platform_gate_control.sh REPO_ROOT WORK
#
# Fault prevented: a release gate that accepts a run whose Windows job was
# skipped or failed, accepts when no successful run exists, ignores an older
# complete run because a newer one was skipped, treats an unreadable gh as a
# pass, or accepts a commit that is not on origin/main. A local bare origin, a
# working repository and a fake gh prepended on PATH exercise every direction
# offline. The release gate itself is unchanged: the fake exists only in this
# control's PATH, never as a production bypass. WORK is removed on success so no
# fixture object database reaches the artifact scan.
set -eu

if [ "$#" -ne 2 ]; then
  printf 'usage: platform_gate_control.sh REPO_ROOT WORK\n' >&2
  exit 2
fi

repo=$(cd "$1" && pwd -P)
work=$2

refuse_work() {
  printf 'platform_gate_control: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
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

gate=$repo/scripts/check-platform-gate.sh
if [ ! -f "$gate" ]; then
  printf 'platform_gate_control: the platform gate is missing: %s\n' "$gate" >&2
  exit 1
fi

fail() {
  printf 'platform_gate_control: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'platform_gate_control: %s: ok\n' "$1"
}

# A bare origin plus a working repository: no network is used. The gate's own
# fetch reads the local origin.
origin=$work/origin.git
fixture=$work/repo
git init -q --bare "$origin"
git init -q -b main "$fixture"
git -C "$fixture" remote add origin "$origin"
printf '# platform gate control\n' >"$fixture/README"
git -C "$fixture" add README
git -C "$fixture" -c user.name=control -c user.email=control@example.com \
  -c commit.gpgsign=false commit -q -m fixture
git -C "$fixture" push -q origin main
sha=$(git -C "$fixture" rev-parse HEAD)

# The fake gh derives its fixture root from its own location, logs every argv
# line, and emits the bare run ids and name<TAB>conclusion lines that the gate's
# --jq expressions would produce. Its mode file and fixture files live directly
# under WORK, one level above the bin directory it sits in.
mkdir -p "$work/bin"
cat >"$work/bin/gh" <<'SHIM'
#!/bin/sh
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd -P)
printf '%s\n' "$*" >>"$root/gh-calls"
mode=ok
if [ -f "$root/gh-mode" ]; then
  mode=$(cat "$root/gh-mode")
fi
case $mode in
  fail) exit 1 ;;
esac
case "$*" in
  *"/actions/workflows/"*)
    cat "$root/runs.txt"
    exit 0
    ;;
esac
for arg in "$@"; do
  case $arg in
    *"/actions/runs/"*)
      rest=${arg#*/actions/runs/}
      run_id=${rest%%/*}
      cat "$root/jobs-$run_id.txt"
      exit 0
      ;;
  esac
done
exit 0
SHIM
chmod +x "$work/bin/gh"

# run_case CASE SHA EXPECTED_RC EXPECTED_TEXT: run the gate inside the fixture
# repository with the fake gh first on PATH, then require the exact status and a
# message substring. The gate appends advice to several lines, so the assertion
# is a substring, never string equality.
run_case() {
  label=$1
  case_sha=$2
  expect_rc=$3
  expect_text=$4
  rc=0
  (cd "$fixture" && PATH="$work/bin:$PATH" LYNX_GITHUB_REPO=control/repo \
    sh "$gate" "$case_sha") >"$work/$label.log" 2>&1 || rc=$?
  if [ "$rc" -ne "$expect_rc" ]; then
    cat "$work/$label.log" >&2
    fail "$label" "expected exit $expect_rc, got $rc"
  fi
  if ! grep -Fq -- "$expect_text" "$work/$label.log"; then
    cat "$work/$label.log" >&2
    fail "$label" "output does not contain: $expect_text"
  fi
  ok "$label"
}

printf 'ok\n' >"$work/gh-mode"
printf '100\n' >"$work/runs.txt"
printf 'macos\tsuccess\nwindows\tsuccess\n' >"$work/jobs-100.txt"
rm -f "$work/gh-calls"
run_case both_green "$sha" 0 "platform gate: $sha passed macOS and Windows in run 100"
grep -Fq -- "actions/workflows/platforms.yml/runs?head_sha=$sha" "$work/gh-calls" ||
  fail both_green "the runs endpoint was not requested"
grep -Fq -- 'actions/runs/100/jobs' "$work/gh-calls" ||
  fail both_green "the jobs endpoint was not requested"
ok shim_endpoints

printf 'macos\tsuccess\nwindows\tskipped\n' >"$work/jobs-100.txt"
run_case windows_skipped "$sha" 1 \
  "platform gate: no successful run of platforms.yml has both platform jobs green for $sha"

printf 'macos\tsuccess\nwindows\tfailure\n' >"$work/jobs-100.txt"
run_case windows_failed "$sha" 1 \
  "platform gate: no successful run of platforms.yml has both platform jobs green for $sha"

: >"$work/runs.txt"
run_case no_runs "$sha" 1 "platform gate: no successful Platform gate run for $sha"

printf '200\n100\n' >"$work/runs.txt"
printf 'macos\tsuccess\nwindows\tskipped\n' >"$work/jobs-200.txt"
printf 'macos\tsuccess\nwindows\tsuccess\n' >"$work/jobs-100.txt"
run_case newest_skipped_older_complete "$sha" 0 \
  "platform gate: $sha passed macOS and Windows in run 100"

printf 'fail\n' >"$work/gh-mode"
run_case gh_failure "$sha" 1 'platform gate: the Platform gate runs could not be read'
printf 'ok\n' >"$work/gh-mode"

# A commit that was never pushed to origin main is refused before any gh call.
git -C "$fixture" checkout -q -b side
printf 'side\n' >>"$fixture/README"
git -C "$fixture" add README
git -C "$fixture" -c user.name=control -c user.email=control@example.com \
  -c commit.gpgsign=false commit -q -m side
side_sha=$(git -C "$fixture" rev-parse HEAD)
run_case not_on_main "$side_sha" 1 "$side_sha is not on origin/main"

printf 'platform_gate_control: all cases passed\n'
rm -rf "$work"
