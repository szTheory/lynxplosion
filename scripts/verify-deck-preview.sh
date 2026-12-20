#!/bin/sh
# Verify a shipped Deck preview archive against its sidecar and exact payload.
#
#   sh scripts/verify-deck-preview.sh ARCHIVE [WORK] [--archive-only] [--with-game]
#
# Checks, in order:
#   1. the .sha256 sidecar matches the archive byte for byte;
#   2. the archive members equal the exact payload list (the 11 demo members,
#      plus five Rock Blaster members when --with-game is set);
#   3. the extracted payload passes sha256sum -c SHA256SUMS;
#   4. SHA256SUMS lists every payload file except itself exactly once and
#      names no unknown member;
#   5. the extracted lynxplosion_libretro.so is a non-empty regular file;
#   6. on Linux x86-64 (unless --archive-only) the extracted .so is compiled
#      with frontend/libretro/smoke.c and run on the three extracted demos, and
#      on rock_blaster.lnx when --with-game is set.
# Other hosts perform checks 1-5 and print that the extracted-core re-run is
# Linux x86-64 only. WORK defaults to a fresh temporary directory; a
# caller-supplied WORK is created but never removed.
set -eu

usage() {
  printf 'usage: verify-deck-preview.sh ARCHIVE [WORK] [--archive-only] [--with-game]\n' >&2
  exit 2
}

archive=
work=
archive_only=false
with_game=false
while [ "$#" -gt 0 ]; do
  case $1 in
    --archive-only)
      archive_only=true
      shift
      ;;
    --with-game)
      with_game=true
      shift
      ;;
    -*)
      usage
      ;;
    *)
      if [ -z "$archive" ]; then
        archive=$1
      elif [ -z "$work" ]; then
        work=$1
      else
        usage
      fi
      shift
      ;;
  esac
done
[ -n "$archive" ] || usage
if [ ! -f "$archive" ]; then
  printf 'verify-deck-preview: archive not found: %s\n' "$archive" >&2
  exit 1
fi

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
repo=$(CDPATH='' cd -- "$script_dir/.." && pwd -P)
archive_dir=$(CDPATH='' cd -- "$(dirname -- "$archive")" && pwd -P)
archive_name=$(basename -- "$archive")

if [ -z "$work" ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-deck-verify.XXXXXX")
  trap 'rm -rf -- "$work"' EXIT
else
  mkdir -p "$work"
fi
work=$(CDPATH='' cd -- "$work" && pwd -P)

check_sums() {
  directory=$1
  sums=$2
  if command -v sha256sum >/dev/null 2>&1; then
    (cd "$directory" && sha256sum -c "$sums")
  else
    (cd "$directory" && shasum -a 256 -c "$sums")
  fi
}

# 1. The sidecar covers the archive byte for byte.
if ! check_sums "$archive_dir" "$archive_name.sha256" >"$work/sidecar.log" 2>&1; then
  cat "$work/sidecar.log" >&2
  printf 'verify-deck-preview: archive checksum does not match its sidecar\n' >&2
  exit 1
fi

# 2. The member list is exact. The single flat lynxplosion/ directory entry is
# not a payload member; any other unexpected entry stays in the comparison.
tar -tzf "$archive" | grep -vx 'lynxplosion/' | LC_ALL=C sort >"$work/archive-members"
{
  cat <<'EOF'
lynxplosion/LICENSE
lynxplosion/SHA256SUMS
lynxplosion/SOURCE-COMMIT
lynxplosion/audio_probe.bll
lynxplosion/av_probe.bll
lynxplosion/deck-preview.md
lynxplosion/libretro-MIT.txt
lynxplosion/lynxplosion_libretro.info
lynxplosion/lynxplosion_libretro.so
lynxplosion/muhtari-MIT.txt
lynxplosion/shim-cart.lnx
EOF
  if [ "$with_game" = true ]; then
    cat <<'EOF'
lynxplosion/ROCK-BLASTER-BUILD.md
lynxplosion/cc65-zlib.txt
lynxplosion/rock-blaster-MIT.txt
lynxplosion/rock_blaster.lbl
lynxplosion/rock_blaster.lnx
EOF
  fi
} >"$work/expected-members"
LC_ALL=C sort -o "$work/expected-members" "$work/expected-members"
if ! cmp -s "$work/archive-members" "$work/expected-members"; then
  printf 'verify-deck-preview: archive members differ from the expected payload\n' >&2
  diff -u "$work/expected-members" "$work/archive-members" >&2 || true
  exit 1
fi

# 3. The extracted payload matches its own SHA256SUMS.
extract=$work/extract
mkdir -p "$extract"
tar -xzf "$archive" -C "$extract"
payload=$extract/lynxplosion
if [ ! -d "$payload" ]; then
  printf 'verify-deck-preview: the archive has no lynxplosion/ payload directory\n' >&2
  exit 1
fi
if ! check_sums "$payload" SHA256SUMS >"$work/payload-sums.log" 2>&1; then
  cat "$work/payload-sums.log" >&2
  printf 'verify-deck-preview: extracted payload does not match SHA256SUMS\n' >&2
  exit 1
fi

# 4. SHA256SUMS is complete: every payload file except itself is listed exactly
# once, and every listed name exists. sha256sum -c alone ignores unlisted files.
: >"$work/payload-names"
for path in "$payload"/*; do
  if [ -f "$path" ]; then
    name=${path##*/}
    if [ "$name" != SHA256SUMS ]; then
      printf '%s\n' "$name" >>"$work/payload-names"
    fi
  fi
done
LC_ALL=C sort -o "$work/payload-names" "$work/payload-names"
awk '{print $2}' "$payload/SHA256SUMS" | LC_ALL=C sort >"$work/sums-names"

while IFS= read -r name; do
  count=$(grep -cxF -- "$name" "$work/sums-names" || true)
  if [ "$count" -eq 0 ]; then
    printf 'verify-deck-preview: SHA256SUMS does not list %s\n' "$name" >&2
    exit 1
  fi
  if [ "$count" -gt 1 ]; then
    printf 'verify-deck-preview: SHA256SUMS lists more than once %s\n' "$name" >&2
    exit 1
  fi
done <"$work/payload-names"

while IFS= read -r name; do
  if [ -n "$name" ] && [ ! -f "$payload/$name" ]; then
    printf 'verify-deck-preview: SHA256SUMS names an unknown member %s\n' "$name" >&2
    exit 1
  fi
done <"$work/sums-names"

# 5. No build-tree fallback: the extracted core must be a non-empty regular
# file on every host, before the platform branch.
lib=$payload/lynxplosion_libretro.so
if [ ! -f "$lib" ] || [ -L "$lib" ] || [ ! -s "$lib" ]; then
  printf 'verify-deck-preview: extracted lynxplosion_libretro.so is missing or empty\n' >&2
  exit 1
fi

# 6. Re-run the shipped core, never the build-tree copy.
case $(uname -s):$(uname -m) in
  Linux:x86_64)
    if [ "$archive_only" = true ]; then
      printf 'verify-deck-preview: archive checks passed; extracted-core re-run skipped (--archive-only)\n'
      exit 0
    fi
    cc=${CC:-cc}
    smoke=$work/smoke
    if ! "$cc" -std=c17 -I "$repo/third_party/libretro" -I "$repo/frontend/libretro" \
      -Wl,-rpath,"$payload" \
      "$repo/frontend/libretro/smoke.c" "$lib" -o "$smoke" \
      >"$work/compile.log" 2>&1; then
      cat "$work/compile.log" >&2
      printf 'verify-deck-preview: could not compile the smoke harness against the extracted core\n' >&2
      exit 1
    fi
    smoke_one() {
      demo=$1
      if ! LD_LIBRARY_PATH="$payload${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
        "$smoke" "$payload/$demo" >"$work/smoke-$demo.log" 2>&1; then
        cat "$work/smoke-$demo.log" >&2
        printf 'verify-deck-preview: extracted core failed on %s\n' "$demo" >&2
        exit 1
      fi
    }
    for demo in av_probe.bll audio_probe.bll shim-cart.lnx; do
      smoke_one "$demo"
    done
    if [ "$with_game" = true ]; then
      smoke_one rock_blaster.lnx
    fi
    printf 'verify-deck-preview: archive checks and extracted-core re-run passed\n'
    ;;
  *)
    if [ "$archive_only" = true ]; then
      printf 'verify-deck-preview: archive checks passed; extracted-core re-run skipped (--archive-only)\n'
    else
      printf 'verify-deck-preview: archive checks passed; extracted-core re-run is Linux x86-64 only\n'
    fi
    ;;
esac
