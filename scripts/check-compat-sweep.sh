#!/bin/sh
# Per-title content ladder sweep: one process per title, two passes in that
# process, counts-only output.
#
#   sh scripts/check-compat-sweep.sh [--cc65 DIR] [--work DIR] [--out DIR]
#                                    [--only ALIAS]... [--self-test]
#                                    [--audio yes|no] [--budget SECONDS]
#
# --cc65 defaults to build/pins/cc65 and --out to build/toolchain. --work
# defaults to a private mktemp -d outside build/; the work tree is removed on
# success and retained on failure for diagnosis. The release core and the
# harness are built in that private tree, so a sweep leaves the fast-gate build
# tree as it found it.
#
# The one shared ladder (fixtures/compat/ladder.txt) is validated by
# scripts/check-ladder.sh before anything is built and is passed to every
# harness invocation. The default title set is all six: Rock Blaster, Jump
# Quest, Nova Defense, the first and av_probe BLL controls and the V2.19
# fixture. Each selected title runs in its own process under a hard
# 120 s timeout with a fresh temporary save directory. A title that reaches the
# timeout is reported as first_fault=timeout and does not fail the lane. The
# total title-run budget (default 900 s) starts after the build phase; when it
# is exhausted every remaining title is printed as first_fault=budget-exhausted.
#
# Only the alias, the rung values, the first-fault class and the counts are
# printed. Content bytes, frame hashes and absolute paths never are. The
# LADDER and LADDER-COUNTS lines are written to build/compat/ladder-evidence.txt
# (artifact only, never tracked) for the workflow upload.
#
# This is not the fast PR gate: it needs the pinned toolchain and, for a game
# title, the pinned game source archives.
#
# Exit status: 0 on a completed sweep, 1 on any finding, 2 on misuse.
set -eu

usage() {
  printf 'usage: check-compat-sweep.sh [--cc65 DIR] [--work DIR] [--out DIR]\n' >&2
  printf '                              [--only ALIAS]... [--self-test]\n' >&2
  printf '                              [--audio yes|no] [--budget SECONDS]\n' >&2
  exit 2
}

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
cc65=build/pins/cc65
work=
out=$root/build/toolchain
self_test=false
audio_override=
budget=900
only_list=

while [ "$#" -gt 0 ]; do
  case "$1" in
    --cc65)
      [ "$#" -ge 2 ] || usage
      cc65=$2
      shift 2
      ;;
    --work)
      [ "$#" -ge 2 ] || usage
      work=$2
      shift 2
      ;;
    --out)
      [ "$#" -ge 2 ] || usage
      out=$2
      shift 2
      ;;
    --only)
      [ "$#" -ge 2 ] || usage
      only_list="$only_list $2"
      shift 2
      ;;
    --self-test)
      self_test=true
      shift
      ;;
    --audio)
      [ "$#" -ge 2 ] || usage
      case $2 in
        yes | no) audio_override=$2 ;;
        *) usage ;;
      esac
      shift 2
      ;;
    --budget)
      [ "$#" -ge 2 ] || usage
      budget=$2
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

finding() {
  printf 'check-compat-sweep: %s\n' "$1" >&2
  exit 1
}

alias_allowed() {
  case $1 in
    rock_blaster | jump_quest | nova_defense | first | av_probe | shim_cart_v219)
      return 0
      ;;
  esac
  return 1
}

# The per-title inputs. The only differences between titles are the content
# path, the format, the profile and the audio declaration; the harness carries
# no title-specific symbol.
title_content() {
  case $1 in
    rock_blaster) printf '%s\n' "$out/rock_blaster.lnx" ;;
    jump_quest) printf '%s\n' "$out/jump_quest.lnx" ;;
    nova_defense) printf '%s\n' "$out/nova_defense.lnx" ;;
    first) printf '%s\n' "$work/first.bll" ;;
    av_probe) printf '%s\n' "$work/av_probe.bll" ;;
    shim_cart_v219) printf '%s\n' "$out/shim-cart-v219.lnx" ;;
    *) return 1 ;;
  esac
}

title_format() {
  case $1 in
    rock_blaster | jump_quest | nova_defense | shim_cart_v219) printf '%s\n' lnx ;;
    first | av_probe) printf '%s\n' bll ;;
    *) return 1 ;;
  esac
}

title_profile() {
  case $1 in
    rock_blaster) printf '%s\n' lynx2 ;;
    jump_quest | nova_defense) printf '%s\n' lynx1 ;;
    first | av_probe | shim_cart_v219) printf '%s\n' none ;;
    *) return 1 ;;
  esac
}

# The audio declaration is read from the title's fixture manifest, the only
# source of the audio skip rule; it is never inferred from the title name.
# The V2.19 fixture has no manifest while its build is a named blocker, and it
# produces no audio path, so it declares no.
title_manifest() {
  case $1 in
    rock_blaster) printf '%s\n' "$root/fixtures/manifests/rock-blaster.manifest" ;;
    jump_quest) printf '%s\n' "$root/fixtures/manifests/jump-quest.manifest" ;;
    nova_defense) printf '%s\n' "$root/fixtures/manifests/nova-defense.manifest" ;;
    first) printf '%s\n' "$root/fixtures/manifests/first-diagnostic.manifest" ;;
    av_probe) printf '%s\n' "$root/fixtures/manifests/av-probe.manifest" ;;
    shim_cart_v219) printf '%s\n' "$root/fixtures/manifests/shim-cart-v219.manifest" ;;
    *) return 1 ;;
  esac
}

title_audio() {
  audio_manifest=$(title_manifest "$1") || return 1
  if [ -f "$audio_manifest" ]; then
    audio_value=$(awk '
      { i = index($0, " = ") }
      i > 0 && substr($0, 1, i - 1) == "audio" { print substr($0, i + 3); exit }
    ' "$audio_manifest")
    case $audio_value in
      yes | no)
        printf '%s\n' "$audio_value"
        return 0
        ;;
    esac
    return 1
  fi
  printf '%s\n' no
}

# Print "alias startup_tier first_fault rungs" from the first LADDER line.
parse_ladder_line() {
  awk '
    $1 == "LADDER" {
      alias = ""
      tier = ""
      fault = ""
      rungs = ""
      for (i = 2; i <= NF; i++) {
        if (index($i, "alias=") == 1) alias = substr($i, 7)
        else if (index($i, "startup_tier=") == 1) tier = substr($i, 14)
        else if (index($i, "first_fault=") == 1) fault = substr($i, 13)
        else if (index($i, "rungs=") == 1) rungs = substr($i, 7)
      }
      print alias " " tier " " fault " " rungs
      exit
    }
  ' "$1"
}

# True when the rung list is exactly the eight shared names in order with a
# yes, no or skip value each.
check_rungs() {
  printf '%s\n' "$1" | awk -F, '
    {
      n = split($0, pairs, ",")
      if (n != 8) exit 1
      split("refused admitted video changing audio responds sustained playable", want, " ")
      for (i = 1; i <= 8; i++) {
        split(pairs[i], kv, ":")
        if (kv[1] != want[i]) exit 1
        if (kv[2] != "yes" && kv[2] != "no" && kv[2] != "skip") exit 1
      }
      exit 0
    }'
}

# A refused title prints its own line: startup_tier=none and a defined rung
# set, with audio skipped for a no-audio title.
refused_line() {
  refused_audio=skip
  if [ "$3" = yes ]; then
    refused_audio=no
  fi
  printf 'LADDER alias=%s startup_tier=none first_fault=%s rungs=refused:yes,admitted:no,video:no,changing:no,audio:%s,responds:no,sustained:skip,playable:skip\n' \
    "$1" "$2" "$refused_audio"
}

timeout_line() {
  timeout_audio=skip
  if [ "$2" = yes ]; then
    timeout_audio=no
  fi
  printf 'LADDER alias=%s startup_tier=none first_fault=timeout rungs=refused:no,admitted:yes,video:no,changing:no,audio:%s,responds:no,sustained:skip,playable:skip\n' \
    "$1" "$timeout_audio"
}

budget_line() {
  budget_audio=skip
  if [ "$2" = yes ]; then
    budget_audio=no
  fi
  printf 'LADDER alias=%s startup_tier=none first_fault=budget-exhausted rungs=refused:no,admitted:no,video:no,changing:no,audio:%s,responds:no,sustained:skip,playable:skip\n' \
    "$1" "$budget_audio"
}

ladder=$root/fixtures/compat/ladder.txt
script=$root/fixtures/compat/input-script.txt

if [ "$self_test" = true ]; then
  sh scripts/check-ladder.sh --root "$root" || finding "the ladder check failed"
  selftest_dir=$(mktemp -d "${TMPDIR:-/tmp}/lynx-sweep-selftest.XXXXXX") ||
    finding "mktemp failed"
  trap 'rm -rf "$selftest_dir"' EXIT
  printf '%s\n' 'LADDER alias=rock_blaster startup_tier=shim first_fault=none rungs=refused:no,admitted:yes,video:yes,changing:yes,audio:yes,responds:yes,sustained:skip,playable:skip' \
    >"$selftest_dir/line"
  parsed=$(parse_ladder_line "$selftest_dir/line")
  want='rock_blaster shim none refused:no,admitted:yes,video:yes,changing:yes,audio:yes,responds:yes,sustained:skip,playable:skip'
  [ "$parsed" = "$want" ] ||
    finding "the self-test parser did not round-trip the LADDER line"
  if alias_allowed not_a_title; then
    finding "the self-test accepted an unknown alias"
  fi
  printf 'check-compat-sweep: self-test ok\n'
  exit 0
fi

case $cc65 in
  /*) ;;
  *) cc65=$root/$cc65 ;;
esac

titles=
# shellcheck disable=SC2086 # only_list is a deliberate word list
for title_alias in $only_list; do
  alias_allowed "$title_alias" ||
    finding "alias $title_alias is not in the sweep allow-list"
  titles="$titles $title_alias"
done
if [ -z "$titles" ]; then
  titles=" rock_blaster jump_quest nova_defense first av_probe shim_cart_v219"
fi

created_work=0
if [ -z "$work" ]; then
  work=$(mktemp -d "${TMPDIR:-/tmp}/lynx-compat-sweep.XXXXXX") || finding "mktemp failed"
  created_work=1
else
  mkdir -p "$work" || finding "cannot create --work $work"
fi
save_dirs=

cleanup() {
  cleanup_rc=$?
  trap - EXIT INT TERM
  # shellcheck disable=SC2086 # save_dirs is a deliberate word list
  for cleanup_dir in $save_dirs; do
    rm -rf "$cleanup_dir"
  done
  if [ "$cleanup_rc" -eq 0 ]; then
    if [ "$created_work" -eq 1 ]; then
      rm -rf "$work"
    else
      rm -rf "$work/core" "$work/game" "$work/games" "$work/ladder_sweep" \
        "$work/evidence.txt" "$work"/title-*.txt \
        "$work/first.bll" "$work/first.lbl" "$work/first.o" "$work/first.s" \
        "$work/av_probe.bll" "$work/av_probe.lbl" "$work/av_probe.o" \
        "$work/av_probe.s" "$work/bll.cfg" "$work/av_probe.cfg"
    fi
  else
    if [ -n "${SWEEP_DEBUG:-}" ]; then
      printf 'check-compat-sweep: work tree retained at %s\n' "$work" >&2
    else
      printf 'check-compat-sweep: work tree retained (set SWEEP_DEBUG=1 for its path)\n' >&2
    fi
  fi
  exit "$cleanup_rc"
}
trap cleanup EXIT
trap 'exit 1' INT TERM

build_start=$(date +%s)

printf '== ladder\n'
sh scripts/check-ladder.sh --root "$root" || finding "the ladder check failed"

cc65_rel=${cc65#"$root/"}
[ -x "$cc65/bin/cl65" ] || finding "the pinned cl65 is missing at $cc65_rel/bin/cl65"
command -v cc >/dev/null 2>&1 || finding "cc is not available"
command -v cmake >/dev/null 2>&1 || finding "cmake is not available"
command -v ninja >/dev/null 2>&1 || finding "ninja is not available"

printf '== build the release core\n'
cmake -S "$root" -B "$work/core" -G Ninja -DCMAKE_BUILD_TYPE=Release >&2 ||
  finding "the core configure failed"
cmake --build "$work/core" --target lynx_core_release >&2 ||
  finding "the release core build failed"

harness=$work/ladder_sweep
printf '== compile the sweep harness\n'
cc -std=c17 -O2 -I "$root/include" -I "$root/core" -I "$root/host" \
  "$root/tests/compat/ladder_sweep.c" "$root/host/save_file.c" \
  "$work/core/liblynx_core_release.a" -o "$harness" -lm ||
  finding "the sweep harness compile failed"

selected() {
  case " $titles " in
    *" $1 "*) return 0 ;;
  esac
  return 1
}

if selected rock_blaster; then
  printf '== build Rock Blaster\n'
  sh scripts/build-rock-blaster.sh --cc65 "$cc65" --work "$work/game" --out "$out" >&2 ||
    finding "the Rock Blaster build failed"
fi

if selected jump_quest || selected nova_defense; then
  printf '== build the MIT games\n'
  game_only=
  if selected jump_quest; then game_only="$game_only --only jump_quest"; fi
  if selected nova_defense; then game_only="$game_only --only nova_defense"; fi
  # shellcheck disable=SC2086 # game_only is a fixed option list
  sh scripts/build-lynx-games.sh --cc65 "$cc65" --work "$work/games" --out "$out" \
    $game_only >&2 ||
    finding "the game build failed"
fi

if selected first; then
  printf '== assemble the first control\n'
  cp fixtures/diagnostic/first.s fixtures/diagnostic/bll.cfg "$work/" ||
    finding "cannot copy the first control sources"
  env -i PATH="$cc65/bin:/usr/bin:/bin" CC65_HOME="$cc65" \
    ca65 --cpu 65SC02 -D "DIAG_FAULT=0" -o "$work/first.o" "$work/first.s" >&2 ||
    finding "ca65 failed for the first control"
  env -i PATH="$cc65/bin:/usr/bin:/bin" CC65_HOME="$cc65" \
    ld65 -C "$work/bll.cfg" -Ln "$work/first.lbl" -o "$work/first.bll" \
    "$work/first.o" >&2 ||
    finding "ld65 failed for the first control"
  rm -f "$work/first.o"
fi

if selected av_probe; then
  printf '== assemble the av_probe control\n'
  cp fixtures/diagnostic/av_probe.s fixtures/diagnostic/av_probe.cfg "$work/" ||
    finding "cannot copy the av_probe control sources"
  env -i PATH="$cc65/bin:/usr/bin:/bin" CC65_HOME="$cc65" \
    ca65 --cpu 65SC02 -o "$work/av_probe.o" "$work/av_probe.s" >&2 ||
    finding "ca65 failed for the av_probe control"
  env -i PATH="$cc65/bin:/usr/bin:/bin" CC65_HOME="$cc65" \
    ld65 -C "$work/av_probe.cfg" -Ln "$work/av_probe.lbl" -o "$work/av_probe.bll" \
    "$work/av_probe.o" >&2 ||
    finding "ld65 failed for the av_probe control"
  rm -f "$work/av_probe.o"
fi

if selected shim_cart_v219; then
  printf '== build the V2.19 fixture\n'
  sh scripts/build-cc65-v219.sh >&2 ||
    finding "the V2.19 toolchain build failed"
  sh scripts/build-shim-cart-v219.sh --out "$out" --harness "$harness" >&2 ||
    finding "the V2.19 fixture build failed"
fi

build_end=$(date +%s)
printf 'BUILD seconds=%d\n' "$((build_end - build_start))"
run_start=$(date +%s)

: >"$work/evidence.txt"
c_refused=0
c_admitted=0
c_video=0
c_changing=0
c_audio=0
c_responds=0

add_rungs() {
  add_rows=$(printf '%s\n' "$1" | tr ',' '\n' | awk -F: '{ print $1, $2 }')
  while IFS=' ' read -r rung_name rung_value; do
    [ -n "$rung_name" ] || continue
    case "$rung_name:$rung_value" in
      refused:yes) c_refused=$((c_refused + 1)) ;;
      admitted:yes) c_admitted=$((c_admitted + 1)) ;;
      video:yes) c_video=$((c_video + 1)) ;;
      changing:yes) c_changing=$((c_changing + 1)) ;;
      audio:yes) c_audio=$((c_audio + 1)) ;;
      responds:yes) c_responds=$((c_responds + 1)) ;;
    esac
  done <<EOF
$add_rows
EOF
}

record_line() {
  printf '%s\n' "$1"
  printf '%s\n' "$1" >>"$work/evidence.txt"
}

# Record a synthesized refused/timeout/budget line and count its rungs too, so
# LADDER-COUNTS covers every selected title rather than only harness-observed
# ones and never contradicts a per-title first_fault.
record_synth_line() {
  rs_line=$1
  record_line "$rs_line"
  add_rungs "${rs_line##*rungs=}"
}

exhausted=0
# shellcheck disable=SC2086 # titles is a deliberate word list
for title_alias in $titles; do
  audio_decl=$(title_audio "$title_alias") ||
    finding "$title_alias has no valid audio declaration"
  if [ -n "$audio_override" ]; then
    audio_decl=$audio_override
  fi

  if [ "$exhausted" -eq 1 ]; then
    record_synth_line "$(budget_line "$title_alias" "$audio_decl")"
    continue
  fi
  now=$(date +%s)
  if [ "$((now - run_start))" -ge "$budget" ]; then
    exhausted=1
    record_synth_line "$(budget_line "$title_alias" "$audio_decl")"
    continue
  fi

  route=run
  case $title_alias in
    jump_quest | nova_defense)
      if [ -f "$out/$title_alias.lynx-blocker" ] ||
        [ ! -f "$(title_content "$title_alias")" ]; then
        route=build-blocker
      fi
      ;;
    shim_cart_v219)
      if [ -f "$root/build/pins/cc65-v219/.lynx-blocker" ] ||
        [ -f "$out/shim-cart-v219.build-blocker" ]; then
        route=build-blocker
      elif [ -f "$out/shim-cart-v219.boot-blocker" ]; then
        route=boot-blocker
      fi
      ;;
  esac
  if [ "$route" != run ]; then
    record_synth_line "$(refused_line "$title_alias" "$route" "$audio_decl")"
    continue
  fi

  content=$(title_content "$title_alias") ||
    finding "alias $title_alias has no content path in this build"
  format=$(title_format "$title_alias") ||
    finding "alias $title_alias has no format in this build"
  profile=$(title_profile "$title_alias") ||
    finding "alias $title_alias has no profile in this build"
  [ -f "$content" ] || finding "$title_alias content is missing"

  save_dir=$(mktemp -d "${TMPDIR:-/tmp}/lynx-sweep-save.XXXXXX") ||
    finding "mktemp failed"
  save_dirs="$save_dirs $save_dir"
  title_out=$work/title-$title_alias.txt

  printf '== run %s\n' "$title_alias"
  if command -v timeout >/dev/null 2>&1; then
    if timeout 120 "$harness" --ladder "$ladder" --alias "$title_alias" \
      --content "$content" --format "$format" --profile "$profile" \
      --audio "$audio_decl" --script "$script" --save-dir "$save_dir" \
      >"$title_out" 2>&1; then
      run_rc=0
    else
      run_rc=$?
    fi
  else
    "$harness" --ladder "$ladder" --alias "$title_alias" \
      --content "$content" --format "$format" --profile "$profile" \
      --audio "$audio_decl" --script "$script" --save-dir "$save_dir" \
      >"$title_out" 2>&1 &
    harness_pid=$!
    (
      sleep 120
      kill -TERM "$harness_pid" 2>/dev/null || true
      sleep 5
      kill -KILL "$harness_pid" 2>/dev/null || true
    ) &
    watcher_pid=$!
    if wait "$harness_pid"; then
      run_rc=0
    else
      run_rc=$?
    fi
    kill "$watcher_pid" 2>/dev/null || true
    wait "$watcher_pid" 2>/dev/null || true
  fi

  if [ "$run_rc" -eq 124 ] || [ "$run_rc" -eq 143 ] || [ "$run_rc" -eq 137 ]; then
    record_synth_line "$(timeout_line "$title_alias" "$audio_decl")"
    continue
  fi
  if [ "$run_rc" -ne 0 ]; then
    cat "$title_out" >&2
    finding "$title_alias failed (exit $run_rc)"
  fi

  parsed=$(parse_ladder_line "$title_out")
  [ -n "$parsed" ] || finding "$title_alias printed no LADDER line"
  out_alias=${parsed%% *}
  parsed_rest=${parsed#* }
  out_tier=${parsed_rest%% *}
  parsed_rest=${parsed_rest#* }
  out_fault=${parsed_rest%% *}
  out_rungs=${parsed_rest#* }
  [ "$out_alias" = "$title_alias" ] ||
    finding "$title_alias printed alias $out_alias"
  check_rungs "$out_rungs" ||
    finding "$title_alias printed a malformed rung list"
  record_line "LADDER alias=$out_alias startup_tier=$out_tier first_fault=$out_fault rungs=$out_rungs"
  add_rungs "$out_rungs"
done

counts_line=$(printf 'LADDER-COUNTS refused=%d admitted=%d video=%d changing=%d audio=%d responds=%d sustained=skip playable=skip' \
  "$c_refused" "$c_admitted" "$c_video" "$c_changing" "$c_audio" "$c_responds")
record_line "$counts_line"

mkdir -p "$root/build/compat" || finding "cannot create build/compat"
cp "$work/evidence.txt" "$root/build/compat/ladder-evidence.txt" ||
  finding "cannot write the evidence file"
printf 'check-compat-sweep: ok (evidence at build/compat/ladder-evidence.txt)\n'
