#!/bin/sh
# Per-field controls for frontend/libretro/lynxplosion_libretro.info, run as
#   tests/libretro/info_controls.sh REPO_ROOT TEST_BINARY INFO_FILE WORK
#
# Fault prevented: an .info contract test that passes a field the binary does
# not report. The committed file is the positive case; each case copies it,
# applies exactly one mutation, asserts the mutation actually changed the file
# text, and requires `TEST_BINARY info_contract` to exit 1 with a message
# naming that field. A silent miss (a mutation that leaves the text unchanged)
# fails the control, so a vacuous mutation cannot look green. WORK is removed
# on success and preserved on failure.
set -eu

if [ "$#" -ne 4 ]; then
  printf 'usage: info_controls.sh REPO_ROOT TEST_BINARY INFO_FILE WORK\n' >&2
  exit 2
fi

repo=$(cd "$1" && pwd -P)
binary=$2
info=$3
work=$4

case $info in
  /*) info_abs=$info ;;
  *) info_abs=$repo/$info ;;
esac
[ -f "$info_abs" ] || {
  printf 'info_controls: missing committed .info: %s\n' "$info_abs" >&2
  exit 2
}
[ -x "$binary" ] || {
  printf 'info_controls: missing test binary: %s\n' "$binary" >&2
  exit 2
}

refuse_work() {
  printf 'info_controls: refusing unsafe WORK %s: %s\n' "$work" "$1" >&2
  exit 2
}

# Validate WORK before any recursive delete. It must resolve to a scratch
# directory that is not the repository, a checked directory, the home directory
# or the filesystem root, and must not be an ancestor of the repository. The
# parent must exist so aliases and symlinks cannot hide the real target.
case $work in
  '' | / | . | .. | */ | *//* | ./* | ../* | */./* | */../* | */. | */..)
    refuse_work "path is empty, aliased, or contains traversal"
    ;;
esac
case $work in
  /*) work_abs=$work ;;
  *) work_abs=$(pwd -P)/$work ;;
esac
work_parent=${work_abs%/*}
work_leaf=${work_abs##*/}
if [ -z "$work_parent" ] || [ -z "$work_leaf" ]; then
  refuse_work "path has no final directory name"
fi
[ -d "$work_parent" ] || refuse_work "parent directory does not exist"
canonical_parent=$(CDPATH='' cd -P "$work_parent" 2>/dev/null && pwd -P) ||
  refuse_work "parent cannot be resolved"
work=$canonical_parent/$work_leaf
case $work/ in
  "$repo"/) refuse_work "the repository root is not scratch" ;;
  "$repo"/docs/* | "$repo"/scripts/* | "$repo"/tests/inventory/*)
    refuse_work "path is inside a checked directory"
    ;;
esac
if [ -n "${HOME:-}" ] && [ "$work" = "$HOME" ]; then
  refuse_work "the home directory is not scratch"
fi
case $repo/ in
  "$work"/*) refuse_work "path is an ancestor of the repository" ;;
esac

rm -rf "$work"
mkdir -p "$work"
work=$(cd "$work" && pwd -P)

fail() {
  printf 'info_controls: %s: FAILED: %s\n' "$1" "$2" >&2
  exit 1
}
ok() {
  printf 'info_controls: %s: ok\n' "$1"
}

# run_expect LABEL FILE FIELD: require exit 1 and FIELD in the output.
run_expect() {
  label=$1
  file=$2
  field=$3
  out=$work/$label.log
  if "$binary" info_contract "$file" >"$out" 2>&1; then
    fail "$label" "info_contract accepted a mutated file"
  fi
  if ! grep -Fq -- "$field" "$out"; then
    fail "$label" "expected a message naming $field; got: $(cat "$out")"
  fi
  ok "$label"
}

# replace_line FILE BEFORE AFTER: replace one whole-line match in place.
replace_line() {
  file=$1
  before=$2
  after=$3
  if ! grep -Fxq -- "$before" "$file"; then
    fail "$(basename "$file")" "line '$before' is absent"
  fi
  awk -v before="$before" -v after="$after" '
    $0 == before { print after; next }
    { print }
  ' "$file" >"$file.tmp"
  mv "$file.tmp" "$file"
}

# changed ORIGINAL MUTATED: fail when the mutation did not alter the text.
changed() {
  if cmp -s "$1" "$2"; then
    fail "$(basename "$2")" "the mutation did not change the file text"
  fi
}

# Positive case: the committed file passes before any mutation is derived.
if ! "$binary" info_contract "$info_abs" >"$work/positive.log" 2>&1; then
  fail positive "the committed .info did not pass: $(cat "$work/positive.log")"
fi
ok positive

# 1. corename -> a different library_name
cp "$info_abs" "$work/corename.info"
replace_line "$work/corename.info" \
  'corename = "Lynxplosion"' 'corename = "Not Lynxplosion"'
changed "$info_abs" "$work/corename.info"
run_expect corename "$work/corename.info" corename

# 2. supported_extensions bll|lnx -> bll
cp "$info_abs" "$work/extensions.info"
replace_line "$work/extensions.info" \
  'supported_extensions = "bll|lnx"' 'supported_extensions = "bll"'
changed "$info_abs" "$work/extensions.info"
run_expect extensions "$work/extensions.info" supported_extensions

# 3. systemname -> empty
cp "$info_abs" "$work/systemname.info"
replace_line "$work/systemname.info" \
  'systemname = "Atari Lynx"' 'systemname = ""'
changed "$info_abs" "$work/systemname.info"
run_expect systemname "$work/systemname.info" systemname

# 4. database -> empty
cp "$info_abs" "$work/database.info"
replace_line "$work/database.info" \
  'database = "Atari - Lynx"' 'database = ""'
changed "$info_abs" "$work/database.info"
run_expect database "$work/database.info" database

# 5. savestate true -> false
cp "$info_abs" "$work/savestate.info"
replace_line "$work/savestate.info" \
  'savestate = "true"' 'savestate = "false"'
changed "$info_abs" "$work/savestate.info"
run_expect savestate "$work/savestate.info" savestate

# 6. firmware_count 0 -> 1
cp "$info_abs" "$work/firmware.info"
replace_line "$work/firmware.info" \
  'firmware_count = "0"' 'firmware_count = "1"'
changed "$info_abs" "$work/firmware.info"
run_expect firmware "$work/firmware.info" firmware_count

# 7. add core_options = "true"
cp "$info_abs" "$work/core-options.info"
printf 'core_options = "true"\n' >>"$work/core-options.info"
changed "$info_abs" "$work/core-options.info"
run_expect core-options "$work/core-options.info" core_options

# 8. delete supported_extensions -> missing-field failure
cp "$info_abs" "$work/missing.info"
grep -Fvx 'supported_extensions = "bll|lnx"' "$work/missing.info" \
  >"$work/missing.info.tmp"
mv "$work/missing.info.tmp" "$work/missing.info"
if grep -Fqx 'supported_extensions = "bll|lnx"' "$work/missing.info"; then
  fail missing "the deletion did not remove supported_extensions"
fi
changed "$info_abs" "$work/missing.info"
run_expect missing "$work/missing.info" supported_extensions

# 9. libretro_saves false -> true: the adapter writes its own .lsv, never a .srm.
cp "$info_abs" "$work/libretro-saves.info"
replace_line "$work/libretro-saves.info" \
  'libretro_saves = "false"' 'libretro_saves = "true"'
changed "$info_abs" "$work/libretro-saves.info"
run_expect libretro-saves "$work/libretro-saves.info" libretro_saves

# 10. delete notes -> the player is no longer told where the save goes.
cp "$info_abs" "$work/notes.info"
grep -Fvx 'notes = "EEPROM saves use saves/lynxplosion/ with a 64-hex key and .lsv extension; no .srm is written"' \
  "$work/notes.info" >"$work/notes.info.tmp"
mv "$work/notes.info.tmp" "$work/notes.info"
if grep -Fqx 'notes = "EEPROM saves use saves/lynxplosion/ with a 64-hex key and .lsv extension; no .srm is written"' \
  "$work/notes.info"; then
  fail notes "the deletion did not remove notes"
fi
changed "$info_abs" "$work/notes.info"
run_expect notes "$work/notes.info" notes

rm -rf "$work"
printf 'info_controls: all field mutations failed at their named field\n'
