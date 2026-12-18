#!/bin/sh
# Keep private paths out of the public index and all newly published trees.
set -eu

# Ancestry already public before planning moved. Preserve that history.
published=a6d86f5fd73042a9f35e72eb9b44e83891ebbcc7

# A private workspace segment is a path component that is exactly .planning,
# .local or .gsd, in any case, at any depth. A name such as docs/planning.md or
# src/.planning2 is not a segment and stays public.
check_names() {
  if printf '%s\n' "$1" | grep -iqE '(^|/)\.(planning|local|gsd)(/|$)'; then
    printf 'public-tree: private workspace path in %s\n' "$2" >&2
    exit 1
  fi
}

case ${1:-} in
  --index)
    # The bare form catches a regular file named exactly .planning, .local or
    # .gsd; the /** form catches anything beneath a directory of that name at
    # any depth. :(top,...) makes the pathspec repository-relative when the
    # script runs from a subdirectory.
    names=$(git ls-files --full-name -- \
      ':(top,glob,icase)**/.planning' ':(top,glob,icase)**/.planning/**' \
      ':(top,glob,icase)**/.local' ':(top,glob,icase)**/.local/**' \
      ':(top,glob,icase)**/.gsd' ':(top,glob,icase)**/.gsd/**')
    if [ -n "$names" ]; then
      printf 'public-tree: private workspace path in the public index\n' >&2
      exit 1
    fi
    ;;
  --history)
    shift
    [ "$#" -gt 0 ] || set -- HEAD
    # A shallow clone or a fixture repository lacks the published commit;
    # git rev-list would die with an opaque fatal, so refuse by name first.
    if ! git cat-file -e "$published^{commit}" 2>/dev/null; then
      printf 'public-tree: published exclusion ref %s is missing; refusing to scan history\n' "$published" >&2
      exit 1
    fi
    commits=$(git rev-list "$@" --not "$published")
    for commit in $commits; do
      names=$(git ls-tree -r --name-only "$commit")
      check_names "$names" "public commit $commit"
    done
    ;;
  *) printf 'usage: check-public-tree.sh --index | --history [commit ...]\n' >&2; exit 2 ;;
esac
