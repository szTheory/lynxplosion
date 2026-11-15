# Milestones

## v1 Deterministic Lynx Core Checkpoint (Shipped: 2026-11-15)

**Phases completed:** 8 phases, 76 plans, 123 tasks

**Key accomplishments:**
- One command (scripts/check.sh) builds a sanitized C17 core, runs an exact-inventory test of a machine created in caller memory through the public C API, and the same command is green on ubuntu-24.04 in GitHub Actions.
- The core now computes the SHA-256 of loaded content (vector-proven FIPS 180-4 unit adapted from muhtari) and reports it with profile, RAM policy and seed through `lynx_get_identity`, and every build carries a configure-time, path-free build identity string through `lynx_build_id`.
- `lynx-run` drives the public API and writes a text-only bundle (run.manifest, three hex observation dumps, byte-sorted digests.txt); two fresh processes agree byte for byte, every printed digest is labelled "repeatability (R), not accuracy", and the CLI contract including the fixed-0x00 default is pinned by tests.
- A test that is missing, extra, duplicated, failed, or skipped without a declared reason can no longer leave `scripts/check.sh` green: the registered set must equal `fast.txt` at configure time, the executed set must equal it in the JUnit file, and 25 built-fault cases (plus the no-skip fixture control) prove each rule fires with the exact exit code and message.
- `lynx_reset` plus six contract tests that prove every host-API refusal and every inspect call by a whole-buffer `memcmp` of the caller-owned instance, with bounded-advance boundaries and SplitMix64 power-on checked against an independent reference.
- Versioned `LYNXSNAP` snapshots (identity header plus SHA-256-protected payload) with a ten-step validate-then-apply restore, proven by whole-buffer `memcmp` across every header byte, sampled payload bytes, wrong lengths and versions, mismatched identities and valid-hash bad values.
- The fixed-workload observation digest is committed as a cross-compiler golden (4e63d100...b251d, equal on Apple clang and on Linux gcc), two instances in one process produce byte-identical whole bundles, sensitivity controls show the digest reacts to seed, content, budget and single register, time and RAM bits, and `scripts/validate-kv.sh` strictly validates run manifests with 18 built controls.
- The check command now fetches cc65 and lynx-tests by commit-SHA archive URL, verifies each SHA-256 before unpacking, records a per-file SHA-256 list of every verified archive (4288 and 75 files) for the plan 01-11 rights scan, and a no-network scan with built controls keeps every test offline.
- Every fixture now has a validated manifest (identity, source, licence, allowed use), and check.sh builds the pinned cc65 in two sequential make runs, prints tool hashes and a 594-byte linked probe whose SHA-256 CTest compares with its manifest, and records every file the build added so the plan 01-11 rights scan can accept them.
- The check now fails closed on firmware-like binaries (exact-512-byte rule in every zone, manifest, pin-list and toolchain-magic rules per the amended CONTEXT) and on home paths, non-noreply emails, credential-shaped tokens and non-noreply commit identities, each rule proven by seeded controls that fail and then pass once the seed is removed.
- O8 and the public-repository decision are recorded, the README links the policy and claim documents, and the whole gate (55 tests, cc65 build, probe, artifacts and history scans) is green on the public ubuntu-24.04 runner in 29 s of job time after a ctest-parallelism change.
- A pure, cycle-stepped 65C02-class core whose every access is a posted request, two profile tables from one X-macro file (they differ in exactly the 32 bit-op opcodes), proven white-box on a flat test bus with 64 hand-authored per-cycle lists, interrupt/BRK/reset sequences and a 47,725-state validity sweep.
- `validate-kv.sh` gains `--startup-tiers` (default `A`); fixture manifests and claims accept `none` for software-model vectors, run manifests still accept only `A`, each direction proven by a seeded control; the exposure record lists every Phase 2 research source and states no emulator source was opened.
- `scripts/vectors-full.sh pin sample` downloads the 512 pinned SingleStepTests files over https, verifies them, and reproduces two committed 16,384-vector sample containers plus the 512-row pin record and the upstream MIT LICENSE; `sh scripts/check.sh` passes with the data, manifests and provenance notice and no scan rule touched.
- All 8,128 asserted synertek vectors pass under lynx1, all 8,128 rockwell vectors under lynx2 and 7,104 synertek vectors under none (with the 32 bit-op opcodes proven undefined), each against an exact committed inventory, with no CPU change needed.
- The vector gates now fail in the failing direction: lynx2 data under lynx1 and lynx1 data under lynx2 each fail on exactly the 32 `$x7/$xF` bit-operation opcodes, and the full network lane (`scripts/vectors-full.sh run`) is written and statically checked but not run.
- The CPU now passes 99 (lynx2) and 78 (lynx1) authored scenarios, every one tagged with its source and an unverified flag: CLI latency and the lynx-tests Test 8 shape are the only interrupt claims tagged as hardware-informed, and both new controls fail for the intended reason. No CPU defect was exposed; `core/cpu.c` is unchanged.
- Two project-authored programs, a terminating one with a cited hand-derived trace (consumed 525 ticks, stop undefined at PC $021B) and a never-ending seeded-RAM loop (255 ticks per iteration after a 70-tick prelude), now assemble from committed ca65 source with the pinned cc65 on every check and must equal their committed hex byte for byte.
- Bounded binary BS93 runner loading with core-owned startup metadata and complete-object ownership/refusal tests
- Normal API and runner paths now use strict BLL, while CPU-vector tests retain a private flat-bus machine-loop path with distinct identity.
- A single MAPCTL decoder now routes CPU accesses and mapped peeks, with atomic refusal for unsupported ranges and host-only latch observation.
- Exact inventory controls now exercise MAPCTL and unavailable-target behavior, while a one-shot CPU write watch returns after committed execution at grant+1.
- Snapshot restore now clears host watch state only after guest-state validation, and permanent controls show watched, segmented and restored runs retain identical guest results.
- A source-built tier-A BS93 diagnostic now reports a bounded, symbol-labelled result that an independent public-API harness checks through faults and continuation paths.
- The pinned CPU and timer assembly now builds and loads through the public BS93 path, with the exact first timer-register refusal observable and rights-bound test artifacts.
- An instance-owned eight-counter timer bank now advances on the machine tick scheduler, with a real timer-0 guest trace and explicit phase, tie-order, and evidence limits.
- Guest-written CTLB controls now drive a bounded, source-labeled timer borrow/link model with explicit refusals for unavailable inputs.
- Timer IRQ and scheduler tests capture exact pending, POLL, timer-prefix, watch-return and arithmetic behavior without claiming hardware timing accuracy.
- The private bus-hold seam preserves real CPU requests while timers advance, reports only actual priced-cycle delay, and keeps unsupported FD91 sleep behavior explicit.
- Format 4 restores active timer and held-request state with reachable validation, and coarse, sliced, watched, and restored runs agree at common ticks.
- The pinned CPU source oracle now drives a completed public-API cpu/lynx1 run, with fail-closed source, oracle, symbol, and guest-time controls.
- The pinned CPU suite records both explicit CPU profiles from fresh zeroed and seeded memory, with independently matched guest probes, source tuples, and bounded completion evidence.
- The pinned timer guest now produces identity-bound Lynx1/Lynx2 observations, an independent 64-phase count proof, and fail-closed controls around the one D-10 source mismatch.
- CPU and timer suites now prove held no-run refusal, actual guest completion faults, and identity-checked captured-record controls for both profiles.
- Five isolated timer, scheduler and IRQ mutants now fail their exact independent API assertions while clean timer/CPU observations preserve the approved D-10 boundary.
- The reviewed timer observation/control slice passed both local platforms and exact-head CI while retaining the strict index-14 mismatch for Phase 5.
- A source-built guest now produces timer-bounded raw frames through the public C API and visibly changes a pen at the recorded A-input tick.
- Timer-driven raw frames now honor guest cadence, omit incomplete DMA rows and expose aligned normal-mode geometry with per-row palette observations.
- Full-capacity transactional frame/input checks with stop ordering and reset/load capture isolation.
- Every logical input level now has independent all-mask guest-read coverage, and replay edges are pinned to the actual CPU bus grant tick.
- Reachable format 5 states restore atomically, and versioned guest digests preserve input-aware raw frame observations across sliced, watched and restored execution.
- A bounded canonical timeline now drives exact-tick input edges, and an independent consumer verifies the original guest’s input-responsive raw frames and rendered artifacts across sequential and interleaved runs.
- Replay now rejects aliased or hostile host paths before side effects, publishes frames from an invocation-owned complete bundle, and distinguishes guest progress/input response failures from malformed results and rendered-color faults.
- Eight copied-source DMA, palette, input-map, handedness, and sample-tick faults now fail only at their named guest-semantic assertions.
- The pinned page-mode suite now builds from unchanged source and records the precise pre-test SERCTL blocker for both profiles without claiming results or agreement.
- Two-profile VIDEO_POLICY1 timer observations preserve the strict 0F/0D mismatch while controls reject any second mismatch or inherited D-10 exception.
- The reviewed raw-video and input slice passed final macOS, independent Ubuntu, and exact-head hosted qualification with its declared skips and timer mismatches preserved.
- An original A-edge tracer now produces changed raw video and non-silent stereo PCM through public caller-owned spans, with format-6 snapshot and digest coverage.
- Pinned audio/audio2 guests now build from unchanged MIT assembly, and an opt-in source oracle emits all 36 expected rows without changing the CPU/timer default.
- Four-channel audio arithmetic and all stereo routes now have exact authored tests, including portable signed-volume decoding and side-effect-free mapped inspection.
- A lossless T1→T3→T5→T7→A0→A1→A2→A3→T1 ring now preserves deferred pulse debt through snapshots, with deterministic 400-tick sampling and event ordering.
- Full-span A/V validation, ordered capacity stops, and exact retry with caller-owned buffers
- Format-7 audio snapshots now reject unreachable state before apply, and the source-built A/V guest has stream-by-stream continuation coverage across execution and restore paths.
- The public `av-replay` consumer now records and restores complete input, progress, frame, audio-event, and PCM streams with independent bundle validation.
- Fresh audio and audio2 source observations now retain all 18 rows on both profiles, with named controls guarding the public-suite inventory.
- Ten private mutations now prove that the audio regressions detect channel, stereo, cadence, and restored-phase defects.
- Five identical A/V workload runs now report public API throughput separately from frame encoding, stream assembly, and publication.
- A public mapped unsigned multiply now completes on guest time, survives a busy snapshot, and contributes canonical state to format 8 and digest v4.
- Signed, accumulated and divide register behavior now has independent mapped vectors, deadline boundaries, atomic snapshot checks and four semantic fault controls.
- Pinned math and memio now complete on both profiles with whole raw captures, strict source agreement and independent adversarial evidence.
- The Suzy math and register-mirror software scope is independently reviewed, security-audited (SECURED, 17/17 threats closed) and qualified at exact source `3b50de6`, with strict timing results and all physical, rights and release stops unchanged.
- A busy Suzy math write is now held to the operation deadline by one derived, guarded `cpu_tick = suzy_tick;` (no state, ABI, snapshot or digest change) and proven by a 28-address `suzy.busy_wait` row, a `suzy.fault.wait` mutation control and a slicing/snapshot/IRQ/AV/reset determinism matrix.
- The header and `docs/suzy-math.md` now carry the math write wait as an unverified software scheduling policy with the Epyx evidence limits and the terminal headroom case, W2 to W6 and W8 drift is closed across six older documents and the integration record, and a registered `docs.suzy_drift` gate with a three-fault self-test keeps the golden, the retired phrases and the header needle from drifting back.
- The status-poll guest is proven slicing-independent with an exact divide status-read tie observed through the real scheduler, three fresh-context reviews closed with batched repairs, and `29ee2a6` passes the native canonical gate, the owning GNU groups and hosted CI as a software-only result with no hardware claim.

**Closeout type:** override_closeout (explicit owner instruction to close out, 2026-11-15)

**Known gaps:**
- EVD-02 (strict timer row 14 agreement) is unmet: legacy `0C` and video-policy-1 `0F` against source `0D`. Carried forward as ROADMAP backlog 999.1. This is not an accuracy waiver; the physical track is parked and no oracle change or tuning was made.
- Deferred, outside the 58 milestone rows: SUZ-02 whole-suite math/memio obligation; two page-mode SERCTL missing observations.

**Known verification overrides:** Phases 1-7 read `stale` in the SDK projection because later shared-core changes moved their source fingerprints; their verdicts are preserved as evidence at their recorded sources and current regression plus the 2026-11-15 integration delta cover current behaviour (see `.planning/AUTONOMY.md`). 4 open debug/quick-task items (all EVD-02 timer investigation) acknowledged, 0 carried from a prior close.

**Evidence at close:** 57 of 58 requirements satisfied, 8/8 phases verified, integration delta clean at HEAD (115/115 focused tests plus 32/32 flow tests), Nyquist compliant on all phases, 0 open security threats. Audit: `milestones/v1-MILESTONE-AUDIT.md`.

**Release:** none. This milestone number is not a software version; no tag, publication or licence decision exists (owner gates O5, O10).

---
