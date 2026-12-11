#!/bin/sh
# Keep private paths out of the public index and all newly published trees.
set -eu

# Ancestry already public before planning moved. Preserve that history.
published=a6d86f5fd73042a9f35e72eb9b44e83891ebbcc7

check_names() {
  if printf '%s\n' "$1" | grep -iqE '^\.(planning|local|gsd)(/|$)'; then
    printf 'public-tree: private workspace path in %s\n' "$2" >&2
    exit 1
  fi
}

case ${1:-} in
  --index)
    names=$(git ls-files --full-name -- ':(top,icase,literal).planning' \
      ':(top,icase,literal).local' ':(top,icase,literal).gsd')
    if [ -n "$names" ]; then
      printf 'public-tree: private workspace path in the public index\n' >&2
      exit 1
    fi
    ;;
  --history)
    shift
    [ "$#" -gt 0 ] || set -- HEAD
    commits=$(git rev-list "$@" --not "$published")
    for commit in $commits; do
      names=$(git ls-tree --name-only "$commit")
      check_names "$names" "public commit $commit"
    done
    ;;
  *) printf 'usage: check-public-tree.sh --index | --history [commit ...]\n' >&2; exit 2 ;;
esac
