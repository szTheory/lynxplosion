#!/bin/sh
set -eu

cd "$(git rev-parse --show-toplevel)"
# Read the local object for each outgoing ref. Deletions carry an all-zero ID.
set --
while read -r local_ref local_oid _remote_ref _remote_oid; do
  case $local_ref in
    '(delete)') continue ;;
  esac
  commit=$(git rev-parse --verify "$local_oid^{commit}")
  set -- "$@" "$commit"
done
[ "$#" -eq 0 ] || sh scripts/check-public-tree.sh --history "$@"
