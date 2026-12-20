#!/bin/sh
# Compares two A/V release bundles by the per-stream equality set, run as
#   scripts/compare-release-outputs.sh LEFT RIGHT
#
# The equality set is the 12 non-manifest streams compared by exact size and
# SHA-256, plus av.manifest compared byte-for-byte after removing exactly one
# build_id line. The combined output digest cannot be held equal across
# compilers because av.manifest embeds lynx_build_id(); this script is the
# documented interpretation (see docs/performance.md, "HOST-04 interpretation").
#
# Both inputs must be directories containing exactly the 13 expected streams.
# Nothing is uploaded or written; a failure names the stream or line.
set -eu
LC_ALL=C
export LC_ALL

usage() {
  printf 'usage: %s LEFT RIGHT\n' "${0##*/}" >&2
  exit 2
}
fail() {
  printf 'compare-release-outputs: %s\n' "$*" >&2
  exit 1
}

if [ "$#" -ne 2 ]; then
  usage
fi
left=$1
right=$2

streams='released.raw released.ppm pressed.raw pressed.ppm frames.raw frames.ppm input.timeline input.applied guest.progress audio.pcm audio.wav audio.events'

sha256_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    shasum -a 256 "$1" | awk '{print $1}'
  fi
}

# Exactly the 13 expected streams: no missing and no extra entry.
check_bundle() {
  dir=$1
  if [ ! -d "$dir" ]; then
    fail "not a directory: $dir"
  fi
  missing=
  for name in $streams av.manifest; do
    if [ ! -f "$dir/$name" ]; then
      missing="$missing $name"
    fi
  done
  if [ -n "$missing" ]; then
    fail "$dir: missing stream(s):$missing"
  fi
  extra=
  for path in "$dir"/* "$dir"/.[!.]* "$dir"/..?*; do
    if [ -e "$path" ] || [ -L "$path" ]; then
      name=${path##*/}
      known=0
      for expected_name in $streams av.manifest; do
        if [ "$name" = "$expected_name" ]; then
          known=1
        fi
      done
      if [ "$known" -eq 0 ]; then
        extra="$extra $name"
      fi
    fi
  done
  if [ -n "$extra" ]; then
    fail "$dir: unexpected entry(ies):$extra"
  fi
}

check_bundle "$left"
check_bundle "$right"

for name in $streams; do
  left_size=$(wc -c <"$left/$name" | tr -d ' ')
  right_size=$(wc -c <"$right/$name" | tr -d ' ')
  if [ "$left_size" -ne "$right_size" ]; then
    fail "$name differs (size $left_size vs $right_size)"
  fi
  left_sha=$(sha256_of "$left/$name")
  right_sha=$(sha256_of "$right/$name")
  if [ "$left_sha" != "$right_sha" ]; then
    fail "$name differs ($left_sha vs $right_sha)"
  fi
done

# The manifest carries one compiler-specific build_id line. Require exactly one
# on each side, remove only that line, and compare the remaining bytes exactly.
left_count=$(grep -c '^build_id = ' "$left/av.manifest" || true)
right_count=$(grep -c '^build_id = ' "$right/av.manifest" || true)
if [ "$left_count" != "1" ]; then
  fail "$left/av.manifest: must contain exactly one build_id line (found $left_count)"
fi
if [ "$right_count" != "1" ]; then
  fail "$right/av.manifest: must contain exactly one build_id line (found $right_count)"
fi

left_build_line=$(grep -m1 '^build_id = ' "$left/av.manifest")
right_build_line=$(grep -m1 '^build_id = ' "$right/av.manifest")
left_total=$(wc -c <"$left/av.manifest" | tr -d ' ')
right_total=$(wc -c <"$right/av.manifest" | tr -d ' ')
left_filtered=$((left_total - ${#left_build_line} - 1))
right_filtered=$((right_total - ${#right_build_line} - 1))
if [ "$left_filtered" -ne "$right_filtered" ]; then
  fail "av.manifest differs in non-build_id bytes ($left_filtered vs $right_filtered)"
fi

if ! awk -v leftfile="$left/av.manifest" '
  FILENAME == leftfile {
    if ($0 ~ /^build_id = /) next
    kept++
    left[kept] = $0
    next
  }
  {
    if ($0 ~ /^build_id = /) next
    seen++
    if (seen > kept || $0 != left[seen]) {
      printf "compare-release-outputs: av.manifest differs at line %d: %s\n", FNR, $0 > "/dev/stderr"
      bad = 1
      exit 1
    }
  }
  END {
    if (bad) exit 1
    if (seen != kept) {
      printf "compare-release-outputs: av.manifest differs in non-build_id line count (%d vs %d)\n", kept, seen > "/dev/stderr"
      exit 1
    }
  }
' "$left/av.manifest" "$right/av.manifest"; then
  exit 1
fi

printf 'compare-release-outputs: 12 streams and the manifest minus its build_id line are equal\n'
