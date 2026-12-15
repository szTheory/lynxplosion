#!/bin/sh
set -eu

# Build and reverify the unchanged pinned sdoneack test assembly as a direct
# load BLL. Outputs are confined to build/check/scratch or invocation TMPDIR.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
CC65_DIR=$ROOT/build/pins/cc65
SUITES_DIR=$ROOT/build/pins/lynx-tests
WRAPPER=$ROOT/fixtures/suites/sdoneack-wrapper.s
MANIFEST=$ROOT/fixtures/manifests/sdoneack-tests.manifest
LAYOUT=$ROOT/fixtures/suites/bll.cfg
ORACLE_SCRIPT=$ROOT/scripts/generate-sdoneack-oracle.sh
MODE=
OUT_ARG=
CREATED_OUT=0

usage() {
  printf 'usage: sh scripts/build-sdoneack.sh --out DIR | --verify DIR\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --out)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      OUT_ARG=$2
      MODE=build
      shift 2
      ;;
    --verify)
      if [ "$#" -lt 2 ] || [ -n "$MODE" ]; then usage; fi
      OUT_ARG=$2
      MODE=verify
      shift 2
      ;;
    *) usage ;;
  esac
done
if [ -z "$MODE" ] || [ -z "$OUT_ARG" ]; then usage; fi

case "$OUT_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'sdoneack build: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUT_PATH=$OUT_ARG ;;
  *) OUT_PATH=$ROOT/$OUT_ARG ;;
esac
OUT_PARENT=$(dirname -- "$OUT_PATH")
OUT_BASE=$(basename -- "$OUT_PATH")
if [ -z "$OUT_BASE" ] || [ "$OUT_BASE" = . ] || [ "$OUT_BASE" = .. ]; then
  printf 'sdoneack build: invalid output directory\n' >&2
  exit 1
fi
[ -d "$OUT_PARENT" ] || { printf 'sdoneack build: output parent must already exist\n' >&2; exit 1; }
[ ! -L "$OUT_PARENT" ] || { printf 'sdoneack build: refusing symlink output parent\n' >&2; exit 1; }
PARENT_REAL=$(CDPATH='' cd -P -- "$OUT_PARENT" && pwd -P)
SCRATCH_ROOT=$ROOT/build/check/scratch
TMP_ROOT=${TMPDIR:-/tmp}
[ -d "$SCRATCH_ROOT" ] || { printf 'sdoneack build: owned scratch root is missing\n' >&2; exit 1; }
[ -d "$TMP_ROOT" ] || { printf 'sdoneack build: invocation temporary root is missing\n' >&2; exit 1; }
SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
TMP_REAL=$(CDPATH='' cd -P -- "$TMP_ROOT" && pwd -P)
case "$PARENT_REAL" in
  "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
  *) printf 'sdoneack build: output must be inside owned scratch or invocation TMPDIR\n' >&2; exit 1 ;;
esac
OUT=$PARENT_REAL/$OUT_BASE
[ ! -L "$OUT" ] || { printf 'sdoneack build: refusing symlink output directory\n' >&2; exit 1; }
if [ "$MODE" = build ]; then
  if [ -e "$OUT" ]; then
    printf 'sdoneack build: refusing to overwrite existing output\n' >&2
    exit 1
  fi
  (umask 077 && mkdir -- "$OUT")
  CREATED_OUT=1
else
  [ -d "$OUT" ] || { printf 'sdoneack build: verification output directory is missing\n' >&2; exit 1; }
fi
OUT_REAL=$(CDPATH='' cd -P -- "$OUT" && pwd -P)
[ "$OUT_REAL" = "$OUT" ] || { printf 'sdoneack build: output resolved through a symlink\n' >&2; exit 1; }

cleanup_failed_build() {
  result=$?
  if [ "$result" -ne 0 ] && [ "$CREATED_OUT" -eq 1 ]; then
    rm -rf -- "$OUT"
  fi
  exit "$result"
}
trap cleanup_failed_build EXIT HUP INT TERM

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
  source_path=$SUITES_DIR/$relative
  if [ ! -f "$source_path" ] || [ -L "$source_path" ]; then
    printf 'sdoneack build: pinned source missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  actual=$(sha256 "$source_path")
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' \
    "$SUITES_DIR/.lynx-pin-files") || {
      printf 'sdoneack build: pinned source identity missing or duplicated: %s\n' "$relative" >&2
      return 1
    }
  [ "$actual" = "$expected" ] || {
    printf 'sdoneack build: pinned source hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}
verify_cc65_file() {
  relative=$1
  tool_path=$CC65_DIR/$relative
  if [ ! -f "$tool_path" ] || [ -L "$tool_path" ]; then
    printf 'sdoneack build: pinned cc65 input missing or aliased: %s\n' "$relative" >&2
    return 1
  fi
  actual=$(sha256 "$tool_path")
  if [ "$relative" = asminc/lynx.inc ]; then
    file_list=$CC65_DIR/.lynx-pin-files
  else
    file_list=$CC65_DIR/.lynx-build-files
  fi
  expected=$(awk -v path="$relative" \
    '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' \
    "$file_list") || {
      printf 'sdoneack build: cc65 input identity missing or duplicated: %s\n' "$relative" >&2
      return 1
    }
  [ "$actual" = "$expected" ] || {
    printf 'sdoneack build: pinned cc65 input hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}
record_value() {
  key=$1
  awk -F= -v key="$key" \
    '$1 == key { print substr($0, length(key) + 2); found++ } END { if (found != 1) exit 1 }' \
    "$OUT/build-record.txt"
}
expect_record() {
  key=$1
  expected=$2
  actual=$(record_value "$key") || {
    printf 'sdoneack build: missing or duplicate build-record key: %s\n' "$key" >&2
    return 1
  }
  [ "$actual" = "$expected" ] || {
    printf 'sdoneack build: stale artifact identity: %s\n' "$key" >&2
    return 1
  }
}
validate_build_record() {
  if ! awk -F= '
    BEGIN {
      required = "format lynx_tests_version lynx_tests_revision lynx_tests_pin lynx_archive_url lynx_main_sha256 lynx_assembly_sha256 lynx_shared_sprites_sha256 license_sha256 cc65_pin cc65_revision cc65_archive_url cc65_build_record_sha256 cc65_build_files_sha256 ca65_tool_sha256 ld65_tool_sha256 lynx_include_sha256 wrapper_sha256 linker_layout_sha256 manifest_sha256 fixture_notice_sha256 builder_sha256 oracle_script_sha256 oracle_sha256 object_sha256 labels_sha256 notice_sha256"
      expected = split(required, keys, " ")
      for (i = 1; i <= expected; i++) known[keys[i]] = 1
    }
    {
      if (NF != 2 || $1 !~ /^[a-z0-9_]+$/ || !($1 in known) || seen[$1]++) bad = 1
    }
    END {
      for (key in known) if (!(key in seen)) bad = 1
      if (NR != expected || bad) exit 1
    }
  ' "$OUT/build-record.txt"; then
    printf 'sdoneack build: build record has malformed, missing, duplicate or unknown fields\n' >&2
    return 1
  fi
}
manifest_value() {
  key=$1
  awk -F ' = ' -v key="$key" \
    '$1 == key { print substr($0, length(key) + 4); found++ } END { if (found != 1) exit 1 }' \
    "$MANIFEST"
}
expect_manifest() {
  key=$1
  expected=$2
  actual=$(manifest_value "$key") || {
    printf 'sdoneack build: manifest field missing or duplicated: %s\n' "$key" >&2
    return 1
  }
  [ "$actual" = "$expected" ] || {
    printf 'sdoneack build: manifest identity mismatch: %s\n' "$key" >&2
    return 1
  }
}

LYNX_PIN=$(pin_field 4 lynx-tests)
LYNX_VERSION=$(pin_field 2 lynx-tests)
LYNX_URL=$(pin_field 3 lynx-tests)
LYNX_REVISION=$(printf '%s\n' "$LYNX_URL" | sed 's#.*/archive/##; s/\.tar\.gz$//')
CC65_PIN=$(pin_field 4 cc65)
CC65_REVISION=$(pin_field 2 cc65)
CC65_URL=$(pin_field 3 cc65)
if ! printf '%s\n' "$LYNX_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
   ! printf '%s\n' "$LYNX_URL" | grep -Eq "/archive/$LYNX_REVISION\.tar\.gz$"; then
  printf 'sdoneack build: lynx-tests pin is not an immutable commit archive\n' >&2
  exit 1
fi
if ! printf '%s\n' "$CC65_REVISION" | grep -Eq '^[0-9a-f]{40}$' ||
   ! printf '%s\n' "$CC65_URL" | grep -Eq "/archive/$CC65_REVISION\.tar\.gz$"; then
  printf 'sdoneack build: cc65 pin is not an immutable commit archive\n' >&2
  exit 1
fi
for record in "$SUITES_DIR/.lynx-pin" "$CC65_DIR/.lynx-pin"; do
  if [ ! -f "$record" ] || [ -L "$record" ]; then
    printf 'sdoneack build: pinned archive marker missing or aliased: %s\n' "$record" >&2
    exit 1
  fi
done
[ "$(cat "$SUITES_DIR/.lynx-pin")" = "$LYNX_PIN" ] || {
  printf 'sdoneack build: lynx-tests pin marker mismatch\n' >&2
  exit 1
}
[ "$(cat "$CC65_DIR/.lynx-pin")" = "$CC65_PIN" ] || {
  printf 'sdoneack build: cc65 pin marker mismatch\n' >&2
  exit 1
}
if [ ! -f "$SUITES_DIR/.lynx-pin-files" ] || [ -L "$SUITES_DIR/.lynx-pin-files" ]; then
  printf 'sdoneack build: lynx-tests file hash list missing or aliased\n' >&2
  exit 1
fi
if [ ! -f "$CC65_DIR/.lynx-build" ] || [ ! -f "$CC65_DIR/.lynx-build-files" ]; then
  printf 'sdoneack build: verified cc65 build records are missing\n' >&2
  exit 1
fi
if ! awk -v pin="$CC65_PIN" '
  $1 == "pin_sha256" && $2 == "=" { pin_seen++; pin_value = $3 }
  $1 == "recipe" && $2 == "=" { recipe_seen++; recipe_value = $3 }
  $1 == "build_seconds" && $2 == "=" { seconds_seen++; seconds_value = $3 }
  END {
    if (pin_seen != 1 || pin_value != pin || recipe_seen != 1 || recipe_value != "1" ||
        seconds_seen != 1 || seconds_value !~ /^(0|[1-9][0-9]*)$/) exit 1
  }
' "$CC65_DIR/.lynx-build"; then
  printf 'sdoneack build: cc65 build record is not a successful pinned recipe-1 build\n' >&2
  exit 1
fi

verify_inputs() {
  MAIN_SHA=$(verify_pinned_file sdoneack/main.c)
  ASM_SHA=$(verify_pinned_file sdoneack/tests.s)
  SHARED_SHA=$(verify_pinned_file shared/sprites.inc)
  LICENSE_SHA=$(verify_pinned_file LICENSE)
  CA65_SHA=$(verify_cc65_file bin/ca65)
  LD65_SHA=$(verify_cc65_file bin/ld65)
  LYNX_INCLUDE_SHA=$(verify_cc65_file asminc/lynx.inc)
  CC65_BUILD_SHA=$(sha256 "$CC65_DIR/.lynx-build")
  CC65_FILES_SHA=$(sha256 "$CC65_DIR/.lynx-build-files")
  WRAPPER_SHA=$(sha256 "$WRAPPER")
  LAYOUT_SHA=$(sha256 "$LAYOUT")
  MANIFEST_SHA=$(sha256 "$MANIFEST")
  FIXTURE_NOTICE_SHA=$(sha256 "$ROOT/fixtures/suites/NOTICE")
  BUILDER_SHA=$(sha256 "$ROOT/scripts/build-sdoneack.sh")
  ORACLE_SCRIPT_SHA=$(sha256 "$ORACLE_SCRIPT")
  expect_manifest sha256 "$ASM_SHA"
  expect_manifest wrapper_sha256 "$WRAPPER_SHA"
  expect_manifest revision "$LYNX_REVISION (archive SHA-256 $LYNX_PIN)"
}

validate_artifacts() {
  directory=$1
  if [ ! -s "$directory/sdoneack.bll" ] || [ -L "$directory/sdoneack.bll" ] ||
     [ ! -s "$directory/sdoneack.lbl" ] || [ -L "$directory/sdoneack.lbl" ]; then
    printf 'sdoneack build: guest or linker labels missing, empty or aliased\n' >&2
    return 1
  fi
  object_bytes=$(wc -c < "$directory/sdoneack.bll" | tr -d ' ')
  header=$(od -An -t x1 -N10 "$directory/sdoneack.bll" | tr -d ' \n')
  size_hex=$(printf '%04x' "$object_bytes")
  if [ "$object_bytes" -le 10 ] || [ "$object_bytes" -gt 65535 ] ||
     [ "$header" != "80080200${size_hex}42533933" ]; then
    printf 'sdoneack build: BLL header, size or direct-load address is malformed\n' >&2
    return 1
  fi
  witness=$(awk -v object_size="$object_bytes" '
    function hex(text, i, ch, n, value) {
      if (text !~ /^[0-9A-Fa-f]+$/) return -1
      value = 0
      for (i = 1; i <= length(text); i++) {
        ch = tolower(substr(text, i, 1))
        n = index("0123456789abcdef", ch) - 1
        value = value * 16 + n
      }
      return value
    }
    $1 == "al" && $3 ~ /^\.(suite_|_run_tests|_g_results)/ {
      name = substr($3, 2)
      count[name]++
      address[name] = hex($2)
    }
    END {
      required = "suite_entry suite_test_entry suite_test_return suite_after_tests suite_result_begin suite_result_end suite_progress suite_model suite_done suite_probe_result suite_end _run_tests _g_results"
      n = split(required, names, " ")
      for (i = 1; i <= n; i++) {
        if (count[names[i]] != 1 || address[names[i]] < 0) {
          printf "sdoneack build: missing or duplicate label %s\n", names[i] > "/dev/stderr"
          bad = 1
        }
      }
      if (address["suite_entry"] != 512 ||
          address["suite_test_entry"] != address["_run_tests"] ||
          address["suite_test_entry"] <= address["suite_entry"] ||
          address["suite_test_return"] != address["suite_after_tests"] ||
          address["suite_test_return"] <= address["suite_entry"] ||
          address["suite_test_return"] >= address["suite_test_entry"] ||
          address["suite_result_begin"] != address["_g_results"] ||
          address["suite_result_end"] - address["suite_result_begin"] != 20 ||
          address["suite_result_begin"] < 32768 || address["suite_result_end"] > 49152 ||
          address["suite_end"] <= address["suite_test_entry"] || address["suite_end"] >= 32768 ||
          address["suite_end"] - 502 != object_size) bad = 1
      witnesses[1] = "suite_progress"
      witnesses[2] = "suite_model"
      witnesses[3] = "suite_done"
      for (i = 1; i <= 3; i++) {
        name = witnesses[i]
        if (address[name] < 32768 || address[name] >= 49152 ||
            (address[name] >= address["suite_result_begin"] &&
             address[name] < address["suite_result_end"])) bad = 1
        for (j = 1; j < i; j++) {
          if (address[name] == address[witnesses[j]]) bad = 1
        }
      }
      # The upstream sdoneack source reserves thirteen zero-page bytes. The
      # independent RMB0 profile probe follows those bytes and must stay in ZP.
      probe = address["suite_probe_result"]
      if (probe < 13 || probe >= 256) bad = 1
      for (i = 1; i <= 3; i++) {
        if (probe == address[witnesses[i]]) bad = 1
      }
      if (bad) {
        print "sdoneack build: labels do not prove a bounded BLL, return witness, disjoint result span and unique zero-page profile probe" > "/dev/stderr"
        exit 1
      }
      print address["suite_test_entry"], address["suite_test_return"], address["suite_after_tests"],
        address["suite_progress"], address["suite_done"]
    }
  ' "$directory/sdoneack.lbl") || return 1
  read -r entry_addr return_addr after_addr progress_addr done_addr <<EOF_WITNESS
$witness
EOF_WITNESS
  jsr=$(od -An -tx1 -j "$((return_addr - 502 - 3))" -N3 "$directory/sdoneack.bll" | tr -d ' \n')
  expected_jsr=$(printf '20%02x%02x' "$((entry_addr % 256))" "$((entry_addr / 256))")
  marker=$(od -An -tx1 -j "$((after_addr - 502))" -N10 "$directory/sdoneack.bll" | tr -d ' \n')
  expected_marker=$(printf 'a9088d%02x%02xa9a78d%02x%02x' \
    "$((progress_addr % 256))" "$((progress_addr / 256))" \
    "$((done_addr % 256))" "$((done_addr / 256))")
  if [ "$jsr" != "$expected_jsr" ]; then
    printf 'sdoneack build: return label does not follow a direct JSR to _run_tests\n' >&2
    return 1
  fi
  if [ "$marker" != "$expected_marker" ]; then
    printf 'sdoneack build: post-return progress and one-shot completion marker bytes differ\n' >&2
    return 1
  fi
  if [ "$(awk '$1 == "sta" && $2 == "suite_done" { count++ } END { print count + 0 }' "$WRAPPER")" -ne 1 ]; then
    printf 'sdoneack build: wrapper must write its completion marker exactly once\n' >&2
    return 1
  fi
}

verify_inputs
if [ "$MODE" = verify ]; then
  if [ ! -f "$OUT/build-record.txt" ] || [ -L "$OUT/build-record.txt" ]; then
    printf 'sdoneack build: build record missing or aliased\n' >&2
    exit 1
  fi
  for relative in sdoneack.bll sdoneack.lbl sdoneack-tests.manifest sdoneack.oracle NOTICE; do
    if [ ! -f "$OUT/$relative" ] || [ -L "$OUT/$relative" ]; then
      printf 'sdoneack build: output artifact missing or aliased: %s\n' "$relative" >&2
      exit 1
    fi
  done
  for artifact in "$OUT"/*; do
    [ -e "$artifact" ] || continue
    case "${artifact##*/}" in
      build-record.txt|sdoneack.bll|sdoneack.lbl|sdoneack-tests.manifest|sdoneack.oracle|NOTICE) ;;
      *) printf 'sdoneack build: unexpected stale artifact: %s\n' "${artifact##*/}" >&2; exit 1 ;;
    esac
  done
  cmp "$SUITES_DIR/LICENSE" "$OUT/NOTICE" || {
    printf 'sdoneack build: copied pinned MIT notice mismatch\n' >&2
    exit 1
  }
  cmp "$MANIFEST" "$OUT/sdoneack-tests.manifest" || {
    printf 'sdoneack build: copied fixture manifest mismatch\n' >&2
    exit 1
  }
  sh "$ORACLE_SCRIPT" --verify "$OUT/sdoneack.oracle"
  validate_build_record
  validate_artifacts "$OUT"
  expect_record format 2
  expect_record lynx_tests_version "$LYNX_VERSION"
  expect_record lynx_tests_revision "$LYNX_REVISION"
  expect_record lynx_tests_pin "$LYNX_PIN"
  expect_record lynx_archive_url "$LYNX_URL"
  expect_record lynx_main_sha256 "$MAIN_SHA"
  expect_record lynx_assembly_sha256 "$ASM_SHA"
  expect_record lynx_shared_sprites_sha256 "$SHARED_SHA"
  expect_record license_sha256 "$LICENSE_SHA"
  expect_record cc65_pin "$CC65_PIN"
  expect_record cc65_revision "$CC65_REVISION"
  expect_record cc65_archive_url "$CC65_URL"
  expect_record cc65_build_record_sha256 "$CC65_BUILD_SHA"
  expect_record cc65_build_files_sha256 "$CC65_FILES_SHA"
  expect_record ca65_tool_sha256 "$CA65_SHA"
  expect_record ld65_tool_sha256 "$LD65_SHA"
  expect_record lynx_include_sha256 "$LYNX_INCLUDE_SHA"
  expect_record wrapper_sha256 "$WRAPPER_SHA"
  expect_record linker_layout_sha256 "$LAYOUT_SHA"
  expect_record manifest_sha256 "$MANIFEST_SHA"
  expect_record fixture_notice_sha256 "$FIXTURE_NOTICE_SHA"
  expect_record builder_sha256 "$BUILDER_SHA"
  expect_record oracle_script_sha256 "$ORACLE_SCRIPT_SHA"
  expect_record oracle_sha256 "$(sha256 "$OUT/sdoneack.oracle")"
  expect_record object_sha256 "$(sha256 "$OUT/sdoneack.bll")"
  expect_record labels_sha256 "$(sha256 "$OUT/sdoneack.lbl")"
  expect_record notice_sha256 "$(sha256 "$OUT/NOTICE")"
else
  for relative in build-record.txt sdoneack-tests.manifest sdoneack.oracle NOTICE \
    sdoneack.bll sdoneack.lbl sdoneack.o; do
    if [ -e "$OUT/$relative" ] || [ -L "$OUT/$relative" ]; then
      printf 'sdoneack build: refusing to overwrite existing output: %s\n' "$relative" >&2
      exit 1
    fi
  done
  cp "$SUITES_DIR/LICENSE" "$OUT/NOTICE"
  cp "$MANIFEST" "$OUT/sdoneack-tests.manifest"
  (
    cd "$SUITES_DIR/sdoneack"
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ca65" --cpu 65C02 \
      -I "$SUITES_DIR/sdoneack" -I "$SUITES_DIR" -I "$CC65_DIR/asminc" \
      -o "$OUT/sdoneack.o" "$WRAPPER"
  )
  env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
    "$CC65_DIR/bin/ld65" -C "$LAYOUT" -Ln "$OUT/sdoneack.lbl" \
    -o "$OUT/sdoneack.bll" "$OUT/sdoneack.o"
  validate_artifacts "$OUT"
  rm -f -- "$OUT/sdoneack.o"
  MAIN_AFTER=$(verify_pinned_file sdoneack/main.c)
  ASM_AFTER=$(verify_pinned_file sdoneack/tests.s)
  SHARED_AFTER=$(verify_pinned_file shared/sprites.inc)
  LICENSE_AFTER=$(verify_pinned_file LICENSE)
  CA65_AFTER=$(verify_cc65_file bin/ca65)
  LD65_AFTER=$(verify_cc65_file bin/ld65)
  LYNX_INCLUDE_AFTER=$(verify_cc65_file asminc/lynx.inc)
  if [ "$MAIN_SHA" != "$MAIN_AFTER" ] || [ "$ASM_SHA" != "$ASM_AFTER" ] ||
     [ "$SHARED_SHA" != "$SHARED_AFTER" ] || [ "$LICENSE_SHA" != "$LICENSE_AFTER" ] ||
     [ "$CA65_SHA" != "$CA65_AFTER" ] || [ "$LD65_SHA" != "$LD65_AFTER" ] ||
     [ "$LYNX_INCLUDE_SHA" != "$LYNX_INCLUDE_AFTER" ]; then
    printf 'sdoneack build: pinned source or tool changed while assembling\n' >&2
    exit 1
  fi
  sh "$ORACLE_SCRIPT" --out "$OUT/sdoneack.oracle"
  sh "$ORACLE_SCRIPT" --verify "$OUT/sdoneack.oracle"
  {
    printf 'format=2\n'
    printf 'lynx_tests_version=%s\n' "$LYNX_VERSION"
    printf 'lynx_tests_revision=%s\n' "$LYNX_REVISION"
    printf 'lynx_tests_pin=%s\n' "$LYNX_PIN"
    printf 'lynx_archive_url=%s\n' "$LYNX_URL"
    printf 'lynx_main_sha256=%s\n' "$MAIN_AFTER"
    printf 'lynx_assembly_sha256=%s\n' "$ASM_AFTER"
    printf 'lynx_shared_sprites_sha256=%s\n' "$SHARED_AFTER"
    printf 'license_sha256=%s\n' "$LICENSE_AFTER"
    printf 'cc65_pin=%s\n' "$CC65_PIN"
    printf 'cc65_revision=%s\n' "$CC65_REVISION"
    printf 'cc65_archive_url=%s\n' "$CC65_URL"
    printf 'cc65_build_record_sha256=%s\n' "$CC65_BUILD_SHA"
    printf 'cc65_build_files_sha256=%s\n' "$CC65_FILES_SHA"
    printf 'ca65_tool_sha256=%s\n' "$CA65_AFTER"
    printf 'ld65_tool_sha256=%s\n' "$LD65_AFTER"
    printf 'lynx_include_sha256=%s\n' "$LYNX_INCLUDE_AFTER"
    printf 'wrapper_sha256=%s\n' "$WRAPPER_SHA"
    printf 'linker_layout_sha256=%s\n' "$LAYOUT_SHA"
    printf 'manifest_sha256=%s\n' "$MANIFEST_SHA"
    printf 'fixture_notice_sha256=%s\n' "$FIXTURE_NOTICE_SHA"
    printf 'builder_sha256=%s\n' "$BUILDER_SHA"
    printf 'oracle_script_sha256=%s\n' "$ORACLE_SCRIPT_SHA"
    printf 'oracle_sha256=%s\n' "$(sha256 "$OUT/sdoneack.oracle")"
    printf 'object_sha256=%s\n' "$(sha256 "$OUT/sdoneack.bll")"
    printf 'labels_sha256=%s\n' "$(sha256 "$OUT/sdoneack.lbl")"
    printf 'notice_sha256=%s\n' "$(sha256 "$OUT/NOTICE")"
  } > "$OUT/build-record.txt"
  sh "$ROOT/scripts/build-sdoneack.sh" --verify "$OUT"
fi

trap - EXIT HUP INT TERM
CREATED_OUT=0
printf 'sdoneack build: verified pinned BLL, source oracle, direct return, result span and MIT notice\n'
