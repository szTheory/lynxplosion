#!/bin/sh
set -eu

# Derive the named sdoneack expectations from unchanged pinned sources.
umask 077
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
SOURCE=$ROOT/build/pins/lynx-tests
MODE=
PATH_ARG=
TEMP=
TEST_DIR=

usage() {
  printf 'usage: sh scripts/generate-sdoneack-oracle.sh --out FILE | --verify FILE | --self-test DIR\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --out)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      MODE=out; PATH_ARG=$2; shift 2
      ;;
    --verify)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      MODE=verify; PATH_ARG=$2; shift 2
      ;;
    --self-test)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      MODE=self-test; PATH_ARG=$2; shift 2
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ] || [ -z "$PATH_ARG" ]; then usage; fi

cleanup() {
  result=$?
  if [ -n "$TEMP" ]; then rm -f -- "$TEMP"; fi
  if [ -n "$TEST_DIR" ]; then rm -rf -- "$TEST_DIR"; fi
  exit "$result"
}
trap cleanup EXIT HUP INT TERM

sha256() { shasum -a 256 "$1" | awk '{print $1}'; }
pin_field() {
  field=$1
  name=$2
  awk -v field="$field" -v name="$name" \
    '$1 == name { print $field; found++ } END { if (found != 1) exit 1 }' \
    "$ROOT/pins.txt"
}
verify_pinned_file() {
  relative=$1
  file=$SOURCE/$relative
  if [ ! -f "$file" ] || [ -L "$file" ]; then
    printf 'sdoneack oracle: pinned source missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  actual=$(sha256 "$file")
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' \
    "$SOURCE/.lynx-pin-files") || {
      printf 'sdoneack oracle: pinned source identity missing or duplicated: %s\n' "$relative" >&2
      return 1
    }
  [ "$actual" = "$expected" ] || {
    printf 'sdoneack oracle: pinned source hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}

LYNX_PIN=$(pin_field 4 lynx-tests)
LYNX_VERSION=$(pin_field 2 lynx-tests)
LYNX_URL=$(pin_field 3 lynx-tests)
LYNX_REVISION=$(printf '%s\n' "$LYNX_URL" | sed 's#.*/archive/##; s/\.tar\.gz$//')
if ! printf '%s\n' "$LYNX_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
   ! printf '%s\n' "$LYNX_URL" | grep -Eq "/archive/$LYNX_REVISION\.tar\.gz$"; then
  printf 'sdoneack oracle: lynx-tests pin is not an immutable commit archive\n' >&2
  exit 1
fi
if [ ! -f "$SOURCE/.lynx-pin" ] || [ -L "$SOURCE/.lynx-pin" ]; then
  printf 'sdoneack oracle: lynx-tests pin marker missing or aliased\n' >&2
  exit 1
fi
if [ ! -f "$SOURCE/.lynx-pin-files" ] || [ -L "$SOURCE/.lynx-pin-files" ]; then
  printf 'sdoneack oracle: lynx-tests file hash list missing or aliased\n' >&2
  exit 1
fi
[ "$(cat "$SOURCE/.lynx-pin")" = "$LYNX_PIN" ] || {
  printf 'sdoneack oracle: lynx-tests pin marker mismatch\n' >&2
  exit 1
}
MAIN_SHA=$(verify_pinned_file sdoneack/main.c)
ASM_SHA=$(verify_pinned_file sdoneack/tests.s)
LICENSE_SHA=$(verify_pinned_file LICENSE)

parse_source() {
  source_dir=$1
  main_file=$source_dir/sdoneack/main.c
  asm_file=$source_dir/sdoneack/tests.s
  if [ ! -f "$main_file" ] || [ -L "$main_file" ]; then
    printf 'sdoneack oracle: source main.c missing or aliased\n' >&2
    return 1
  fi
  if [ ! -f "$asm_file" ] || [ -L "$asm_file" ]; then
    printf 'sdoneack oracle: source tests.s missing or aliased\n' >&2
    return 1
  fi
  awk -v mainfile="$main_file" -v asmfile="$asm_file" '
    function reject(message) {
      if (!bad) print "sdoneack oracle: source shape: " message > "/dev/stderr"
      bad = 1
      exit 1
    }
    function expected_byte(token, text, i, ch, n, value) {
      if (token !~ /^0[xX][0-9A-Fa-f][0-9A-Fa-f]$/) return -1
      text = substr(token, 3)
      value = 0
      for (i = 1; i <= 2; i++) {
        ch = tolower(substr(text, i, 1))
        n = index("0123456789abcdef", ch) - 1
        value = value * 16 + n
      }
      return value
    }
    function parse_expectations(text, rest, token, value) {
      rest = text
      while (match(rest, /EXPECT\([^()]*\)/)) {
        token = substr(rest, RSTART + 7, RLENGTH - 8)
        gsub(/[[:space:]]/, "", token)
        value = expected_byte(token)
        if (value < 0) reject("malformed EXPECT byte")
        expected[++expected_count] = value
        rest = substr(rest, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/EXPECT\([^()]*\)/, "", rest)
      gsub(/[[:space:],{};]/, "", rest)
      if (rest != "") reject("unexpected token in EXPECT array")
    }
    function parse_names(text, rest, name) {
      rest = text
      while (match(rest, /"[^"]*"/)) {
        name = substr(rest, RSTART + 1, RLENGTH - 2)
        if (name !~ /^[A-Z0-9 _-]+$/) reject("malformed test name")
        if (name in seen_names) reject("duplicate test name: " name)
        seen_names[name] = 1
        names[++name_count] = name
        rest = substr(rest, RSTART + RLENGTH)
      }
      gsub(/\/\*[^*]*\*\//, "", rest)
      gsub(/"[^"]*"/, "", rest)
      gsub(/[[:space:],{};]/, "", rest)
      if (rest != "") reject("unexpected token in test-name array")
    }
    BEGIN {
      result_count = 0; test_count = 0; expected_count = 0; name_count = 0
      expected_open = 0; names_open = 0; found_expected = 0; found_names = 0
      found_result_extent = 0; found_run_export = 0; found_result_export = 0
    }
    FILENAME == mainfile {
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+RESULT_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0; gsub(/[[:space:]]/, "", line); sub(/^#defineRESULT_COUNT/, "", line)
        if (result_count != 0) reject("duplicate RESULT_COUNT")
        result_count = line + 0
      }
      if ($0 ~ /^[[:space:]]*#define[[:space:]]+TEST_COUNT[[:space:]]+[0-9]+[[:space:]]*$/) {
        line = $0; gsub(/[[:space:]]/, "", line); sub(/^#defineTEST_COUNT/, "", line)
        if (test_count != 0) reject("duplicate TEST_COUNT")
        test_count = line + 0
      }
      if (index($0, "k_expected_results[RESULT_COUNT]") != 0) {
        if (expected_open || found_expected++) reject("duplicate EXPECT array")
        expected_open = 1
        next
      }
      if (expected_open) {
        line = $0
        if (line ~ /};/) { sub(/};.*/, "", line); expected_open = 0 }
        parse_expectations(line)
        next
      }
      if (index($0, "k_test_names[TEST_COUNT]") != 0) {
        if (names_open || found_names++) reject("duplicate test-name array")
        names_open = 1
        next
      }
      if (names_open) {
        line = $0
        if (line ~ /};/) { sub(/};.*/, "", line); names_open = 0 }
        parse_names(line)
      }
      next
    }
    FILENAME == asmfile {
      line = $0
      gsub(/^[[:space:]]+|[[:space:]]+$/, "", line)
      if (line == ".export _run_tests") found_run_export++
      if (line == ".export _g_results") found_result_export++
      if (line ~ /^_g_results:[[:space:]]*\.res[[:space:]]+/) {
        extent = line
        sub(/^_g_results:[[:space:]]*\.res[[:space:]]+/, "", extent)
        if (found_result_extent++ || extent !~ /^[1-9][0-9]*$/) {
          reject("malformed or duplicate _g_results extent")
        }
        result_extent = extent + 0
      }
      next
    }
    END {
      if (bad) exit 1
      if (expected_open || names_open) reject("unterminated source array")
      if (result_count != 20 || test_count != 10 || expected_count != 20 || name_count != 10) {
        reject("expected exactly 20 result bytes, 10 named cases, and 20 EXPECT values")
      }
      if (found_expected != 1 || found_names != 1) reject("source expectation or test-name array missing")
      if (found_run_export != 1 || found_result_export != 1 ||
          found_result_extent != 1 || result_extent != 20) {
        reject("tests.s must export _run_tests and a 20-byte _g_results block")
      }
      for (i = 0; i < 20; i++) {
        name = names[int(i / 2) + 1]
        field = (i % 2 == 0) ? "flags" : "irq_count"
        printf "byte\t%d\t%s\t%s\t%02X\n", i, name, field, expected[i + 1]
      }
    }
  ' "$main_file" "$asm_file"
}

validate_oracle_file() {
  oracle_file=$1
  if [ ! -f "$oracle_file" ] || [ -L "$oracle_file" ]; then
    printf 'sdoneack oracle: oracle missing or aliased\n' >&2
    return 1
  fi
  awk -F '\t' -v archive="$LYNX_PIN" -v revision="$LYNX_REVISION" \
    -v version="$LYNX_VERSION" -v main_sha="$MAIN_SHA" -v asm_sha="$ASM_SHA" \
    -v license_sha="$LICENSE_SHA" '
    function reject(message) {
      if (!bad) print "sdoneack oracle: malformed or stale oracle: " message > "/dev/stderr"
      bad = 1
      exit 1
    }
    NR == 1 { if ($0 != "LYNX-SDONEACK-ORACLE\t1") reject("unsupported header"); next }
    NR == 2 { if (NF != 2 || $1 != "archive_sha256" || $2 != archive) reject("archive identity mismatch"); next }
    NR == 3 { if (NF != 2 || $1 != "revision" || $2 != revision) reject("source revision mismatch"); next }
    NR == 4 { if (NF != 2 || $1 != "version" || $2 != version) reject("source version mismatch"); next }
    NR == 5 { if (NF != 2 || $1 != "main_sha256" || $2 != main_sha) reject("source identity mismatch: main.c"); next }
    NR == 6 { if (NF != 2 || $1 != "assembly_sha256" || $2 != asm_sha) reject("source identity mismatch: tests.s"); next }
    NR == 7 { if (NF != 2 || $1 != "license_sha256" || $2 != license_sha) reject("source identity mismatch: MIT license"); next }
    NR == 8 { if (NF != 2 || $1 != "result_extent" || $2 != "20") reject("result extent must be 20"); next }
    NR == 9 { if (NF != 2 || $1 != "test_count" || $2 != "10") reject("test count must be 10"); next }
    NR >= 10 {
      row = NR - 10
      if (NF != 5 || $1 != "byte") reject("malformed byte row at index " row)
      if ($2 !~ /^(0|[1-9][0-9]*)$/ || $2 + 0 != row) {
        reject("byte index is duplicate, out of order or extra at row " row)
      }
      if ($5 !~ /^[0-9A-F][0-9A-F]$/) reject("invalid byte value at index " row)
      if ($3 !~ /^[A-Z0-9 _-]+$/) reject("invalid case name at index " row)
      expected_field = (row % 2 == 0) ? "flags" : "irq_count"
      if ($4 != expected_field) reject("invalid result field at index " row)
      if (row % 2 == 0) {
        if ($3 in names) reject("duplicate case name: " $3)
        names[$3] = 1; last_name = $3; cases++
      } else if ($3 != last_name) reject("case name pair mismatch at index " row)
      rows++
      next
    }
    END {
      if (bad) exit 1
      if (rows != 20) {
        printf "sdoneack oracle: malformed or stale oracle: expected 20 byte rows, found %d\n", rows > "/dev/stderr"
        exit 1
      }
      if (cases != 10) {
        print "sdoneack oracle: malformed or stale oracle: expected ten unique named cases" > "/dev/stderr"
        exit 1
      }
      if (NR != 29) {
        print "sdoneack oracle: malformed or stale oracle: unexpected trailing rows" > "/dev/stderr"
        exit 1
      }
    }
  ' "$oracle_file"
}

emit_oracle() {
  destination=$1
  source_dir=$2
  {
    printf 'LYNX-SDONEACK-ORACLE\t1\n'
    printf 'archive_sha256\t%s\n' "$LYNX_PIN"
    printf 'revision\t%s\n' "$LYNX_REVISION"
    printf 'version\t%s\n' "$LYNX_VERSION"
    printf 'main_sha256\t%s\n' "$MAIN_SHA"
    printf 'assembly_sha256\t%s\n' "$ASM_SHA"
    printf 'license_sha256\t%s\n' "$LICENSE_SHA"
    printf 'result_extent\t20\n'
    printf 'test_count\t10\n'
    parse_source "$source_dir"
  } > "$destination"
}

check_sources_unchanged() {
  main_after=$(verify_pinned_file sdoneack/main.c)
  asm_after=$(verify_pinned_file sdoneack/tests.s)
  license_after=$(verify_pinned_file LICENSE)
  if [ "$MAIN_SHA" != "$main_after" ] || [ "$ASM_SHA" != "$asm_after" ] ||
     [ "$LICENSE_SHA" != "$license_after" ]; then
    printf 'sdoneack oracle: pinned source changed while extracting expectations\n' >&2
    return 1
  fi
}

expect_parse_failure() {
  label=$1; source_dir=$2; expected=$3
  output=$TEST_DIR/$label.log
  if parse_source "$source_dir" > "$output" 2>&1; then
    printf 'sdoneack oracle self-test: malformed %s source was accepted\n' "$label" >&2
    return 1
  fi
  if ! grep -F "$expected" "$output" >/dev/null; then
    printf 'sdoneack oracle self-test: %s rejection was not attributable\n' "$label" >&2
    sed -n '1,8p' "$output" >&2
    return 1
  fi
}

expect_oracle_failure() {
  label=$1; oracle_file=$2; expected=$3
  output=$TEST_DIR/$label-oracle.log
  if validate_oracle_file "$oracle_file" > "$output" 2>&1; then
    printf 'sdoneack oracle self-test: malformed %s oracle was accepted\n' "$label" >&2
    return 1
  fi
  if ! grep -F "$expected" "$output" >/dev/null; then
    printf 'sdoneack oracle self-test: %s oracle rejection was not attributable\n' "$label" >&2
    sed -n '1,8p' "$output" >&2
    return 1
  fi
}

copy_source() {
  target=$1
  mkdir -p -- "$target/sdoneack"
  cp "$SOURCE/sdoneack/tests.s" "$target/sdoneack/tests.s"
  cp "$SOURCE/sdoneack/main.c" "$target/sdoneack/main.c"
}

run_self_test() {
  test_root=$1
  if [ ! -d "$test_root" ] || [ -L "$test_root" ]; then
    printf 'sdoneack oracle self-test: scratch root missing or aliased\n' >&2
    return 1
  fi
  TEST_REAL=$(CDPATH='' cd -P -- "$test_root" && pwd -P)
  SCRATCH_ROOT=$ROOT/build/check/scratch
  TMP_ROOT=${TMPDIR:-/tmp}
  if [ ! -d "$SCRATCH_ROOT" ] || [ ! -d "$TMP_ROOT" ]; then
    printf 'sdoneack oracle self-test: owned scratch root is missing\n' >&2
    return 1
  fi
  SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
  TMP_REAL=$(CDPATH='' cd -P -- "$TMP_ROOT" && pwd -P)
  case "$TEST_REAL" in
    "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
    *) printf 'sdoneack oracle self-test: scratch root is outside owned scratch and invocation TMPDIR\n' >&2; return 1 ;;
  esac
  TEST_DIR=$(mktemp -d "$TEST_REAL/.sdoneack-oracle-selftest.XXXXXXXX")
  EXPECTED=$TEST_DIR/expected.tsv
  emit_oracle "$EXPECTED" "$SOURCE"
  validate_oracle_file "$EXPECTED"

  copy_source "$TEST_DIR/short-source"
  awk '
    index($0, "k_expected_results[RESULT_COUNT]") { in_expected = 1; print; next }
    in_expected && !changed && /EXPECT\(/ {
      if (sub(/EXPECT\([^)]*\)[,]?[[:space:]]*/, "", $0)) changed = 1
    }
    { print }
    END { if (!changed) exit 1 }
  ' "$SOURCE/sdoneack/main.c" > "$TEST_DIR/short-source/sdoneack/main.c"
  expect_parse_failure short "$TEST_DIR/short-source" 'expected exactly 20 result bytes'

  copy_source "$TEST_DIR/extra-source"
  awk '
    index($0, "k_expected_results[RESULT_COUNT]") { in_expected = 1; print; next }
    in_expected && !changed && /};/ { print "    EXPECT(0x01),"; changed = 1 }
    { print }
    END { if (!changed) exit 1 }
  ' "$SOURCE/sdoneack/main.c" > "$TEST_DIR/extra-source/sdoneack/main.c"
  expect_parse_failure extra "$TEST_DIR/extra-source" 'expected exactly 20 result bytes'

  copy_source "$TEST_DIR/duplicate-name-source"
  awk '
    index($0, "k_test_names[TEST_COUNT]") { in_names = 1; print; next }
    in_names && !changed && index($0, "\"ACK AFTER\"") {
      sub(/"ACK AFTER"/, "\"ACK BEFORE\""); changed = 1
    }
    { print }
    END { if (!changed) exit 1 }
  ' "$SOURCE/sdoneack/main.c" > "$TEST_DIR/duplicate-name-source/sdoneack/main.c"
  expect_parse_failure duplicate-name "$TEST_DIR/duplicate-name-source" 'duplicate test name'

  copy_source "$TEST_DIR/invalid-source"
  awk '
    index($0, "k_expected_results[RESULT_COUNT]") { in_expected = 1; print; next }
    in_expected && !changed && /EXPECT\(/ {
      sub(/0[xX][0-9A-Fa-f][0-9A-Fa-f]/, "0xGG"); changed = 1
    }
    { print }
    END { if (!changed) exit 1 }
  ' "$SOURCE/sdoneack/main.c" > "$TEST_DIR/invalid-source/sdoneack/main.c"
  expect_parse_failure invalid "$TEST_DIR/invalid-source" 'malformed EXPECT byte'

  awk -F '\t' -v OFS='\t' '$1 == "byte" && $2 == "19" { next } { print }' \
    "$EXPECTED" > "$TEST_DIR/short.tsv"
  expect_oracle_failure short "$TEST_DIR/short.tsv" 'expected 20 byte rows, found 19'
  awk -F '\t' -v OFS='\t' 'NR == 20 { $2 = "9" } { print }' \
    "$EXPECTED" > "$TEST_DIR/duplicate.tsv"
  expect_oracle_failure duplicate "$TEST_DIR/duplicate.tsv" 'byte index is duplicate, out of order or extra'
  cp "$EXPECTED" "$TEST_DIR/extra.tsv"
  tail -n 1 "$EXPECTED" >> "$TEST_DIR/extra.tsv"
  expect_oracle_failure extra "$TEST_DIR/extra.tsv" 'byte index is duplicate, out of order or extra'
  awk -F '\t' -v OFS='\t' 'NR == 10 { $5 = "GG" } { print }' \
    "$EXPECTED" > "$TEST_DIR/invalid.tsv"
  expect_oracle_failure invalid "$TEST_DIR/invalid.tsv" 'invalid byte value at index 0'
  awk -F '\t' -v OFS='\t' 'NR == 5 { $2 = "0000000000000000000000000000000000000000000000000000000000000000" } { print }' \
    "$EXPECTED" > "$TEST_DIR/stale.tsv"
  expect_oracle_failure stale-identity "$TEST_DIR/stale.tsv" 'source identity mismatch: main.c'
  printf 'sdoneack oracle: malformed source, short/duplicate/extra/invalid rows and stale identities rejected\n'
}

if [ "$MODE" = self-test ]; then
  run_self_test "$PATH_ARG"
  exit 0
fi

case "$PATH_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'sdoneack oracle: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUTPUT_PATH=$PATH_ARG ;;
  *) OUTPUT_PATH=$ROOT/$PATH_ARG ;;
esac
OUTPUT_PARENT=$(dirname -- "$OUTPUT_PATH")
OUTPUT_NAME=$(basename -- "$OUTPUT_PATH")
if [ -z "$OUTPUT_NAME" ] || [ "$OUTPUT_NAME" = . ] || [ "$OUTPUT_NAME" = .. ]; then
  printf 'sdoneack oracle: invalid output path\n' >&2
  exit 1
fi
if [ ! -d "$OUTPUT_PARENT" ] || [ -L "$OUTPUT_PARENT" ]; then
  printf 'sdoneack oracle: output parent missing or aliased\n' >&2
  exit 1
fi
OUTPUT_PARENT_REAL=$(CDPATH='' cd -P -- "$OUTPUT_PARENT" && pwd -P)
SCRATCH_ROOT=$ROOT/build/check/scratch
TMP_ROOT=${TMPDIR:-/tmp}
if [ ! -d "$SCRATCH_ROOT" ] || [ ! -d "$TMP_ROOT" ]; then
  printf 'sdoneack oracle: owned scratch root is missing\n' >&2
  exit 1
fi
SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
TMP_REAL=$(CDPATH='' cd -P -- "$TMP_ROOT" && pwd -P)
case "$OUTPUT_PARENT_REAL" in
  "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
  *) printf 'sdoneack oracle: output must be inside owned scratch or invocation TMPDIR\n' >&2; exit 1 ;;
esac
OUTPUT=$OUTPUT_PARENT_REAL/$OUTPUT_NAME
[ ! -L "$OUTPUT" ] || { printf 'sdoneack oracle: refusing symlink output\n' >&2; exit 1; }
if [ "$MODE" = out ] && [ -e "$OUTPUT" ]; then
  printf 'sdoneack oracle: refusing to overwrite existing oracle\n' >&2
  exit 1
fi
if [ "$MODE" = verify ] && { [ ! -f "$OUTPUT" ] || [ -L "$OUTPUT" ]; }; then
  printf 'sdoneack oracle: verification oracle missing or aliased\n' >&2
  exit 1
fi

OUTPUT_PARENT=$OUTPUT_PARENT_REAL
TEMP=$(mktemp "$OUTPUT_PARENT/.sdoneack-oracle.XXXXXXXX")
emit_oracle "$TEMP" "$SOURCE"
check_sources_unchanged
validate_oracle_file "$TEMP"
if [ "$MODE" = verify ]; then
  validate_oracle_file "$OUTPUT"
  if ! cmp -s "$TEMP" "$OUTPUT"; then
    printf 'sdoneack oracle: stale or mismatched oracle bytes or case pairings\n' >&2
    exit 1
  fi
  printf 'sdoneack oracle: verified 20 source-derived named bytes\n'
else
  mv -- "$TEMP" "$OUTPUT"
  TEMP=
  if [ ! -f "$OUTPUT" ] || [ -L "$OUTPUT" ]; then
    printf 'sdoneack oracle: generated output is not a regular file\n' >&2
    exit 1
  fi
  printf 'sdoneack oracle generated: %s\n' "$OUTPUT"
fi
