#!/bin/sh
# Build a Linux x86-64 libretro preview after scripts/check.sh prepared cc65.
set -eu

case $(uname -s):$(uname -m) in
  Linux:x86_64) ;;
  *) printf 'Deck packaging requires an x86-64 Linux builder\n' >&2; exit 1 ;;
esac
if [ "$#" -ne 1 ] || [ ! -d "$1" ]; then
  printf 'usage: sh scripts/package-deck-preview.sh EXISTING_OUTPUT_DIRECTORY\n' >&2
  exit 2
fi
out=$(cd "$1" && pwd -P)
cd "$(git rev-parse --show-toplevel)"
if [ -n "$(git status --porcelain)" ]; then
  printf 'Deck packaging requires a clean Git checkout\n' >&2
  exit 1
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-deck-package.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
trap 'exit 1' INT TERM
work=$(cd "$work" && pwd -P)
payload=$work/lynxplosion
mkdir "$payload"

config=fixtures/diagnostic/av_probe.cfg
source=fixtures/diagnostic/av_probe.s
manifest=fixtures/manifests/av-probe.manifest
audio_config=fixtures/diagnostic/audio_probe.cfg
audio_source=fixtures/diagnostic/audio_probe.s
audio_manifest=fixtures/manifests/audio-probe.manifest
for tool in ca65 ld65; do
  awk -v path="bin/$tool" '$2 == path {print}' build/pins/cc65/.lynx-build-files >"$work/$tool.sha256"
  (cd build/pins/cc65 && sha256sum -c "$work/$tool.sha256")
done
build/pins/cc65/bin/ca65 --cpu 65SC02 -o "$work/av_probe.o" "$source"
build/pins/cc65/bin/ld65 -C "$config" -o "$payload/av_probe.bll" "$work/av_probe.o"
guest_sha=$(sed -n 's/^av_guest_sha256 = //p' "$manifest")
printf '%s  %s\n' "$guest_sha" "$payload/av_probe.bll" | sha256sum -c -
build/pins/cc65/bin/ca65 --cpu 65SC02 -o "$work/audio_probe.o" "$audio_source"
build/pins/cc65/bin/ld65 -C "$audio_config" -o "$payload/audio_probe.bll" "$work/audio_probe.o"
audio_guest_sha=$(sed -n 's/^av_guest_sha256 = //p' "$audio_manifest")
printf '%s  %s\n' "$audio_guest_sha" "$payload/audio_probe.bll" | sha256sum -c -

sh scripts/build-shim-cart.sh --root "$PWD" --cc65 "$PWD/build/pins/cc65"
shim_sha=$(sed -n 's/^sha256 = //p' fixtures/manifests/shim-cart.manifest)
printf '%s  %s\n' "$shim_sha" build/toolchain/shim-cart.lnx | sha256sum -c -
cp build/toolchain/shim-cart.lnx "$payload/"

cmake -S . -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DLYNX_LIBRETRO=ON
cmake --build "$work/build" --target lynx-libretro-smoke
"$work/build/lynx-libretro-smoke" "$payload/av_probe.bll"
"$work/build/lynx-libretro-smoke" "$payload/audio_probe.bll"
cp "$work/build/lynxplosion_libretro.so" "$payload/"
cp frontend/libretro/lynxplosion_libretro.info LICENSE docs/deck-preview.md "$payload/"
cp docs/licenses/muhtari-MIT.txt "$payload/"
sed -n '12,27s/^ \* \{0,1\}//p' third_party/libretro/libretro.h > "$payload/libretro-MIT.txt"
source_sha=$(git rev-parse HEAD)
printf '%s\n' "$source_sha" > "$payload/SOURCE-COMMIT"
(cd "$payload" && sha256sum lynxplosion_libretro.so lynxplosion_libretro.info av_probe.bll audio_probe.bll shim-cart.lnx LICENSE deck-preview.md muhtari-MIT.txt libretro-MIT.txt SOURCE-COMMIT > SHA256SUMS)

# The archive is deterministic: the commit time, sorted member names and numeric
# ownership make the same tagged tree produce the same bytes. gzip -n keeps the
# member name and mtime out of the compressed stream.
archive=lynxplosion-linux-x86_64.tar.gz
SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD)
export SOURCE_DATE_EPOCH
tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
  -C "$work" -cf "$work/package.tar" lynxplosion
gzip -n <"$work/package.tar" >"$out/$archive"
rm -f "$work/package.tar"
(cd "$out" && sha256sum "$archive" >"$archive.sha256")
archive_sha=$(awk '{print $1}' "$out/$archive.sha256")

# The build receipt is a release sidecar, not an archive member: a file cannot
# carry the SHA-256 of the archive that contains it. It binds the source commit,
# the agreed version, the archive digest and the exact sorted member list.
version=$(sed -n \
  's/^project([^)]*[[:space:]]VERSION[[:space:]]\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\).*/\1/p' \
  CMakeLists.txt | head -n 1)
info_display_version=$(sed -n \
  's/^display_version[[:space:]]*=[[:space:]]*"\{0,1\}\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)"\{0,1\}[[:space:]]*$/\1/p' \
  frontend/libretro/lynxplosion_libretro.info | head -n 1)
if [ -z "$version" ] || [ "$version" != "$info_display_version" ]; then
  printf 'Deck packaging requires one agreed version (CMake %s, .info %s)\n' \
    "${version:-missing}" "${info_display_version:-missing}" >&2
  exit 1
fi
payload_json=$(tar -tzf "$out/$archive" | grep -v '/$' | LC_ALL=C sort |
  awk 'BEGIN { first = 1 } { printf "%s\"%s\"", first ? "" : ",", $0; first = 0 }')
printf '{"schema":1,"source_sha":"%s","version":"%s","archive_sha256":"%s","info_display_version":"%s","payload":[%s]}\n' \
  "$source_sha" "$version" "$archive_sha" "$info_display_version" "$payload_json" \
  >"$out/build-receipt.json"
(cd "$out" && sha256sum "$archive" build-receipt.json > SHA256SUMS)
receipt_sha=$(sed -n 's/.*"archive_sha256":"\([0-9a-f]\{64\}\)".*/\1/p' \
  "$out/build-receipt.json")
if [ "$receipt_sha" != "$archive_sha" ]; then
  printf 'build-receipt.json does not bind the archive it ships with\n' >&2
  exit 1
fi
sh scripts/verify-deck-preview.sh "$out/$archive"
