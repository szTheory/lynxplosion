#!/bin/sh
# Opt-in working checkout for OpenGSD. The public build never calls this.
set -eu

cd "$(git rev-parse --show-toplevel)"
repo=szTheory/lynxplosion-planning
url=https://github.com/$repo.git

die() {
  printf 'planning: %s\n' "$*" >&2
  exit 1
}

require_private() {
  visibility=$(gh api --hostname github.com "repos/$repo" --jq '[.full_name, .visibility] | join(" ")') ||
    die 'GitHub repository visibility could not be verified'
  [ "$visibility" = "$repo private" ] || die 'the configured GitHub repository must be private'
}

planning_git() {
  git -C .planning "$@"
}

require_checkout() {
  # A submodule checkout records .git as a file holding a gitdir pointer; a
  # nested clone records it as a directory. Either is a real private checkout;
  # a symlink is never one.
  if [ -L .planning ] || [ -L .planning/.git ] ||
    { [ ! -d .planning/.git ] && [ ! -f .planning/.git ]; }; then
    die 'run sh scripts/planning.sh mount to create the private checkout'
  fi
  [ "$(planning_git rev-parse --show-toplevel)" = "$(pwd -P)/.planning" ] ||
    die 'Git did not resolve the private planning checkout'
  if [ "$(planning_git remote get-url origin)" != "$url" ] ||
    [ "$(planning_git remote get-url --push --all origin)" != "$url" ]; then
    die 'the planning checkout origin differs from the configured private repository'
  fi
  [ "$(planning_git symbolic-ref -q HEAD)" = refs/heads/main ] ||
    die 'switch the planning checkout to main first'
}

action=${1:-}
case $action in
  mount) [ "$#" -eq 1 ] || die 'usage: planning.sh mount' ;;
  save | sync) [ "$#" -le 2 ] || die 'usage: planning.sh save|sync [message]' ;;
  *) die 'usage: planning.sh mount | save [message] | sync [message]' ;;
esac

sh scripts/check-public-tree.sh --index
# The public tree may hold at most a gitlink pointer at .planning (the submodule
# form) or no entry at all (the older gitignored nested clone). Anything else
# means private workspace content reached the public index. Test the pointer
# form first: git check-ignore refuses a path inside a submodule outright.
if git config -f .gitmodules --get submodule.planning.path >/dev/null 2>&1; then
  :
elif git check-ignore -q .planning 2>/dev/null; then
  :
else
  die '.planning must be ignored by the public repository or mounted as a submodule'
fi

case $action in
  mount)
    if [ -e .planning ] || [ -L .planning ]; then
      require_checkout
    elif [ -n "$(git config -f .gitmodules --get-regexp '\.path$' 2>/dev/null |
      awk '$2 == ".planning"')" ]; then
      # The submodule route: the public repo carries the pointer, so the
      # checkout comes from the recorded gitlink rather than a bare clone.
      require_private
      git -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
        submodule update --init -- .planning
    else
      require_private
      [ "$(git ls-remote --get-url "$url")" = "$url" ] ||
        die 'Git rewrites the configured private repository URL'
      git -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
        clone --branch main --single-branch -- "$url" .planning
    fi
    ;;
  save | sync)
    require_checkout
    if [ "$action" = sync ]; then
      require_private
    fi
    planning_git add -A -- .
    staged=$(planning_git diff --cached --name-only)
    if [ -z "$staged" ]; then
      printf 'planning: no new changes to save\n'
    else
      planning_git commit -m "${2:-docs: update OpenGSD planning}"
    fi
    if [ "$action" = sync ]; then
      planning_git -c credential.helper= -c 'credential.helper=!gh auth git-credential' \
        push --no-follow-tags origin HEAD:refs/heads/main
    fi
    ;;
esac
