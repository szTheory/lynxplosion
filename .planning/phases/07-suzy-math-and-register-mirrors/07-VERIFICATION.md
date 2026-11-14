---
phase: 07-suzy-math-and-register-mirrors
verified: 2026-11-14T16:08:20Z
status: passed
score: 20/20 must-haves verified
covered_files:
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-01-PLAN.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-01-SUMMARY.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-02-PLAN.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-02-SUMMARY.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-03-PLAN.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-03-SUMMARY.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-04-PLAN.md"
  - ".planning/phases/07-suzy-math-and-register-mirrors/07-04-SUMMARY.md"
  - "core/input.c"
  - "core/internal.h"
  - "core/machine.c"
  - "core/snapshot.c"
  - "core/suzy.c"
  - "core/video.c"
  - "docs/claims/skeleton-repeatability.claim"
  - "docs/public-suites.md"
  - "docs/suzy-math.md"
  - "fixtures/manifests/math-tests.manifest"
  - "fixtures/manifests/memio-tests.manifest"
  - "fixtures/suites/math-wrapper.s"
  - "fixtures/suites/memio-wrapper.s"
  - "scripts/build-suites.sh"
  - "scripts/generate-suite-oracle.sh"
  - "tests/det/test_det.c"
  - "tests/gates/math-script-controls.sh"
  - "tests/golden/skeleton.digest"
  - "tests/inventory/fast.txt"
  - "tests/suites/run.cmake"
  - "tests/suites/test_public_suites.c"
  - "tests/suites/tests.cmake"
  - "tests/suzy/fault_controls.cmake"
  - "tests/suzy/test_suzy.c"
  - "tests/suzy/tests.cmake"
covered_digest: "v4:sha256:96ac6ae5bb7e3f21cb310ba9c55fd2c87f0ebe9057a549bdb86f0c22537cba7a"
behavior_unverified: 0
overrides_applied: 0
---

# Phase 7: Suzy Math and Register Mirrors Verification Report

**Phase Goal:** CPU-visible Suzy arithmetic and register mirrors have independently checked results, deterministic operation progress and snapshot continuation, with source-built math/memio evidence and separately reported timing comparisons.
**Verified:** 2026-11-14T16:08:20Z
**Status:** passed
**Re-verification:** No, initial verification
**Verified source:** `3b50de6` (the last commit touching `core/`, `tests/`, `scripts/`, `fixtures/`, `docs/`, `CMakeLists.txt` or `.github/`); HEAD `d174a2d` adds only `.planning/` records (`git diff 3b50de6 HEAD` over the source trees is empty).

## Goal Achievement

The goal is achieved in the codebase. The verdict rests on code I read, tests I ran, one independent mutation check, and two hosted CI runs I queried directly. It does not rest on SUMMARY, UAT, QUALIFICATION or SECURITY claims. Two non-blocking warnings are recorded below (W1: the GNU flag description in 07-QUALIFICATION is inaccurate; W2: the CI duplicate-work inspection is not recorded). Neither removes coverage or changes a truth's status.

### Observable Truths

Roadmap success criteria (R1-R4) are the contract. Plan `must_haves` truths (P01-P04) add detail; none reduces scope.

| # | Truth | Status | Evidence |
|---|-------|--------|----------|
| R1 | CPU access and public inspection agree on registers/mirrors and byte side effects; input behavior and unsupported-span refusal remain covered | ✓ VERIFIED | One decoder, `register_index()` in `core/suzy.c:124`, backs CPU bus access (`machine.c:582-588`), opcode peek (`:447`), request availability (`:476`) and public `lynx_read_cpu_memory` (`:1217-1233`). `suzy.registers`, `memory.map_matrix`, `api.memory_peek_pure`, `api.input_*` and the other `api.*`/`memory.*` tests pass: 141/141 in my focused run. |
| R2 | Independent arithmetic vectors and scoped pinned comparisons establish multiply/divide, signed/accumulate/flags and edge behavior | ✓ VERIFIED | `suzy.arithmetic` and `suzy.flags` drive a real BS93 guest and compare with a test-owned `uint64_t` model plus hand-derived vectors (`test_suzy.c:441-628`: FFFD*5 = FFFFFFF1, 8000 stays positive, negative zero, stale CD sign, accumulator wrap and warning, divide remainder/exact/zero). The pinned math observation matches 14/14 scoped bytes on both profiles. I ran all of these: pass. |
| R3 | Guest-timed busy completion is deterministic across slicing, instances, reset and mid-operation snapshot continuation/refusal | ✓ VERIFIED | `suzy.lifecycle` (deadlines 44/54/176+14*clz16, half-open target, same-tick read sees completion, reset/load cancel, busy-write refusal, headroom), `suzy.snapshot_tracer`, `suzy.snapshot_refusal` (seven rehashed forged candidates, whole-instance bytes unchanged), `det.suzy_paths` (coarse/1-tick/irregular/interleaved/restored) and `suzy.coarse_deadline` (0-400 NOP sweep, both timing policies). All pass in my run. |
| R4 | Source-built math/memio observations on both profiles have bounded progress, exact inventories and negative controls; timing rows and strict mismatches remain visible without a whole-suite accuracy claim | ✓ VERIFIED | `suite.math.observation.lynx1/2`, `suite.memio.observation.lynx1/2`, `suite.math.controls`, `suite.memio.controls`, `suite.math.source_controls` and `suite.math.strict_comparison_controls` pass. Required selection is exactly 14 IDs (`run.cmake:2977`) and is itself tested for empty or unknown IDs. `docs/public-suites.md:30-83` keeps all 18 raw bytes, scoped/strict counts and an explicit "not SUZ-02 / not hardware accuracy" statement. |
| P01-1 | Real guest starts unsigned multiply, observes busy, reads the independently expected product after the completion event | ✓ VERIFIED | `suzy.tracer` passes on Lynx1 and Lynx2. Guest sees busy then EFGH=000001FE through the CPU bus and through `lynx_read_cpu_memory`. |
| P01-2 | Mid-operation snapshot continuation preserves the guest suffix; old formats and invalid candidates refuse atomically | ✓ VERIFIED | `suzy.snapshot_tracer` compares source/restored RAM, digest and final snapshot bytes. `lynx__suzy_valid` (`suzy.c:298-342`) runs before any apply (`snapshot.c:860-889`). `api.snapshot_refusal` passes (formats 1-7 refused). |
| P01-3 | Input sampling, pure mapped inspection, hidden-RAM isolation and unsupported mixed-span refusal still hold | ✓ VERIFIED | Holes FC30..3F and FC70..7F are unavailable (`suzy.c:130`). The FDFF..FE00 span under MAPCTL=02 is covered in `test_api.c:1584-1594`. `api.input_orientation`, `api.input_edges`, `api.timer_unavailable` and `memory.map_matrix` pass. |
| P01-4 | Snapshot readers, copied fault builds, goldens and inventory agree at the first state change; GNU integration is optimized/sanitized | ✓ VERIFIED (see W1) | Snapshot format 8 / payload 78196 / Suzy record at 78108 / domain `lynxplosion.guest-state.v4` agree in `core/snapshot.c`, `core/internal.h`, `tests/api/test_api.c`, `tests/diag/test_diag.c` and the docs. `core/suzy.c` is in `CMakeLists.txt:34` and the three copied-core recipes. `det.golden`, `det.golden.self_test`, `det.suzy_sensitivity` and `docs.claim_template*` pass. The GNU flag wording is inaccurate (W1); coverage was unaffected. |
| P02-1 | Signed, unsigned, accumulated and division results/status agree with independent vectors and hand-derived quirks | ✓ VERIFIED | See R2. |
| P02-2 | Both register views preserve byte clearing; only explicit command ports trigger operations/sign conversion | ✓ VERIFIED | `suzy.c:203-238` clears the paired high byte for any even address, but triggers only on `addr == 0xFC53/FC55/FC63/FC6C` (the FC40 view). `suzy.registers` passes. The `suzy.fault.decoder` mutant (disabled FC55 action) fails only its named assertion. |
| P02-3 | Guest-time completion and refusal boundaries are repeatable across slicing, reset, independent machines and busy snapshots | ✓ VERIFIED | See R3. |
| P02-4 | Independent decoder, result, deadline and snapshot faults fail named behavioral assertions between clean brackets | ✓ VERIFIED | `suzy.fault.decoder`, `.result`, `.completion` and `.snapshot` all pass in my run. They are copied-source mutants with source/binary identity checks and clean positive runs on both sides (`fault_controls.cmake`). |
| P03-1 | Unchanged pinned math and memio source executes to bounded completion on both profiles through public APIs | ✓ VERIFIED | The four observation tests pass. The harness bounds guest time at `SOURCE_TICK_MAX=1000000`, requires progress 8 / sentinel, and checks runtime PC and S at `suite_idle` (WR-01 repair). The wrapper `.include "tests.s"` is the unmodified pin. |
| P03-2 | All 18 bytes of each result retained; arithmetic/register, timing and reserved rows distinguished | ✓ VERIFIED | Math: 14 arithmetic bytes, 14-15 timing, 16-17 reserved. Memio: groups 4/4/5 at 0/4/8, 13-17 reserved. The oracle derives group metadata from the pinned `main.c` (`generate-suite-oracle.sh`). I checked that the memio expectations are all `0x00` and that failure paths in `memio/tests.s` store nonzero codes, so an all-zero result is not self-evidently vacuous. A completion sentinel and progress are required, and the real Green-palette defect found by the guest is evidence it does exercise the device. |
| P03-3 | Arithmetic/register agreement gates separately from strict timing; timing mismatches stay visible and cannot imply SUZ-02 | ✓ VERIFIED | `suite.math.strict_comparison_controls` (8 subcases, each bracketed by a clean record) passes. The run records hard-code `hardware_accuracy=unverified`. Observed strict mismatch count is 0 for math and memio under unchanged source expectations. |
| P03-4 | Missing, extra, duplicate, malformed, stale, unexecuted or wrong observations fail independent controls and exact inventory validation | ✓ VERIFIED | `suite.math.controls`, `suite.memio.controls`, `suite.math.source_controls` (14 copied-source/builder/identity faults plus actual faulty-core guest runs) pass. Selection controls reject empty and unknown IDs. |
| P04-1 | Independent review/security resolves all scoped defects and high/critical threats before final qualification | ✓ VERIFIED | 07-REVIEW (CR-01, WR-01, WR-02 fixed in `0fe0734`, `7848e48`, `612c1e4`) and 07-SECURITY (17/17 closed). I reproduced the T-07-03 defect: with `core/machine.c` from `b287750^`, `suzy.coarse_deadline` fails at "policy 1 nops 68 deadline 1198 left busy". With HEAD it passes. This confirms the regression test is non-vacuous and the repair is effective. |
| P04-2 | Final reviewed source passes native Debug canonical, owning GNU optimized sanitizer groups with ShellCheck 0.9, and hosted Debug canonical | ✓ VERIFIED (see W1) | Hosted runs 43612316517 (`3b50de6`) and 43612949846 (`d187ad0`) are both `success`, push/main, per `gh run view`. The second log shows "271 tests accounted for once each (2 declared skips)", 0 failed, ShellCheck 0.9.0, and every `suzy.*`/`suite.math|memio.*` test Passed on GCC 13.3. The GNU container clone is at `3b50de6` with a clean tracked tree and ShellCheck 0.9.0. Native: 271 registered tests (`ctest -N`) equals the `fast.txt` line count, and my focused runs of 26 + 141 tests pass. The full native 271/271 gate is taken from 07-QUALIFICATION and corroborated by the hosted full run on the same source. |
| P04-3 | Hosted CI success is bound to the exact pushed reviewed source, with measured critical path and duplicate work inspected | ✓ VERIFIED (see W2) | Binding verified: run 43612316517 `headSha` = `3b50de650226f392655c65660c94655c97ea8ea0`. Stage times are recorded in 07-QUALIFICATION. The explicit duplicate-work conclusion is not written down (W2). |
| P04-4 | Final evidence distinguishes arithmetic/register policy, raw timing, strict disagreements and hardware unknowns without closing parked requirements or stops | ✓ VERIFIED | `docs/suzy-math.md` labels 44/54/176+14n ticks, the remainder rule and sign quirks as software policy. `REQUIREMENTS.md` keeps EVD-02 `[ ]` and SUZ-02 in v2. `docs/public-suites.md:81-82` keeps both open. |

**Score:** 20/20 truths verified (0 present-but-behavior-unverified)

Behavior-dependent truths (cancel on reset/load, atomic refusal, completion-before-same-tick-read, no step past a pending deadline) each have a named passing behavioral test that I ran, so none is left at PRESENT_BEHAVIOR_UNVERIFIED.

### Deferred Items

None. No gap was filtered against a later phase. Full SUZ-02 and EVD-02 are not Phase 7 truths (D-03/D-04) and are reported separately below.

### Required Artifacts

`verify.artifacts` returned 4/4, 4/4, 5/5 and 4/4 for plans 01-04.

| Artifact | Expected | Status | Details |
|----------|----------|--------|---------|
| `core/suzy.c` | Instance-owned registers, scheduled multiply/divide, validation, 88-byte record | ✓ VERIFIED | 396 lines of real arithmetic, scheduling, `lynx__suzy_valid` and fieldwise serialization. No stubs or markers. |
| `tests/suzy/test_suzy.c` | Public guest tracer, independent model, lifecycle, faults | ✓ VERIFIED | 1503 lines; 12 registered cases. |
| `tests/suzy/fault_controls.cmake` | Four copied-source semantic mutants | ✓ VERIFIED | All four pass. |
| `docs/suzy-math.md` | Policy/unknown distinctions, snapshot and arithmetic contract | ✓ VERIFIED | Honest about unmeasured policy. See the minor note under W3. |
| `tests/golden/skeleton.digest` | Digest regenerated for domain v4 | ✓ VERIFIED | Changed in `b1b67ac` (4118959d... to 7cd1222c...). `det.golden` passes. |
| `scripts/build-suites.sh`, `scripts/generate-suite-oracle.sh`, `fixtures/suites/{math,memio}-wrapper.s`, manifests | Source-built producer, oracle, wrappers | ✓ VERIFIED | Exercised by the observation and control tests. |
| `tests/suites/test_public_suites.c`, `run.cmake`, `tests/gates/math-script-controls.sh` | Capture, strict/scoped comparison, controls | ✓ VERIFIED | Exercised by 8 `suite.math|memio.*` tests. |
| `07-REVIEW.md`, `07-SECURITY.md`, `07-QUALIFICATION.md`, `07-VALIDATION.md` | Review, ASVS1 audit, qualification, validation | ✓ VERIFIED | All exist and are internally consistent. Corrections for W1 and W2 are noted below. |

### Key Link Verification

`verify.key-links` reported several "Target not referenced in source" results. The tool does a textual reference check. These links are semantic (link-time, include-path or hash binding), so I verified each by hand.

| From | To | Via | Status | Details |
|------|----|-----|--------|---------|
| `core/machine.c` | `core/suzy.c` | shared adapters, completion before same-tick CPU | ✓ WIRED | 11 `lynx__suzy_` references; event priority 5 sits before CPU priority 6; `apply` at `machine.c:828-831`. |
| `core/snapshot.c` | `core/suzy.c` / `internal.h` | format 8 record, candidate validation | ✓ WIRED | `LYNX__SUZY_SNAPSHOT_LEN`, `_Static_assert(P_SUZY == 78108)`, `valid()` before apply. The tool's "not referenced" is a false negative. |
| `tests/diag/test_diag.c` | `core/snapshot.c` | independent format interpretation | ✓ WIRED | Deliberately has no source reference. It hard-codes `SNAP_FORMAT=8` and `SNAP_PAYLOAD_SIZE=78196`. |
| `docs/claims/skeleton-repeatability.claim` | `tests/inventory/fast.txt` | inventory SHA-256 | ✓ WIRED | The claim's `inventory_sha256` (`f7d0671f...`) equals `sha256(fast.txt)` computed now. `docs.claim_template` passes. |
| `tests/suzy/test_suzy.c` | `core/suzy.c` | public guest and `lynx_core` link | ✓ WIRED | `target_link_libraries(lynx-test-suzy PRIVATE lynx_core)`; 15 `lynx__suzy_` references. |
| `fixtures/suites/math-wrapper.s` | pinned `math/tests.s` | `.include "tests.s"` | ✓ WIRED | Unmodified include; the return boundary is checked at runtime. |
| `scripts/generate-suite-oracle.sh` | pinned `memio/main.c` | group offsets 0/4/8, sizes 4/4/5 | ✓ WIRED | Source-derived, with the shape check at the script's line 221. |
| `tests/suites/*` | `tests/inventory/fast.txt` | exact required-suite/control selection | ✓ WIRED | 14-ID selection with empty/unknown-ID negative controls (`run.cmake:2977-3017`). |
| `07-QUALIFICATION.md` | CI at exact source | run URL / `headSha` | ✓ WIRED | Confirmed with `gh run view`. |

### Data-Flow Trace (Level 4)

| Artifact | Data variable | Source | Produces real data | Status |
|----------|---------------|--------|--------------------|--------|
| `lynx__suzy_peek` / CPU read | `registers[]`, `warning/carry/unsafe` | `lynx__suzy_write` latches, then `lynx__suzy_apply` computes at the deadline event | Yes: guest-written operands to latched values to computed product/quotient/flags, observed by both the guest and public peek | ✓ FLOWING |
| Snapshot record | 88-byte Suzy record | `lynx__suzy_snapshot_write` to payload@78108 to `snapshot_read` to `valid` to apply | Yes: restored instance reproduces the busy suffix and digest | ✓ FLOWING |
| Suite observation | `g_results[18]` | Unmodified pinned guest, run on a fresh machine via the public API; results read by symbol | Yes: arithmetic bytes come from the device model; the Green-palette defect surfaced here | ✓ FLOWING |

### Behavioral Spot-Checks

Run in the background against the existing `build/check` after a rebuild (build exit 0). No tracked files were modified.

| Behavior | Command | Result | Status |
|----------|---------|--------|--------|
| Phase 7 owning groups | `ctest --preset check -R '^(suzy\.\|det\.suzy_\|suite\.(math\|memio)\.\|docs\.claim_template\|det\.golden)'` | 26/26 passed (8 suite, 12 suzy, 4 det, 2 docs) | ✓ PASS |
| Existing-guarantee groups | `ctest --preset check -R '^(memory\.\|api\.\|diag\.\|cpu\.vectors\|timer\.fault\|video\.fault\|audio\.fault\|det\.\|docs\.\|core\.)'` | 141/141 passed | ✓ PASS |
| Inventory exactness | `ctest -N` vs `fast.txt` | 271 = 271; sha256 matches the claim | ✓ PASS |
| T-07-03 regression is non-vacuous | Scratch build of the core with `machine.c` from `b287750^`, then `./suzy_prefix coarse_deadline` | exit 1: "policy 1 nops 68 deadline 1198 left busy" (the same alignment the SECURITY audit named) | ✓ PASS (mutant detected) |
| Hosted CI at exact source | `gh run view 43612316517` and `43612949846` | both `completed/success`, push/main, `headSha` `3b50de6` and `d187ad0`; the second log shows 271 accounted, 2 declared skips | ✓ PASS |
| GNU clone identity | `docker exec ... git rev-parse HEAD`, `git status`, `shellcheck --version` | `3b50de6`, clean tracked tree, 0.9.0 | ✓ PASS |

### Probe Execution

Step 7c: SKIPPED. The phase declares no `probe-*.sh` and none exists under `scripts/*/tests/`.

### Requirements Coverage

Requirement IDs were extracted from all four PLAN frontmatters (01: SMR-01, SMR-03; 02: SMR-01, SMR-02, SMR-03; 03: SMR-02, SMR-04; 04: SMR-01..04). All are present in `.planning/REQUIREMENTS.md`. The only "Phase 7" rows in REQUIREMENTS.md are SMR-01..04, so there are no orphaned requirements.

| Requirement | Source plans | Description | Status | Evidence |
|-------------|--------------|-------------|--------|----------|
| SMR-01 | 07-01, 07-02, 07-04 | CPU and public inspection share Suzy register/mirror decoding and byte-write side effects; input and mixed-span refusal remain covered | ✓ SATISFIED | R1, P01-3, P02-2. |
| SMR-02 | 07-02, 07-03, 07-04 | Multiply/divide, signed, accumulate and flags agree with independent vectors and scoped pinned comparisons, incl. divide-by-zero | ✓ SATISFIED | R2, P02-1, P03-1..2. Divide-by-zero is covered (quotient FFFFFFFF, warning and carry). The remainder rule is a documented software policy. |
| SMR-03 | 07-01, 07-02, 07-04 | Guest-time busy/completion; reset and snapshot continuation/refusal; coarse/sliced advance; independent instances | ✓ SATISFIED | R3, P01-2, P02-3. |
| SMR-04 | 07-03, 07-04 | Source-built math/memio inventories, completion/bounds/negative controls on both profiles; timing visible; native + hosted gates | ✓ SATISFIED | R4, P03-1..4, P04-2. |

**Open, honestly reported (outside Phase 7 scope):**

| Item | Status |
|------|--------|
| SUZ-02 (full `math` and `memio` suite agreement) | OPEN, deferred to v2. Phase 7 gives scoped arithmetic/register agreement only; the docs say so. Not counted as met. |
| EVD-02 (strict timer comparison) | OPEN. `.planning/REQUIREMENTS.md` keeps `[ ]` and "Pending". Timer row 14 (legacy 0C vs source 0D) is untouched; it is a prior-phase gap, not a Phase 7 regression. Not counted as met. |
| Physical hardware, model baseline O1, rights, release | Stops preserved per D-04/D-10. Not automatable and not Phase 7 truths, so they are not human-verification items for this phase. |

### Anti-Patterns Found

| File | Line | Pattern | Severity | Impact |
|------|------|---------|----------|--------|
| (phase diff, 43 files) | n/a | `TBD`/`FIXME`/`XXX` in added lines | none | The single `XXX` hit is a `mktemp` template (`math-script-controls.sh`), not a debt marker. |
| (phase diff) | n/a | `TODO`/`HACK`/`PLACEHOLDER`/not-implemented | none | No matches. |
| `core/suzy.c` | n/a | stubs, `return null`, empty handlers | none | None. |

### Human Verification Required

None. Every item is covered by automated evidence. The physical, rights and release stops are explicitly out of Phase 7 scope and cannot be automated.

### Warnings (non-blocking; no truth reclassified)

**W1. 07-QUALIFICATION misstates the GNU effective flags.** The report says GNU ran "Release with explicit `-O2 -g -UNDEBUG`, assertions on" and that the effective flags are "the same" as the plan's RelWithDebInfo recipe. The container's final `build/check` (cache written 2026-11-14 15:48 UTC, just before the CI push) has `CMAKE_BUILD_TYPE=Release`, `CMAKE_C_FLAGS=-O2 -g -UNDEBUG` and `CMAKE_C_FLAGS_RELEASE=-O3 -DNDEBUG`. `ninja -t commands` shows `-O2 -g -UNDEBUG -O3 -DNDEBUG -fsanitize=address,undefined -fno-sanitize-recover=all`. The later `-DNDEBUG` wins, so `NDEBUG` is defined and `-O3` applies. A preprocessor probe in the container confirms `#define NDEBUG 1`. The plan's own `fails_when` ("NDEBUG is present") would have rejected this configuration.

Impact is nil on coverage. The tree has no `assert()` calls and no `<assert.h>` include (checked across `core/`, `include/` and `tests/`), so NDEBUG removes no check. Tests use unconditional `CHECK*` macros and `_Static_assert`. ASan and UBSan were active and non-recoverable. The full 271-test hosted run on GCC 13.3 (Debug, sanitizers, no NDEBUG) at the exact source independently covers the GNU-compiler sanitizer gap. Suggested fix: correct the wording in 07-QUALIFICATION (state "Release, -O3 -DNDEBUG, ASan/UBSan, no assert() in tree"), or rerun the focused GNU groups once with the literal `RelWithDebInfo` recipe in the background.

**W2. CI duplicate-work and critical-path inspection is not recorded.** AGENTS.md and Plan 04 ask for an inspection of the slowest critical-path jobs, duplicated work and low-risk improvements after each CI run. 07-QUALIFICATION records stage timings (CTest 206s, artifacts, history 50s, total 277s) but no conclusion, and `docs/performance.md` was not touched in Phase 7. My reading of the second hosted run's log (not a project record) shows total 186s: pins 2s, cc65 8s, ShellCheck 4s, build + CTest 133s, artifacts 2s, history 37s. The slowest control tests are `suite.math.controls` (about 17s) and `suzy.coarse_deadline` (about 8s). I saw no duplicated work worth changing; the 277s vs 186s difference between the two runs looks like runner variance. A one-paragraph addendum to 07-QUALIFICATION would close this.

**W3. Minor documentation drift (informational).**
- The "Early integration record" that 07-01 added to `docs/suzy-math.md` was later removed when the doc was rewritten. The facts remain in 07-01-SUMMARY and git history (`a3938ef`).
- The header comment in `tests/golden/skeleton.digest` still describes the Phase 6 `guest-state.v3` change and does not mention v4/Phase 7. The digest value itself is correct.
- `docs/suzy-math.md` still says "No schema or digest input field changed in this plan", which is Plan 02 phrasing.

**Bookkeeping for the orchestrator at phase close (not gaps):**
- `.planning/REQUIREMENTS.md` SMR-01..04 are checked `[x]`, but the traceability table (rows 271-274) still says "Pending".
- `.planning/ROADMAP.md` still shows Phase 7 as `[ ]` in the phase list and "4/4 | Planning" in the progress table.

### Gaps Summary

No gaps. All four roadmap success criteria and all 16 plan-level truths are met in the code and by tests I ran. The ASVS1 security audit shows 17/17 threats closed, and I independently reproduced the one high-severity defect it found (T-07-03) and confirmed that its repair and regression test are effective. SUZ-02 and EVD-02 remain open, as policy requires, and Phase 7 neither claims nor closes them. W1 and W2 are record-keeping corrections and do not reduce delivered coverage.

---

_Verified: 2026-11-14T16:08:20Z_
_Verifier: Claude (gsd-verifier)_

## Post-verification doc corrections

After this report, a docs-only commit corrected W1-W3 (QUALIFICATION GNU flags, CI efficiency review, suzy-math.md and skeleton.digest comments). No code or digest value changed. det/docs/suzy groups (22 tests) passed, and `covered_digest` was recomputed with `verification.fingerprint` over the same covered files.
