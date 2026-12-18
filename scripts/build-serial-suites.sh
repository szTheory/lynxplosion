#!/bin/sh
set -eu

# Assemble one unchanged pinned serial guest as a direct-load BLL. All output
# must belong to build/check/scratch or this invocation's TMPDIR.
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
CC65_DIR=$ROOT/build/pins/cc65
SUITES_DIR=$ROOT/build/pins/lynx-tests
MODE=
SUITE=
OUT_ARG=

usage() {
  printf 'usage: sh scripts/build-serial-suites.sh --suite uart|uart2|uart3|timers2 --out DIR | --verify DIR\n' >&2
  exit 2
}

while [ "$#" -gt 0 ]; do
  case "$1" in
    --suite)
      if [ "$#" -lt 2 ] || [ -n "$SUITE" ]; then usage; fi
      SUITE=$2
      shift 2
      ;;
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
if [ "$MODE" = build ]; then
  case "$SUITE" in uart|uart2|uart3|timers2) ;; *) usage ;; esac
elif [ -n "$SUITE" ]; then
  printf 'serial build: --suite is selected from the build record with --verify\n' >&2
  exit 2
fi

case "$OUT_ARG" in
  /|.|..|*/.|*/..|../*|*'/../'*)
    printf 'serial build: refusing output alias or parent traversal\n' >&2
    exit 1
    ;;
  /*) OUT_PATH=$OUT_ARG ;;
  *) OUT_PATH=$ROOT/$OUT_ARG ;;
esac
OUT_PARENT=$(dirname -- "$OUT_PATH")
OUT_BASE=$(basename -- "$OUT_PATH")
if [ -z "$OUT_BASE" ] || [ "$OUT_BASE" = . ] || [ "$OUT_BASE" = .. ]; then
  printf 'serial build: invalid output directory\n' >&2
  exit 1
fi
[ -d "$OUT_PARENT" ] || { printf 'serial build: output parent must already exist\n' >&2; exit 1; }
[ ! -L "$OUT_PARENT" ] || { printf 'serial build: refusing symlink output parent\n' >&2; exit 1; }
PARENT_REAL=$(CDPATH='' cd -P -- "$OUT_PARENT" && pwd -P)
SCRATCH_ROOT=$ROOT/build/check/scratch
TMP_ROOT=${TMPDIR:-/tmp}
[ -d "$SCRATCH_ROOT" ] || { printf 'serial build: owned scratch root is missing\n' >&2; exit 1; }
[ -d "$TMP_ROOT" ] || { printf 'serial build: invocation temporary root is missing\n' >&2; exit 1; }
SCRATCH_REAL=$(CDPATH='' cd -P -- "$SCRATCH_ROOT" && pwd -P)
TMP_REAL=$(CDPATH='' cd -P -- "$TMP_ROOT" && pwd -P)
case "$PARENT_REAL" in
  "$SCRATCH_REAL"|"$SCRATCH_REAL"/*|"$TMP_REAL"|"$TMP_REAL"/*) ;;
  *) printf 'serial build: output parent is outside owned scratch and invocation temporary roots\n' >&2; exit 1 ;;
esac
OUT=$PARENT_REAL/$OUT_BASE
[ ! -L "$OUT" ] || { printf 'serial build: refusing symlink output directory\n' >&2; exit 1; }
if [ -e "$OUT" ] && [ ! -d "$OUT" ]; then
  printf 'serial build: output path exists and is not a directory\n' >&2
  exit 1
fi
if [ "$MODE" = build ]; then mkdir -p -- "$OUT"; fi
[ -d "$OUT" ] || { printf 'serial build: verification output directory is missing\n' >&2; exit 1; }
OUT_REAL=$(CDPATH='' cd -P -- "$OUT" && pwd -P)
[ "$OUT_REAL" = "$OUT" ] || { printf 'serial build: output directory resolved through a symlink\n' >&2; exit 1; }

sha256_stream() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$@"
  else
    shasum -a 256 "$@"
  fi
}
sha256() { sha256_stream "$1" | awk '{print $1}'; }
manifest_value() {
  key=$1
  awk -F ' = ' -v key="$key" \
    '$1 == key { print substr($0, length(key) + 4); found++ } END { if (found != 1) exit 1 }' "$MANIFEST"
}
pin_value() {
  awk -v name="$1" '$1 == name { print $4; found++ } END { if (found != 1) exit 1 }' "$ROOT/pins.txt"
}
pin_url() {
  awk -v name="$1" '$1 == name { print $3; found++ } END { if (found != 1) exit 1 }' "$ROOT/pins.txt"
}
verify_pinned_file() {
  relative=$1
  [ -f "$SUITES_DIR/$relative" ] || {
    printf 'serial build: pinned source missing: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$SUITES_DIR/$relative")
  expected=$(awk -v path="$relative" '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$SUITES_DIR/.lynx-pin-files")
  [ "$actual" = "$expected" ] || {
    printf 'serial build: pinned source hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}
verify_tool() {
  relative=$1
  [ -x "$CC65_DIR/$relative" ] || {
    printf 'serial build: pinned cc65 tool missing: %s\n' "$relative" >&2
    return 1
  }
  actual=$(sha256 "$CC65_DIR/$relative")
  expected=$(awk -v path="$relative" '$2 == path { print $1; found++ } END { if (found != 1) exit 1 }' "$CC65_DIR/.lynx-build-files")
  [ "$actual" = "$expected" ] || {
    printf 'serial build: pinned cc65 tool hash mismatch: %s\n' "$relative" >&2
    return 1
  }
  printf '%s\n' "$actual"
}
record_value() {
  key=$1
  awk -F= -v key="$key" '$1 == key { print substr($0, length(key) + 2); found++ } END { if (found != 1) exit 1 }' "$OUT/build-record.txt"
}
expect_record() {
  key=$1
  expected=$2
  actual=$(record_value "$key") || {
    printf 'serial build: missing or duplicate build-record key: %s\n' "$key" >&2
    return 1
  }
  [ "$actual" = "$expected" ] || {
    printf 'serial build: stale artifact identity: %s\n' "$key" >&2
    return 1
  }
}
emit_irq_bridge() {
  case "$1" in
    uart|uart2)
      printf '%s\n' \
        '.setcpu "65C02"' \
        '.include "lynx.inc"' \
        '.segment "BSS"' \
        'irq_bridge_pointer: .res 2' \
        '.segment "CODE"' \
        '.export _set_irq, _get_irq' \
        '_set_irq:' \
        '        sta irq_bridge_pointer' \
        '        stx irq_bridge_pointer+1' \
        '        php' \
        '        sei' \
        '        lda irq_bridge_pointer' \
        '        sta INTVECTL' \
        '        lda irq_bridge_pointer+1' \
        '        sta INTVECTH' \
        '        plp' \
        '        rts' \
        '_get_irq:' \
        '        php' \
        '        sei' \
        '        lda INTVECTL' \
        '        ldx INTVECTH' \
        '        plp' \
        '        rts'
      ;;
    *) return 1 ;;
  esac
}
irq_bridge_sha() {
  case "$1" in
    uart|uart2) emit_irq_bridge "$1" | sha256_stream | awk '{print $1}' ;;
    *) printf 'none\n' ;;
  esac
}
write_irq_bridge() {
  destination=$2
  emit_irq_bridge "$1" > "$destination"
}
validate_artifacts() {
  suite=$1
  directory=$2
  case "$suite" in
    uart) result_bytes=27; return_offset=44 ;;
    uart2) result_bytes=27; return_offset=23 ;;
    uart3) result_bytes=27; return_offset=32 ;;
    timers2) result_bytes=10; return_offset=41 ;;
    *) return 1 ;;
  esac
  if [ ! -s "$directory/$suite.bll" ] || [ ! -s "$directory/$suite.lbl" ]; then
    printf 'serial build: missing linked guest or label file\n' >&2
    return 1
  fi
  object_bytes=$(wc -c < "$directory/$suite.bll" | tr -d ' ')
  header=$(od -An -t x1 -N10 "$directory/$suite.bll" | tr -d ' \n')
  size_hex=$(printf '%04x' "$object_bytes")
  if [ "$object_bytes" -le 10 ] || [ "$object_bytes" -gt 65535 ] ||
    [ "$header" != "80080200${size_hex}42533933" ]; then
    printf 'serial build: BLL header or direct-load address is malformed\n' >&2
    return 1
  fi
  witness=$(awk -v suite="$suite" -v bytes="$result_bytes" -v ret="$return_offset" -v object_size="$object_bytes" '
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
    $1 == "al" && ($3 ~ /^\.suite_/ || $3 == "._run_tests") {
      count[substr($3, 2)]++
      address[substr($3, 2)] = hex($2)
    }
    END {
      required = "suite_entry suite_test_entry suite_test_return suite_after_tests suite_result_begin suite_result_end suite_progress suite_model suite_done suite_probe_result suite_first_test suite_first_mapped suite_end _run_tests"
      n = split(required, names, " ")
      for (i = 1; i <= n; i++) {
        if (count[names[i]] != 1 || address[names[i]] < 0) {
          printf "serial build: missing or duplicate label %s\n", names[i] > "/dev/stderr"
          bad = 1
        }
      }
      if (suite == "timers2") {
        if (count["suite_debug_begin"] != 1 || count["suite_debug_end"] != 1 ||
            address["suite_debug_end"] - address["suite_debug_begin"] != 10) bad = 1
      } else if (count["suite_debug_begin"] || count["suite_debug_end"]) bad = 1
      if (address["suite_entry"] != 512 || address["suite_test_entry"] <= address["suite_entry"] ||
          address["suite_after_tests"] < address["suite_entry"] + 3 ||
          address["suite_after_tests"] >= address["suite_test_entry"] ||
          address["suite_test_return"] != address["_run_tests"] + ret ||
          address["suite_test_entry"] != address["_run_tests"] ||
          address["suite_result_end"] - address["suite_result_begin"] != bytes ||
          address["suite_result_begin"] < 32768 || address["suite_progress"] < address["suite_result_end"] ||
          address["suite_model"] <= address["suite_progress"] || address["suite_done"] <= address["suite_model"] ||
          address["suite_end"] <= address["suite_test_return"] || address["suite_end"] >= 32768 ||
          address["suite_end"] - 502 != object_size) bad = 1
      if (bad) {
        print "serial build: linked labels do not prove the expected direct-load entry, result extents, and return witness" > "/dev/stderr"
        exit 1
      }
      print address["suite_test_entry"], address["suite_test_return"], address["suite_after_tests"]
    }
  ' "$directory/$suite.lbl") || return 1
  read -r entry_addr return_addr caller_addr <<EOF_WITNESS
$witness
EOF_WITNESS
  rts=$(od -An -tx1 -j "$((return_addr - 502))" -N1 "$directory/$suite.bll" | tr -d ' \n')
  jsr=$(od -An -tx1 -j "$((caller_addr - 502 - 3))" -N3 "$directory/$suite.bll" | tr -d ' \n')
  expected_jsr=$(printf '20%02x%02x' "$((entry_addr % 256))" "$((entry_addr / 256))")
  if [ "$rts" != 60 ] || [ "$jsr" != "$expected_jsr" ]; then
    printf 'serial build: guest bytes do not contain the declared JSR and RTS\n' >&2
    return 1
  fi
}

LYNX_PIN=$(pin_value lynx-tests)
CC65_PIN=$(pin_value cc65)
LYNX_URL=$(pin_url lynx-tests)
CC65_URL=$(pin_url cc65)
LYNX_REVISION=$(printf '%s\n' "$LYNX_URL" | sed 's#.*/archive/##; s/\.tar\.gz$//')
if [ ! -f "$SUITES_DIR/.lynx-pin" ] || [ "$(cat "$SUITES_DIR/.lynx-pin")" != "$LYNX_PIN" ]; then
  printf 'serial build: lynx-tests pin marker mismatch\n' >&2
  exit 1
fi
if [ ! -f "$CC65_DIR/.lynx-pin" ] || [ "$(cat "$CC65_DIR/.lynx-pin")" != "$CC65_PIN" ]; then
  printf 'serial build: cc65 pin marker mismatch\n' >&2
  exit 1
fi
if [ ! -f "$CC65_DIR/.lynx-build" ] || [ ! -f "$CC65_DIR/.lynx-build-files" ]; then
  printf 'serial build: verified cc65 build records are missing\n' >&2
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
  printf 'serial build: cc65 build record is not a successful pinned recipe-1 build\n' >&2
  exit 1
fi
CA65_SHA=$(verify_tool bin/ca65)
LD65_SHA=$(verify_tool bin/ld65)
CC65_BUILD_SHA=$(sha256 "$CC65_DIR/.lynx-build")
CC65_FILES_SHA=$(sha256 "$CC65_DIR/.lynx-build-files")
LAYOUT_SHA=$(sha256 "$ROOT/fixtures/suites/bll.cfg")
MANIFEST=$ROOT/fixtures/manifests/serial-tests.manifest
WRAPPER_SHA=$(sha256 "$ROOT/fixtures/suites/serial-wrapper.s")
MANIFEST_SHA=$(sha256 "$MANIFEST")
manifest_wrapper=$(manifest_value wrapper_sha256) || {
  printf 'serial build: fixture manifest wrapper identity missing\n' >&2
  exit 1
}
if [ "$manifest_wrapper" != "$WRAPPER_SHA" ]; then
  printf 'serial build: fixture manifest wrapper identity mismatch\n' >&2
  exit 1
fi
BUILDER_SHA=$(sha256 "$ROOT/scripts/build-serial-suites.sh")
ORACLE_SCRIPT_SHA=$(sha256 "$ROOT/scripts/generate-serial-oracle.sh")
LICENSE_SHA=$(verify_pinned_file LICENSE)

suite_id() {
  case "$1" in uart) printf '1\n' ;; uart2) printf '2\n' ;; uart3) printf '3\n' ;; timers2) printf '4\n' ;; esac
}
if [ "$MODE" = verify ]; then
  [ -f "$OUT/build-record.txt" ] || { printf 'serial build: build record missing\n' >&2; exit 1; }
  if [ ! -f "$OUT/NOTICE" ] || [ -L "$OUT/NOTICE" ]; then printf 'serial build: source notice missing or aliased\n' >&2; exit 1; fi
  cmp "$SUITES_DIR/LICENSE" "$OUT/NOTICE" || { printf 'serial build: copied source notice mismatch\n' >&2; exit 1; }
  suite=$(record_value suite) || { printf 'serial build: suite missing from build record\n' >&2; exit 1; }
  case "$suite" in uart|uart2|uart3|timers2) ;; *) printf 'serial build: unknown suite in build record\n' >&2; exit 1 ;; esac
  IRQ_BRIDGE_SHA=$(irq_bridge_sha "$suite")
  for relative in "$suite.bll" "$suite.lbl" serial-tests.oracle serial-tests.manifest; do
    if [ ! -f "$OUT/$relative" ] || [ -L "$OUT/$relative" ]; then
      printf 'serial build: output artifact missing or aliased: %s\n' "$relative" >&2
      exit 1
    fi
  done
  validate_artifacts "$suite" "$OUT"
  cmp "$ROOT/fixtures/manifests/serial-tests.manifest" "$OUT/serial-tests.manifest" || {
    printf 'serial build: copied fixture manifest mismatch\n' >&2
    exit 1
  }
  main_sha=$(verify_pinned_file "$suite/main.c")
  asm_sha=$(verify_pinned_file "$suite/tests.s")
  expect_record format 1
  expect_record suite "$suite"
  expect_record lynx_tests_revision "$LYNX_REVISION"
  expect_record lynx_tests_pin "$LYNX_PIN"
  expect_record lynx_main_sha256 "$main_sha"
  expect_record lynx_assembly_sha256 "$asm_sha"
  expect_record license_sha256 "$LICENSE_SHA"
  expect_record cc65_pin "$CC65_PIN"
  expect_record cc65_archive_url "$CC65_URL"
  expect_record lynx_archive_url "$LYNX_URL"
  expect_record cc65_build_record_sha256 "$CC65_BUILD_SHA"
  expect_record cc65_build_files_sha256 "$CC65_FILES_SHA"
  expect_record ca65_tool_sha256 "$CA65_SHA"
  expect_record ld65_tool_sha256 "$LD65_SHA"
  expect_record builder_sha256 "$BUILDER_SHA"
  expect_record oracle_script_sha256 "$ORACLE_SCRIPT_SHA"
  expect_record irq_bridge_sha256 "$IRQ_BRIDGE_SHA"
  expect_record wrapper_sha256 "$WRAPPER_SHA"
  expect_record linker_layout_sha256 "$LAYOUT_SHA"
  expect_record manifest_sha256 "$MANIFEST_SHA"
  expect_record object_sha256 "$(sha256 "$OUT/$suite.bll")"
  expect_record labels_sha256 "$(sha256 "$OUT/$suite.lbl")"
  expect_record oracle_sha256 "$(sha256 "$OUT/serial-tests.oracle")"
  sh "$ROOT/scripts/generate-serial-oracle.sh" --suite "$suite" --verify "$OUT/serial-tests.oracle"
else
  suite=$SUITE
  IRQ_BRIDGE_SHA=$(irq_bridge_sha "$SUITE")
  for relative in build-record.txt NOTICE serial-tests.manifest serial-tests.oracle \
    uart.bll uart.lbl uart2.bll uart2.lbl uart3.bll uart3.lbl timers2.bll timers2.lbl \
    uart.o uart2.o uart3.o timers2.o serial-irq-bridge.s serial-irq-bridge.o; do
    if [ -e "$OUT/$relative" ] || [ -L "$OUT/$relative" ]; then
      printf 'serial build: refusing to overwrite existing output: %s\n' "$relative" >&2
      exit 1
    fi
  done
  mkdir -p -- "$OUT"
  id=$(suite_id "$SUITE")
  MAIN_BEFORE=$(verify_pinned_file "$SUITE/main.c")
  ASM_BEFORE=$(verify_pinned_file "$SUITE/tests.s")
  cp "$SUITES_DIR/LICENSE" "$OUT/NOTICE"
  cp "$ROOT/fixtures/manifests/serial-tests.manifest" "$OUT/serial-tests.manifest"
  cmp "$SUITES_DIR/LICENSE" "$OUT/NOTICE" || { printf 'serial build: failed to preserve pinned MIT notice\n' >&2; exit 1; }
  cmp "$ROOT/fixtures/manifests/serial-tests.manifest" "$OUT/serial-tests.manifest" || {
    printf 'serial build: failed to preserve fixture manifest\n' >&2
    exit 1
  }
  (
    cd "$SUITES_DIR/$SUITE"
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ca65" --cpu 65C02 -D "SERIAL_SUITE=$id" \
      -I "$SUITES_DIR/$SUITE" -I "$CC65_DIR/asminc" \
      -o "$OUT/$SUITE.o" "$ROOT/fixtures/suites/serial-wrapper.s"
  )
  if [ "$IRQ_BRIDGE_SHA" != none ]; then
    write_irq_bridge "$SUITE" "$OUT/serial-irq-bridge.s"
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ca65" --cpu 65C02 -I "$SUITES_DIR/$SUITE" -I "$CC65_DIR/asminc" \
      -o "$OUT/serial-irq-bridge.o" "$OUT/serial-irq-bridge.s"
    [ "$(sha256 "$OUT/serial-irq-bridge.s")" = "$IRQ_BRIDGE_SHA" ] || {
      printf 'serial build: generated IRQ bridge identity mismatch\n' >&2
      exit 1
    }
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ld65" -C "$ROOT/fixtures/suites/bll.cfg" \
      -Ln "$OUT/$SUITE.lbl" -o "$OUT/$SUITE.bll" "$OUT/$SUITE.o" "$OUT/serial-irq-bridge.o"
    rm -f -- "$OUT/serial-irq-bridge.s" "$OUT/serial-irq-bridge.o"
  else
    env -i PATH=/usr/bin:/bin LC_ALL=C CC65_HOME="$CC65_DIR" \
      "$CC65_DIR/bin/ld65" -C "$ROOT/fixtures/suites/bll.cfg" \
      -Ln "$OUT/$SUITE.lbl" -o "$OUT/$SUITE.bll" "$OUT/$SUITE.o"
  fi
  if [ ! -s "$OUT/$SUITE.bll" ] || [ ! -s "$OUT/$SUITE.lbl" ]; then
    printf 'serial build: missing linked guest or labels\n' >&2
    exit 1
  fi
  validate_artifacts "$SUITE" "$OUT"
  rm -f -- "$OUT/$SUITE.o"
  sh "$ROOT/scripts/generate-serial-oracle.sh" --suite "$SUITE" --out "$OUT/serial-tests.oracle"
  sh "$ROOT/scripts/generate-serial-oracle.sh" --suite "$SUITE" --verify "$OUT/serial-tests.oracle"
  MAIN_AFTER=$(verify_pinned_file "$SUITE/main.c")
  ASM_AFTER=$(verify_pinned_file "$SUITE/tests.s")
  if [ "$MAIN_BEFORE" != "$MAIN_AFTER" ] || [ "$ASM_BEFORE" != "$ASM_AFTER" ]; then
    printf 'serial build: pinned source changed during assembly\n' >&2
    exit 1
  fi
  {
    printf 'format=1\n'
    printf 'suite=%s\n' "$SUITE"
    printf 'lynx_tests_revision=%s\n' "$LYNX_REVISION"
    printf 'lynx_tests_pin=%s\n' "$LYNX_PIN"
    printf 'lynx_archive_url=%s\n' "$LYNX_URL"
    printf 'lynx_main_sha256=%s\n' "$MAIN_AFTER"
    printf 'lynx_assembly_sha256=%s\n' "$ASM_AFTER"
    printf 'license_sha256=%s\n' "$LICENSE_SHA"
    printf 'cc65_pin=%s\n' "$CC65_PIN"
    printf 'cc65_archive_url=%s\n' "$CC65_URL"
    printf 'cc65_build_record_sha256=%s\n' "$CC65_BUILD_SHA"
    printf 'cc65_build_files_sha256=%s\n' "$CC65_FILES_SHA"
    printf 'ca65_tool_sha256=%s\n' "$CA65_SHA"
    printf 'ld65_tool_sha256=%s\n' "$LD65_SHA"
    printf 'builder_sha256=%s\n' "$BUILDER_SHA"
    printf 'oracle_script_sha256=%s\n' "$ORACLE_SCRIPT_SHA"
    printf 'irq_bridge_sha256=%s\n' "$IRQ_BRIDGE_SHA"
    printf 'wrapper_sha256=%s\n' "$WRAPPER_SHA"
    printf 'linker_layout_sha256=%s\n' "$LAYOUT_SHA"
    printf 'manifest_sha256=%s\n' "$MANIFEST_SHA"
    printf 'object_sha256=%s\n' "$(sha256 "$OUT/$SUITE.bll")"
    printf 'labels_sha256=%s\n' "$(sha256 "$OUT/$SUITE.lbl")"
    printf 'oracle_sha256=%s\n' "$(sha256 "$OUT/serial-tests.oracle")"
  } > "$OUT/build-record.txt"
  sh "$0" --verify "$OUT"
fi

printf 'serial build: verified %s BLL, symbols, source oracle, manifest, notice and pinned inputs\n' "$suite"
