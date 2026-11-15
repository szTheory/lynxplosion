---
milestone: "1"
audited: "2026-11-15T13:40:00+00:00"
status: gaps_found
scores:
  requirements: "57/58"
  phases: "8/8"
  integration: "7/7"
  flows: "7/7"
gaps:
  requirements:
    - id: EVD-02
      status: unsatisfied
      phase: "4 and 5; global v1 obligation"
      verification_status: gaps_found
      evidence: "Strict timer row14 remains legacy0C/source0D and video-policy1 0F/source0D; current controls preserve the disagreement."
      claimed_by_plans:
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-01-PLAN.md"
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-07-PLAN.md"
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-08-PLAN.md"
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-09-PLAN.md"
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-10-PLAN.md"
        - ".planning/phases/04-timers-interrupts-and-first-public-suites/04-12-PLAN.md"
        - ".planning/phases/05-display-raw-video-and-input/05-10-PLAN.md"
        - ".planning/phases/05-display-raw-video-and-input/05-11-PLAN.md"
        - ".planning/phases/05-display-raw-video-and-input/05-12-PLAN.md"
      completed_by_plans:
  integration: []   # no blocking wiring gap; Phase 7 warnings W1-W8 were closed or annotated by Phase 07.1 (re-audited 2026-11-15)
  flows: []
nyquist:
  compliant_phases: ["01", "02", "03", "04", "05", "06", "07", "07.1"]
  partial_phases: []
  not_validated_phases: []
  missing_phases: []
  overall: compliant
tech_debt:
  - phase: "02"
    items:
      - "Full-vector transfer post-size bound, pin-record overwrite guard and temporary-directory signal cleanup remain nonblocking hardening work."
      - "Sample parser final-object leniency is hash-bound; long-checkout-path control fragility has historical evidence but no new reproduction here."
  - phase: "07"
    items:
      - "W1-W8 (Phase 7 integration warnings) closed or annotated by Phase 07.1; see the 07.1 refresh in the report body. Residual, non-blocking: W6 PERF-01 baseline (build 93959ca) is argued from code and fixture, not re-measured; the consumer labels the terminal math-headroom LYNX_STOP_UNAVAILABLE 'unavailable CPU route' (consumer/main.c:563), which is imprecise; v1-INTEGRATION.md code line citations have drifted."
      - "SUZ-02 (whole-suite math/memio obligation) stays a deferred requirement outside the 58 milestone rows; Phase 7 gives scoped agreement only."
  - phase: "cross-phase"
    items:
      - "SDK milestone projection counts only fresh fingerprints; preserve historical own-source verdicts and use current regression/integration rather than blind hash refreshes."
---

# v1 milestone audit — checkpoint qualified, milestone open

**Refreshed 2026-11-15 for Phase 07.1** (close W1 and integration doc drift).
Phase 07.1 is verified and complete (27/27 truths, UAT passed, 0 open threats).
A fresh integration delta at HEAD (code identical to qualified source 29ee2a6)
finds no blocking wiring gap and all seven end-to-end flows connected: focused
ctest 115/115 plus 32/32 flow tests, snapshot format 8, digest domain v4, the
golden `7cd1222c`, the public ABI and the stop-reason set all unchanged. W1 is
closed by a derived CPU wait on a busy Suzy math-backing write (an unverified
software scheduling policy, not a hardware claim; it replaces the Phase 7 D-13
refusal); W2-W5, W7 are closed (W5 now gated by `docs.suzy_drift`), W8 and W6 are
annotated (W6 argued, not re-measured). Requirements are unchanged at 57 of 58
satisfied. **The milestone status stays `gaps_found` solely because EVD-02 is
unmet**; no other requirement, integration or flow gap is open. Paragraphs below
are retained as the dated record and still describe W1-W8 as open where they
predate this refresh.

**Refreshed 2026-11-14 for Phase 7** (Suzy math and register mirrors, owner-approved
software-only extension). Phase 7 is verified (20/20 must-haves, SMR-01..04
satisfied; native 271/271, GNU 142/142, hosted CI green at the exact source) and
the Phase 7 integration delta shows no blocking wiring gap and all three
specified end-to-end flows complete. The milestone status is unchanged:
`gaps_found`, because EVD-02 is still unmet (57 of 58 rows satisfied).
Warnings W1-W8 from the integration check are recorded under `tech_debt`; W1
needs an owner policy decision. The sections below were written for six phases and
are retained as the dated record.

All six planned software phases and69 plans are executed. The independent
Phase6 verifier passes45/45 truths at its recorded source, and the independent integration audit finds
all six end-to-end flows connected with no new wiring blocker. The reviewed
implementation has native/GNU/hosted canonical qualification at the exact source
recorded inPhase6 qualification. This does **not** satisfy the unchanged full
milestone definition of done: EVD-02 remains open.

The scope is the roadmap's project v1 checkpoint. The SDK has no milestone
version/name marker, so `1` here denotes that existing v1 scope; it assigns no
software release version, tag or publication authority.

## The remaining decision, in plain language

The pinned timer diagnostic produces an interrupt acknowledgment count different from its unchanged
source expectation. The harness runs and observes it correctly, but strict
agreement remains a real failure: row14 is0C under legacy flat5 and0F under
video-policy1 against source0D. Phase4's approved exception closed its
observation/control slice; the Phase5 revisit and Phase6 work did not close the
global comparison requirement. All other15 timer rows agree.

The playable A/V checkpoint is implemented and repeatable, but a complete
public-suite agreement claim is unavailable. EVD-02 stays unchecked/Pending.
The recommended next action is a focused, evidence-led timer investigation,
reusing the existing traces, source pin and controls. Do not change the oracle,
add an exception or tune to0D without source-supported behavioral evidence.

The owner approved the recommended focused investigation on2026-11-13. It found
and repaired a CPU/video/refresh grant overlap; strict counts remain12/15 versus13.
See the [focused investigation](debug/evidence/timer-focused-bus-accounting.md).
The reviewed followup also repairs snapshot acceptance for CPU-delayed work;
its [canonical qualification](debug/evidence/timer-bus-qualification.md) preserves
the unchanged strict failure. A [bounded next evidence proposal](debug/evidence/timer-next-evidence-protocol.md)
is prepared; physical execution needs owner hardware details and explicit approval.
This approval does not accept the unmet comparison as a milestone-scope change.
The milestone remains open automatically; no confirmation is needed
to keep the existing hardware/rights/release stops in place. No new phase,
archive cleanup, tag or release has been started.

Follow-up on2026-11-13: the software study package is implemented, reviewed and
qualified. The owner could not identify available equipment and delegated the
recommendation. Treat equipment as unavailable and park the physical track;
do not keep asking for a model/loader or approval. The bounded
[existing-evidence check](debug/evidence/timer-no-equipment-evidence.md) governs
that route. This removes the stale owner questionnaire, not EVD-02's unmet
comparison or the milestone boundary. No accuracy waiver was requested or given.

## Three-source requirement reconciliation

All54 v1 definitions/traceability rows were cross-checked against canonical phase
VERIFICATION requirement tables and `requirements-completed` from all69 SUMMARY
frontmatters, extracted by the installed SDK. No requirement is orphaned. Shared
consumer/fault requirements are closed only after their final Phase6 evidence;
earlier partial slice verdicts are retained as history. Summary claims alone
never close a requirement; EVD-02 remains unmet despite slice-completion entries.

| Requirement | Assigned phase | Checkbox / traceability | Latest verification | Summary claim | Audit |
|---|---|---|---|---|---|
| FND-01 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-02 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-03 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-04 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-05 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-06 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-07 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-08 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| FND-09 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-01 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-02 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-03 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-04 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-05 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-06 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| API-07 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| API-08 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| DET-01 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| DET-02 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| DET-03 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| DET-04 | Phase 1 | checked / Complete | Phase1: SATISFIED | present | satisfied |
| DET-05 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| CPU-01 | Phase 2 | checked / Complete | Phase2: SATISFIED | present | satisfied |
| CPU-02 | Phase 2 | checked / Complete | Phase2: SATISFIED | present | satisfied |
| CPU-03 | Phase 2 | checked / Complete | Phase2: SATISFIED | present | satisfied |
| CPU-04 | Phase 2 | checked / Complete | Phase2: SATISFIED | present | satisfied |
| CPU-05 | Phase 2 | checked / Complete | Phase2: SATISFIED | present | satisfied |
| MEM-01 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| MEM-02 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| MEM-03 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| MEM-04 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| TIM-01 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| TIM-02 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| TIM-03 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| TIM-04 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| VID-01 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| VID-02 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| VID-03 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| VID-04 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| VID-05 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| INP-01 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| AUD-01 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| AUD-02 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| EVD-01 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| EVD-02 | Phases 4 and 5 | unchecked / Pending | Phase5: OPEN globally | missing | unsatisfied |
| EVD-03 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| EVD-04 | Phase 4 | checked / Complete | Phase4: SATISFIED | present | satisfied |
| EVD-05 | Phases 4, 5 and 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| EVD-06 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| HB-01 | Phase 3 | checked / Complete | Phase3: SATISFIED | present | satisfied |
| HB-02 | Phase 5 | checked / Complete | Phase5: SATISFIED | present | satisfied |
| HB-03 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| CON-01 | Phases 3, 5, 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| PERF-01 | Phase 6 | checked / Complete | Phase6: SATISFIED | present | satisfied |
| SMR-01 | Phase 7 | checked / Complete | Phase7: SATISFIED | present | satisfied |
| SMR-02 | Phase 7 | checked / Complete | Phase7: SATISFIED | present | satisfied |
| SMR-03 | Phase 7 | checked / Complete | Phase7: SATISFIED | present | satisfied |
| SMR-04 | Phase 7 | checked / Complete | Phase7: SATISFIED | present | satisfied |

## Phase, integration and coverage evidence

| Phase | Recorded goal verification | Current evidence disposition |
|---|---|---|
| 1 | [5/5 roadmap success criteria verified; 18/18 requirements satisfied](phases/01-evidence-harness-and-walking-skeleton/01-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 2 | [4/4 roadmap success criteria verified (5/5 requirements satisfied)](phases/02-cpu-profiles-and-per-opcode-vectors/02-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 3 | [46/46 must-haves verified](phases/03-memory-map-direct-load-startup-and-first-diagnostic/03-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 4 | [49/49 must-haves verified](phases/04-timers-interrupts-and-first-public-suites/04-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 5 | [44/44 must-haves verified](phases/05-display-raw-video-and-input/05-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 6 | [45/45 must-haves verified](phases/06-audio-and-playable-checkpoint/06-VERIFICATION.md) | Passed at its recorded source; current registered regressions and integration remain qualified. |
| 7 | [20/20 must-haves verified](phases/07-suzy-math-and-register-mirrors/07-VERIFICATION.md) | Passed at exact source 3b50de6 (docs-only changes since); native 271/271, GNU 142/142, hosted CI green; integration delta has no blocking gap. |
| 07.1 | [27/27 must-haves verified](phases/07.1-close-w1-busy-suzy-register-write-policy-plus-integration-do/07.1-VERIFICATION.md) | Passed at exact source 29ee2a6 (records-only changes since); native 275 tests, GNU 51/51 owning-group, hosted CI run 43672749633 green; 7 judgment-tier prohibitions reviewed (automated wording lint plus full read), 0 open threats. Closes W1-W8. |

[Independent integration report](v1-INTEGRATION.md) traces the loader/CPU/bus,
logical input/A/V streams, format7 and in-memory checkpoint, independent bundle
validation/publication, pinned suites/inventory, and separated benchmark timing.
It maps every v1 requirement, with0 broken connections or orphaned audited C APIs.
No HTTP, frontend, live audio, physical device or persisted checkpoint-file
interface is required by this milestone.

All six coverage records use the current validated/compliant schema. Phase4's
legacy `complete` marker was normalized from its already-recorded final25-task
qualification, preserving its historical results and explicitly open global
comparison. Current native/GNU/hosted inventories each account for246 rows:
244 pass, exactly two declared page-mode skips, zero failures. Those two guests
stop at unsupported06→FD8C before results; EVD-06 explicitly permits a visible
blocker. They are missing observations, not suite or hardware passes.

Earlier phase fingerprints became stale as later shared core contracts changed;
SDK milestone-op therefore projects only one fresh phase. That is recorded as a
tooling projection limitation, not six missing implementations. Historical
verdicts/fingerprints are not blindly rewritten. The current Phase6 fingerprint
is fresh, and exact-source canonical regression plus independent integration
provide the current behavior evidence.

## Efficiency and metadata repairs applied

- Reused current research, warm executors and the existing self-contained Linux
  clone; disabled needless pattern mapping and stopped extra process-audit fanout.
- Kept the first complete runnable path ahead of required fault expansion,
  batched repairs and reused current qualification for regression/report prose.
- Removed repeated sensitivity interleaving while preserving complete logical
  inputs, profiles/handedness and every independent frame assertion. The older
  GNU case passed234.34s and timed out240.01s; the revised case passed138.69s
  inside final GNU qualification and12.97s in hosted source CI. These are observed
  harness costs, not controlled core speedups; limits were unchanged.
- Added per-environment artifact preflight after one avoidable363.46s test run
  reached old generated outputs. Only verified owned evidence was moved with
  complete matching inventories; no scanner exemption or unrelated cleanup.
- Repaired four YAML regex-reference quoting errors with exact literal command
  preservation. All69 summaries now parse. Added SDK summary extraction before
  future guarded commits; current Phase6 fingerprint was independently refreshed.
- Kept requirement Status cells machine-readable and details in definition notes;
  inspected per-ID write sets instead of treating a zero tool exit as full success.

Detailed costs, failures and uncertainty remain inPhase6
[qualification](phases/06-audio-and-playable-checkpoint/06-QUALIFICATION.md),
[efficiency review](phases/06-audio-and-playable-checkpoint/06-EFFICIENCY-REVIEW.md),
[lessons](LESSONS.md) and [autonomy defaults](AUTONOMY.md). No new cache,
concurrency setting, dependency or CI matrix was justified by measurement.

## Repository followups

There are no open PRs to triage. The previously recommended Actions full-SHA
policy is enabled. An active main required-check ruleset now binds `check` to
the observed GitHub Actions publisher, with a narrowly scoped audited owner-only
bypass preserving the explicit checked-main workflow. It does not require a new
PR workflow or waive local review and exact-source CI. See[repository policy](REPO-POLICY.md).

## Nonblocking debt and authority

The integration report triages historical NMI/reset-seam, parser, vector
resource/pin-overwrite, cleanup and long-path advisories. The bus timestamp is
now consumed. None exposed a new missing milestone connection; unresolved
hardening remains explicit rather than expanded into unplanned source work.

O1/O5/O6/O9, rights-bearing content, physical qualification, release/new-channel
and shared LibFuturo boundaries remain open. Software repeatability is not
hardware accuracy. This audit accepts no new risk, comparison exception or
milestone gap on the owner's behalf.
