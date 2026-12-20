#!/bin/sh
set -eu
umask 077

# Build a pinned sprite suite as a bounded direct-load BLL in owned scratch.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
CC65_DIR=$ROOT/build/pins/cc65
SUITES_DIR=$ROOT/build/pins/lynx-tests
WRAPPER=$ROOT/fixtures/suites/sprite-wrapper.s
LAYOUT=$ROOT/fixtures/suites/bll.cfg
MANIFEST=$ROOT/fixtures/manifests/sprite-tests.manifest
DERIVER=$ROOT/scripts/derive-sprites2.sh
ORACLE=$ROOT/scripts/generate-sprite-oracle.sh
SCRATCH_ROOT=$ROOT/build/check/scratch
MODE=
SUITE=
OUT_ARG=
OUT=
WORK=
CREATED_OUT=0

usage() {
  printf 'usage: sh scripts/build-sprite-suite.sh --suite spritesN --out DIR | --suite spritesN --verify DIR | --self-test DIR\n' >&2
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
      MODE=${1#--}; OUT_ARG=$2; shift 2
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ] || [ -z "$OUT_ARG" ]; then usage; fi
if [ "$MODE" != self-test ] &&
   ! printf '%s\n' "$SUITE" | grep -Eq '^sprites[1-5]$'; then
  printf 'sprite build: unsupported suite\n' >&2
  exit 2
fi
if [ "$MODE" = self-test ] && [ -n "$SUITE" ]; then usage; fi

cleanup() {
  result=$?
  if [ -n "$WORK" ]; then rm -rf -- "$WORK"; fi
  if [ "$result" -ne 0 ] && [ "$CREATED_OUT" -eq 1 ] && [ -n "$OUT" ]; then rm -rf -- "$OUT"; fi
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
  file=$SUITES_DIR/$relative
  if [ ! -f "$file" ] || [ -L "$file" ]; then
    printf 'sprite build: pinned source missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$SUITES_DIR/.lynx-pin-files") || {
    printf 'sprite build: source identity missing or duplicated: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$file")
  if [ "$actual" != "$expected" ]; then
    printf 'sprite build: pinned source SHA-256 mismatch: %s\n' "$relative" >&2
    return 1
  fi
  printf '%s\n' "$actual"
}
verify_cc65_file() {
  relative=$1
  file=$CC65_DIR/$relative
  if [ ! -f "$file" ] || [ -L "$file" ]; then
    printf 'sprite build: pinned cc65 input missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  if [ "$relative" = asminc/lynx.inc ]; then file_list=$CC65_DIR/.lynx-pin-files
  else file_list=$CC65_DIR/.lynx-build-files; fi
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$file_list") || {
    printf 'sprite build: cc65 identity missing or duplicated: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$file")
  if [ "$actual" != "$expected" ]; then
    printf 'sprite build: pinned cc65 SHA-256 mismatch: %s\n' "$relative" >&2
    return 1
  fi
  printf '%s\n' "$actual"
}
manifest_value() {
  key=$1
  awk -F ' = ' -v key="$key" \
    '$1 == key { print substr($0, length(key) + 4); found++ } END { if (found != 1) exit 1 }' "$MANIFEST"
}
expect_record() {
  key=$1
  expected=$2
  actual=$(awk -F= -v key="$key" \
    '$1 == key { print substr($0, length(key) + 2); found++ } END { if (found != 1) exit 1 }' "$OUT/build-record.txt") || {
    printf 'sprite build: build-record field missing or duplicated: %s\n' "$key" >&2
    return 1
  }
  if [ "$actual" != "$expected" ]; then
    printf 'sprite build: artifact identity mismatch: %s\n' "$key" >&2
    return 1
  fi
}
validate_record_shape() {
  if ! awk -F= '
    BEGIN {
      required = "format suite lynx_tests_version lynx_tests_revision lynx_tests_pin lynx_archive_url assembly_sha256 main_sha256 shared_sprites_sha256 shared_runner_sha256 license_sha256 cc65_pin cc65_revision cc65_archive_url cc65_build_record_sha256 cc65_build_files_sha256 ca65_tool_sha256 ld65_tool_sha256 lynx_include_sha256 wrapper_sha256 linker_layout_sha256 manifest_sha256 source_set_sha256 fixture_notice_sha256 builder_sha256 deriver_sha256 oracle_script_sha256 oracle_sha256 source_subset_sha256 subset_policy subset_transform result_extent descriptor_count bll_sha256 labels_sha256 listing_sha256 notice_sha256"
      count = split(required, names, " ")
      for (i = 1; i <= count; i++) allowed[names[i]] = 1
    }
    { if (NF != 2 || $1 !~ /^[a-z0-9_]+$/ || !($1 in allowed) || seen[$1]++) bad = 1 }
    END { for (name in allowed) if (!(name in seen)) bad = 1; if (NR != count || bad) exit 1 }
  ' "$OUT/build-record.txt"; then
    printf 'sprite build: malformed, duplicate, missing or unknown build-record field\n' >&2
    return 1
  fi
}
label_values() {
  label_file=$1
  awk '
    function hex(text, i, ch, n, value) {
      if (text !~ /^[0-9A-Fa-f]+$/) return -1
      value = 0
      for (i = 1; i <= length(text); i++) {
        ch = tolower(substr(text, i, 1)); n = index("0123456789abcdef", ch) - 1
        value = value * 16 + n
      }
      return value
    }
    $1 == "al" && $3 ~ /^\./ {
      name = substr($3, 2); count[name]++; address[name] = hex($2)
    }
    END {
      required = "suite_entry suite_test_entry suite_test_return suite_after_tests suite_result_begin suite_result_end suite_result_storage_end suite_descriptor_begin suite_descriptor_end suite_test_count suite_progress suite_model suite_done suite_probe_result suite_end _run_tests _g_results __BSS_RUN__ __BSS_SIZE__"
      n = split(required, names, " ")
      for (i = 1; i <= n; i++) {
        if (count[names[i]] != 1 || address[names[i]] < 0) {
          printf "sprite build: missing or duplicate linker label %s\n", names[i] > "/dev/stderr"; bad = 1
        }
      }
      if (bad) exit 1
      for (i = 1; i <= n; i++) printf "%s%s", (i == 1 ? "" : " "), address[names[i]]
      printf "\n"
    }
  ' "$label_file"
}
mutate_label() {
  input=$1
  symbol=.$2
  delta=$3
  output=$4
  awk -v symbol="$symbol" -v delta="$delta" '
    function hex(text, i, ch, n, value) {
      value = 0
      for (i = 1; i <= length(text); i++) {
        ch = tolower(substr(text, i, 1)); n = index("0123456789abcdef", ch) - 1
        if (n < 0) exit 1
        value = value * 16 + n
      }
      return value
    }
    $3 == symbol { $2 = sprintf("%06X", hex($2) + delta); changed++ }
    { print }
    END { if (changed != 1) exit 1 }
  ' "$input" > "$output"
}
validate_artifacts() {
  directory=$1
  suite=$2
  if [ ! -s "$directory/sprite-suite.bll" ] || [ -L "$directory/sprite-suite.bll" ] ||
     [ ! -s "$directory/sprite-suite.lbl" ] || [ -L "$directory/sprite-suite.lbl" ]; then
    printf 'sprite build: BLL or linked labels missing, empty or aliased\n' >&2
    return 1
  fi
  rows=8
  if [ "$suite" = sprites2 ]; then rows=7; fi
  result_bytes=$((rows * 4))
  object_bytes=$(wc -c < "$directory/sprite-suite.bll" | tr -d ' ')
  header=$(od -An -t x1 -N10 "$directory/sprite-suite.bll" | tr -d ' \n')
  size_hex=$(printf '%04x' "$object_bytes")
  if [ "$object_bytes" -le 10 ] || [ "$object_bytes" -gt 65535 ] ||
     [ "$header" != "80080200${size_hex}42533933" ]; then
    printf 'sprite build: BLL header, payload size or direct-load address is malformed\n' >&2
    return 1
  fi
  values=$(label_values "$directory/sprite-suite.lbl") || return 1
  # shellcheck disable=SC2086 # label_values emits a fixed list of decimal fields.
  set -- $values
  entry=$1; test_entry=$2; test_return=$3; after_tests=$4
  result_begin=$5; result_end=$6; result_storage_end=$7
  descriptor_begin=$8; descriptor_end=$9
  shift 9
  test_count=$1; progress=$2; model=$3; done_marker=$4; probe=$5
  suite_end=$6; run_tests=$7; results=$8; bss_run=$9
  shift 9
  bss_size=$1
  bss_end=$((bss_run + bss_size))
  if [ "$suite" = sprites2 ]; then expected_rows=7; else expected_rows=8; fi
  if [ "$entry" -ne 512 ] || [ "$test_entry" -ne "$run_tests" ] ||
     [ "$test_entry" -le "$entry" ] || [ "$test_return" -ne "$after_tests" ] ||
     [ "$test_return" -le "$entry" ] || [ "$test_return" -ge "$test_entry" ] ||
     [ "$result_begin" -ne "$results" ] || [ $((result_end - result_begin)) -ne "$result_bytes" ] ||
     [ $((result_storage_end - result_begin)) -ne "$result_bytes" ] ||
     [ "$test_count" -ne "$expected_rows" ] ||
     [ $((descriptor_end - descriptor_begin)) -ne "$((expected_rows * 4))" ] ||
     [ "$suite_end" -le "$test_entry" ] || [ "$suite_end" -ge 32768 ] ||
     [ $((suite_end - 502)) -ne "$object_bytes" ] ||
     [ "$bss_run" -lt 32768 ] || [ "$bss_end" -gt 36864 ] ||
     [ "$result_begin" -lt "$bss_run" ] || [ "$result_end" -gt "$bss_end" ] ||
     [ "$result_end" -gt 36864 ] || [ "$descriptor_begin" -lt 512 ] ||
     [ "$descriptor_end" -gt "$suite_end" ]; then
    printf 'sprite build: linked count, descriptor extent, BSS result reservation or memory bounds invalid\n' >&2
    return 1
  fi
  if [ "$progress" -lt "$result_storage_end" ] || [ "$model" -lt "$result_storage_end" ] ||
     [ "$done_marker" -lt "$result_storage_end" ] ||
     [ "$progress" -eq "$model" ] || [ "$progress" -eq "$done_marker" ] || [ "$model" -eq "$done_marker" ] ||
     [ "$progress" -ge "$bss_end" ] || [ "$model" -ge "$bss_end" ] || [ "$done_marker" -ge "$bss_end" ] ||
     [ "$probe" -lt 18 ] || [ "$probe" -ge 256 ]; then
    printf 'sprite build: result, profile witness or completion markers overlap or escape BSS/ZP\n' >&2
    return 1
  fi
  return_pc=$((test_return - 502))
  jsr=$(od -An -tx1 -j "$((return_pc - 3))" -N3 "$directory/sprite-suite.bll" | tr -d ' \n')
  expected_jsr=$(printf '20%02x%02x' "$((test_entry % 256))" "$((test_entry / 256))")
  marker_pc=$((after_tests - 502))
  marker=$(od -An -tx1 -j "$marker_pc" -N10 "$directory/sprite-suite.bll" | tr -d ' \n')
  expected_marker=$(printf 'a9%02x8d%02x%02xa9a78d%02x%02x' \
    "$expected_rows" "$((progress % 256))" "$((progress / 256))" \
    "$((done_marker % 256))" "$((done_marker / 256))")
  if [ "$jsr" != "$expected_jsr" ] || [ "$marker" != "$expected_marker" ]; then
    printf 'sprite build: direct _run_tests return or one-shot completion witness bytes differ\n' >&2
    return 1
  fi
}
verify_inputs() {
  LYNX_PIN=$(pin_field 4 lynx-tests)
  LYNX_VERSION=$(pin_field 2 lynx-tests)
  LYNX_URL=$(pin_field 3 lynx-tests)
  LYNX_REVISION=$(printf '%s\n' "$LYNX_URL" | sed 's#.*/archive/##; s/\.tar\.gz$//')
  CC65_PIN=$(pin_field 4 cc65)
  CC65_REVISION=$(pin_field 2 cc65)
  CC65_URL=$(pin_field 3 cc65)
  if ! printf '%s\n' "$LYNX_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
     ! printf '%s\n' "$LYNX_URL" | grep -Eq "/archive/$LYNX_REVISION\.tar\.gz$" ||
     ! printf '%s\n' "$CC65_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
     ! printf '%s\n' "$CC65_URL" | grep -Eq "/archive/$CC65_REVISION\.tar\.gz$"; then
    printf 'sprite build: source or cc65 URL is not an immutable commit archive\n' >&2
    return 1
  fi
  if [ ! -f "$SUITES_DIR/.lynx-pin" ] || [ -L "$SUITES_DIR/.lynx-pin" ] ||
     [ "$(cat "$SUITES_DIR/.lynx-pin")" != "$LYNX_PIN" ] ||
     [ ! -f "$SUITES_DIR/.lynx-pin-files" ] || [ -L "$SUITES_DIR/.lynx-pin-files" ] ||
     [ ! -f "$CC65_DIR/.lynx-pin" ] || [ -L "$CC65_DIR/.lynx-pin" ] ||
     [ "$(cat "$CC65_DIR/.lynx-pin")" != "$CC65_PIN" ]; then
    printf 'sprite build: pinned archive marker or file inventory is missing or mismatched\n' >&2
    return 1
  fi
  if ! awk -v pin="$CC65_PIN" '
    $1 == "pin_sha256" && $2 == "=" { pin_seen++; pin_value = $3 }
    $1 == "recipe" && $2 == "=" { recipe_seen++; recipe_value = $3 }
    $1 == "build_seconds" && $2 == "=" { seconds_seen++; seconds_value = $3 }
    END { if (pin_seen != 1 || pin_value != pin || recipe_seen != 1 || recipe_value != "1" ||
      seconds_seen != 1 || seconds_value !~ /^(0|[1-9][0-9]*)$/) exit 1 }
  ' "$CC65_DIR/.lynx-build"; then
    printf 'sprite build: pinned cc65 build record is invalid\n' >&2
    return 1
  fi
  ASM_SHA=$(verify_pinned_file "$SUITE/tests.s")
  MAIN_SHA=$(verify_pinned_file "$SUITE/main.c")
  SHARED_SHA=$(verify_pinned_file shared/sprites.inc)
  RUNNER_SHA=$(verify_pinned_file shared/sprite-runner.inc)
  LICENSE_SHA=$(verify_pinned_file LICENSE)
  CA65_SHA=$(verify_cc65_file bin/ca65)
  LD65_SHA=$(verify_cc65_file bin/ld65)
  LYNX_INCLUDE_SHA=$(verify_cc65_file asminc/lynx.inc)
  CC65_BUILD_SHA=$(sha256 "$CC65_DIR/.lynx-build")
  CC65_FILES_SHA=$(sha256 "$CC65_DIR/.lynx-build-files")
  for source_suite in sprites1 sprites2 sprites3 sprites4 sprites5; do
    verify_pinned_file "$source_suite/tests.s" >/dev/null
    verify_pinned_file "$source_suite/main.c" >/dev/null
  done
  SOURCE_SET_SHA=$(awk '
    $2 ~ /^(sprites[1-5]\/(tests\.s|main\.c)|shared\/(sprites\.inc|sprite-runner\.inc)|LICENSE)$/ {
      print $2 "=" $1; count++
    }
    END { if (count != 13) exit 1 }
  ' "$SUITES_DIR/.lynx-pin-files" | LC_ALL=C sort | sha256_stream | awk '{print $1}')
  WRAPPER_SHA=$(sha256 "$WRAPPER")
  LAYOUT_SHA=$(sha256 "$LAYOUT")
  MANIFEST_SHA=$(sha256 "$MANIFEST")
  FIXTURE_NOTICE_SHA=$(sha256 "$ROOT/fixtures/suites/NOTICE")
  BUILDER_SHA=$(sha256 "$ROOT/scripts/build-sprite-suite.sh")
  DERIVER_SHA=$(sha256 "$DERIVER")
  ORACLE_SCRIPT_SHA=$(sha256 "$ORACLE")
  if [ "$(manifest_value sha256)" != "$SOURCE_SET_SHA" ] ||
     [ "$(manifest_value wrapper_sha256)" != "$WRAPPER_SHA" ] ||
     [ "$(manifest_value revision)" != "$LYNX_REVISION (archive SHA-256 $LYNX_PIN)" ]; then
    printf 'sprite build: fixture manifest source, wrapper or pin identity mismatch\n' >&2
    return 1
  fi
  SUBSET_SHA=unchanged-source
  SUBSET_POLICY=unchanged-pinned-assembly
  SUBSET_TRANSFORM=none
  if [ "$SUITE" = sprites2 ]; then
    SUBSET_SHA=d5bf480480d0a27b4281c062addaf6ecba2fb1d537d623cb137cbff76f8f91e7
    SUBSET_POLICY=seven-row-derivative-row-8-withheld-unexecuted-under-O7
    SUBSET_TRANSFORM='line-6-TEST_COUNT-8-to-7 omit-lines-7,31-36,50-65,74,81-89,93-103'
  fi
}
verify_output() {
  OUT=$1
  suite=$2
  if [ ! -d "$OUT" ] || [ -L "$OUT" ]; then
    printf 'sprite build: verification directory missing or aliased\n' >&2
    return 1
  fi
  for relative in build-record.txt sprite-suite.bll sprite-suite.lbl sprite-suite.lst \
    sprite-tests.manifest sprite-suite.oracle NOTICE; do
    if [ ! -f "$OUT/$relative" ] || [ -L "$OUT/$relative" ]; then
      printf 'sprite build: output artifact missing or aliased: %s\n' "$relative" >&2
      return 1
    fi
  done
  for artifact in "$OUT"/* "$OUT"/.[!.]* "$OUT"/..?*; do
    if [ ! -e "$artifact" ] && [ ! -L "$artifact" ]; then continue; fi
    case "${artifact##*/}" in
      build-record.txt|sprite-suite.bll|sprite-suite.lbl|sprite-suite.lst|sprite-tests.manifest|sprite-suite.oracle|NOTICE) ;;
      *) printf 'sprite build: unexpected stale output: %s\n' "${artifact##*/}" >&2; return 1 ;;
    esac
  done
  if ! cmp -s "$ROOT/fixtures/suites/NOTICE" "$OUT/NOTICE" ||
     ! cmp -s "$MANIFEST" "$OUT/sprite-tests.manifest"; then
    printf 'sprite build: copied notice or manifest differs from the verified source\n' >&2
    return 1
  fi
  sh "$ORACLE" --suite "$suite" --verify "$OUT/sprite-suite.oracle" || return 1
  validate_artifacts "$OUT" "$suite" || return 1
  validate_record_shape || return 1
  expected_rows=8
  if [ "$suite" = sprites2 ]; then expected_rows=7; fi
  expect_record format 1 || return 1
  expect_record suite "$suite" || return 1
  expect_record lynx_tests_version "$LYNX_VERSION" || return 1
  expect_record lynx_tests_revision "$LYNX_REVISION" || return 1
  expect_record lynx_tests_pin "$LYNX_PIN" || return 1
  expect_record lynx_archive_url "$LYNX_URL" || return 1
  expect_record assembly_sha256 "$ASM_SHA" || return 1
  expect_record main_sha256 "$MAIN_SHA" || return 1
  expect_record shared_sprites_sha256 "$SHARED_SHA" || return 1
  expect_record shared_runner_sha256 "$RUNNER_SHA" || return 1
  expect_record license_sha256 "$LICENSE_SHA" || return 1
  expect_record cc65_pin "$CC65_PIN" || return 1
  expect_record cc65_revision "$CC65_REVISION" || return 1
  expect_record cc65_archive_url "$CC65_URL" || return 1
  expect_record cc65_build_record_sha256 "$CC65_BUILD_SHA" || return 1
  expect_record cc65_build_files_sha256 "$CC65_FILES_SHA" || return 1
  expect_record ca65_tool_sha256 "$CA65_SHA" || return 1
  expect_record ld65_tool_sha256 "$LD65_SHA" || return 1
  expect_record lynx_include_sha256 "$LYNX_INCLUDE_SHA" || return 1
  expect_record wrapper_sha256 "$WRAPPER_SHA" || return 1
  expect_record linker_layout_sha256 "$LAYOUT_SHA" || return 1
  expect_record manifest_sha256 "$MANIFEST_SHA" || return 1
  expect_record source_set_sha256 "$SOURCE_SET_SHA" || return 1
  expect_record fixture_notice_sha256 "$FIXTURE_NOTICE_SHA" || return 1
  expect_record builder_sha256 "$BUILDER_SHA" || return 1
  expect_record deriver_sha256 "$DERIVER_SHA" || return 1
  expect_record oracle_script_sha256 "$ORACLE_SCRIPT_SHA" || return 1
  expect_record oracle_sha256 "$(sha256 "$OUT/sprite-suite.oracle")" || return 1
  expect_record source_subset_sha256 "$SUBSET_SHA" || return 1
  expect_record subset_policy "$SUBSET_POLICY" || return 1
  expect_record subset_transform "$SUBSET_TRANSFORM" || return 1
  expect_record result_extent "$((expected_rows * 4))" || return 1
  expect_record descriptor_count "$expected_rows" || return 1
  expect_record bll_sha256 "$(sha256 "$OUT/sprite-suite.bll")" || return 1
  expect_record labels_sha256 "$(sha256 "$OUT/sprite-suite.lbl")" || return 1
  expect_record listing_sha256 "$(sha256 "$OUT/sprite-suite.lst")" || return 1
  expect_record notice_sha256 "$(sha256 "$OUT/NOTICE")" || return 1
}
build_one() {
  suite=$1
  output=$2
  SUITE=$suite
  OUT=$output
  if [ -e "$OUT" ] || [ -L "$OUT" ]; then
    printf 'sprite build: refusing to overwrite existing output\n' >&2
    return 1
  fi
  (umask 077 && mkdir -p -- "$(dirname -- "$OUT")" && mkdir -- "$OUT")
  CREATED_OUT=1
  verify_inputs || return 1
  WORK=$(mktemp -d "$SCRATCH_ROOT/.sprite-build.XXXXXXXX")
  mkdir -p -- "$WORK/source/$suite" "$WORK/source/shared"
  cp "$SUITES_DIR/shared/sprites.inc" "$WORK/source/shared/sprites.inc"
  cp "$SUITES_DIR/shared/sprite-runner.inc" "$WORK/source/shared/sprite-runner.inc"
  if [ "$suite" = sprites2 ]; then
    sh "$DERIVER" --out "$WORK/source/sprites2/tests.s"
    sh "$DERIVER" --verify "$WORK/source/sprites2/tests.s"
  else
    cp "$SUITES_DIR/$suite/tests.s" "$WORK/source/$suite/tests.s"
    if ! cmp -s "$SUITES_DIR/$suite/tests.s" "$WORK/source/$suite/tests.s"; then
      printf 'sprite build: unchanged assembly copy differs from pinned source\n' >&2
      return 1
    fi
  fi
  (
    cd "$WORK/source/$suite"
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ca65" --cpu 65C02 -I "$WORK/source/$suite" -I "$CC65_DIR/asminc" \
      -l "$WORK/sprite-suite.lst" -o "$WORK/sprite-suite.o" "$WRAPPER"
  )
  env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
    "$CC65_DIR/bin/ld65" -C "$LAYOUT" -Ln "$WORK/sprite-suite.lbl" \
    -o "$WORK/sprite-suite.bll" "$WORK/sprite-suite.o"
  validate_artifacts "$WORK" "$suite" || return 1
  rm -f -- "$WORK/sprite-suite.o"
  cp "$MANIFEST" "$OUT/sprite-tests.manifest"
  cp "$ROOT/fixtures/suites/NOTICE" "$OUT/NOTICE"
  cp "$WORK/sprite-suite.bll" "$OUT/sprite-suite.bll"
  cp "$WORK/sprite-suite.lbl" "$OUT/sprite-suite.lbl"
  cp "$WORK/sprite-suite.lst" "$OUT/sprite-suite.lst"
  sh "$ORACLE" --suite "$suite" --out "$OUT/sprite-suite.oracle" || return 1
  {
    printf 'format=1\n'
    printf 'suite=%s\n' "$suite"
    printf 'lynx_tests_version=%s\n' "$LYNX_VERSION"
    printf 'lynx_tests_revision=%s\n' "$LYNX_REVISION"
    printf 'lynx_tests_pin=%s\n' "$LYNX_PIN"
    printf 'lynx_archive_url=%s\n' "$LYNX_URL"
    printf 'assembly_sha256=%s\n' "$ASM_SHA"
    printf 'main_sha256=%s\n' "$MAIN_SHA"
    printf 'shared_sprites_sha256=%s\n' "$SHARED_SHA"
    printf 'shared_runner_sha256=%s\n' "$RUNNER_SHA"
    printf 'license_sha256=%s\n' "$LICENSE_SHA"
    printf 'cc65_pin=%s\n' "$CC65_PIN"
    printf 'cc65_revision=%s\n' "$CC65_REVISION"
    printf 'cc65_archive_url=%s\n' "$CC65_URL"
    printf 'cc65_build_record_sha256=%s\n' "$CC65_BUILD_SHA"
    printf 'cc65_build_files_sha256=%s\n' "$CC65_FILES_SHA"
    printf 'ca65_tool_sha256=%s\n' "$CA65_SHA"
    printf 'ld65_tool_sha256=%s\n' "$LD65_SHA"
    printf 'lynx_include_sha256=%s\n' "$LYNX_INCLUDE_SHA"
    printf 'wrapper_sha256=%s\n' "$WRAPPER_SHA"
    printf 'linker_layout_sha256=%s\n' "$LAYOUT_SHA"
    printf 'manifest_sha256=%s\n' "$MANIFEST_SHA"
    printf 'source_set_sha256=%s\n' "$SOURCE_SET_SHA"
    printf 'fixture_notice_sha256=%s\n' "$FIXTURE_NOTICE_SHA"
    printf 'builder_sha256=%s\n' "$BUILDER_SHA"
    printf 'deriver_sha256=%s\n' "$DERIVER_SHA"
    printf 'oracle_script_sha256=%s\n' "$ORACLE_SCRIPT_SHA"
    printf 'oracle_sha256=%s\n' "$(sha256 "$OUT/sprite-suite.oracle")"
    printf 'source_subset_sha256=%s\n' "$SUBSET_SHA"
    printf 'subset_policy=%s\n' "$SUBSET_POLICY"
    printf 'subset_transform=%s\n' "$SUBSET_TRANSFORM"
    printf 'result_extent=%s\n' "$((expected_rows * 4))"
    printf 'descriptor_count=%s\n' "$expected_rows"
    printf 'bll_sha256=%s\n' "$(sha256 "$OUT/sprite-suite.bll")"
    printf 'labels_sha256=%s\n' "$(sha256 "$OUT/sprite-suite.lbl")"
    printf 'listing_sha256=%s\n' "$(sha256 "$OUT/sprite-suite.lst")"
    printf 'notice_sha256=%s\n' "$(sha256 "$OUT/NOTICE")"
  } > "$OUT/build-record.txt"
  verify_output "$OUT" "$suite" || return 1
  rm -rf -- "$WORK"
  WORK=
  CREATED_OUT=0
  printf 'sprite build: verified %s pinned direct-load guest (%s rows, %s result bytes)\n' "$suite" "$expected_rows" "$((expected_rows * 4))"
}
expect_artifact_failure() {
  label=$1
  directory=$2
  suite=$3
  expected=$4
  log=$TEST_DIR/$label.log
  if validate_artifacts "$directory" "$suite" > "$log" 2>&1; then
    printf 'sprite build self-test: malformed %s artifact was accepted\n' "$label" >&2
    return 1
  fi
  if ! grep -F "$expected" "$log" >/dev/null; then
    printf 'sprite build self-test: %s rejection was not attributable\n' "$label" >&2
    sed -n '1,8p' "$log" >&2
    return 1
  fi
}
run_self_test() {
  test_root=$1
  if [ ! -d "$test_root" ] || [ -L "$test_root" ]; then
    printf 'sprite build self-test: scratch root missing or aliased\n' >&2
    return 1
  fi
  test_real=$(CDPATH='' cd -P -- "$test_root" && pwd -P)
  scratch_real=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
  tmp_real=$(CDPATH='' cd -P -- "${TMPDIR:-/tmp}" && pwd -P)
  case "$test_real" in
    "$scratch_real"|"$scratch_real"/*|"$tmp_real"|"$tmp_real"/*) ;;
    *) printf 'sprite build self-test: scratch root outside owned scratch and invocation TMPDIR\n' >&2; return 1 ;;
  esac
  TEST_DIR=$(mktemp -d "$test_real/.sprite-build-selftest.XXXXXXXX")
  mkdir -p -- "$TEST_DIR/valid"
  for suite in sprites1 sprites2 sprites3 sprites4 sprites5; do
    sh "$ROOT/scripts/build-sprite-suite.sh" --suite "$suite" --out "$TEST_DIR/valid/$suite"
  done
  sh "$DERIVER" --self-test "$TEST_DIR"
  if sh "$ROOT/scripts/build-sprite-suite.sh" --suite unsupported --out "$TEST_DIR/unsupported" > "$TEST_DIR/unsupported.log" 2>&1; then
    printf 'sprite build self-test: unsupported suite was accepted\n' >&2
    return 1
  fi

  SUITE=sprites2
  verify_inputs
  cp -R "$TEST_DIR/valid/sprites2" "$TEST_DIR/stale-bll"
  printf '\001' | dd of="$TEST_DIR/stale-bll/sprite-suite.bll" bs=1 seek=12 conv=notrunc 2>/dev/null
  if verify_output "$TEST_DIR/stale-bll" sprites2 > "$TEST_DIR/stale-bll.log" 2>&1; then
    printf 'sprite build self-test: stale BLL bytes were accepted\n' >&2
    return 1
  fi
  if ! grep -F 'artifact identity mismatch: bll_sha256' "$TEST_DIR/stale-bll.log" >/dev/null; then
    printf 'sprite build self-test: stale BLL rejection was not attributable\n' >&2
    sed -n '1,8p' "$TEST_DIR/stale-bll.log" >&2
    return 1
  fi
  cp -R "$TEST_DIR/valid/sprites2" "$TEST_DIR/wrong-label"
  awk '$3 == ".suite_test_entry" { $2 = "000201"; changed++ } { print } END { if (changed != 1) exit 1 }' \
    "$TEST_DIR/wrong-label/sprite-suite.lbl" > "$TEST_DIR/wrong-label/tmp"
  mv -- "$TEST_DIR/wrong-label/tmp" "$TEST_DIR/wrong-label/sprite-suite.lbl"
  expect_artifact_failure wrong-label "$TEST_DIR/wrong-label" sprites2 'linked count, descriptor extent'

  cp -R "$TEST_DIR/valid/sprites2" "$TEST_DIR/extra-descriptor"
  mutate_label "$TEST_DIR/extra-descriptor/sprite-suite.lbl" suite_descriptor_end 4 "$TEST_DIR/extra-descriptor/tmp"
  mv -- "$TEST_DIR/extra-descriptor/tmp" "$TEST_DIR/extra-descriptor/sprite-suite.lbl"
  expect_artifact_failure extra-descriptor "$TEST_DIR/extra-descriptor" sprites2 'linked count, descriptor extent'

  cp -R "$TEST_DIR/valid/sprites2" "$TEST_DIR/wrong-result-extent"
  mutate_label "$TEST_DIR/wrong-result-extent/sprite-suite.lbl" suite_result_end 1 "$TEST_DIR/wrong-result-extent/tmp"
  mv -- "$TEST_DIR/wrong-result-extent/tmp" "$TEST_DIR/wrong-result-extent/sprite-suite.lbl"
  expect_artifact_failure wrong-result-extent "$TEST_DIR/wrong-result-extent" sprites2 'linked count, descriptor extent'
  printf 'sprite build: five guest builds, O7 subset, stale BLL, label, descriptor and result extent controls verified\n'
}

if [ ! -d "$SCRATCH_ROOT" ] || [ -L "$SCRATCH_ROOT" ]; then
  printf 'sprite build: owned scratch root missing or aliased\n' >&2
  exit 1
fi
if [ "$MODE" = self-test ]; then
  run_self_test "$OUT_ARG"
  exit 0
fi
case "$OUT_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'sprite build: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUT=$OUT_ARG ;;
  *) OUT=$ROOT/$OUT_ARG ;;
esac
OUT_PARENT=$(dirname -- "$OUT")
OUT_BASE=$(basename -- "$OUT")
if [ -z "$OUT_BASE" ] || [ "$OUT_BASE" = . ] || [ "$OUT_BASE" = .. ] ||
   [ ! -d "$OUT_PARENT" ] || [ -L "$OUT_PARENT" ]; then
  printf 'sprite build: output parent missing or aliased\n' >&2
  exit 1
fi
OUT_PARENT=$(CDPATH='' cd -P -- "$OUT_PARENT" && pwd -P)
OUT=$OUT_PARENT/$OUT_BASE
TMP_REAL=$(CDPATH='' cd -P -- "${TMPDIR:-/tmp}" && pwd -P)
SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
case "$OUT_PARENT" in
  "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
  *) printf 'sprite build: output must be inside owned scratch or invocation TMPDIR\n' >&2; exit 1 ;;
esac
if [ -L "$OUT" ]; then
  printf 'sprite build: refusing symlink output\n' >&2
  exit 1
fi
if [ "$MODE" = out ]; then
  build_one "$SUITE" "$OUT"
else
  if [ ! -d "$OUT" ]; then
    printf 'sprite build: verification output directory missing\n' >&2
    exit 1
  fi
  verify_inputs
  verify_output "$OUT" "$SUITE"
  printf 'sprite build: verified existing %s fixture guest\n' "$SUITE"
fi
