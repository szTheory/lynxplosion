#!/bin/sh
# Build the project-authored cc65 cartridge fixture with the pinned cc65 V2.19.
#
#   sh scripts/build-shim-cart-v219.sh [--out DIR] [--harness PATH]
#
# Writes DIR/shim-cart-v219.lnx from fixtures/cart/shim-cart.c with the
# toolchain built by scripts/build-cc65-v219.sh. --out defaults to
# build/toolchain; the blocker and boot records land beside the fixture in the
# same directory. The intermediate .o and .s files cl65 writes in the build
# directory are removed.
#
# A toolchain blocker, a cl65 failure, a missing fixture or a 512-byte fixture
# is a named blocker, never an unrecorded nonzero exit: the first line of
# build/toolchain/shim-cart-v219.build-blocker names the stage. The build-blocker
# route leaves no .lnx or intermediate behind. With --harness the built fixture
# is booted through the shim; a boot failure writes
# build/toolchain/shim-cart-v219.boot-blocker with the observed markers and then
# removes the unmanifested fixture. Every run clears the stale records first, so
# exactly one record reflects the latest run.
#
# When fixtures/manifests/shim-cart-v219.manifest exists, its sha256 must equal
# the built fixture: a mismatch is a finding (the recorded identity is stale).
#
# Exit status: 0 on success or a recorded blocker, 1 on a stale manifest or an
# argument error.
set -eu
set -f

usage() {
  printf 'usage: build-shim-cart-v219.sh [--out DIR] [--harness PATH]\n' >&2
  exit 2
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
out_dir=$root/build/toolchain
harness=
while [ "$#" -gt 0 ]; do
  case $1 in
    --out)
      [ "$#" -ge 2 ] || usage
      out_dir=$2
      shift 2
      ;;
    --harness)
      [ "$#" -ge 2 ] || usage
      harness=$2
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done
case $out_dir in
  /*) ;;
  *) out_dir=$PWD/$out_dir ;;
esac
if [ -n "$harness" ]; then
  case $harness in
    /*) ;;
    *) harness=$PWD/$harness ;;
  esac
fi

cc65=$root/build/pins/cc65-v219
source_file=$root/fixtures/cart/shim-cart.c
out=$out_dir/shim-cart-v219.lnx
build_blocker=$out_dir/shim-cart-v219.build-blocker
boot_blocker=$out_dir/shim-cart-v219.boot-blocker
boot_record=$out_dir/shim-cart-v219.boot
toolchain_blocker=$cc65/.lynx-blocker
manifest=$root/fixtures/manifests/shim-cart-v219.manifest

sha_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    so_out=$(sha256sum "$1")
  else
    so_out=$(shasum -a 256 "$1")
  fi
  printf '%s\n' "${so_out%% *}"
}

remove_intermediates() {
  rm -f "$out_dir/shim-cart-v219.o" "$out_dir/shim-cart-v219.s" \
    "$out_dir/shim-cart.o" "$out_dir/shim-cart.s" \
    "$root/fixtures/cart/shim-cart.o" "$root/fixtures/cart/shim-cart.s" \
    "$root/fixtures/cart/shim-cart-v219.o" "$root/fixtures/cart/shim-cart-v219.s"
}

# Write the build blocker with the named stage, the exact command, the exit
# status and the last 20 output lines, then print its first line.
write_build_blocker() {
  wb_stage=$1
  wb_status=$2
  wb_command=$3
  wb_log=$4
  {
    printf 'shim-cart-v219: BLOCKER build %s\n' "$wb_stage"
    printf 'exit status: %s\n' "$wb_status"
    printf 'command: %s\n' "$wb_command"
    tail -n 20 "$wb_log"
  } >"$build_blocker"
  printf 'shim-cart-v219: BLOCKER build %s\n' "$wb_stage"
}

mkdir -p "$out_dir"
rm -f "$build_blocker" "$boot_blocker" "$boot_record"

if [ -f "$toolchain_blocker" ]; then
  rm -f "$boot_record" "$boot_blocker"
  printf 'shim-cart-v219: BLOCKER (toolchain)\n'
  exit 0
fi

[ -f "$source_file" ] || {
  log=$(mktemp "${TMPDIR:-/tmp}/shim-cart-v219.XXXXXX")
  printf 'shim-cart-v219: the cart source is missing\n' >"$log"
  write_build_blocker missing 0 "cl65 -t lynx -o shim-cart-v219.lnx $source_file" "$log"
  rm -f "$log"
  exit 0
}

rm -f "$out"
remove_intermediates

log=$(mktemp "${TMPDIR:-/tmp}/shim-cart-v219.XXXXXX")
trap 'rm -f "$log"' EXIT

build_command="env -i PATH=$cc65/bin:/usr/bin:/bin HOME=$out_dir CC65_HOME=$cc65 cl65 -t lynx -o shim-cart-v219.lnx $source_file"
if (
  cd "$out_dir" &&
    env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$out_dir" CC65_HOME="$cc65" \
      cl65 -t lynx -o shim-cart-v219.lnx "$source_file"
) >"$log" 2>&1; then
  build_rc=0
else
  build_rc=$?
fi
remove_intermediates

if [ "$build_rc" -ne 0 ]; then
  rm -f "$out"
  remove_intermediates
  write_build_blocker cl65 "$build_rc" "$build_command" "$log"
  exit 0
fi

if [ ! -f "$out" ]; then
  write_build_blocker missing 0 "$build_command" "$log"
  exit 0
fi

size=$(wc -c <"$out" | tr -d ' ')
if [ "$size" -eq 512 ]; then
  rm -f "$out"
  remove_intermediates
  write_build_blocker size-512 0 "$build_command" "$log"
  exit 0
fi

fixture_sha=$(sha_of "$out")
printf 'shim-cart-v219: lnx %s %s\n' "$fixture_sha" "$size"

if [ -f "$manifest" ]; then
  want=$(sed -n 's/^sha256 = \([0-9a-f]\{64\}\)$/\1/p' "$manifest" | head -n 1)
  if [ "$want" != "$fixture_sha" ]; then
    printf 'shim-cart-v219: manifest sha256 %s differs from the built %s\n' \
      "${want:-missing}" "$fixture_sha" >&2
    exit 1
  fi
fi

if [ -n "$harness" ]; then
  boot_log=$(mktemp "${TMPDIR:-/tmp}/shim-cart-v219-boot.XXXXXX")
  if "$harness" --content "$out" --format lnx --profile none --markers \
    --ladder "$root/fixtures/compat/ladder.txt" >"$boot_log" 2>&1; then
    printf 'shim-cart-v219: BOOT ok 8000=53 8001=a5\n' >"$boot_record"
    printf 'shim-cart-v219: BOOT ok 8000=53 8001=a5\n'
  else
    boot_rc=$?
    markers=$(sed -n \
      's/^MARKER 8000=\([0-9a-fA-F][0-9a-fA-F]\) 8001=\([0-9a-fA-F][0-9a-fA-F]\).*/\1 \2/p' \
      "$boot_log" | head -n 1)
    if [ -n "$markers" ]; then
      seen_8000=${markers% *}
      seen_8001=${markers#* }
    else
      seen_8000=unknown
      seen_8001=unknown
    fi
    {
      printf 'shim-cart-v219: BLOCKER boot 8000=%s 8001=%s\n' "$seen_8000" "$seen_8001"
      printf 'exit status: %s\n' "$boot_rc"
      printf 'command: %s --content %s --format lnx --profile none --markers --ladder %s\n' \
        "$harness" "$out" "$root/fixtures/compat/ladder.txt"
      tail -n 20 "$boot_log"
    } >"$boot_blocker"
    rm -f "$out"
    remove_intermediates
    printf 'shim-cart-v219: BLOCKER boot 8000=%s 8001=%s\n' "$seen_8000" "$seen_8001"
  fi
  rm -f "$boot_log"
fi

exit 0
