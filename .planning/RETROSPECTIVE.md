# Project Retrospective

*A living document updated after each milestone. Lessons feed forward into future planning.*

## Milestone: v1 — Deterministic Lynx Core Checkpoint

**Shipped:** 2026-11-15 (closed with one known gap, EVD-02)
**Phases:** 8 (1-7 and inserted 07.1) | **Plans:** 76 | **Tasks:** 123 | **Commits:** 511 over 2026-11-09 to 2026-11-15 | **Sessions:** not recorded

### What Was Built
- A deterministic C17 core behind a public C ABI: CPU profiles as data, MAPCTL memory map, timers/IRQ, display/raw video/input, four-channel audio, Suzy math, snapshot format 8, digest domain v4.
- An independent public-API consumer, pinned public suites read from guest RAM, and one local check command (`scripts/check.sh`, 275 tests) shared with CI.
- Rights, hygiene and exact-inventory gates with named-fault negative controls.

### What Worked
- Exact test inventories plus seeded negative controls made "skipped or missing" visible and stopped silent green runs.
- Independent fresh-context review passes found real defects late (Phase 07.1: three review rounds, three warnings repaired, one plan assumption proved impossible and replaced by a divide tie).
- Writing the milestone audit as a dated record, then refreshing it per phase, kept the open gap (EVD-02) honest instead of letting it fade.
- Automating judgment-tier verification (wording lint plus full read) removed the last human UAT item in 07.1.

### What Was Inefficient
- EVD-02 consumed a long investigation (focused bus accounting, snapshot repair, no-equipment evidence) without closing; the real blocker was missing hardware or documentation from the start.
- Review and qualification loops re-ran the ~330 s full native check several times; hygiene self-test timeouts under host load cost a retry with no established cause.
- Orphaned long-running test processes (about 36 hours at 99% CPU) went unnoticed across sessions.
- SDK projection marks earlier phases `stale` after later shared-core changes, so milestone readiness needs a manual override each time.

### Patterns Established
- Hash-bound exact-source qualification (native, GNU container, hosted CI) recorded per phase.
- Unverified software policies are labelled as such in header, docs and qualification; shared-core determinism is never presented as hardware accuracy.
- A drift gate (`docs.suzy_drift`) for facts that went stale between phases.
- Public docs link into `.planning/phases/`, so milestone close keeps phase directories in place (`--no-archive-phases`).

### Key Lessons
1. When a requirement needs evidence that does not exist (hardware, fuller bus documentation), park it early with a named next-evidence path; do not keep investigating by tuning.
2. Verify against the live scheduler, not only the model: an exact-tie test the plan called feasible was impossible for a multiply guest, and only a divide guest tied.
3. Treat a stalled-progress path (livelock) as a distinct failure class and pin it with a mutation control that reproduces it when the guard line is removed.
4. Run cheap consistency checks before the long suite; check for stray background processes at phase start and close.
5. Close the milestone with an explicit known-gap record and carry-forward, not a waiver and not an indefinitely open milestone.

### Cost Observations
- Model mix: not recorded
- Sessions: not recorded
- Notable: full native check about 330 s; hosted CI about 4 minutes.

---

## Cross-Milestone Trends

### Process Evolution

| Milestone | Sessions | Phases | Key Change |
|-----------|----------|--------|------------|
| v1 | n/a | 8 | Established evidence-first workflow: exact inventories, negative controls, independent review, hash-bound qualification |

### Cumulative Quality

| Milestone | Tests | Coverage | Zero-Dep Additions |
|-----------|-------|----------|-------------------|
| v1 | 275 (2 declared skips) | not measured | n/a |

### Top Lessons (Verified Across Milestones)

1. Not yet verified across milestones; v1 is the first.
