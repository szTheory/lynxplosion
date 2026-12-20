#!/bin/sh
# Planted controls for scripts/release-dry-run.sh, run as
#   tests/gates/release_dry_run_controls.sh REPO_ROOT WORK
#
# Fault prevented: a dry run that archives a dirty tree, archives a commit other
# than HEAD, proceeds without the platform gate, adds a forbidden member, or
# reports members that do not equal git ls-tree. A synthetic repository under
# WORK, a stub gate that records each call and a local test identity exercise
# every refusal; the positive case asserts the archive, SOURCE-COMMIT, the
# SHA-256 sidecar and the exact member list. No network and no upload path is
# used. WORK is removed on success and preserved on failure.
set -eu

if [ "$#" -ne 2 ]; then
  printf 'usage: release_dry_run_controls.sh REPO_ROOT WORK\n' >&2
  exit 2
fi

project=$(cd "$1" && pwd -P)
work=$2

refuse_work() {
  printf 'release_dry_run_controls: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. The caller-supplied path must
# resolve to a scratch directory that is not the project root, a checked
# directory, the home directory or the filesystem root, and must not be an
# ancestor of the project. The parent must exist so aliases and symlinks cannot
# hide the real target.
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
  "$project"/) refuse_work "the project root is not scratch" ;;
  "$project"/docs/* | "$project"/scripts/* | "$project"/tests/inventory/*)
    refuse_work "path is inside a checked directory"
    ;;
esac
if [ -n "${HOME:-}" ] && [ "$work" = "$HOME" ]; then
  refuse_work "the home directory is not scratch"
fi
case $project/ in
  "$work"/*) refuse_work "path is an ancestor of the project" ;;
esac

rm -rf "$work"
mkdir -p "$work"
work=$(cd "$work" && pwd -P)

real=$project/scripts/release-dry-run.sh
if [ ! -f "$real" ]; then
  printf 'release_dry_run_controls: the dry run is missing: %s\n' "$real" >&2
  exit 1
fi

trap 'exit 1' INT TERM

fail() {
  printf 'release_dry_run_controls: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'release_dry_run_controls: %s: ok\n' "$1"
}

ctrl=$work/repo
mkdir -p "$ctrl"
git -C "$ctrl" init -q
git -C "$ctrl" config user.name 'Lynxplosion release control'
git -C "$ctrl" config user.email 'release-control'
printf '# Control tree\n' >"$ctrl/README.md"
printf 'Apache-2.0 control fixture\n' >"$ctrl/LICENSE"
printf '# Third-party notices control fixture\n' >"$ctrl/THIRD-PARTY-NOTICES.md"
git -C "$ctrl" add README.md LICENSE THIRD-PARTY-NOTICES.md
git -C "$ctrl" -c commit.gpgsign=false commit -q -m 'control tree'
sha=$(git -C "$ctrl" rev-parse HEAD)

# The stub gate records its one argument and fails only when told to.
stub=$work/gate.sh
cat >"$stub" <<'STUB'
#!/bin/sh
dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
printf '%s\n' "$1" >>"$dir/gate-calls"
mode=$(cat "$dir/gate-mode")
case $mode in
  fail) exit 1 ;;
esac
exit 0
STUB
chmod +x "$stub"
printf 'pass\n' >"$work/gate-mode"

count_calls() {
  if [ -f "$work/gate-calls" ]; then
    wc -l <"$work/gate-calls" | tr -d ' '
  else
    printf '0'
  fi
}

run_expect_pass() {
  label=$1
  outdir=$2
  if (cd "$ctrl" && LYNX_PLATFORM_GATE="$stub" sh "$real" "$outdir" \
    >"$work/$label.log" 2>&1); then
    return 0
  fi
  fail "$label" "the dry run refused a clean tree: $(cat "$work/$label.log")"
}

run_expect_fail() {
  label=$1
  outdir=$2
  expect=$3
  if (cd "$ctrl" && LYNX_PLATFORM_GATE="$stub" sh "$real" "$outdir" \
    >"$work/$label.log" 2>&1); then
    fail "$label" "the dry run accepted a refused condition"
  fi
  if ! grep -Fq -- "$expect" "$work/$label.log"; then
    fail "$label" "expected '$expect'; got: $(cat "$work/$label.log")"
  fi
  ok "$label"
}

assert_no_archive() {
  label=$1
  outdir=$2
  [ ! -e "$outdir/lynxplosion-src-$sha.tar.gz" ] ||
    fail "$label" "an archive was written"
  [ ! -e "$outdir/SOURCE-COMMIT" ] ||
    fail "$label" "SOURCE-COMMIT was written"
  [ ! -e "$outdir/lynxplosion-src-$sha.tar.gz.sha256" ] ||
    fail "$label" "a SHA-256 sidecar was written"
}

# Positive: one archive, one gate call, exact file members and identity.
out_pass=$work/out-pass
mkdir -p "$out_pass"
rm -f "$work/gate-calls"
run_expect_pass positive "$out_pass"
archive=$out_pass/lynxplosion-src-$sha.tar.gz
[ -f "$archive" ] || fail positive "the archive is missing"
[ "$(cat "$out_pass/SOURCE-COMMIT")" = "$sha" ] ||
  fail positive "SOURCE-COMMIT does not hold the full SHA"
[ "$(count_calls)" -eq 1 ] ||
  fail positive "the gate was called $(count_calls) times, want 1"
grep -qx -- "$sha" "$work/gate-calls" ||
  fail positive "the stub gate did not receive the full SHA"
tar -tzf "$archive" | grep -v '/$' | LC_ALL=C sort >"$work/archive-members"
git -C "$ctrl" ls-tree -r --name-only "$sha" | sed 's|^|lynxplosion/|' |
  LC_ALL=C sort >"$work/tree-members"
cmp -s "$work/archive-members" "$work/tree-members" ||
  fail positive "archive members differ from git ls-tree"
for required in LICENSE THIRD-PARTY-NOTICES.md README.md; do
  grep -qx "lynxplosion/$required" "$work/archive-members" ||
    fail positive "the archive is missing $required"
done
sidecar_sha=$(awk '{print $1}' "$archive.sha256")
if command -v sha256sum >/dev/null 2>&1; then
  actual_sha=$(sha256sum "$archive")
else
  actual_sha=$(shasum -a 256 "$archive")
fi
[ "$sidecar_sha" = "${actual_sha%% *}" ] ||
  fail positive "the SHA-256 sidecar does not match the archive"
ok positive

# Offline mode must never call the platform gate. Point LYNX_PLATFORM_GATE at a
# sentinel that records each call and fails, then assert the run passes and the
# sentinel was never invoked. Both the flag and the environment variable select
# the offline mode.
sentinel=$work/gate-sentinel.sh
cat >"$sentinel" <<'SENTINEL'
#!/bin/sh
dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
printf '%s\n' "$1" >>"$dir/gate-sentinel-calls"
exit 1
SENTINEL
chmod +x "$sentinel"

out_offline_flag=$work/out-offline-flag
mkdir -p "$out_offline_flag"
rm -f "$work/gate-sentinel-calls"
if ! (cd "$ctrl" && LYNX_PLATFORM_GATE="$sentinel" sh "$real" --offline "$out_offline_flag" \
  >"$work/offline-flag.log" 2>&1); then
  fail offline-flag "the dry run refused a clean tree in offline mode: $(cat "$work/offline-flag.log")"
fi
[ ! -e "$work/gate-sentinel-calls" ] ||
  fail offline-flag "offline mode invoked the platform gate"
[ -f "$out_offline_flag/lynxplosion-src-$sha.tar.gz" ] ||
  fail offline-flag "the offline archive is missing"
ok offline-flag

out_offline_env=$work/out-offline-env
mkdir -p "$out_offline_env"
rm -f "$work/gate-sentinel-calls"
if ! (cd "$ctrl" && LYNX_RELEASE_OFFLINE=1 LYNX_PLATFORM_GATE="$sentinel" \
  sh "$real" "$out_offline_env" >"$work/offline-env.log" 2>&1); then
  fail offline-env "the dry run refused a clean tree with LYNX_RELEASE_OFFLINE=1: $(cat "$work/offline-env.log")"
fi
[ ! -e "$work/gate-sentinel-calls" ] ||
  fail offline-env "LYNX_RELEASE_OFFLINE=1 invoked the platform gate"
[ -f "$out_offline_env/lynxplosion-src-$sha.tar.gz" ] ||
  fail offline-env "the offline-env archive is missing"
ok offline-env

# A modified tracked file is refused before the gate is called again.
printf 'dirty\n' >>"$ctrl/README.md"
out_dirty=$work/out-dirty
mkdir -p "$out_dirty"
run_expect_fail dirty "$out_dirty" 'the working tree is not clean'
assert_no_archive dirty "$out_dirty"
[ "$(count_calls)" -eq 1 ] ||
  fail dirty "the gate was called for a dirty tree"
git -C "$ctrl" checkout -q -- README.md

# A failing platform gate is refused before any archive is written.
printf 'fail\n' >"$work/gate-mode"
out_gate=$work/out-gate
mkdir -p "$out_gate"
rm -f "$work/gate-calls"
run_expect_fail gate "$out_gate" 'the platform gate refused'
assert_no_archive gate "$out_gate"
[ "$(count_calls)" -eq 1 ] ||
  fail gate "the gate was called $(count_calls) times, want exactly 1"
printf 'pass\n' >"$work/gate-mode"

# A tracked build/ member is refused at the member policy.
mkdir -p "$ctrl/build"
printf 'not for release\n' >"$ctrl/build/forbidden.txt"
git -C "$ctrl" add build/forbidden.txt
git -C "$ctrl" -c commit.gpgsign=false commit -q -m 'track a forbidden member'
sha=$(git -C "$ctrl" rev-parse HEAD)
out_forbidden=$work/out-forbidden
mkdir -p "$out_forbidden"
run_expect_fail forbidden "$out_forbidden" 'forbidden archive member'
assert_no_archive forbidden "$out_forbidden"

printf 'release_dry_run_controls: all planted controls failed at their named assertions\n'
rm -rf "$work"
