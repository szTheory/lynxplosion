# Roadmap: Lynxplosion

## Milestones

- ✅ **v1 Deterministic Lynx Core Checkpoint** — Phases 1-7 and 07.1 (shipped 2026-11-15, closed with one known gap: EVD-02, carried forward below)
- 📋 **Next milestone** — not yet discussed; start with `/gsd-new-milestone`

## Phases

<details>
<summary>✅ v1 Deterministic Lynx Core Checkpoint (Phases 1-7, 07.1) — SHIPPED 2026-11-15</summary>

- [x] **Phase 1: Evidence Harness and Walking Skeleton** - One check command, pinned and manifested fixtures, fail-closed rights and core-boundary checks, and a repeatable skeleton machine behind the host API (completed 2026-11-09)
- [x] **Phase 2: CPU Profiles and Per-Opcode Vectors** - 65C02-class CPU with Lynx I and Lynx II profiles as data, tick-stamped bus cycles, proven by pinned vectors (completed 2026-11-10)
- [x] **Phase 3: Memory Map, Direct-Load Startup and First Diagnostic** - MAPCTL memory map, startup tier A, original diagnostic reporting through a RAM result block, first labelled snapshot via an independent consumer (completed 2026-11-10)
- [x] **Phase 4: Timers, Interrupts and First Public Suites** - Master-tick scheduler, Mikey timer bank, IRQ and minimal sleep; `timers` and `cpu` suites read from guest RAM with controls (completed 2026-11-11)
- [x] **Phase 5: Display, Raw Video and Input** - Timer-driven frames, display DMA, per-line palette, raw video and logical input; live input-responsive homebrew frame (completed 2026-11-12)
- [x] **Phase 6: Audio and Playable Checkpoint** - Four audio channels and integer PCM; homebrew with sound; v1 suite inventory and throughput baseline (completed 2026-11-13)
- [x] **Phase 7: Suzy Math and Register Mirrors** (completed 2026-11-14)
- [x] **Phase 07.1: Close W1: busy Suzy register write policy, plus integration doc drift** (completed 2026-11-15)

Archives: [roadmap](milestones/v1-ROADMAP.md), [requirements](milestones/v1-REQUIREMENTS.md), [milestone audit](milestones/v1-MILESTONE-AUDIT.md), [integration report](milestones/v1-INTEGRATION.md). Phase directories stay in `.planning/phases/` on purpose: public docs and `docs/policy/exposure-record.md` link to their evidence. Closed 57 of 58 requirements; EVD-02 is the known gap. GSD milestone `v1` is not a software release version and assigns no tag or publication authority.

</details>

## Owner boundaries (still in force)

**Owner boundaries this roadmap keeps (O-numbers are defined under "Owner decisions pending" in `milestones/v1-REQUIREMENTS.md`):**
- No Lynx I or Lynx II baseline is adopted (O1 open). Both CPU profiles exist
  as data. Suite results are recorded per selected profile. No suite-pass claim
  is made for any profile until O1 is decided.
- The implementation language, build and API are not locked (O8 open). C17
  with CMake, Ninja, CTest and a C ABI is the research default only.
- Not scheduled in v1: BIOS or owner firmware (O3), HLE decrypt or "free" boot
  ROM (O4), project boot ROM or shim (O2), `.lnx` cartridge boot, publication
  or release (O10), physical hardware (O11). Every v1 run is `startup=A`
  (direct RAM load) and is never boot, cartridge or loader evidence.

## Release status

Pending. No software release version, tag or publication exists. Gates: project licence (O5), publication/release route (O10), rights review of fixtures and any firmware, and owner authority. Owner: repository owner. Next action: owner decides licence and release route; then target a release from the exact tested commit with its qualification record.

## Later Milestones (unscheduled)

These come from the v2 list in `milestones/v1-REQUIREMENTS.md`. They are listed so the roadmap stays
rolling, but they are not scheduled, numbered or committed. Each returns
through a later milestone discussion with its own evidence plan and owner
gates.

- **UART / ComLynx**: single-console UART (`uart`, `uart2`, `uart3`); multi-instance link (O12). `uart4` needs physical hardware (O11).
- **Suzy**: bus-master state machine (`sdoneack`), math unit and register mirrors (`math`, `memio`), sprite painter (`sprites3`), sprite timing (`sprites1`, `sprites2`, `sprites4`, `sprites5`; O7 for the `sprites2` literal).
- **Cartridge and `.lnx` boot**: port-level address and data components, strict `.lnx` parser with content identity, cartridge boot via a project-authored shim (O2; O3 and O4 remain owner-gated).
- **EEPROM and persistence**: 93Cx6 as explicit configuration, with host-owned persistence keyed by content plus hardware identity.
- **Host integration / LibFuturo**: installed independent consumer; LibFuturo adapter after a real consumer round-trips (O9); trace ring, breakpoints and status API.
- **Second model**: qualification of whichever of Lynx I or II is not the baseline, with its own inventory (O13).
- **CI and performance**: CI lane expansion only after a distinct failure class is shown; optimisation of a measured bottleneck with digests held constant.

## Backlog

### Phase 999.1: Carry-forward — EVD-02 strict timer row 14 agreement (BACKLOG)

**Goal:** Close global EVD-02: the pinned timer suite agrees with its unchanged source expectation at offset 14 under the recorded timing policies, or the disagreement is explained by source-supported hardware evidence.
**Source:** v1 milestone audit (`milestones/v1-MILESTONE-AUDIT.md`), closed 2026-11-15 as a known gap, not a waiver.
**State:** Strict row 14 reads legacy `0C` and video-policy-1 `0F` against source `0D`; the other 15 timer rows agree. The focused bus investigation repaired a CPU/video/refresh grant overlap but strict counts still read 12/15 against 13.
**Constraints:** Do not change the oracle, add an exception or tune to `0D` without source-supported behavioural evidence. The physical track is parked (owner has no identified equipment); this is not an accuracy waiver, hardware approval or purchasing authority.
**Next evidence:** fuller independent bus documentation or a hardware observation; see `debug/evidence/timer-next-evidence-protocol.md`, `debug/evidence/timer-no-equipment-evidence.md` and the [approval packet](quick/261113-h5w-prepare-a-source-built-timer-hardware-ev/APPROVAL-PACKET.md).
**Also carried:** SUZ-02 (whole-suite math/memio obligation) and the two page-mode SERCTL missing observations stay deferred, as stated in the v1 audit.
