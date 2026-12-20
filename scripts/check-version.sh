#!/bin/sh
# Version identity gate: one release version, agreed by every place that
# records it.
#
#   sh scripts/check-version.sh [--root DIR]
#
# Reads, under DIR (default: the repository):
#   - CMakeLists.txt: project(<name> VERSION X.Y.Z ...)
#   - frontend/libretro/lynxplosion_libretro.info: display_version = "X.Y.Z"
#   - .release-please-manifest.json: "." : "X.Y.Z" (only when the file exists)
# Requires every present value to agree. When GITHUB_REF_TYPE=tag, requires
# GITHUB_REF_NAME to be vX.Y.Z, so a tag can never publish a different version.
# Prints one line per check. Exit status: 0 clean, 1 findings, 2 usage error.
#
# Fault prevented: a tag or release whose CMake version, RetroArch display
# version and release-please manifest disagree, or a tag whose name does not
# name the version it publishes.
LC_ALL=C
export LC_ALL

usage() {
  printf 'usage: check-version.sh [--root DIR]\n' >&2
  exit 2
}

here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/.." && pwd -P)
while [ $# -gt 0 ]; do
  case "$1" in
    --root)
      [ $# -ge 2 ] || usage
      root=$(cd "$2" 2>/dev/null && pwd -P) || {
        printf 'check-version: --root %s: not a directory\n' "$2" >&2
        exit 2
      }
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

status=0

# The CMake project version is the authoritative software version.
cmake=$root/CMakeLists.txt
cmake_version=
if [ ! -f "$cmake" ]; then
  printf 'check-version: CMakeLists.txt: cannot read the project version\n' >&2
  status=1
else
  cmake_version=$(sed -n \
    's/^project([^)]*[[:space:]]VERSION[[:space:]]\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\).*/\1/p' \
    "$cmake" | head -n 1)
  if [ -z "$cmake_version" ]; then
    printf 'check-version: CMakeLists.txt: cannot read the project version\n' >&2
    status=1
  else
    printf 'check-version: CMakeLists.txt: project version %s\n' "$cmake_version"
  fi
fi

# RetroArch shows this value, so it must be the same version.
info=$root/frontend/libretro/lynxplosion_libretro.info
info_version=
if [ ! -f "$info" ]; then
  printf 'check-version: frontend/libretro/lynxplosion_libretro.info: cannot read display_version\n' >&2
  status=1
else
  info_version=$(sed -n \
    's/^display_version[[:space:]]*=[[:space:]]*"\{0,1\}\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)"\{0,1\}[[:space:]]*$/\1/p' \
    "$info" | head -n 1)
  if [ -z "$info_version" ]; then
    printf 'check-version: frontend/libretro/lynxplosion_libretro.info: cannot read display_version\n' >&2
    status=1
  else
    printf 'check-version: frontend/libretro/lynxplosion_libretro.info: display_version %s\n' \
      "$info_version"
  fi
fi

# release-please is optional in this repository, but when its manifest exists
# it is another recorded version and must agree.
manifest=$root/.release-please-manifest.json
manifest_version=
if [ -f "$manifest" ]; then
  manifest_version=$(sed -n \
    's/.*"\."[[:space:]]*:[[:space:]]*"\([0-9][0-9]*\.[0-9][0-9]*\.[0-9][0-9]*\)".*/\1/p' \
    "$manifest" | head -n 1)
  if [ -z "$manifest_version" ]; then
    printf 'check-version: .release-please-manifest.json: cannot read the "." version\n' >&2
    status=1
  else
    printf 'check-version: .release-please-manifest.json: version %s\n' "$manifest_version"
  fi
fi

if [ -n "$cmake_version" ] && [ -n "$info_version" ] &&
  [ "$info_version" != "$cmake_version" ]; then
  printf 'check-version: version mismatch: CMakeLists.txt has %s but frontend/libretro/lynxplosion_libretro.info has %s\n' \
    "$cmake_version" "$info_version" >&2
  status=1
fi
if [ -n "$cmake_version" ] && [ -n "$manifest_version" ] &&
  [ "$manifest_version" != "$cmake_version" ]; then
  printf 'check-version: version mismatch: CMakeLists.txt has %s but .release-please-manifest.json has %s\n' \
    "$cmake_version" "$manifest_version" >&2
  status=1
fi
if [ "$status" -eq 0 ] && [ -n "$cmake_version" ]; then
  printf 'check-version: version %s\n' "$cmake_version"
fi

# A tag is a promise about the version it publishes.
if [ "${GITHUB_REF_TYPE:-}" = "tag" ]; then
  ref_name=${GITHUB_REF_NAME:-}
  if [ -z "$ref_name" ]; then
    printf 'check-version: GITHUB_REF_TYPE=tag but GITHUB_REF_NAME is empty\n' >&2
    status=1
  elif [ -z "$cmake_version" ]; then
    printf 'check-version: cannot compare tag %s without a project version\n' "$ref_name" >&2
    status=1
  elif [ "$ref_name" != "v$cmake_version" ]; then
    printf 'check-version: GITHUB_REF_NAME %s does not match version %s (expected v%s)\n' \
      "$ref_name" "$cmake_version" "$cmake_version" >&2
    status=1
  else
    printf 'check-version: tag %s matches version %s\n' "$ref_name" "$cmake_version"
  fi
fi

exit "$status"
