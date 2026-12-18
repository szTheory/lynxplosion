#!/bin/sh
set -eu
umask 077
set -f

# Parse only the pinned source names, CRCs and timing windows. Timing is
# retained as an observation; it is not an acceptance range for the emulator.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SOURCE=$ROOT/build/pins/lynx-tests
MANIFEST=$ROOT/fixtures/manifests/sprite-tests.manifest
DERIVER=$ROOT/scripts/derive-sprites2.sh
SCRATCH_ROOT=$ROOT/build/check/scratch
MODE=
SUITE=
PATH_ARG=
TEMP_DIR=
TEMP_FILE=
OUTPUT_TEMP=
TEST_DIR=

usage() {
  printf 'usage: sh scripts/generate-sprite-oracle.sh --suite spritesN --out FILE | --suite spritesN --verify FILE | --self-test DIR\n' >&2
  exit 2
}
while [ "$#" -gt 0 ]; do
  case "$1" in
    --suite)
      if [ "$#" -lt 2 ] || [ -n "$SUITE" ]; then usage; fi
      SUITE=$2; shift 2
      ;;
    --out|--verify|--self-test)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      MODE=${1#--}; PATH_ARG=$2; shift 2
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ] || [ -z "$PATH_ARG" ]; then usage; fi
if [ "$MODE" != self-test ] &&
   ! printf '%s\n' "$SUITE" | grep -Eq '^sprites[1-5]$'; then
  printf 'sprite oracle: unsupported suite\n' >&2
  exit 2
fi
if [ "$MODE" = self-test ] && [ -n "$SUITE" ]; then usage; fi

cleanup() {
  result=$?
  if [ -n "$TEMP_FILE" ]; then rm -f -- "$TEMP_FILE"; fi
  if [ -n "$OUTPUT_TEMP" ]; then rm -f -- "$OUTPUT_TEMP"; fi
  if [ -n "$TEMP_DIR" ]; then rm -rf -- "$TEMP_DIR"; fi
  if [ -n "$TEST_DIR" ]; then rm -rf -- "$TEST_DIR"; fi
  exit "$result"
}
trap cleanup EXIT HUP INT TERM

sha256_stream() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$@"
  else
    shasum -a 256 "$@"
  fi
}
sha256() { sha256_stream "$1" | awk '{print $1}'; }
pin_field() {
  field=$1
  name=$2
  awk -v field="$field" -v name="$name" \
    '$1 == name { print $field; found++ } END { if (found != 1) exit 1 }' "$ROOT/pins.txt"
}
verify_pinned_file() {
  relative=$1
  file=$SOURCE/$relative
  if [ ! -f "$file" ] || [ -L "$file" ]; then
    printf 'sprite oracle: pinned source missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$SOURCE/.lynx-pin-files") || {
    printf 'sprite oracle: source identity missing or duplicated: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$file")
  if [ "$actual" != "$expected" ]; then
    printf 'sprite oracle: pinned source SHA-256 mismatch: %s\n' "$relative" >&2
    return 1
  fi
  printf '%s\n' "$actual"
}
allowed_root() {
  candidate=$1
  scratch_real=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
  temporary_real=$(CDPATH='' cd -P -- "${TMPDIR:-/tmp}" && pwd -P)
  case "$candidate" in
    "$scratch_real"|"$scratch_real"/*|"$temporary_real"|"$temporary_real"/*) return 0 ;;
    *) return 1 ;;
  esac
}
manifest_value() {
  key=$1
  awk -F ' = ' -v key="$key" \
    '$1 == key { print substr($0, length(key) + 4); found++ } END { if (found != 1) exit 1 }' "$MANIFEST"
}
allowed_names() {
  case "$1" in
    sprites1) printf '%s\n' 'LIT 1B FULL|LIT 2B FULL|LIT 3B FULL|LIT 4B FULL|LIT 1B W20|LIT 4B W20|EXPAND W8|EXPAND W64' ;;
    sprites2) printf '%s\n' 'ALIGN 1B X0|ALIGN 1B X1|ALIGN 4B X1|CLIP RIGHT|CLIP LEFT|SUPER CLIP|VCLIP DOWN' ;;
    sprites3) printf '%s\n' 'TYPE BG|TYPE BGNC|TYPE BSHD|TYPE BNDY|TYPE NORM|TYPE NCOL|TYPE XOR|TYPE SHDW' ;;
    sprites4) printf '%s\n' 'PACK RLE W32|PACK RLE W64|PACK LIT W64|PACK PEN E|PACK XOR F|LINK 2 SCB|LINK 4 SCB|DMA EXP W24' ;;
    sprites5) printf '%s\n' 'ZOOM OUT .5|ZOOM 16X8|STRETCH +.5|STRETCH -1|TILT +.5|TILT +1|TILT -1|BOTH +1' ;;
    *) return 2 ;;
  esac
}
parse_source() {
  main_file=$1
  suite=$2
  names=$3
  awk -v suite="$suite" -v expected_names="$names" '
    function reject(message) {
      if (!bad) print "sprite oracle: source shape: " message > "/dev/stderr"
      bad = 1
      exit 1
    }
    function hex_value(token, digits, i, ch, n, value) {
      if (token !~ /^0[xX][0-9A-Fa-f]+$/) return -1
      digits = substr(token, 3)
      value = 0
      for (i = 1; i <= length(digits); i++) {
        ch = tolower(substr(digits, i, 1)); n = index("0123456789abcdef", ch) - 1
        value = value * 16 + n
      }
      return value
    }
    function parse_ranges(text, rest, token, args, lower, upper) {
      rest = text
      while (match(rest, /EXPECT_RANGE16\([^()]*\)/)) {
        token = substr(rest, RSTART + 15, RLENGTH - 16)
        split(token, args, ",")
        gsub(/[[:space:]]/, "", args[1]); gsub(/[[:space:]]/, "", args[2])
        lower = hex_value(args[1]); upper = hex_value(args[2])
        if (length(args[1]) != 6 || length(args[2]) != 6 || lower < 0 || upper < lower || upper > 65535) {
          reject("invalid EXPECT_RANGE16 window")
        }
        timing_low[++timing_count] = lower
        timing_high[timing_count] = upper
        rest = substr(rest, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/EXPECT_RANGE16\([^()]*\)/, "", rest)
      gsub(/[[:space:],{};]/, "", rest)
      if (rest != "") reject("unexpected token in timing array")
    }
    function parse_crcs(text, rest, token, value) {
      rest = text
      while (match(rest, /EXPECT\([^()]*\)/)) {
        token = substr(rest, RSTART + 7, RLENGTH - 8)
        gsub(/[[:space:]]/, "", token)
        value = hex_value(token)
        if (length(token) != 4 || value < 0 || value > 255) reject("invalid EXPECT CRC byte")
        crc[++crc_count] = value
        rest = substr(rest, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/EXPECT\([^()]*\)/, "", rest)
      gsub(/[[:space:],{};]/, "", rest)
      if (rest != "") reject("unexpected token in CRC array")
    }
    function parse_names(text, rest, name) {
      rest = text
      while (match(rest, /"[^"]*"/)) {
        name = substr(rest, RSTART + 1, RLENGTH - 2)
        if (name !~ /^[A-Z0-9 +._-]+$/) reject("invalid test name")
        if (name in seen_names) reject("duplicate test name")
        seen_names[name] = 1
        source_name[++name_count] = name
        rest = substr(rest, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/"[^"]*"/, "", rest)
      gsub(/[[:space:],{};]/, "", rest)
      if (rest != "") reject("unexpected token in names array")
    }
    BEGIN {
      split(expected_names, allowed, "[|]")
      output_count = (suite == "sprites2") ? 7 : 8
      in_timings = 0; in_crcs = 0; in_names = 0
      found_result = 0; found_count = 0; found_timings = 0; found_crcs = 0; found_names = 0
    }
    {
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+RESULT_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0; gsub(/[[:space:]]/, "", line); sub(/^#defineRESULT_COUNT/, "", line)
        if (found_result++ || line !~ /^[0-9]+$/) reject("duplicate or malformed RESULT_COUNT")
        result_count = line + 0
      }
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+TEST_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0; gsub(/[[:space:]]/, "", line); sub(/^#defineTEST_COUNT/, "", line)
        if (found_count++ || line !~ /^[0-9]+$/) reject("duplicate or malformed TEST_COUNT")
        source_count = line + 0
      }
      if (index($0, "k_expected_timings[TEST_COUNT]") != 0) {
        if (in_timings || found_timings++) reject("duplicate timing array")
        in_timings = 1; next
      }
      if (in_timings) {
        line = $0
        if (line ~ /};/) { sub(/};.*/, "", line); in_timings = 0 }
        parse_ranges(line); next
      }
      if (index($0, "k_expected_crcs[TEST_COUNT * 2]") != 0) {
        if (in_crcs || found_crcs++) reject("duplicate CRC array")
        in_crcs = 1; next
      }
      if (in_crcs) {
        line = $0
        if (line ~ /};/) { sub(/};.*/, "", line); in_crcs = 0 }
        parse_crcs(line); next
      }
      if (index($0, "k_test_names[TEST_COUNT]") != 0) {
        if (in_names || found_names++) reject("duplicate test-name array")
        in_names = 1; next
      }
      if (in_names) {
        line = $0
        if (line ~ /};/) { sub(/};.*/, "", line); in_names = 0 }
        parse_names(line); next
      }
    }
    END {
      if (bad) exit 1
      if (in_timings || in_crcs || in_names) reject("unterminated source array")
      if (found_result != 1 || found_count != 1 || found_timings != 1 || found_crcs != 1 || found_names != 1 ||
          result_count != 32 || source_count != 8 || timing_count != 8 || crc_count != 16 || name_count != 8) {
        reject("expected exactly eight names, windows, and CRC pairs plus 32 source result bytes")
      }
      for (i = 1; i <= output_count; i++) {
        if (source_name[i] != allowed[i]) reject("source row membership or order mismatch")
      }
      for (i = 1; i <= output_count; i++) {
        printf "row\t%d\t%s\t%04X\t%04X\t%02X\t%02X\n", i, source_name[i],
          timing_low[i], timing_high[i], crc[(i * 2) - 1], crc[i * 2]
      }
    }
  ' "$main_file"
}
source_context() {
  LYNX_PIN=$(pin_field 4 lynx-tests)
  LYNX_VERSION=$(pin_field 2 lynx-tests)
  LYNX_URL=$(pin_field 3 lynx-tests)
  LYNX_REVISION=$(printf '%s\n' "$LYNX_URL" | sed 's#.*/archive/##; s/\.tar\.gz$//')
  if ! printf '%s\n' "$LYNX_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
     ! printf '%s\n' "$LYNX_URL" | grep -Eq "/archive/$LYNX_REVISION\.tar\.gz$"; then
    printf 'sprite oracle: lynx-tests pin is not an immutable commit archive\n' >&2
    return 1
  fi
  if [ ! -f "$SOURCE/.lynx-pin" ] || [ -L "$SOURCE/.lynx-pin" ] ||
     [ "$(cat "$SOURCE/.lynx-pin")" != "$LYNX_PIN" ] ||
     [ ! -f "$SOURCE/.lynx-pin-files" ] || [ -L "$SOURCE/.lynx-pin-files" ]; then
    printf 'sprite oracle: pinned archive marker or inventory missing or mismatched\n' >&2
    return 1
  fi
  ASM_SHA=$(verify_pinned_file "$SUITE/tests.s")
  MAIN_SHA=$(verify_pinned_file "$SUITE/main.c")
  SHARED_SHA=$(verify_pinned_file shared/sprites.inc)
  RUNNER_SHA=$(verify_pinned_file shared/sprite-runner.inc)
  LICENSE_SHA=$(verify_pinned_file LICENSE)
  SOURCE_SET_SHA=$(awk '
    $2 ~ /^(sprites[1-5]\/(tests\.s|main\.c)|shared\/(sprites\.inc|sprite-runner\.inc)|LICENSE)$/ {
      print $2 "=" $1; count++
    }
    END { if (count != 13) exit 1 }
  ' "$SOURCE/.lynx-pin-files" | LC_ALL=C sort | sha256_stream | awk '{print $1}')
  WRAPPER_SHA=$(sha256 "$ROOT/fixtures/suites/sprite-wrapper.s")
  if [ "$(manifest_value sha256)" != "$SOURCE_SET_SHA" ] ||
     [ "$(manifest_value wrapper_sha256)" != "$WRAPPER_SHA" ] ||
     [ "$(manifest_value revision)" != "$LYNX_REVISION (archive SHA-256 $LYNX_PIN)" ]; then
    printf 'sprite oracle: manifest source, wrapper or pin identity mismatch\n' >&2
    return 1
  fi
  SUBSET_SHA=unchanged-source
  SUBSET_POLICY=unchanged-pinned-assembly
  if [ "$SUITE" = sprites2 ]; then
    if [ -z "$TEMP_DIR" ]; then TEMP_DIR=$(mktemp -d "$SCRATCH_ROOT/.sprite-oracle.XXXXXXXX"); fi
    mkdir -p -- "$TEMP_DIR/derive"
    sh "$DERIVER" --out "$TEMP_DIR/derive/sprites2.s"
    SUBSET_SHA=$(sha256 "$TEMP_DIR/derive/sprites2.s")
    SUBSET_POLICY=seven-row-derivative-row-8-withheld-unexecuted-under-O7
  fi
  NAMES=$(allowed_names "$SUITE")
  EXPECTED_COUNT=8
  if [ "$SUITE" = sprites2 ]; then EXPECTED_COUNT=7; fi
  RESULT_EXTENT=$((EXPECTED_COUNT * 4))
}
emit_oracle() {
  destination=$1
  {
    printf 'LYNX-SPRITE-ORACLE\t1\n'
    printf 'suite\t%s\n' "$SUITE"
    printf 'archive_sha256\t%s\n' "$LYNX_PIN"
    printf 'revision\t%s\n' "$LYNX_REVISION"
    printf 'version\t%s\n' "$LYNX_VERSION"
    printf 'assembly_sha256\t%s\n' "$ASM_SHA"
    printf 'main_sha256\t%s\n' "$MAIN_SHA"
    printf 'shared_sprites_sha256\t%s\n' "$SHARED_SHA"
    printf 'shared_runner_sha256\t%s\n' "$RUNNER_SHA"
    printf 'license_sha256\t%s\n' "$LICENSE_SHA"
    printf 'source_subset_sha256\t%s\n' "$SUBSET_SHA"
    printf 'subset_policy\t%s\n' "$SUBSET_POLICY"
    printf 'result_extent\t%s\n' "$RESULT_EXTENT"
    printf 'test_count\t%s\n' "$EXPECTED_COUNT"
    printf 'timing_policy\tobserve-only-pending-no-emulator-pass-claim\n'
    parse_source "$SOURCE/$SUITE/main.c" "$SUITE" "$NAMES"
  } > "$destination"
}
validate_oracle_file() {
  oracle_file=$1
  if [ ! -f "$oracle_file" ] || [ -L "$oracle_file" ]; then
    printf 'sprite oracle: oracle missing or aliased\n' >&2
    return 1
  fi
  awk -F '\t' -v suite="$SUITE" -v archive="$LYNX_PIN" -v revision="$LYNX_REVISION" \
    -v version="$LYNX_VERSION" -v assembly="$ASM_SHA" -v main="$MAIN_SHA" \
    -v shared="$SHARED_SHA" -v runner="$RUNNER_SHA" -v license="$LICENSE_SHA" \
    -v subset="$SUBSET_SHA" -v policy="$SUBSET_POLICY" -v extent="$RESULT_EXTENT" \
    -v expected_count="$EXPECTED_COUNT" -v expected_names="$NAMES" '
    function reject(message) {
      if (!bad) print "sprite oracle: malformed or stale oracle: " message > "/dev/stderr"
      bad = 1
      exit 1
    }
    function hex(text, i, ch, n, value) {
      value = 0
      for (i = 1; i <= length(text); i++) {
        ch = tolower(substr(text, i, 1)); n = index("0123456789abcdef", ch) - 1
        if (n < 0) return -1
        value = value * 16 + n
      }
      return value
    }
    BEGIN { split(expected_names, names, "[|]") }
    NR == 1 { if ($0 != "LYNX-SPRITE-ORACLE\t1") reject("unsupported header"); next }
    NR == 2 { if (NF != 2 || $1 != "suite" || $2 != suite) reject("suite mismatch"); next }
    NR == 3 { if (NF != 2 || $1 != "archive_sha256" || $2 != archive) reject("archive identity mismatch"); next }
    NR == 4 { if (NF != 2 || $1 != "revision" || $2 != revision) reject("revision mismatch"); next }
    NR == 5 { if (NF != 2 || $1 != "version" || $2 != version) reject("version mismatch"); next }
    NR == 6 { if (NF != 2 || $1 != "assembly_sha256" || $2 != assembly) reject("assembly identity mismatch"); next }
    NR == 7 { if (NF != 2 || $1 != "main_sha256" || $2 != main) reject("source identity mismatch: main.c"); next }
    NR == 8 { if (NF != 2 || $1 != "shared_sprites_sha256" || $2 != shared) reject("shared source identity mismatch"); next }
    NR == 9 { if (NF != 2 || $1 != "shared_runner_sha256" || $2 != runner) reject("shared runner identity mismatch"); next }
    NR == 10 { if (NF != 2 || $1 != "license_sha256" || $2 != license) reject("license identity mismatch"); next }
    NR == 11 { if (NF != 2 || $1 != "source_subset_sha256" || $2 != subset) reject("source subset identity mismatch"); next }
    NR == 12 { if (NF != 2 || $1 != "subset_policy" || $2 != policy) reject("subset policy mismatch"); next }
    NR == 13 { if (NF != 2 || $1 != "result_extent" || $2 != extent) reject("result extent mismatch"); next }
    NR == 14 { if (NF != 2 || $1 != "test_count" || $2 != expected_count) reject("test count mismatch"); next }
    NR == 15 { if (NF != 2 || $1 != "timing_policy" || $2 != "observe-only-pending-no-emulator-pass-claim") reject("timing policy mismatch"); next }
    NR >= 16 {
      row = NR - 15
      if (NF != 7 || $1 != "row") reject("malformed row " row)
      if ($2 !~ /^(0|[1-9][0-9]*)$/ || $2 + 0 != row) reject("row index duplicate, missing, out of order or extra")
      if (row > expected_count) reject("unauthorized extra row")
      if ($3 != names[row]) reject("row membership or order mismatch")
      if ($4 !~ /^[0-9A-F][0-9A-F][0-9A-F][0-9A-F]$/ || $5 !~ /^[0-9A-F][0-9A-F][0-9A-F][0-9A-F]$/) reject("invalid timing window value")
      if (hex($4) > hex($5)) reject("invalid timing window bounds")
      if ($6 !~ /^[0-9A-F][0-9A-F]$/ || $7 !~ /^[0-9A-F][0-9A-F]$/) reject("invalid CRC value")
      rows++
      next
    }
    END {
      if (bad) exit 1
      if (NR < 15 || rows != expected_count || NR != 15 + expected_count) {
        printf "sprite oracle: malformed or stale oracle: expected %d ordered rows, found %d\n", expected_count, rows > "/dev/stderr"
        exit 1
      }
    }
  ' "$oracle_file"
}
check_sources_unchanged() {
  if [ "$ASM_SHA" != "$(verify_pinned_file "$SUITE/tests.s")" ] ||
     [ "$MAIN_SHA" != "$(verify_pinned_file "$SUITE/main.c")" ] ||
     [ "$SHARED_SHA" != "$(verify_pinned_file shared/sprites.inc)" ] ||
     [ "$RUNNER_SHA" != "$(verify_pinned_file shared/sprite-runner.inc)" ] ||
     [ "$LICENSE_SHA" != "$(verify_pinned_file LICENSE)" ]; then
    printf 'sprite oracle: pinned source changed during extraction\n' >&2
    return 1
  fi
}
expect_oracle_failure() {
  label=$1
  file=$2
  expected=$3
  log=$TEST_DIR/$label.log
  if validate_oracle_file "$file" > "$log" 2>&1; then
    printf 'sprite oracle self-test: malformed %s oracle was accepted\n' "$label" >&2
    return 1
  fi
  if ! grep -F "$expected" "$log" >/dev/null; then
    printf 'sprite oracle self-test: %s rejection was not attributable\n' "$label" >&2
    sed -n '1,8p' "$log" >&2
    return 1
  fi
}
synthetic_source() {
  destination=$1
  {
    printf '#define RESULT_COUNT 32\n#define TEST_COUNT 8\n'
    printf 'static const expected_range16_t k_expected_timings[TEST_COUNT] = {\n'
    i=1
    while [ "$i" -le 8 ]; do printf 'EXPECT_RANGE16(0x0001, 0x0002),\n'; i=$((i + 1)); done
    printf '};\nstatic const expected_result_t k_expected_crcs[TEST_COUNT * 2] = {\n'
    i=1
    while [ "$i" -le 16 ]; do printf 'EXPECT(0x%02X),\n' "$i"; i=$((i + 1)); done
    printf '};\nstatic const char* k_test_names[TEST_COUNT] = {\n'
    i=1
    while [ "$i" -le 8 ]; do printf '"SYNTHETIC %s",\n' "$i"; i=$((i + 1)); done
    printf '};\n'
  } > "$destination"
}
expect_parse_failure() {
  label=$1
  file=$2
  expected=$3
  log=$TEST_DIR/$label-source.log
  if parse_source "$file" sprites1 'SYNTHETIC 1|SYNTHETIC 2|SYNTHETIC 3|SYNTHETIC 4|SYNTHETIC 5|SYNTHETIC 6|SYNTHETIC 7|SYNTHETIC 8' > "$log" 2>&1; then
    printf 'sprite oracle self-test: malformed synthetic %s source was accepted\n' "$label" >&2
    return 1
  fi
  if ! grep -F "$expected" "$log" >/dev/null; then
    printf 'sprite oracle self-test: synthetic %s rejection was not attributable\n' "$label" >&2
    sed -n '1,8p' "$log" >&2
    return 1
  fi
}
run_self_test() {
  test_root=$1
  if [ ! -d "$test_root" ] || [ -L "$test_root" ] || ! allowed_root "$(CDPATH='' cd -P -- "$test_root" && pwd -P)"; then
    printf 'sprite oracle self-test: scratch root missing, aliased or outside owned scratch\n' >&2
    return 1
  fi
  TEST_DIR=$(mktemp -d "$(CDPATH='' cd -P -- "$test_root" && pwd -P)/.sprite-oracle-selftest.XXXXXXXX")
  SUITE=sprites1
  source_context
  TEMP_FILE=$TEST_DIR/expected.tsv
  emit_oracle "$TEMP_FILE"
  validate_oracle_file "$TEMP_FILE"

  synthetic_source "$TEST_DIR/synthetic.c"
  synthetic_names='SYNTHETIC 1|SYNTHETIC 2|SYNTHETIC 3|SYNTHETIC 4|SYNTHETIC 5|SYNTHETIC 6|SYNTHETIC 7|SYNTHETIC 8'
  if [ "$(parse_source "$TEST_DIR/synthetic.c" sprites1 "$synthetic_names" | awk 'END { print NR }')" -ne 8 ]; then
    printf 'sprite oracle self-test: clean synthetic source did not produce eight rows\n' >&2
    return 1
  fi
  awk 'index($0, "k_expected_crcs") { in_array = 1 } in_array && /EXPECT\(/ && !changed { sub(/EXPECT\([^)]*\),?/, ""); changed = 1 } { print } END { if (!changed) exit 1 }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/missing-crc.c"
  expect_parse_failure missing-crc "$TEST_DIR/missing-crc.c" 'exactly eight names, windows, and CRC pairs'
  awk 'index($0, "k_expected_timings") { in_array = 1 } in_array && /EXPECT_RANGE16/ && !changed { sub(/EXPECT_RANGE16\([^)]*\),?/, ""); changed = 1 } { print } END { if (!changed) exit 1 }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/short-window.c"
  expect_parse_failure short-window "$TEST_DIR/short-window.c" 'exactly eight names, windows, and CRC pairs'
  awk 'index($0, "SYNTHETIC 2") { sub(/SYNTHETIC 2/, "SYNTHETIC 1") } { print }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/duplicate-name.c"
  expect_parse_failure duplicate-name "$TEST_DIR/duplicate-name.c" 'duplicate test name'
  awk 'index($0, "k_expected_crcs") { in_array = 1 } in_array && /EXPECT\(/ && !changed { sub(/0x[0-9A-Fa-f][0-9A-Fa-f]/, "0xGG"); changed = 1 } { print } END { if (!changed) exit 1 }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/invalid-crc.c"
  expect_parse_failure invalid-crc "$TEST_DIR/invalid-crc.c" 'invalid EXPECT CRC byte'
  awk 'index($0, "k_expected_timings") { in_array = 1 } in_array && /EXPECT_RANGE16/ && !changed { sub(/0x0001/, "0xFFFF"); changed = 1 } { print } END { if (!changed) exit 1 }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/invalid-window.c"
  expect_parse_failure invalid-window "$TEST_DIR/invalid-window.c" 'invalid EXPECT_RANGE16 window'
  awk 'index($0, "k_expected_crcs") { in_array = 1 } in_array && /};/ && !changed { print "EXPECT(0x01),"; changed = 1 } { print } END { if (!changed) exit 1 }' \
    "$TEST_DIR/synthetic.c" > "$TEST_DIR/extra-crc.c"
  expect_parse_failure extra-crc "$TEST_DIR/extra-crc.c" 'exactly eight names, windows, and CRC pairs'

  awk -F '\t' -v OFS='\t' '$1 == "row" && $2 == 8 { next } { print }' "$TEMP_FILE" > "$TEST_DIR/missing-row.tsv"
  expect_oracle_failure missing-row "$TEST_DIR/missing-row.tsv" 'expected 8 ordered rows, found 7'
  awk -F '\t' -v OFS='\t' '$1 == "row" && $2 == 1 { NF = 6 } { print }' "$TEMP_FILE" > "$TEST_DIR/short-row.tsv"
  expect_oracle_failure short-row "$TEST_DIR/short-row.tsv" 'malformed row 1'
  awk -F '\t' -v OFS='\t' '$1 == "row" && $2 == 2 { $2 = "1" } { print }' "$TEMP_FILE" > "$TEST_DIR/duplicate-row.tsv"
  expect_oracle_failure duplicate-row "$TEST_DIR/duplicate-row.tsv" 'row index duplicate, missing, out of order or extra'
  cp "$TEMP_FILE" "$TEST_DIR/trailing.tsv"
  printf 'unexpected\ttrailing\n' >> "$TEST_DIR/trailing.tsv"
  expect_oracle_failure trailing "$TEST_DIR/trailing.tsv" 'malformed row 9'
  cp "$TEMP_FILE" "$TEST_DIR/extra-row.tsv"
  printf 'row\t9\tSYNTHETIC\t0001\t0002\t01\t02\n' >> "$TEST_DIR/extra-row.tsv"
  expect_oracle_failure extra-row "$TEST_DIR/extra-row.tsv" 'unauthorized extra row'
  awk -F '\t' -v OFS='\t' '$1 == "row" && $2 == 1 { $6 = "GG" } { print }' "$TEMP_FILE" > "$TEST_DIR/invalid-value.tsv"
  expect_oracle_failure invalid-value "$TEST_DIR/invalid-value.tsv" 'invalid CRC value'
  awk -F '\t' -v OFS='\t' '$1 == "row" && $2 == 1 { $4 = "FFFF" } { print }' "$TEMP_FILE" > "$TEST_DIR/invalid-window.tsv"
  expect_oracle_failure invalid-window "$TEST_DIR/invalid-window.tsv" 'invalid timing window bounds'
  awk -F '\t' -v OFS='\t' 'NR == 2 { $2 = "sprites5" } { print }' "$TEMP_FILE" > "$TEST_DIR/wrong-suite.tsv"
  expect_oracle_failure wrong-suite "$TEST_DIR/wrong-suite.tsv" 'suite mismatch'
  awk -F '\t' -v OFS='\t' 'NR == 7 { $2 = "stale" } { print }' "$TEMP_FILE" > "$TEST_DIR/stale-source.tsv"
  expect_oracle_failure stale-source "$TEST_DIR/stale-source.tsv" 'source identity mismatch: main.c'
  awk -F '\t' -v OFS='\t' 'NR == 11 { $2 = "stale" } { print }' "$TEMP_FILE" > "$TEST_DIR/stale-artifact.tsv"
  expect_oracle_failure stale-artifact "$TEST_DIR/stale-artifact.tsv" 'source subset identity mismatch'
  check_sources_unchanged
  printf 'sprite oracle: source parser and missing, short, duplicate, trailing, extra, value, window, suite and identity controls verified\n'
}

if [ ! -d "$SCRATCH_ROOT" ] || [ -L "$SCRATCH_ROOT" ]; then
  printf 'sprite oracle: owned scratch root missing or aliased\n' >&2
  exit 1
fi
if [ "$MODE" = self-test ]; then
  run_self_test "$PATH_ARG"
  exit 0
fi
if ! printf '%s\n' "$SUITE" | grep -Eq '^sprites[1-5]$'; then
  printf 'sprite oracle: unsupported suite\n' >&2
  exit 2
fi
case "$PATH_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'sprite oracle: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUTPUT_PATH=$PATH_ARG ;;
  *) OUTPUT_PATH=$ROOT/$PATH_ARG ;;
esac
OUTPUT_PARENT=$(dirname -- "$OUTPUT_PATH")
OUTPUT_NAME=$(basename -- "$OUTPUT_PATH")
if [ -z "$OUTPUT_NAME" ] || [ "$OUTPUT_NAME" = . ] || [ "$OUTPUT_NAME" = .. ] ||
   [ ! -d "$OUTPUT_PARENT" ] || [ -L "$OUTPUT_PARENT" ]; then
  printf 'sprite oracle: output parent missing or aliased\n' >&2
  exit 1
fi
OUTPUT_PARENT=$(CDPATH='' cd -P -- "$OUTPUT_PARENT" && pwd -P)
if ! allowed_root "$OUTPUT_PARENT"; then
  printf 'sprite oracle: output must be inside owned scratch or invocation TMPDIR\n' >&2
  exit 1
fi
OUTPUT=$OUTPUT_PARENT/$OUTPUT_NAME
if [ -L "$OUTPUT" ] || { [ "$MODE" = out ] && [ -e "$OUTPUT" ]; } ||
   { [ "$MODE" = verify ] && [ ! -f "$OUTPUT" ]; }; then
  printf 'sprite oracle: output missing, aliased or already exists\n' >&2
  exit 1
fi
TEMP_DIR=$(mktemp -d "$SCRATCH_ROOT/.sprite-oracle.XXXXXXXX")
TEMP_FILE=$TEMP_DIR/oracle.tsv
source_context
emit_oracle "$TEMP_FILE"
check_sources_unchanged
validate_oracle_file "$TEMP_FILE"
if [ "$MODE" = verify ]; then
  validate_oracle_file "$OUTPUT"
  if ! cmp -s "$TEMP_FILE" "$OUTPUT"; then
    printf 'sprite oracle: output bytes differ from the independently parsed source\n' >&2
    exit 1
  fi
  printf 'sprite oracle: verified %s source-derived rows with paired CRCs and observe-only timing windows\n' "$EXPECTED_COUNT"
else
  OUTPUT_TEMP=$(mktemp "$OUTPUT_PARENT/.sprite-oracle.XXXXXXXX")
  cp "$TEMP_FILE" "$OUTPUT_TEMP"
  if [ -e "$OUTPUT" ] || [ -L "$OUTPUT" ]; then
    printf 'sprite oracle: refusing to overwrite existing output\n' >&2
    exit 1
  fi
  mv -- "$OUTPUT_TEMP" "$OUTPUT"
  OUTPUT_TEMP=
  printf 'sprite oracle generated: %s\n' "$OUTPUT"
fi
