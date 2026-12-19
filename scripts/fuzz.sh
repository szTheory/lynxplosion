#!/bin/sh
# Local libFuzzer lane (HOST-06).
#
# Builds exactly the Clang fuzz preset from CMakePresets.json and runs one or
# both harnesses for a bounded wall time over an untracked, project-authored
# corpus. A crash artifact is written under fuzz/artifacts/ (also untracked)
# and is the input to a named test mutation; it is never committed. Nothing
# here publishes, uploads or reads owner data.
#
# Set LYNX_FUZZ_CC to a Clang whose libFuzzer runtime is installed when the
# default `clang` on PATH has none (common for Apple's command-line Clang).
# Set LYNX_FUZZ_SANITIZERS to lower the instrumentation set on a host whose
# compiler-rt AddressSanitizer cannot initialise; docs/fuzzing.md records why.
set -eu

cd "$(dirname "$0")/.."

usage() {
  cat <<'EOF'
usage: sh scripts/fuzz.sh [--seconds N] [--harness NAME]

Builds the Clang fuzz preset and runs the selected libFuzzer harness for a
bounded wall time over the untracked corpus in fuzz/corpus/.

  --seconds N     per-harness time limit in seconds (default 60)
  --harness NAME  fuzz_load_bll, fuzz_snapshot_restore, fuzz_load_lnx,
                  fuzz_cart_eeprom or all (default all)
  --help          print this text and exit

The corpus is project-authored and untracked; every crash artifact goes to
fuzz/artifacts/ and becomes a named mutation in tests/api/test_api.c.
EOF
}

seconds=60
harness=all
while [ "$#" -gt 0 ]; do
  case "$1" in
    --seconds)
      [ "$#" -ge 2 ] || { printf 'fuzz: --seconds needs a value\n' >&2; exit 2; }
      seconds=$2
      shift 2
      ;;
    --harness)
      [ "$#" -ge 2 ] || { printf 'fuzz: --harness needs a value\n' >&2; exit 2; }
      harness=$2
      shift 2
      ;;
    --help|-h)
      usage
      exit 0
      ;;
    *)
      printf 'fuzz: unknown argument: %s\n' "$1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

case "$seconds" in
  ''|*[!0-9]*) printf 'fuzz: --seconds must be a non-negative integer\n' >&2; exit 2 ;;
esac
case "$harness" in
  all|fuzz_load_bll|fuzz_snapshot_restore|fuzz_load_lnx|fuzz_cart_eeprom) : ;;
  *) printf 'fuzz: unknown harness: %s\n' "$harness" >&2; exit 2 ;;
esac

build_dir=build/fuzz
corpus_root=fuzz/corpus
artifact_root=fuzz/artifacts

mkdir -p "$corpus_root/fuzz_load_bll" "$corpus_root/fuzz_snapshot_restore" \
  "$corpus_root/fuzz_load_lnx" "$corpus_root/fuzz_cart_eeprom" "$artifact_root"

# Appends $1 zero bytes to the file named $2, using octal escapes.
write_zeros() {
  count=$1
  file=$2
  while [ "$count" -gt 0 ]; do
    printf '\000' >>"$file"
    count=$((count - 1))
  done
}

# Project-authored seeds. A seed is only written when absent so a fuzzer-grown
# corpus is not reset; none of these bytes are rights-bearing.
load_seed="$corpus_root/fuzz_load_bll/minimal.bll"
if [ ! -f "$load_seed" ]; then
  # 80 08 marker, load address 0x0200, length 12, "BS93", branch-to-self.
  printf '\200\010\002\000\000\014BS93\200\376' >"$load_seed"
fi
clean_seed="$corpus_root/fuzz_snapshot_restore/clean.seed"
if [ ! -f "$clean_seed" ]; then
  # Mode 0 (payload) with no mutation: the harness restores its clean seed.
  printf '\000' >"$clean_seed"
fi
header_seed="$corpus_root/fuzz_snapshot_restore/header.seed"
if [ ! -f "$header_seed" ]; then
  # Mode 1 (header), field 0 (magic), byte 0, xor 0xff.
  printf '\001\000\000\377' >"$header_seed"
fi

lnx_seed="$corpus_root/fuzz_load_lnx/header.lnx"
if [ ! -f "$lnx_seed" ]; then
  # 64-byte header (LYNX, page0 512, page1 0, version 1, byte 60 zero) and 64
  # zero data bytes. There is no JMP and no vector, so the direct loader
  # refuses and the shim loader refuses at the stage-1 signature.
  printf 'LYNX\000\002\000\000\001\000' >"$lnx_seed"
  write_zeros 118 "$lnx_seed"
fi
shim_seed="$corpus_root/fuzz_load_lnx/shim.lnx"
if [ ! -f "$shim_seed" ]; then
  # 64-byte header (LYNX, page0 1024, page1 0, version 1, byte 60 zero) and
  # 530 data bytes: the pinned 52-byte stage-1 signature then 478 zero bytes.
  # The top-512 window is beyond the supplied data, so the shim loader accepts.
  printf 'LYNX\000\004\000\000\001\000' >"$shim_seed"
  write_zeros 54 "$shim_seed"
  printf '\377\266\273\202\325\237\110\317\043\067\216\007\070\365\266\060\326\057\022\051\237\103\133\056\365\146\134\333\223\032\170\125\136\311\015\162\033\351\330\115\057\344\225\300\117\177\033\146\213\247\374\041' >>"$shim_seed"
  write_zeros 478 "$shim_seed"
fi
cart_guest_seed="$corpus_root/fuzz_cart_eeprom/guest.seed"
if [ ! -f "$cart_guest_seed" ]; then
  # Operation 0 (bounded guest time) with selector index 0 (no EEPROM).
  printf '\000\000' >"$cart_guest_seed"
fi
cart_snapshot_seed="$corpus_root/fuzz_cart_eeprom/snapshot.seed"
if [ ! -f "$cart_snapshot_seed" ]; then
  # Operation 3 (snapshot round trip) with selector index 3 (93C86).
  printf '\003\003' >"$cart_snapshot_seed"
fi

# LYNX_FUZZ_CC names a Clang when the default has no libFuzzer runtime.
# LYNX_FUZZ_SANITIZERS lowers the instrumentation set on a host whose
# compiler-rt AddressSanitizer cannot initialise; docs/fuzzing.md records why.
set --
if [ -n "${LYNX_FUZZ_CC:-}" ]; then
  set -- "$@" "-DCMAKE_C_COMPILER=$LYNX_FUZZ_CC"
fi
if [ -n "${LYNX_FUZZ_SANITIZERS:-}" ]; then
  set -- "$@" "-DLYNX_FUZZ_SANITIZERS=$LYNX_FUZZ_SANITIZERS"
fi
cmake --preset fuzz "$@"

cache="$build_dir/CMakeCache.txt"
if [ ! -f "$cache" ]; then
  printf 'fuzz: %s was not written; the fuzz preset did not configure\n' "$cache" >&2
  exit 1
fi
compiler=$(sed -n 's/^CMAKE_C_COMPILER:[A-Z]*=//p' "$cache" | head -n 1)
if [ -z "$compiler" ]; then
  printf 'fuzz: the fuzz preset recorded no C compiler\n' >&2
  exit 1
fi

# Preflight the libFuzzer runtime before building, so a toolchain without it
# fails with an actionable message instead of a linker error.
probe_dir="$build_dir/probe"
mkdir -p "$probe_dir"
printf 'int LLVMFuzzerTestOneInput(const unsigned char *data, unsigned long size) { return (data != 0 && size == 0u) ? 1 : 0; }\n' >"$probe_dir/probe.c"
if ! "$compiler" -fsanitize=fuzzer "$probe_dir/probe.c" -o "$probe_dir/probe" 2>"$probe_dir/probe.err"; then
  {
    printf 'fuzz: %s cannot link the libFuzzer runtime.\n' "$compiler"
    printf 'fuzz: the toolchain reported:\n'
    sed 's/^/fuzz:   /' "$probe_dir/probe.err"
    printf 'fuzz: install a Clang with libFuzzer and name it explicitly, for example:\n'
    printf 'fuzz:   brew install llvm\n'
    printf "fuzz:   LYNX_FUZZ_CC=\"\$(brew --prefix llvm)/bin/clang\" sh scripts/fuzz.sh --seconds 300\n"
  } >&2
  exit 1
fi

cmake --build --preset fuzz

run_one() {
  name=$1
  printf '== fuzz %s: %ss, corpus %s/%s\n' "$name" "$seconds" "$corpus_root" "$name"
  "$build_dir/fuzz/$name" "$corpus_root/$name" \
    "-max_total_time=$seconds" -rss_limit_mb=2048 \
    "-artifact_prefix=$artifact_root/$name-" -print_final_stats=1
}

if [ "$harness" = all ] || [ "$harness" = fuzz_load_bll ]; then
  run_one fuzz_load_bll
fi
if [ "$harness" = all ] || [ "$harness" = fuzz_snapshot_restore ]; then
  run_one fuzz_snapshot_restore
fi
if [ "$harness" = all ] || [ "$harness" = fuzz_load_lnx ]; then
  run_one fuzz_load_lnx
fi
if [ "$harness" = all ] || [ "$harness" = fuzz_cart_eeprom ]; then
  run_one fuzz_cart_eeprom
fi

printf 'fuzz: bounded run complete; artifacts (if any) are under %s/\n' "$artifact_root"
