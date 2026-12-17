#!/bin/sh
# Release preflight: a release must not depend on a Linux-only CI pass.
#
# Refuses unless the exact commit has a successful Platform gate run
# (.github/workflows/platforms.yml) on main in which both the macOS and Windows
# jobs succeeded. A run that skipped a platform job is not proof, and a
# pull-request "check" run never counts.
#
# Run this before publishing any release, from the commit being published.
set -eu

repo=${LYNX_GITHUB_REPO:-szTheory/lynxplosion}
workflow=platforms.yml

usage() {
  printf 'usage: sh scripts/check-platform-gate.sh [COMMIT]\n' >&2
  exit 2
}

die() {
  printf 'platform gate: %s\n' "$*" >&2
  exit 1
}

[ "$#" -le 1 ] || usage
sha=${1:-}
if [ -z "$sha" ]; then
  sha=$(git rev-parse HEAD) || die 'no commit to check'
fi
case $sha in
  *[!0-9a-f]*) die "not a full commit hash: $sha" ;;
esac
if [ "${#sha}" -ne 40 ]; then
  die "not a full commit hash: $sha"
fi
command -v gh >/dev/null 2>&1 || die 'the GitHub CLI (gh) is required'

if ! git fetch --quiet origin main 2>/dev/null; then
  die 'could not fetch origin/main'
fi
if ! git merge-base --is-ancestor "$sha" origin/main 2>/dev/null; then
  die "$sha is not on origin/main (a shallow clone cannot verify ancestry; fetch full history)"
fi

# No branch filter: a run at this exact commit proves this exact tree, whether
# it came from the nightly on main or a dispatch for the commit. Filtering on
# branch main would miss a dispatched release commit and any intermediate
# commit the nightly skipped. Ancestry above still bounds it to main's history.
run_ids=$(gh api --hostname github.com --paginate \
  "repos/$repo/actions/workflows/$workflow/runs?head_sha=$sha&status=success&per_page=100" \
  --jq '.workflow_runs[].id' 2>/dev/null) ||
  die 'the Platform gate runs could not be read (is gh authenticated?)'
if [ -z "$run_ids" ]; then
  die "no successful Platform gate run for $sha; dispatch $workflow and wait for it"
fi

# A later no-op run at the same commit succeeds with the platform jobs skipped,
# so every successful run for the commit is examined, newest first, and the
# first one that actually ran both platforms is the proof.
last_jobs=
for run_id in $run_ids; do
  jobs=$(gh api --hostname github.com "repos/$repo/actions/runs/$run_id/jobs?per_page=100" \
    --jq '.jobs[] | "\(.name)\t\(.conclusion)"' 2>/dev/null) ||
    die "the jobs of run $run_id could not be read"
  last_jobs=$jobs
  complete=1
  for platform in macos windows; do
    if ! printf '%s\n' "$jobs" |
      awk -F '\t' -v want="$platform" '$1 == want && $2 == "success" { found = 1 } END { exit found ? 0 : 1 }'; then
      complete=0
    fi
  done
  if [ "$complete" -eq 1 ]; then
    printf 'platform gate: %s passed macOS and Windows in run %s\n' "$sha" "$run_id"
    exit 0
  fi
done

printf 'platform gate: no successful run of %s has both platform jobs green for %s\n' \
  "$workflow" "$sha" >&2
printf '%s\n' "$last_jobs" | sed 's/^/platform gate:   /' >&2
exit 1
