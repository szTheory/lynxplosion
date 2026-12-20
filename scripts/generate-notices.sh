#!/bin/sh
# shellcheck disable=SC2016 # Markdown backticks are literal output text, not substitutions.
# Generate THIRD-PARTY-NOTICES.md deterministically from the repository.
#
# Default mode rewrites the tracked file. --check regenerates it into a
# temporary file and fails when the tracked copy differs, so the notices step of
# scripts/check.sh detects a stale or partial notice set without network access.
#
# The output has no timestamps, host names, absolute paths, current dates or
# generated hashes: the same tree always produces the same bytes.
set -eu

usage() {
  printf 'usage: sh scripts/generate-notices.sh [--check]\n' >&2
  exit 2
}

mode='write'
case ${1:-} in
  '') ;;
  --check)
    [ "$#" -eq 1 ] || usage
    mode='check'
    ;;
  *) usage ;;
esac

repo=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$repo"

out=THIRD-PARTY-NOTICES.md
tmp=$(mktemp "${out}.XXXXXX")
trap 'rm -f "$tmp"' EXIT
trap 'exit 1' INT TERM

die() {
  printf 'generate-notices: %s\n' "$*" >&2
  exit 1
}

# The complete libretro.h MIT notice, stripped of its C comment leader. The
# block starts at the second copyright line, after the sentence naming the
# header, and ends at the closing comment line.
libretro_notice() {
  awk '
    /^ \* The following license statement only applies/ { after = 1; next }
    after && /^ \* Copyright \(C\) 2010-2024 The RetroArch team/ { emit = 1 }
    emit && /^ \*\/$/ { exit }
    emit { sub(/^ \* ?/, ""); print }
  ' third_party/libretro/libretro.h
}

for required in LICENSE docs/licenses/muhtari-MIT.txt docs/licenses/cc65-zlib.txt \
  docs/licenses/lynx-tests-MIT.txt docs/licenses/rock-blaster-MIT.txt \
  fixtures/suites/NOTICE fixtures/vectors/sst65x02/LICENSE \
  third_party/libretro/libretro.h docs/provenance.md pins.txt \
  fixtures/pins/rock-blaster.pins; do
  [ -f "$required" ] || die "missing source file: $required"
done

cc65_commit=$(awk '$1 == "cc65" { print $2 }' pins.txt)
cc65_archive=$(awk '$1 == "cc65" { print $4 }' pins.txt)
lynx_version=$(awk '$1 == "lynx-tests" { print $2 }' pins.txt)
lynx_url=$(awk '$1 == "lynx-tests" { print $3 }' pins.txt)
lynx_commit=$(printf '%s\n' "$lynx_url" |
  sed -n 's|.*/archive/\([0-9a-f]\{40\}\)\.tar\.gz$|\1|p')
lynx_archive=$(awk '$1 == "lynx-tests" { print $4 }' pins.txt)
sst_commit=$(grep -A2 'SingleStepTests/65x02' docs/provenance.md |
  grep -oE '[0-9a-f]{40}' | head -n 1)
# Derive the two identities the notice used to hardcode from the same declared
# source docs/provenance.md, so a provenance bump cannot leave the tracked
# notices silently stale. muhtari records a short commit id; libretro.h a full
# 40-hex commit. Both extractions fail closed on a missing or ambiguous match.
muhtari_commit=$(grep -oE 'adapted from it at commit `[0-9a-f]+`' docs/provenance.md |
  sed -n 's/.*`\([0-9a-f]*\)`.*/\1/p')
libretro_commit=$(grep -oE 'libretro-common` at commit `[0-9a-f]+`' docs/provenance.md |
  sed -n 's/.*`\([0-9a-f]*\)`.*/\1/p')
# The Rock Blaster component follows the game pin, not pins.txt: the fixture
# pin file is the single source of its commit, archive URL and archive digest.
rock_commit=$(awk '$1 == "lynx_games" { print $2 }' fixtures/pins/rock-blaster.pins)
rock_url=$(awk '$1 == "lynx_games" { print $3 }' fixtures/pins/rock-blaster.pins)
rock_archive=$(awk '$1 == "lynx_games" { print $4 }' fixtures/pins/rock-blaster.pins)

[ "${#cc65_commit}" -eq 40 ] || die 'pins.txt has no cc65 commit'
[ "${#cc65_archive}" -eq 64 ] || die 'pins.txt has no cc65 archive SHA-256'
[ -n "$lynx_version" ] || die 'pins.txt has no lynx-tests version'
[ "${#lynx_commit}" -eq 40 ] || die 'pins.txt has no lynx-tests commit'
[ "${#lynx_archive}" -eq 64 ] || die 'pins.txt has no lynx-tests archive SHA-256'
[ "${#sst_commit}" -eq 40 ] || die 'docs/provenance.md has no SingleStepTests commit'
case $muhtari_commit in
  '' | *[!0-9a-f]*) die 'docs/provenance.md has no single muhtari commit' ;;
esac
[ "${#muhtari_commit}" -ge 7 ] ||
  die 'docs/provenance.md has no muhtari commit'
[ "${#libretro_commit}" -eq 40 ] ||
  die 'docs/provenance.md has no libretro commit'
[ "${#rock_commit}" -eq 40 ] ||
  die 'fixtures/pins/rock-blaster.pins has no lynx_games commit'
[ -n "$rock_url" ] ||
  die 'fixtures/pins/rock-blaster.pins has no lynx_games archive URL'
[ "${#rock_archive}" -eq 64 ] ||
  die 'fixtures/pins/rock-blaster.pins has no lynx_games archive SHA-256'

libretro_text=$(libretro_notice)
printf '%s\n' "$libretro_text" | grep -q 'RetroArch team' ||
  die 'the libretro.h notice no longer names the RetroArch team'
printf '%s\n' "$libretro_text" | grep -q 'Permission is hereby granted' ||
  die 'the libretro.h notice no longer contains the permission grant'

# emit_file FILE: the file's text followed by one newline, inside a fence.
emit_file() {
  printf '```text\n'
  cat "$1"
  printf '\n```\n\n'
}

# emit_text TEXT: a variable's text inside a fence.
emit_text() {
  printf '```text\n%s\n```\n\n' "$1"
}

generate() {
  printf '# Third-party notices\n\n'
  printf 'This file is generated by `scripts/generate-notices.sh` from the repository.\n'
  printf 'Do not edit it by hand; run the script to regenerate it. The notices step\n'
  printf 'of `scripts/check.sh` fails when this tracked copy is stale.\n\n'
  printf 'Lynxplosion-owned work is Apache-2.0 (see `LICENSE`). The sections below\n'
  printf 'list every third-party component, its source and its complete licence text.\n\n'

  printf '## Lynxplosion - Apache-2.0\n\n'
  printf -- '- Component: Lynxplosion\n'
  printf -- '- Version: the repository tree this file is generated from\n'
  printf -- '- Source: `LICENSE`\n'
  printf -- '- Licence: Apache-2.0\n\n'
  printf 'Complete notice text:\n\n'
  emit_file LICENSE

  printf '## muhtari - MIT\n\n'
  printf -- '- Component: muhtari (owner-authored source adapted into this project)\n'
  printf -- '- Version: commit `%s`\n' "$muhtari_commit"
  printf -- '- Source: `docs/provenance.md`, `docs/licenses/muhtari-MIT.txt`\n'
  printf -- '- Licence: MIT\n\n'
  printf 'Complete notice text:\n\n'
  emit_file docs/licenses/muhtari-MIT.txt

  printf '## libretro.h - MIT\n\n'
  printf -- '- Component: libretro API header (`libretro.h`)\n'
  printf -- '- Version: commit `%s`\n' "$libretro_commit"
  printf -- '- Source: `third_party/libretro/libretro.h`\n'
  printf -- '- Licence: MIT\n\n'
  printf 'Complete notice text:\n\n'
  emit_text "$libretro_text"

  printf '## cc65 - zlib\n\n'
  printf -- '- Component: cc65 guest-side C toolchain\n'
  printf -- '- Version: commit `%s`\n' "$cc65_commit"
  printf -- '- Source: https://github.com/cc65/cc65/archive/%s.tar.gz\n' "$cc65_commit"
  printf -- '- Archive SHA-256: `%s`\n' "$cc65_archive"
  printf -- '- Licence: zlib\n\n'
  printf 'Complete notice text:\n\n'
  emit_file docs/licenses/cc65-zlib.txt

  printf '## lynx-tests - MIT\n\n'
  printf -- '- Component: drhelius/lynx-tests test sources\n'
  printf -- '- Version: %s (commit `%s`)\n' "$lynx_version" "$lynx_commit"
  printf -- '- Source: https://github.com/drhelius/lynx-tests/archive/%s.tar.gz\n' "$lynx_commit"
  printf -- '- Archive SHA-256: `%s`\n' "$lynx_archive"
  printf -- '- Licence: MIT\n\n'
  printf 'Complete notice text:\n\n'
  emit_file docs/licenses/lynx-tests-MIT.txt

  printf '## SingleStepTests/65x02 - MIT\n\n'
  printf -- '- Component: SingleStepTests/65x02 per-opcode CPU test vectors\n'
  printf -- '- Version: commit `%s`\n' "$sst_commit"
  printf -- '- Source: `fixtures/vectors/sst65x02/LICENSE`, `fixtures/vectors/sst65x02/`\n'
  printf -- '- Licence: MIT\n\n'
  printf 'Complete notice text:\n\n'
  emit_file fixtures/vectors/sst65x02/LICENSE

  printf '## Rock Blaster (geekychris/lynx_games) - MIT\n\n'
  printf -- '- Component: Rock Blaster homebrew game (geekychris/lynx_games)\n'
  printf -- '- Version: commit `%s`\n' "$rock_commit"
  printf -- '- Source: %s\n' "$rock_url"
  printf -- '- Archive SHA-256: `%s`\n' "$rock_archive"
  printf -- '- Licence: MIT (Copyright (c) 2026 Chris Collins); redacted notice, upstream LICENSE SHA-256 `2de4e47e7d765cb87e91d32a228999b2c902c2ae1afeaf46151a57a6a64c641d`\n\n'
  printf 'Complete notice text:\n\n'
  emit_file docs/licenses/rock-blaster-MIT.txt
}

generate >"$tmp"

if [ "$mode" = 'check' ]; then
  if cmp -s "$out" "$tmp"; then
    printf 'generate-notices: %s is current\n' "$out"
    exit 0
  fi
  printf 'generate-notices: %s is stale; run sh scripts/generate-notices.sh\n' "$out" >&2
  diff -u "$out" "$tmp" | head -n 40 >&2 || true
  exit 1
fi

mv "$tmp" "$out"
printf 'generate-notices: wrote %s\n' "$out"
