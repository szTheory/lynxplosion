#!/bin/sh
# Install in this public checkout only. Leave other hook configurations alone.
set -eu

cd "$(git rev-parse --show-toplevel)"
if git config --get core.hooksPath >/dev/null; then
  printf 'push guard: custom hooksPath configured. Add scripts/public-pre-push.sh to your existing pre-push hook.\n' >&2
  exit 1
fi
hook=$(git rev-parse --git-path hooks/pre-push)
if [ -f "$hook" ] && cmp -s "$hook" scripts/public-pre-push.sh; then
  printf 'push guard: already installed\n'
  exit 0
fi
if ! (set -C; cat scripts/public-pre-push.sh >"$hook"); then
  printf 'push guard: existing hook retained. Chain scripts/public-pre-push.sh from it.\n' >&2
  exit 1
fi
chmod +x "$hook"
printf 'push guard: installed\n'
