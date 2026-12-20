#!/bin/sh
# Build the project-authored cc65 cartridge fixture with the pinned cl65.
#
#   sh scripts/build-shim-cart.sh [--root DIR] [--cc65 DIR]
#
# Writes $root/build/toolchain/shim-cart.lnx from
# $root/fixtures/cart/shim-cart.c. The source is never copied into build/; the
# intermediate .o and .s that cl65 writes in the build directory are removed.
# The output is asserted to exist and to be something other than exactly 512
# bytes (a firmware-like size has no manifest exemption), and its SHA-256 and
# size are printed.
#
# --root defaults to the repository root and --cc65 to $root/build/pins/cc65.
# Every finding is printed as "build-shim-cart: <reason>" on standard error.
# Exit status: 0 clean, 1 findings, 2 usage error.
set -eu

usage() {
  printf 'usage: build-shim-cart.sh [--root DIR] [--cc65 DIR]\n' >&2
  exit 2
}

root=
cc65=
while [ "$#" -gt 0 ]; do
  case "$1" in
    --root)
      [ "$#" -ge 2 ] || usage
      root=$2
      shift 2
      ;;
    --cc65)
      [ "$#" -ge 2 ] || usage
      cc65=$2
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

if [ -z "$root" ]; then
  root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
fi
if [ -z "$cc65" ]; then
  cc65=$root/build/pins/cc65
fi

source_file=$root/fixtures/cart/shim-cart.c
out_dir=$root/build/toolchain
out=$out_dir/shim-cart.lnx

finding() {
  printf 'build-shim-cart: %s\n' "$1" >&2
  exit 1
}

sha_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha_out=$(sha256sum "$1")
  else
    sha_out=$(shasum -a 256 "$1")
  fi
  printf '%s\n' "${sha_out%% *}"
}

[ -f "$source_file" ] || finding "the cart source $source_file is missing"
[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65/bin/cl65"

mkdir -p "$out_dir"
rm -f "$out" "$out_dir/shim-cart.o" "$out_dir/shim-cart.s"

# Run from the output directory so cl65 writes its intermediates there (and
# they are removed below), never beside the source or in the repository root.
(
  cd "$out_dir" &&
    env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$out_dir" CC65_HOME="$cc65" \
      cl65 -t lynx -o shim-cart.lnx "$source_file"
) || finding "cl65 failed to build $source_file"

rm -f "$out_dir/shim-cart.o" "$out_dir/shim-cart.s"

[ -f "$out" ] || finding "cl65 produced no build/toolchain/shim-cart.lnx"

size=$(wc -c <"$out" | tr -d ' ')
[ "$size" -ne 512 ] || finding "the built cartridge is exactly 512 bytes; change the fixture"

printf 'shim-cart sha256 = %s\n' "$(sha_of "$out")"
printf 'shim-cart size = %s\n' "$size"
