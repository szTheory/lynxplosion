#!/bin/sh
# Release dry run: archive the exact tested commit and prove its identity. This
# script uploads nothing, calls no release API and crosses no owner stop; it is
# local verification, not authority to publish.
#
# usage: sh scripts/release-dry-run.sh [--offline] OUTDIR [COMMIT]
#
# Two modes:
#   default    Runs scripts/check-platform-gate.sh (or LYNX_PLATFORM_GATE) first.
#              That gate needs `gh`, an authenticated GitHub session, network
#              access and `git fetch origin main`. It reads workflow runs only;
#              it uploads and publishes nothing.
#   --offline  Skips the platform gate entirely and uses no network at all. Set
#              LYNX_RELEASE_OFFLINE=1 to select it without the flag.
#
# Both modes refuse a missing output directory, a dirty working tree and a
# commit other than HEAD before writing any archive. LYNX_PLATFORM_GATE exists
# only for the planted controls in tests/gates; production runs leave it unset.
set -eu

usage() {
  printf 'usage: sh scripts/release-dry-run.sh [--offline] OUTDIR [COMMIT]\n' >&2
  exit 2
}

die() {
  printf 'release-dry-run: %s\n' "$*" >&2
  exit 1
}

offline=${LYNX_RELEASE_OFFLINE:-0}
case $offline in
  0 | 1) ;;
  *) die "LYNX_RELEASE_OFFLINE must be 0 or 1, not: $offline" ;;
esac
if [ "${1:-}" = "--offline" ]; then
  offline=1
  shift
fi

[ "$#" -eq 1 ] || [ "$#" -eq 2 ] || usage

outdir=$1
[ -d "$outdir" ] || die "the output directory does not exist: $outdir"
outdir=$(cd "$outdir" && pwd -P)

repo=$(git rev-parse --show-toplevel 2>/dev/null) ||
  die 'not inside a git repository'
cd "$repo"

sha=${2:-$(git rev-parse HEAD)}
case $sha in
  *[!0-9a-f]*) die "not a full commit hash: $sha" ;;
esac
[ "${#sha}" -eq 40 ] || die "not a full commit hash: $sha"

if [ -n "$(git status --porcelain)" ]; then
  die 'the working tree is not clean; commit or discard changes first'
fi

head=$(git rev-parse HEAD)
[ "$sha" = "$head" ] ||
  die "commit $sha is not HEAD ($head); archive the tested commit"

# One fail-closed preflight before any archive exists. The default path runs the
# real gate, which proves that the exact commit has a successful macOS and
# Windows Platform gate run; it needs `gh`, GitHub auth and network. Offline mode
# skips the gate and uses no network.
gate=${LYNX_PLATFORM_GATE:-$repo/scripts/check-platform-gate.sh}
if [ "$offline" = 1 ]; then
  printf 'release-dry-run: offline mode; skipping the platform gate and any network use\n'
else
  [ -f "$gate" ] || die "the platform gate is missing: $gate"
  if ! sh "$gate" "$sha"; then
    die "the platform gate refused $sha; no archive was written"
  fi
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-release-dry-run.XXXXXX")
cleanup() {
  rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

archive=lynxplosion-src-$sha.tar.gz
git archive --format=tar --prefix=lynxplosion/ "$sha" >"$work/source.tar" ||
  die 'git archive failed; no archive was written'
gzip -n <"$work/source.tar" >"$work/$archive" ||
  die 'gzip failed; no archive was written'
rm -f "$work/source.tar"

# git archive records directory entries too; compare the file members only.
tar -tzf "$work/$archive" | grep -v '/$' | LC_ALL=C sort >"$work/archive-members"
git ls-tree -r --name-only "$sha" | sed 's|^|lynxplosion/|' | LC_ALL=C sort \
  >"$work/tree-members"
if ! cmp -s "$work/archive-members" "$work/tree-members"; then
  diff -u "$work/tree-members" "$work/archive-members" | head -n 20 >&2 || true
  die 'archive members differ from git ls-tree; no archive was written'
fi

forbidden=$(grep -E '^lynxplosion/(build|\.planning|\.local|\.gsd)/' \
  "$work/archive-members" || true)
if [ -n "$forbidden" ]; then
  die "forbidden archive member: $(printf '%s\n' "$forbidden" | head -n 1)"
fi

for required in LICENSE THIRD-PARTY-NOTICES.md README.md; do
  grep -qx "lynxplosion/$required" "$work/archive-members" ||
    die "archive is missing the required member: $required"
done

if command -v sha256sum >/dev/null 2>&1; then
  hash_out=$(sha256sum "$work/$archive")
else
  hash_out=$(shasum -a 256 "$work/$archive")
fi
printf '%s  %s\n' "${hash_out%% *}" "$archive" >"$work/$archive.sha256"
printf '%s\n' "$sha" >"$work/SOURCE-COMMIT"

mv "$work/$archive" "$work/$archive.sha256" "$work/SOURCE-COMMIT" "$outdir/"
printf 'release-dry-run: wrote %s and its identity for %s under %s\n' \
  "$archive" "$sha" "$outdir"
