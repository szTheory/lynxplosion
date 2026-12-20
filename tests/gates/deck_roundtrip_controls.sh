#!/bin/sh
# Planted controls for scripts/verify-deck-preview.sh, run as
#   tests/gates/deck_roundtrip_controls.sh REPO_ROOT WORK positive|controls
#
# positive: a synthetic archive with the exact payload members and a matching
#   sidecar passes the verifier with --archive-only, in both payload shapes:
#   the 11 demo members and the 16 members of the opt-in game archive.
# controls: one fault at a time is derived from that baseline and the verifier
#   must fail at its named diagnostic: a removed member, one appended archive
#   byte, an unexpected member, a removed SHA256SUMS line (the completeness
#   check, because sha256sum -c alone ignores unlisted files), a zero-length
#   extracted lynxplosion_libretro.so (the no-build-tree-fallback guard, which
#   runs on every host), a 16-member archive verified without --with-game, a
#   16-member archive missing rock_blaster.lnx, and a game SHA256SUMS that
#   omits rock_blaster.lnx. controls mode also proves the release workflow's
#   compat upload path block holds exactly the two game files, its least common
#   ancestor is build/toolchain, and the package download resolves each game
#   leaf to exactly build/toolchain/rock_blaster.lnx and .lbl.
#
# No network, no build and no production fault switch is used. WORK is removed
# on success and preserved on failure.
set -eu

if [ "$#" -ne 3 ]; then
  printf 'usage: deck_roundtrip_controls.sh REPO_ROOT WORK positive|controls\n' >&2
  exit 2
fi

project=$(cd "$1" && pwd -P)
work=$2
mode=$3
case $mode in
  positive | controls) ;;
  *)
    printf 'deck_roundtrip_controls: mode must be positive or controls\n' >&2
    exit 2
    ;;
esac

refuse_work() {
  printf 'deck_roundtrip_controls: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. The caller-supplied path must
# resolve to a scratch directory that is not the project root, a checked
# directory, the home directory or the filesystem root, and must not be an
# ancestor of the project. The parent must exist so aliases and symlinks cannot
# hide the real target.
case $work in
  '' | / | . | .. | */ | *//* | ./* | ../* | */./* | */../* | */. | */..)
    refuse_work "path is empty, aliased, or contains traversal"
    ;;
esac
case $work in
  /*) work_abs=$work ;;
  *) work_abs=$(pwd -P)/$work ;;
esac
work_parent=${work_abs%/*}
work_leaf=${work_abs##*/}
if [ -z "$work_parent" ] || [ -z "$work_leaf" ]; then
  refuse_work "path has no final directory name"
fi
[ -d "$work_parent" ] || refuse_work "parent directory does not exist"
canonical_parent=$(CDPATH='' cd -P "$work_parent" 2>/dev/null && pwd -P) ||
  refuse_work "parent cannot be resolved"
work=$canonical_parent/$work_leaf
case $work/ in
  "$project"/) refuse_work "the project root is not scratch" ;;
  "$project"/docs/* | "$project"/scripts/* | "$project"/tests/inventory/*)
    refuse_work "path is inside a checked directory"
    ;;
esac
if [ -n "${HOME:-}" ] && [ "$work" = "$HOME" ]; then
  refuse_work "the home directory is not scratch"
fi
case $project/ in
  "$work"/*) refuse_work "path is an ancestor of the project" ;;
esac

rm -rf "$work"
mkdir -p "$work"
work=$(cd "$work" && pwd -P)

verifier=$project/scripts/verify-deck-preview.sh
if [ ! -f "$verifier" ]; then
  printf 'deck_roundtrip_controls: the verifier is missing: %s\n' "$verifier" >&2
  exit 1
fi

trap 'exit 1' INT TERM

fail() {
  printf 'deck_roundtrip_controls: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'deck_roundtrip_controls: %s: ok\n' "$1"
}

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    shasum -a 256 "$1" | awk '{print $1}'
  fi
}

write_sidecar() {
  directory=$1
  name=$2
  hash=$(sha256_of "$directory/$name")
  printf '%s  %s\n' "$hash" "$name" >"$directory/$name.sha256"
}

# make_sums DIRECTORY: one SHA256SUMS line per name on standard input, every
# payload file except SHA256SUMS itself.
make_sums() {
  directory=$1
  : >"$directory/SHA256SUMS"
  while IFS= read -r name; do
    if [ -n "$name" ]; then
      hash=$(sha256_of "$directory/$name")
      printf '%s  %s\n' "$hash" "$name" >>"$directory/SHA256SUMS"
    fi
  done
}

payload_names() {
  cat <<'EOF'
lynxplosion_libretro.so
lynxplosion_libretro.info
av_probe.bll
audio_probe.bll
shim-cart.lnx
LICENSE
deck-preview.md
muhtari-MIT.txt
libretro-MIT.txt
SOURCE-COMMIT
EOF
}

game_payload_names() {
  cat <<'EOF'
rock_blaster.lnx
rock_blaster.lbl
rock-blaster-MIT.txt
cc65-zlib.txt
ROCK-BLASTER-BUILD.md
EOF
}

make_payload() {
  root=$1
  with_game=${2:-false}
  mkdir -p "$root/lynxplosion"
  if [ "$with_game" = true ]; then
    { payload_names; game_payload_names; } >"$work/payload-names"
  else
    payload_names >"$work/payload-names"
  fi
  while IFS= read -r name; do
    printf 'deck round-trip control fixture: %s\n' "$name" >"$root/lynxplosion/$name"
  done <"$work/payload-names"
  make_sums "$root/lynxplosion" <"$work/payload-names"
}

make_archive() {
  source_dir=$1
  archive=$2
  tar -C "$source_dir" -czf "$archive" lynxplosion
  archive_dir=$(dirname "$archive")
  archive_name=$(basename "$archive")
  write_sidecar "$archive_dir" "$archive_name"
}

run_verifier() {
  label=$1
  archive=$2
  shift 2
  mkdir -p "$work/verify-$label"
  if sh "$verifier" "$archive" "$work/verify-$label" "$@" >"$work/$label.log" 2>&1; then
    return 0
  fi
  return 1
}

expect_pass() {
  label=$1
  archive=$2
  shift 2
  if ! run_verifier "$label" "$archive" --archive-only "$@"; then
    fail "$label" "the verifier rejected a valid archive: $(cat "$work/$label.log")"
  fi
  ok "$label"
}

expect_fail() {
  label=$1
  archive=$2
  expect=$3
  shift 3
  if run_verifier "$label" "$archive" "$@"; then
    fail "$label" "the verifier accepted a planted fault"
  fi
  if ! grep -Fq -- "$expect" "$work/$label.log"; then
    fail "$label" "expected '$expect'; got: $(cat "$work/$label.log")"
  fi
  ok "$label"
}

baseline=$work/baseline
make_payload "$baseline"
baseline_archive=$work/lynxplosion-linux-x86_64.tar.gz
make_archive "$baseline" "$baseline_archive"

# The same payload plus the five opt-in Rock Blaster members. The archive name
# differs only so the two baselines can sit side by side.
baseline_game=$work/baseline-game
make_payload "$baseline_game" true
baseline_game_archive=$work/lynxplosion-with-game-linux-x86_64.tar.gz
make_archive "$baseline_game" "$baseline_game_archive"

if [ "$mode" = positive ]; then
  expect_pass positive "$baseline_archive"
  expect_pass positive-with-game "$baseline_game_archive" --with-game
  printf 'deck_roundtrip_controls: the valid archives round-tripped\n'
  rm -rf "$work"
  exit 0
fi

# A removed payload member fails at the exact-member assertion.
variant=$work/variant-member
cp -R "$baseline" "$variant"
rm "$variant/lynxplosion/shim-cart.lnx"
archive=$work/variant-member.tar.gz
make_archive "$variant" "$archive"
expect_fail member "$archive" 'archive members differ' --archive-only

# One appended archive byte fails at the sidecar, before extraction.
archive=$work/variant-byte.tar.gz
cp "$baseline_archive" "$archive"
write_sidecar "$work" variant-byte.tar.gz
printf 'x' >>"$archive"
expect_fail byte "$archive" 'archive checksum does not match its sidecar' --archive-only

# An unexpected member fails at the exact-member assertion.
variant=$work/variant-extra
cp -R "$baseline" "$variant"
printf 'unexpected\n' >"$variant/lynxplosion/extra.txt"
archive=$work/variant-extra.tar.gz
make_archive "$variant" "$archive"
expect_fail extra "$archive" 'archive members differ' --archive-only

# A removed SHA256SUMS line leaves every listed file matching, so the failure
# must come from the completeness check, not sha256sum -c.
variant=$work/variant-sums
cp -R "$baseline" "$variant"
grep -v 'shim-cart.lnx$' "$variant/lynxplosion/SHA256SUMS" >"$variant/lynxplosion/SHA256SUMS.new"
mv "$variant/lynxplosion/SHA256SUMS.new" "$variant/lynxplosion/SHA256SUMS"
archive=$work/variant-sums.tar.gz
make_archive "$variant" "$archive"
expect_fail completeness "$archive" 'SHA256SUMS does not list shim-cart.lnx' --archive-only

# A zero-length extracted .so fails on every host, before the platform branch,
# so no build-tree copy can stand in for the shipped artifact.
variant=$work/variant-empty-so
cp -R "$baseline" "$variant"
: >"$variant/lynxplosion/lynxplosion_libretro.so"
payload_names | make_sums "$variant/lynxplosion"
archive=$work/variant-empty-so.tar.gz
make_archive "$variant" "$archive"
expect_fail empty-so "$archive" 'extracted lynxplosion_libretro.so is missing or empty'

# A 16-member archive verified without --with-game fails at the exact-member
# assertion: the verifier must never accept the game silently.
expect_fail game-without-flag "$baseline_game_archive" 'archive members differ' --archive-only

# A 16-member archive missing rock_blaster.lnx, verified with --with-game,
# fails at the exact-member assertion.
variant=$work/variant-game-member
cp -R "$baseline_game" "$variant"
rm "$variant/lynxplosion/rock_blaster.lnx"
archive=$work/variant-game-member.tar.gz
make_archive "$variant" "$archive"
expect_fail game-missing-lnx "$archive" 'archive members differ' --archive-only --with-game

# A 16-member archive whose SHA256SUMS omits rock_blaster.lnx leaves every
# listed file matching, so the failure must come from the completeness check.
variant=$work/variant-game-sums
cp -R "$baseline_game" "$variant"
grep -v 'rock_blaster.lnx$' "$variant/lynxplosion/SHA256SUMS" >"$variant/lynxplosion/SHA256SUMS.new"
mv "$variant/lynxplosion/SHA256SUMS.new" "$variant/lynxplosion/SHA256SUMS"
archive=$work/variant-game-sums.tar.gz
make_archive "$variant" "$archive"
expect_fail game-completeness "$archive" 'SHA256SUMS does not list rock_blaster.lnx' --archive-only --with-game

# The Deck package step must run on pull requests while the artifact upload
# stays push-only. Read the step blocks from the workflow, not a rendered YAML.
check_workflow() {
  workflow=$project/.github/workflows/ci.yml
  [ -f "$workflow" ] || fail workflow "the CI workflow is missing: $workflow"
  deck=$(awk '
    /^      - name: Build and smoke-test the Deck preview$/ { inblock = 1; next }
    inblock && /^      - / { exit }
    inblock { print }
  ' "$workflow")
  [ -n "$deck" ] || fail workflow "the Deck build step is missing"
  case $deck in
    *"if: github.event_name == 'push'"*)
      fail workflow "the Deck build step is still push-only"
      ;;
  esac
  upload=$(awk '
    /^      - uses: actions\/upload-artifact/ { inblock = 1; next }
    inblock && /^      - / { exit }
    inblock { print }
  ' "$workflow")
  [ -n "$upload" ] || fail workflow "the artifact upload step is missing"
  case $upload in
    *"if: github.event_name == 'push'"*) ;;
    *) fail workflow "the artifact upload lost its push-only condition" ;;
  esac
  ok workflow
}

check_workflow

# The release workflow must hand the game from the compat job to the package
# job through the artifact-root layout the packager reads: both uploaded leaves
# under build/toolchain resolve through the package download path to exactly
# build/toolchain/rock_blaster.lnx and .lbl, never a nested toolchain/toolchain.
check_release_workflow() {
  workflow=$project/.github/workflows/release.yml
  [ -f "$workflow" ] || fail release-workflow-layout "the release workflow is missing: $workflow"

  step_block() {
    awk -v name="$1" '
      index($0, "      - name: " name) == 1 { inblock = 1; next }
      inblock && /^      - / { exit }
      inblock { print }
    ' "$workflow"
  }

  game_upload=$(step_block 'Upload the game files for packaging')
  [ -n "$game_upload" ] || fail release-workflow-layout "the compat game upload step is missing"
  case $game_upload in
    *"name: rock-blaster"*) ;;
    *) fail release-workflow-layout "the compat game upload does not name rock-blaster" ;;
  esac
  # Parse the whole path: block, not just lines that look like build/toolchain
  # entries: a third upload outside build/toolchain would move the artifact's
  # least common ancestor and nest the package download as toolchain/toolchain.
  game_upload_paths=$(printf '%s\n' "$game_upload" | awk '
    /^ *path: *\|/ { inpath = 1; next }
    inpath && /^ *[A-Za-z0-9_-]+:/ { exit }
    inpath {
      sub(/^[ \t]+/, "")
      sub(/[ \t]+$/, "")
      if (length($0) > 0) print
    }
  ')
  [ -n "$game_upload_paths" ] ||
    fail release-workflow-layout "the compat game upload has no path block"
  expected_paths=$(printf '%s\n%s\n' \
    build/toolchain/rock_blaster.lnx build/toolchain/rock_blaster.lbl)
  [ "$game_upload_paths" = "$expected_paths" ] ||
    fail release-workflow-layout "the compat game upload paths are not exactly the two build/toolchain game files"

  # The artifact root is the least common ancestor of every uploaded path; the
  # package download path must equal it or the leaves land one level too deep.
  printf '%s\n' "$game_upload_paths" >"$work/game-upload-paths"
  artifact_root=
  artifact_first=1
  while IFS= read -r uploaded; do
    [ -n "$uploaded" ] || continue
    if [ "$artifact_first" -eq 1 ]; then
      artifact_root=$uploaded
      artifact_first=0
    else
      while :; do
        case $uploaded in
          "$artifact_root" | "$artifact_root"/*) break ;;
        esac
        case $artifact_root in
          */*) artifact_root=${artifact_root%/*} ;;
          *) artifact_root=; break ;;
        esac
        [ -n "$artifact_root" ] || break
      done
    fi
  done <"$work/game-upload-paths"
  [ "$artifact_root" = build/toolchain ] ||
    fail release-workflow-layout "the compat game artifact root is '${artifact_root}', not build/toolchain"

  game_download=$(step_block 'Download the game files')
  [ -n "$game_download" ] || fail release-workflow-layout "the package game download step is missing"
  case $game_download in
    *"name: rock-blaster"*) ;;
    *) fail release-workflow-layout "the package game download does not name rock-blaster" ;;
  esac
  game_download_path=$(printf '%s\n' "$game_download" |
    sed -n 's/^ *path: *\([^[:space:]].*[^[:space:]]\) *$/\1/p' | head -n 1)
  [ "$game_download_path" = build/toolchain ] ||
    fail release-workflow-layout "the package game download path is '$game_download_path', not build/toolchain"
  for leaf in rock_blaster.lnx rock_blaster.lbl; do
    resolved="$game_download_path/$leaf"
    [ "$resolved" = "build/toolchain/$leaf" ] ||
      fail release-workflow-layout "the game download resolves $leaf to $resolved, not build/toolchain/$leaf"
  done

  evidence_upload=$(step_block 'Upload the compat evidence')
  [ -n "$evidence_upload" ] || fail release-workflow-layout "the compat evidence upload step is missing"
  case $evidence_upload in
    *"name: rock-blaster-evidence"*) ;;
    *) fail release-workflow-layout "the compat evidence upload does not name rock-blaster-evidence" ;;
  esac
  evidence_upload_path=$(printf '%s\n' "$evidence_upload" |
    sed -n 's/^ *path: *\([^[:space:]].*[^[:space:]]\) *$/\1/p' | head -n 1)
  [ "$evidence_upload_path" = build/compat/rock-blaster-evidence.txt ] ||
    fail release-workflow-layout "the compat evidence upload path is '$evidence_upload_path'"

  evidence_download=$(step_block 'Download the compat evidence')
  [ -n "$evidence_download" ] || fail release-workflow-layout "the package evidence download step is missing"
  evidence_download_path=$(printf '%s\n' "$evidence_download" |
    sed -n 's/^ *path: *\([^[:space:]].*[^[:space:]]\) *$/\1/p' | head -n 1)
  [ "$evidence_download_path" = build/compat ] ||
    fail release-workflow-layout "the package evidence download path is '$evidence_download_path'"

  package_job=$(awk '
    /^  package:$/ { inblock = 1; next }
    inblock && /^  [A-Za-z0-9_-]+:$/ { exit }
    inblock { print }
  ' "$workflow")
  [ -n "$package_job" ] || fail release-workflow-layout "the package job is missing"
  needs=$(printf '%s\n' "$package_job" |
    sed -n 's/^ *needs: *\(.*\)$/\1/p' | head -n 1)
  case $needs in
    *compat*) ;;
    *) fail release-workflow-layout "the package job does not depend on compat" ;;
  esac

  ok release-workflow-layout
}

check_release_workflow

printf 'deck_roundtrip_controls: all planted controls failed at their named assertions\n'
rm -rf "$work"
