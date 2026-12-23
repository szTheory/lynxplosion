#!/bin/sh
# Keep private paths out of the public index and all newly published trees.
set -eu

# Ancestry already public before planning moved. Preserve that history.
published=a6d86f5fd73042a9f35e72eb9b44e83891ebbcc7

# A private workspace segment is a path component that is exactly .planning,
# .local or .gsd, in any case, at any depth. A name such as docs/planning.md or
# src/.planning2 is not a segment and stays public.
#
# One exception, and it is deliberately narrow: a private workspace directory
# may appear in the public index or tree as a submodule GITLINK. A gitlink
# records a pointer — a commit id — and no content whatsoever, which is exactly
# the "public repo carries only a pointer" posture. So the scans below drop a
# gitlink entry and still refuse a regular file of the same name, and still
# refuse anything tracked beneath such a directory. Git does not recurse into a
# submodule when listing, so content cannot hide behind one.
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
    # script runs from a subdirectory. --stage is what exposes the mode, so a
    # submodule gitlink (mode 160000) can be dropped before the name check.
    names=$(git ls-files --stage --full-name -- \
      ':(top,glob,icase)**/.planning' ':(top,glob,icase)**/.planning/**' \
      ':(top,glob,icase)**/.local' ':(top,glob,icase)**/.local/**' \
      ':(top,glob,icase)**/.gsd' ':(top,glob,icase)**/.gsd/**' |
      awk '$1 != "160000"')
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
    # `git ls-tree --name-only` C-quotes a path holding a non-ASCII byte
    # (core.quotePath default), wrapping the whole name in quotes so a .planning
    # or .local component is no longer at the start or after a slash and the
    # segment check misses it. -z emits the raw bytes. POSIX sh cannot read NUL
    # records directly, so split on newlines and refuse a path that itself holds
    # one rather than scan it wrongly (fail closed).
    names_nul=$(mktemp "${TMPDIR:-/tmp}/lynx-public-tree.XXXXXX")
    trap 'rm -f "$names_nul"' EXIT
    for commit in $commits; do
      # The default ls-tree format is "<mode> SP <type> SP <object> TAB <path>",
      # which exposes the type a submodule gitlink needs: type `commit`. Dropping
      # those entries is what lets the private planning store be a submodule.
      if ! git ls-tree -r -z "$commit" >"$names_nul"; then
        printf 'public-tree: cannot list the tree of %s\n' "$commit" >&2
        exit 1
      fi
      if [ "$(tr -cd '\n' <"$names_nul" | wc -c | tr -d ' ')" != 0 ]; then
        printf 'public-tree: a path in %s contains a newline; refusing to scan\n' "$commit" >&2
        exit 1
      fi
      check_names "$(tr '\0' '\n' <"$names_nul" | awk -F'\t' '$1 !~ / commit / { print $2 }')" \
        "public commit $commit"
    done
    ;;
  --names)
    # Test-only predicate input: raw NUL-separated path names on stdin, checked
    # with the same segment rule as the history scan. This exposes the predicate
    # to a negative control without adding a way to bypass the published ref.
    names_nul=$(mktemp "${TMPDIR:-/tmp}/lynx-public-tree.XXXXXX")
    trap 'rm -f "$names_nul"' EXIT
    cat >"$names_nul"
    if [ "$(tr -cd '\n' <"$names_nul" | wc -c | tr -d ' ')" != 0 ]; then
      printf 'public-tree: a path contains a newline; refusing to scan\n' >&2
      exit 1
    fi
    check_names "$(tr '\0' '\n' <"$names_nul")" "the provided names"
    ;;
  *) printf 'usage: check-public-tree.sh --index | --history [commit ...] | --names\n' >&2; exit 2 ;;
esac
