#!/bin/sh
# The one shared compatibility ladder, checked by name and order.
#
#   sh scripts/check-ladder.sh [--root DIR]
#
# DIR defaults to the repository root. fixtures/compat/ladder.txt must hold
# exactly these eight rungs, in this order:
#
#   refused(reason)
#   admitted
#   video
#   changing
#   audio
#   responds
#   sustained skip automated
#   playable skip automated
#
# Comment and blank lines are ignored. A missing or unreadable file is a
# finding, never "no rungs". Every finding is printed as
# "check-ladder: <reason>" on standard error.
#
# Exit status: 0 clean, 1 finding, 2 usage error.
set -eu

usage() {
  printf 'usage: check-ladder.sh [--root DIR]\n' >&2
  exit 2
}

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
root=$(CDPATH='' cd -- "$here/.." && pwd -P)
while [ "$#" -gt 0 ]; do
  case "$1" in
    --root)
      [ "$#" -ge 2 ] || usage
      root=$(CDPATH='' cd -- "$2" 2>/dev/null && pwd -P) || {
        printf 'check-ladder: --root %s: not a directory\n' "$2" >&2
        exit 2
      }
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

finding() {
  printf 'check-ladder: %s\n' "$1" >&2
  exit 1
}

ladder=$root/fixtures/compat/ladder.txt
[ -f "$ladder" ] || finding "fixtures/compat/ladder.txt is missing"
[ -r "$ladder" ] || finding "fixtures/compat/ladder.txt cannot be read"

rows=$(mktemp "${TMPDIR:-/tmp}/lynx-ladder.XXXXXX") || finding "mktemp failed"
trap 'rm -f "$rows"' EXIT

awk '!/^[ \t]*(#|$)/ { print }' "$ladder" >"$rows" ||
  finding "fixtures/compat/ladder.txt cannot be parsed"

count=$(wc -l <"$rows" | tr -d ' ')
[ "$count" -eq 8 ] || finding "the ladder has $count rungs, expected 8"

index=0
while IFS= read -r row; do
  index=$((index + 1))
  case $index in
    1) want='refused(reason)' ;;
    2) want='admitted' ;;
    3) want='video' ;;
    4) want='changing' ;;
    5) want='audio' ;;
    6) want='responds' ;;
    7) want='sustained skip automated' ;;
    8) want='playable skip automated' ;;
    *) want='' ;;
  esac
  [ "$row" = "$want" ] ||
    finding "rung $index is '$row', expected '$want'"
done <"$rows"

printf 'check-ladder: ok (8 rungs)\n'
