# Fuzzing the loader and snapshot restore (HOST-06)

Local libFuzzer harnesses cover the two public entry points that accept hostile
bytes: `lynx_load_bll` and `lynx_snapshot_restore`. The opt-in build, the two
harnesses and the weekly lane are verification only. They publish nothing,
upload only a crash artifact on failure, and cross no owner stop.

## Opt-in build

Nothing fuzz-related is built by the `check` or `release` presets. The lane is
selected explicitly:

```sh
cmake --preset fuzz          # Clang, Debug, LYNX_FUZZ=ON, LYNX_TESTS=OFF
cmake --build --preset fuzz  # lynx_core_fuzz, fuzz_load_bll, fuzz_snapshot_restore
```

- `LYNX_FUZZ=ON` requires Clang (libFuzzer is LLVM-only) and refuses any other
  compiler at configure time.
- `lynx_core_fuzz` rebuilds the core sources with
  `-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all
  -fno-omit-frame-pointer` and the same warning set (`-Werror`) as every other
  core target. Coverage feedback lives in the core, not in the harness.
- Both harness executables link `lynx_core_fuzz` and are built with
  `-fsanitize=fuzzer,address,undefined`; they land in `build/fuzz/fuzz/`.
- Nothing is exported, installed or registered with CTest. The `check`
  inventory gains three non-fuzzing cases only: `fuzz.surface`,
  `fuzz.load_smoke` and `fuzz.restore_smoke` (below).

Two environment variables exist for hosts whose default toolchain cannot run
the lane; neither changes the committed default:

- `LYNX_FUZZ_CC` names a Clang when the `clang` on `PATH` has no libFuzzer
  runtime (Apple's command-line Clang is one such toolchain).
- `LYNX_FUZZ_SANITIZERS` lowers the instrumentation set. The planned set is
  `fuzzer-no-link,address,undefined`. A host whose compiler-rt
  AddressSanitizer cannot initialise can use `fuzzer-no-link,undefined` for a
  recorded run. On this project's macOS 26 host, a trivial
  `clang -fsanitize=address` program spins in
  `__asan::InitializeShadowMemory` with both Homebrew LLVM 18 and 21, so the
  recorded run below used the reduced set. The weekly Linux lane keeps the
  full address+undefined set.

## Harness modes

### `fuzz_load_bll`

The input is the candidate BS93/BLL object. The harness rejects an empty
input, copies the bytes into an owned buffer clamped to 65,534 bytes (below
`UINT16_MAX`), initialises a fresh machine with a fixed identity (Lynx II
profile, zero RAM, legacy timing) and calls `lynx_load_bll`. A refusal is a
normal return; the harness never aborts on malformed input. On acceptance the
guest runs at most `4096 ticks x 8 slices`; every documented stop reason
(budget, undefined, unavailable, error) ends the loop, so no input can loop or
run unbounded guest time. The owned copy and the machine are freed on every
path.

### `fuzz_snapshot_restore`

Restore validates the exact length, magic, format, header length, build id,
full identity, payload length and payload SHA before the apply path
(`core/snapshot.c`), so a raw-byte fuzzer never reaches apply. The harness is
structure-aware and seeds from a real `lynx_snapshot_save` of the final v2
format-10 snapshot (256-byte header, 78,472-byte payload, payload SHA at
offset 220).

- **Initialisation** saves one seed, checks the documented header fields and
  payload size, then rebuilds the identity and payload SHA on an untouched
  copy and requires it to restore to the same state digest. A moved header or
  payload stops the harness with a layout-drift message instead of fuzzing the
  wrong bytes.
- **Mode 0 (payload, first input byte even)**: copy the seed, mutate up to 32
  input-selected payload bytes at bounded offsets, rebuild every header
  identity field from the fresh save and recompute the payload SHA with
  `core/sha256.h`. Inputs that still pass the field checks reach apply.
- **Mode 1 (header, first input byte odd)**: mutate one of 17 header fields
  (magic, format, header length, build id, profile, RAM policy, seed, content
  SHA/address/length/format, startup tier, entry address, object length,
  payload length, payload SHA, timing policy) to exercise the version and
  identity refusals.

Before every restore the harness copies the complete machine image. On every
refusal it compares that image byte for byte, padding included, and aborts on
any difference. On success it runs at most `2048 ticks x 4 slices`. The
harness reads no file, clock, environment or network.

### Check-lane gate

`tests/gates/fuzz_smoke.cmake` compiles each harness against the check build's
ASan core and runs a fixed input set. The load driver proves the empty,
truncated, oversized-length, clamped and accepted cases. The restore driver
proves the clean seed reaches apply, payload mutations are applied or refused,
and all 17 header mutations are refused with the whole machine unchanged.
These cases keep the harness honest without needing a libFuzzer runtime in
pull-request CI.

## Bounded limits

- Guest time: fixed slices and iteration counts above; no accepted input runs
  without a stop.
- Wall time: `-max_total_time` (the `--seconds` argument; 300 in the weekly
  lane).
- Memory: `-rss_limit_mb=2048`.
- Crash input: written under `fuzz/artifacts/<harness>-<hash>` by
  `-artifact_prefix`.

## Corpus and finding policy

- The corpus lives in `fuzz/corpus/` and is **ignored and untracked**
  (`/fuzz/corpus/`, `/fuzz/artifacts/` in `.gitignore`).
- Seeds are project-authored: one minimal BLL and two restore mode selectors.
  No BIOS image, commercial ROM, save, pin or rights-bearing fixture may enter
  the corpus or an artifact.
- A crash artifact is never committed. A finding becomes a named, minimal
  mutation in `tests/api/test_api.c` (or the matching harness driver), with
  the input bytes described in the test.
- A weekly result that suggests a rights-bearing or scope change raises one
  owner question; everything else is handled inside the existing phase plan.

## Weekly lane

`.github/workflows/fuzz.yml` runs every Saturday at 04:41 UTC and on
`workflow_dispatch`. It has `contents: read`, a 25-minute job timeout, the
pinned checkout and artifact-upload action SHAs used by the rest of CI, an
explicit Clang/libFuzzer availability check, and one five-minute
`sh scripts/fuzz.sh --seconds 300` run. It uploads `fuzz/artifacts/` only on
failure. There is no cache and no matrix: there is no measurement that
justifies either.

**Who reads it:** the orchestrator inspects the latest weekly result at the
next planning checkpoint. A clean run needs no action. A crash or a failed
availability check becomes a named follow-up in the phase state; only a rights
or scope decision is raised to the owner. The lane changes no release state.

## Recorded local run

- **Date:** 2026-12-18 (UTC)
- **Tested source:** `28504dc7a775d7d45dc9327545d1689eae22e56e` (fuzz build id
  `git=28504dc... cc=Clang-21.1.8 sys=Darwin-arm64`)
- **Compiler:** Homebrew clang 21.1.8, selected with `LYNX_FUZZ_CC`
- **Instrumentation:** `fuzzer-no-link,undefined` for the reason above;
  AddressSanitizer is not runnable on this host
- **Command:**
  `LYNX_FUZZ_CC=/opt/homebrew/opt/llvm@21/bin/clang LYNX_FUZZ_SANITIZERS=fuzzer-no-link,undefined sh scripts/fuzz.sh --seconds 30`
- **Results (clean, no artifacts):**

  | Harness | Seconds | Executions | Seeds at start | Corpus after | Peak RSS |
  | --- | ---: | ---: | ---: | ---: | ---: |
  | `fuzz_load_bll` | 30 | 244,566 | 1 | 547 files | 40 MB |
  | `fuzz_snapshot_restore` | 30 | 2,152 | 2 | 32 files | 39 MB |

  The restore count is lower by design: every input saves/restores a
  78,728-byte snapshot and reloads a fresh machine.

- **Follow-up:** on a Linux host (the weekly lane), the full
  `address,undefined` set runs. On a macOS host whose compiler-rt ASan cannot
  initialise, the reduced set above is the supported recorded configuration
  until a working compiler-rt is installed.
