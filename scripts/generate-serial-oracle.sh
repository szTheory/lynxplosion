#!/bin/sh
set -eu

# Generate or recheck source expectations for the four pinned serial suites.
# Format 1 preserves every upstream result byte while marking checked, raw,
# suite-described extra, and reserved rows explicitly.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SUITE=
SOURCE_ARG=
OUT_ARG=
VERIFY_ARG=

usage() {
  printf 'usage: sh scripts/generate-serial-oracle.sh --suite uart|uart2|uart3|timers2 (--out FILE | --verify FILE) [--source DIR]\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --suite)
      if [ "$#" -lt 2 ] || [ -n "$SUITE" ]; then usage; fi
      SUITE=$2
      shift 2
      ;;
    --source)
      if [ "$#" -lt 2 ] || [ -n "$SOURCE_ARG" ]; then usage; fi
      SOURCE_ARG=$2
      shift 2
      ;;
    --out)
      if [ "$#" -lt 2 ] || [ -n "$OUT_ARG" ]; then usage; fi
      OUT_ARG=$2
      shift 2
      ;;
    --verify)
      if [ "$#" -lt 2 ] || [ -n "$VERIFY_ARG" ]; then usage; fi
      VERIFY_ARG=$2
      shift 2
      ;;
    *) usage ;;
  esac
done

case "$SUITE" in uart|uart2|uart3|timers2) ;; *) usage ;; esac
if [ -n "$OUT_ARG" ]; then
  [ -z "$VERIFY_ARG" ] || usage
else
  [ -n "$VERIFY_ARG" ] || usage
fi

SOURCE_ARG=${SOURCE_ARG:-$ROOT/build/pins/lynx-tests}
case "$SOURCE_ARG" in
  /*) SOURCE=$SOURCE_ARG ;;
  *) SOURCE=$ROOT/$SOURCE_ARG ;;
esac
[ -d "$SOURCE" ] || { printf 'serial oracle: pinned source directory missing\n' >&2; exit 1; }
SOURCE=$(CDPATH='' cd -P -- "$SOURCE" && pwd -P)
CANONICAL_SOURCE=$ROOT/build/pins/lynx-tests
[ "$SOURCE" = "$CANONICAL_SOURCE" ] || {
  printf 'serial oracle: production source must be the pinned build/pins/lynx-tests tree\n' >&2
  exit 1
}

case "${OUT_ARG:-$VERIFY_ARG}" in
  /|.|..|*/.|*/..|../*|*/../*)
    printf 'serial oracle: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
esac
case "${OUT_ARG:-$VERIFY_ARG}" in
  /*) OUTPUT_ARG=${OUT_ARG:-$VERIFY_ARG} ;;
  *) OUTPUT_ARG=$ROOT/${OUT_ARG:-$VERIFY_ARG} ;;
esac
OUT_PARENT=$(dirname -- "$OUTPUT_ARG")
OUT_BASE=$(basename -- "$OUTPUT_ARG")
if [ -z "$OUT_BASE" ] || [ "$OUT_BASE" = . ] || [ "$OUT_BASE" = .. ]; then
  printf 'serial oracle: invalid output file\n' >&2
  exit 1
fi
[ -d "$OUT_PARENT" ] || { printf 'serial oracle: output parent must already exist\n' >&2; exit 1; }
[ ! -L "$OUT_PARENT" ] || { printf 'serial oracle: refusing symlink output parent\n' >&2; exit 1; }
PARENT_REAL=$(CDPATH='' cd -P -- "$OUT_PARENT" && pwd -P)
SCRATCH_ROOT=$ROOT/build/check/scratch
TMP_ROOT=${TMPDIR:-/tmp}
[ -d "$SCRATCH_ROOT" ] || { printf 'serial oracle: owned scratch root is missing\n' >&2; exit 1; }
[ -d "$TMP_ROOT" ] || { printf 'serial oracle: invocation temporary root is missing\n' >&2; exit 1; }
SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
TMP_REAL=$(CDPATH='' cd -P -- "$TMP_ROOT" && pwd -P)
case "$PARENT_REAL" in
  "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
  *) printf 'serial oracle: output is outside owned scratch and invocation temporary roots\n' >&2; exit 1 ;;
esac
OUT=$PARENT_REAL/$OUT_BASE
[ ! -L "$OUT" ] || { printf 'serial oracle: refusing symlink output file\n' >&2; exit 1; }
if [ -e "$OUT" ] && [ ! -f "$OUT" ]; then
  printf 'serial oracle: output exists and is not a regular file\n' >&2
  exit 1
fi
if [ -n "$VERIFY_ARG" ] && [ ! -f "$OUT" ]; then
  printf 'serial oracle: verification oracle is missing\n' >&2
  exit 1
fi

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{print $1}'
  else
    shasum -a 256 "$1" | awk '{print $1}'
  fi
}
pin_value() {
  awk -v name="$1" '$1 == name { print $4; found++ } END { if (found != 1) exit 1 }' "$ROOT/pins.txt"
}
pin_url() {
  awk -v name="$1" '$1 == name { print $3; found++ } END { if (found != 1) exit 1 }' "$ROOT/pins.txt"
}
verify_pinned_file() {
  relative=$1
  [ -f "$SOURCE/$relative" ] || {
    printf 'serial oracle: pinned source missing: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$SOURCE/$relative")
  expected=$(awk -v path="$relative" '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$SOURCE/.lynx-pin-files")
  [ "$actual" = "$expected" ] || {
    printf 'serial oracle: pinned source hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}

PIN=$(pin_value lynx-tests)
REVISION=$(pin_url lynx-tests | sed 's#.*/archive/##; s/\.tar\.gz$//')
if [ ! -f "$SOURCE/.lynx-pin" ] || [ "$(cat "$SOURCE/.lynx-pin")" != "$PIN" ]; then
  printf 'serial oracle: source pin marker mismatch\n' >&2
  exit 1
fi
[ -f "$SOURCE/.lynx-pin-files" ] || { printf 'serial oracle: source file manifest missing\n' >&2; exit 1; }
MAIN_BEFORE=$(verify_pinned_file "$SUITE/main.c")
ASM_BEFORE=$(verify_pinned_file "$SUITE/tests.s")
LICENSE_BEFORE=$(verify_pinned_file LICENSE)

# The strict parser checks source-declared counts, EXPECT alternatives, group
# coverage, labels and the assembly result extents before emitting rows.
parse_serial_source() {
  awk -v suite="$SUITE" -v mainfile="$SOURCE/$SUITE/main.c" -v asmfile="$SOURCE/$SUITE/tests.s" '
    function reject(message) {
      print "serial oracle: source shape: " message > "/dev/stderr"
      bad = 1
      exit 1
    }
    function hex_value(text, i, ch, n, value) {
      if (text !~ /^0[xX][0-9A-Fa-f]+$/) return -1
      text = substr(text, 3)
      value = 0
      for (i = 1; i <= length(text); i++) {
        ch = tolower(substr(text, i, 1))
        n = index("0123456789abcdef", ch) - 1
        value = value * 16 + n
      }
      return value <= 255 ? value : -1
    }
    function parse_expected(text, rest, token, fields, n, i, value) {
      rest = text
      while (match(text, /EXPECT\([^()]*\)/)) {
        token = substr(text, RSTART + 7, RLENGTH - 8)
        gsub(/[[:space:]]/, "", token)
        n = split(token, fields, ",")
        if (n < 1 || n > 8) reject("unsupported EXPECT alternative count")
        for (i = 1; i <= n; i++) {
          value = hex_value(fields[i])
          if (value < 0) reject("malformed EXPECT byte")
          for (prior = 1; prior < i; prior++) {
            if (temporary_values[prior] == value) reject("duplicate EXPECT alternative")
          }
          temporary_values[i] = value
          expected[expected_count, i] = value
        }
        expected_sizes[expected_count] = n
        expected_count++
        text = substr(text, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/EXPECT\([^()]*\)/, "", rest)
      gsub(/[[:space:]{},;]/, "", rest)
      if (rest != "") reject("unexpected token in EXPECT array")
    }
    function decimal_list(text, rest, fields, n, i) {
      sub(/^.*=/, "", text)
      gsub(/[[:space:]]/, "", text)
      sub(/^\{/, "", text)
      sub(/\}[^}]*$/, "", text)
      if (text == "") return -1
      n = split(text, fields, ",")
      for (i = 1; i <= n; i++) {
        if (fields[i] !~ /^(0|[1-9][0-9]*)$/) return -1
        list_values[i] = fields[i] + 0
      }
      list_count = n
      return n
    }
    function parse_name_line(text, rest) {
      rest = text
      while (match(text, /"[^\"]*"/)) {
        names[++name_count] = substr(text, RSTART + 1, RLENGTH - 2)
        text = substr(text, RSTART + RLENGTH)
      }
      gsub(/[[:space:]{},;]/, "", text)
      if (text != "") reject("unexpected token in test-label array")
    }
    BEGIN {
      result_count = 0
      test_count = 0
      expected_count = 0
      names_open = 0
      expected_open = 0
      found_offsets = 0
      found_counts = 0
      source_result_extent = 0
      source_debug_extent = 0
      found_run = 0
      found_set_irq = 0
      found_get_irq = 0
      indexed_base_count = 0
    }
    FILENAME == mainfile {
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+RESULT_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0
        gsub(/[[:space:]]/, "", line)
        sub(/^#defineRESULT_COUNT/, "", line)
        if (result_count != 0) reject("duplicate RESULT_COUNT")
        result_count = line + 0
      }
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+TEST_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0
        gsub(/[[:space:]]/, "", line)
        sub(/^#defineTEST_COUNT/, "", line)
        if (test_count != 0) reject("duplicate TEST_COUNT")
        test_count = line + 0
      }
      if (suite != "timers2" && index($0, "k_expected_results[RESULT_COUNT]") != 0) {
        if (expected_open || expected_count != 0) reject("duplicate EXPECT array")
        expected_open = 1
        next
      }
      if (index($0, "k_test_offsets[TEST_COUNT]") != 0) {
        if (found_offsets++) reject("duplicate test-offset array")
        if (decimal_list($0) < 1) reject("malformed test-offset array")
        offset_count = list_count
        for (i = 1; i <= list_count; i++) offsets[i] = list_values[i]
      }
      if (index($0, "k_test_counts[TEST_COUNT]") != 0) {
        if (found_counts++) reject("duplicate test-count array")
        if (decimal_list($0) < 1) reject("malformed test-count array")
        count_count = list_count
        for (i = 1; i <= list_count; i++) counts[i] = list_values[i]
      }
      if (index($0, "k_test_names[TEST_COUNT]") != 0) {
        if (names_open || name_count != 0) reject("duplicate test-label array")
        names_open = 1
        next
      }
      if (names_open) {
        parse_name_line($0)
        if ($0 ~ /};/) names_open = 0
      }
      if (expected_open) {
        expected_text = expected_text $0 "\n"
        if ($0 ~ /};/) {
          expected_open = 0
          parse_expected(expected_text)
        }
      }
      next
    }
    FILENAME == asmfile {
      line = $0
      gsub(/^[[:space:]]+|[[:space:]]+$/, "", line)
      if (line ~ /^_g_results:[[:space:]]*\.res[[:space:]]+/) {
        sub(/^_g_results:[[:space:]]*\.res[[:space:]]+/, "", line)
        if (source_result_extent != 0) reject("duplicate result extent")
        if (line == "TEST_COUNT") source_result_extent = 10
        else if (line ~ /^[1-9][0-9]*$/) source_result_extent = line + 0
        else reject("malformed result extent")
      }
      if (suite == "timers2" && line ~ /^_g_debug_results:[[:space:]]*\.res[[:space:]]+/) {
        sub(/^_g_debug_results:[[:space:]]*\.res[[:space:]]+/, "", line)
        if (source_debug_extent != 0) reject("duplicate debug extent")
        if (line == "TEST_COUNT") source_debug_extent = 10
        else if (line ~ /^[1-9][0-9]*$/) source_debug_extent = line + 0
        else reject("malformed debug extent")
      }
      if (line == ".export _run_tests") found_run++
      if (line == ".import _set_irq") found_set_irq++
      if (line == ".import _get_irq") found_get_irq++
      if (suite == "uart" && line ~ /^sta[[:space:]]+_g_results[[:space:]]*\+[[:space:]]*[0-9]+[[:space:]]*,[[:space:]]*x$/) {
        part = line
        sub(/^.*\+/, "", part)
        gsub(/[^0-9]/, "", part)
        indexed_base[++indexed_base_count] = part + 0
      }
      next
    }
    END {
      if (bad) exit 1
      if (found_run != 1) reject("source runner export missing")
      if (suite == "timers2") {
        if (result_count != 0 || test_count != 10 || source_result_extent != 10 || source_debug_extent != 10 ||
            names_open || name_count != 10 || expected_count != 0) reject("timers2 status/debug extents or labels differ")
        printf "suite\t%s\n", suite
        printf "status_count\t10\n"
        printf "debug_count\t10\n"
        for (i = 1; i <= 10; i++) {
          printf "status\t%d\tzero-success\t00\t%s\n", i - 1, names[i]
          printf "debug\t%d\traw\t%s\n", i - 1, names[i]
        }
        printf "timing_contract\t8\t64\t4f\t50\tRAM,INTSET,INTRST,SERCTL\n"
        printf "timing_sample\t8\tread\tRAM\t4f\t50\t1\n"
        printf "timing_sample\t8\twrite\tRAM\t4f\t50\t2\n"
        printf "timing_sample\t8\tread\tINTSET\t4f\t50\t3\n"
        printf "timing_sample\t8\twrite\tINTRST\t4f\t50\t4\n"
        printf "timing_sample\t8\tread\tSERCTL\t4f\t50\t5\n"
        printf "timing_sample\t8\twrite\tSERCTL\t4f\t50\t6\n"
        exit 0
      }
      if (names_open || expected_open || expected_count != 27 || result_count != 27 ||
          source_result_extent != 27 || test_count < 1 || name_count != test_count ||
          found_offsets != 1 || found_counts != 1 || offset_count != test_count || count_count != test_count) {
        reject("UART result extent, EXPECT rows, or group arrays malformed")
      }
      if ((suite == "uart" && (test_count != 6 || found_set_irq != 1 || found_get_irq != 1)) ||
          (suite == "uart2" && (test_count != 5 || found_set_irq != 1 || found_get_irq != 1)) ||
          (suite == "uart3" && (test_count != 6 || found_set_irq != 0 || found_get_irq != 0))) {
        reject("suite-specific test or IRQ bridge source shape changed")
      }
      if (suite == "uart") {
        if (indexed_base_count != 6) reject("UART indexed result stores changed")
        required_base[1] = 0; required_base[2] = 4; required_base[3] = 8
        required_base[4] = 12; required_base[5] = 16; required_base[6] = 20
        for (i = 1; i <= 6; i++) {
          if (indexed_base[i] != required_base[i]) reject("UART indexed result base changed")
        }
      }
      for (i = 1; i <= test_count; i++) {
        if (counts[i] < 1 || offsets[i] + counts[i] > result_count) reject("test result group exceeds result extent")
        for (j = offsets[i]; j < offsets[i] + counts[i]; j++) {
          if (covered[j]++) reject("overlapping source test groups")
          group_for[j] = i - 1
        }
      }
      if (suite == "uart" || suite == "uart2") {
        meaningful = suite == "uart" ? 24 : 13
        if (suite == "uart" && (offsets[1] != 0 || offsets[2] != 4 || offsets[3] != 8 ||
            offsets[4] != 12 || offsets[5] != 16 || offsets[6] != 20)) reject("UART test offsets changed")
        if (suite == "uart2" && (offsets[1] != 0 || offsets[2] != 2 || offsets[3] != 7 ||
            offsets[4] != 11 || offsets[5] != 12)) reject("UART2 test offsets changed")
      } else {
        meaningful = 13
        if (offsets[1] != 1 || offsets[2] != 3 || offsets[3] != 4 || offsets[4] != 7 ||
            offsets[5] != 9 || offsets[6] != 10 || counts[1] != 1 || counts[2] != 1 ||
            counts[3] != 3 || counts[4] != 1 || counts[5] != 1 || counts[6] != 4) {
          reject("UART3 conventional source test groups changed")
        }
      }
      for (i = 0; i < result_count; i++) {
        if (expected_sizes[i] < 1) reject("missing source EXPECT row")
      }
      printf "suite\t%s\n", suite
      printf "result_count\t%d\n", result_count
      printf "meaningful\t%d\n", meaningful
      for (i = 1; i <= test_count; i++) {
        printf "group\t%d\t%d\t%d\t%s\n", i - 1, offsets[i], counts[i], names[i]
      }
      for (i = 0; i < result_count; i++) {
        category = "reserved"
        group = "-"
        group_name = "-"
        if (covered[i]) {
          category = "checked"
          group = group_for[i]
          group_name = names[group + 1]
        } else if (suite == "uart3") {
          if (i == 0 || i == 2 || i == 8) category = "raw"
          else if (i >= 14 && i <= 25) category = "extra"
          else if (i == 26) category = "reserved"
          else reject("UART3 result row has no declared category")
        }
        printf "result\t%d\t%s\t%d", i, category, expected_sizes[i]
        for (j = 1; j <= expected_sizes[i]; j++) printf "\t%02x", expected[i, j]
        printf "\t%s\t%s\n", group, group_name
      }
    }
  ' "$SOURCE/$SUITE/main.c" "$SOURCE/$SUITE/tests.s"
}

OUT_PARENT=$PARENT_REAL
umask 077
TEMP=$(mktemp "$OUT_PARENT/.serial-oracle.XXXXXXXX")
cleanup_temp() { if [ -n "${TEMP:-}" ]; then rm -f -- "$TEMP"; fi; }
trap 'cleanup_temp' EXIT HUP INT TERM
if [ ! -f "$TEMP" ] || [ -L "$TEMP" ]; then printf 'serial oracle: invalid temporary file\n' >&2; exit 1; fi
chmod 600 "$TEMP"

{
  printf 'LYNX-SERIAL-ORACLE\t1\n'
  printf 'archive\t%s\nrevision\t%s\n' "$PIN" "$REVISION"
  printf 'main_sha256\t%s\nassembly_sha256\t%s\n' "$MAIN_BEFORE" "$ASM_BEFORE"
  printf 'license_sha256\t%s\n' "$LICENSE_BEFORE"
  printf 'manifest_sha256\t%s\n' "$(sha256 "$ROOT/fixtures/manifests/serial-tests.manifest")"
  printf 'wrapper_sha256\t%s\n' "$(sha256 "$ROOT/fixtures/suites/serial-wrapper.s")"
  printf 'layout_sha256\t%s\n' "$(sha256 "$ROOT/fixtures/suites/bll.cfg")"
  parse_serial_source
} > "$TEMP"

MAIN_AFTER=$(verify_pinned_file "$SUITE/main.c")
ASM_AFTER=$(verify_pinned_file "$SUITE/tests.s")
LICENSE_AFTER=$(verify_pinned_file LICENSE)
if [ "$MAIN_BEFORE" != "$MAIN_AFTER" ] || [ "$ASM_BEFORE" != "$ASM_AFTER" ] || [ "$LICENSE_BEFORE" != "$LICENSE_AFTER" ]; then
  printf 'serial oracle: pinned source changed while generating oracle\n' >&2
  exit 1
fi
[ -s "$TEMP" ] || { printf 'serial oracle: generated oracle is empty\n' >&2; exit 1; }
if ! awk -F '\t' '
  NR == 1 && $0 != "LYNX-SERIAL-ORACLE\t1" { exit 1 }
  $1 == "result" { if ($2 !~ /^[0-9]+$/ || $3 !~ /^(checked|raw|extra|reserved)$/) exit 1; results++ }
  $1 == "status" { if ($2 !~ /^[0-9]+$/ || $3 != "zero-success" || $4 != "00") exit 1; statuses++ }
  $1 == "debug" { if ($2 !~ /^[0-9]+$/ || $3 != "raw") exit 1; debug++ }
  END {
    if (NR < 10) exit 1
    if (results > 0 && (results != 27 || statuses != 0 || debug != 0)) exit 1
    if (statuses > 0 && (statuses != 10 || debug != 10 || results != 0)) exit 1
  }
' "$TEMP"; then
  printf 'serial oracle: generated oracle failed its format check\n' >&2
  exit 1
fi

if [ -n "$VERIFY_ARG" ]; then
  if ! cmp -s "$TEMP" "$OUT"; then
    printf 'serial oracle: stale or mismatched oracle artifact\n' >&2
    exit 1
  fi
  printf 'serial oracle: verified source-derived %s oracle\n' "$SUITE"
else
  mv -f -- "$TEMP" "$OUT"
  TEMP=
  trap - EXIT HUP INT TERM
  if [ ! -f "$OUT" ] || [ -L "$OUT" ]; then printf 'serial oracle: published output is not a regular file\n' >&2; exit 1; fi
  printf 'serial oracle generated: %s\n' "$OUT"
fi
