#!/bin/sh
# Pull-request-only inventory and step ratchet: the coverage a pull request had
# at its base cannot disappear at its head without a visible allowance.
#
#   sh scripts/check-gate-ratchet.sh
#
# Inputs (all optional, from the environment):
#   LYNX_RATCHET_BASE   the pull request's base commit (github.event.pull_request.base.sha)
#   LYNX_RATCHET_HEAD   the pull request's head commit (github.event.pull_request.head.sha)
#   LYNX_RATCHET_ALLOW  "true" or "1" when the gate-change label is present
#
# With no base commit the ratchet prints a visible skip and exits 0, so a local
# run and a push event are unaffected. With a base and a head it compares the
# name sets of tests/inventory/fast.txt rows and scripts/check.sh `step NAME`
# lines from `git merge-base BASE HEAD` to HEAD. Only names present at the merge
# base and absent at head are removals: additions pass, a rename reads as a
# removal, reordering is immune, and an entry added to the base after the fork
# is not compared. A deleted file at head contributes no head names, so every
# base entry is a removal (fail closed).
#
# Fault prevented: a pull request that deletes coverage or a gate step while the
# required check stays green, and a ratchet that silently compares the wrong
# range (HEAD is the synthetic merge commit on pull_request).
#
# Exit status: 0 clean or allowed, 1 removals without the label, 2 usage or
# range error (a missing or malformed sha never falls back to HEAD).
set -eu
LC_ALL=C
export LC_ALL

base=${LYNX_RATCHET_BASE:-}
head=${LYNX_RATCHET_HEAD:-}
allow=${LYNX_RATCHET_ALLOW:-false}

if [ -z "$base" ]; then
  printf 'ratchet: no base commit; skipped (pull-request only)\n'
  exit 0
fi

if [ -z "$head" ]; then
  printf 'ratchet: head commit is missing; set LYNX_RATCHET_HEAD\n' >&2
  exit 2
fi

# A full, lower-case 40-digit commit hash and nothing else. A short, upper-case
# or option-like value is refused by name rather than passed to git.
require_sha() {
  require_label=$1
  require_sha=$2
  case $require_sha in
    *[!0-9a-f]*)
      printf 'ratchet: not a full commit hash: %s\n' "$require_sha" >&2
      exit 2
      ;;
  esac
  if [ "${#require_sha}" -ne 40 ]; then
    printf 'ratchet: not a full commit hash: %s\n' "$require_sha" >&2
    exit 2
  fi
  if ! git cat-file -e "$require_sha^{commit}" 2>/dev/null; then
    printf 'ratchet: %s commit %s is not present; fetch the pull-request base and head\n' \
      "$require_label" "$require_sha" >&2
    exit 2
  fi
}

require_sha base "$base"
require_sha head "$head"

if ! merge=$(git merge-base "$base" "$head" 2>/dev/null); then
  printf 'ratchet: %s and %s have no common ancestor\n' "$base" "$head" >&2
  exit 2
fi

# rows_at REV: the first tab-separated field of every non-comment, non-empty
# tests/inventory/fast.txt row at REV; nothing when the path is absent. A git
# read failure returns 2: an unreadable base must never look like an empty set
# (which would report no removals and pass).
rows_at() {
  if git cat-file -e "$1:tests/inventory/fast.txt" 2>/dev/null; then
    rows_out=$(git show "$1:tests/inventory/fast.txt") || {
      printf 'ratchet: could not read %s:tests/inventory/fast.txt\n' "$1" >&2
      return 2
    }
    printf '%s\n' "$rows_out" |
      awk -F '\t' '!/^#/ && NF > 0 { print $1 }'
  fi
}

# steps_at REV: the NAME of every `step NAME` line of scripts/check.sh at REV;
# nothing when the path is absent. A git read failure returns 2 (fail closed).
steps_at() {
  if git cat-file -e "$1:scripts/check.sh" 2>/dev/null; then
    steps_out=$(git show "$1:scripts/check.sh") || {
      printf 'ratchet: could not read %s:scripts/check.sh\n' "$1" >&2
      return 2
    }
    printf '%s\n' "$steps_out" |
      awk '$1 == "step" { print $2 }'
  fi
}

work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-ratchet.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM

rows_at "$merge" >"$work/base-rows" || exit 2
rows_at "$head" >"$work/head-rows" || exit 2
steps_at "$merge" >"$work/base-steps" || exit 2
steps_at "$head" >"$work/head-steps" || exit 2
LC_ALL=C sort -u "$work/base-rows" -o "$work/base-rows"
LC_ALL=C sort -u "$work/head-rows" -o "$work/head-rows"
LC_ALL=C sort -u "$work/base-steps" -o "$work/base-steps"
LC_ALL=C sort -u "$work/head-steps" -o "$work/head-steps"

LC_ALL=C comm -23 "$work/base-rows" "$work/head-rows" >"$work/missing-rows"
LC_ALL=C comm -23 "$work/base-steps" "$work/head-steps" >"$work/missing-steps"

row_count=$(wc -l <"$work/missing-rows" | tr -d ' ')
step_count=$(wc -l <"$work/missing-steps" | tr -d ' ')
total=$((row_count + step_count))

while IFS= read -r name; do
  printf 'ratchet: tests/inventory/fast.txt: row missing at head: %s\n' "$name" >&2
done <"$work/missing-rows"
while IFS= read -r name; do
  printf 'ratchet: scripts/check.sh: step missing at head: %s\n' "$name" >&2
done <"$work/missing-steps"

if [ "$total" -eq 0 ]; then
  printf 'ratchet: no removals at head\n'
  exit 0
fi

case $allow in
  true | 1)
    printf 'ratchet: gate-change label: %s removal(s) allowed\n' "$total"
    exit 0
    ;;
esac

printf 'ratchet: %s removal(s) at head; add the gate-change label to allow this\n' "$total" >&2
exit 1
