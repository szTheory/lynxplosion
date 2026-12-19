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
git rev-parse HEAD > "$payload/SOURCE-COMMIT"
(cd "$payload" && sha256sum lynxplosion_libretro.so lynxplosion_libretro.info av_probe.bll audio_probe.bll shim-cart.lnx LICENSE deck-preview.md muhtari-MIT.txt libretro-MIT.txt SOURCE-COMMIT > SHA256SUMS)
archive=lynxplosion-linux-x86_64.tar.gz
tar -C "$work" -czf "$out/$archive" lynxplosion
(cd "$out" && sha256sum "$archive" > "$archive.sha256")
sh scripts/verify-deck-preview.sh "$out/$archive"
