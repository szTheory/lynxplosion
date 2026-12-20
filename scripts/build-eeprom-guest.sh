#!/bin/sh
# Build the six project-authored EEPROM bit-bang guest images with the pinned
# cl65 and patch each .lnx byte 60 to the matching selector.
#
#   sh scripts/build-eeprom-guest.sh [--root DIR] [--cc65 DIR]
#
# Writes $root/build/toolchain/eeprom/<name>.lnx from
# $root/fixtures/eeprom/eeprom-guest.c. The source is never copied into build/;
# the intermediate .o and .s that cl65 writes in the output directory are
# removed. Each output is asserted to exist and to be something other than
# exactly 512 bytes, and its SHA-256 and size are printed.
#
# The six variants are 93c46-16, 93c66-16, 93c86-16 and the 8-bit organization
# 93c46-8, 93c66-8, 93c86-8. Byte 60 is patched with dd after the link because
# the selector is container metadata, not a compiled constant.
#
# --root defaults to the repository root and --cc65 to $root/build/pins/cc65.
# Every finding is printed as "build-eeprom-guest: <reason>" on standard error.
# Exit status: 0 clean, 1 findings, 2 usage error.
set -eu

usage() {
  printf 'usage: build-eeprom-guest.sh [--root DIR] [--cc65 DIR]\n' >&2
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

source_file=$root/fixtures/eeprom/eeprom-guest.c
out_dir=$root/build/toolchain/eeprom

finding() {
  printf 'build-eeprom-guest: %s\n' "$1" >&2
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

[ -f "$source_file" ] || finding "the guest source $source_file is missing"
[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65/bin/cl65"

mkdir -p "$out_dir"

# build_one NAME DEVICE ORG8 SELECTOR: build one variant and patch byte 60.
# SELECTOR is the three-digit octal byte value: 001, 003, 005 for the 16-bit
# organization and 201, 203, 205 (0x81, 0x83, 0x85) for the 8-bit one.
build_one() {
  name=$1
  device=$2
  org8=$3
  selector=$4
  out=$out_dir/$name.lnx

  rm -f "$out" "$out_dir/$name.o" "$out_dir/$name.s"
  (
    cd "$out_dir" &&
      env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$out_dir" CC65_HOME="$cc65" \
        cl65 -t lynx -DDEVICE="$device" -DORG8="$org8" -o "$name.lnx" "$source_file"
  ) || finding "cl65 failed to build $name"
  rm -f "$out_dir/$name.o" "$out_dir/$name.s"

  [ -f "$out" ] || finding "cl65 produced no build/toolchain/eeprom/$name.lnx"

  if ! printf '%b' "\\$selector" | dd of="$out" bs=1 seek=60 conv=notrunc 2>/dev/null; then
    finding "could not patch byte 60 for $name"
  fi

  size=$(wc -c <"$out" | tr -d ' ')
  [ "$size" -ne 512 ] || finding "the built image $name is exactly 512 bytes; change the guest"

  printf 'eeprom guest sha256 %s %s\n' "$name" "$(sha_of "$out")"
  printf 'eeprom guest size %s %s\n' "$name" "$size"
}

build_one 93c46-16 46 0 001
build_one 93c66-16 66 0 003
build_one 93c86-16 86 0 005
build_one 93c46-8 46 1 201
build_one 93c66-8 66 1 203
build_one 93c86-8 86 1 205
