# Content ladder compatibility sweep

This note records the counts-only content-ladder sweep from Phase 20 and the
cc65 V2.19 compatibility probe that stands beside it: the pinned source, the
toolchain build result, and the named blocker that stands in place of a V2.19
fixture identity. The sweep is the diagnostic that names the largest
first-fault group; it publishes aliases, per-rung counts and first-fault classes
only, never content bytes, frame hashes or absolute paths.

## Counts

Dated 2026-12-21. Full six-title sweep, run three times on the same built
titles.

### Sweep configuration

- Ladder order, evaluated in turn: `refused(reason) > admitted > video >
  changing > audio > responds > sustained > playable`. `sustained` and
  `playable` are `skip automated` in every automated run.
- Total wall-clock budget: 15 minutes, with a 120 s per-title timeout. The
  measured full run is 53 s (build phase 7 s, about 46 s of title runs); the
  compat workflow records the same-class run at 54 s (7 s of builds and 47 s of
  title runs). Both are well inside the budget.
- Each title runs in its own process with a fresh temporary save directory.
- The V2.19 toolchain and fixture build remain a named blocker (see
  `## Named blockers`); `shim_cart_v219` is printed as
  `refused(build-blocker)` with `startup_tier=none` and counts as a refused
  title, not as a run.

### Per-title results

| alias | startup_tier | first_fault |
|-------|--------------|-------------|
| `rock_blaster` | `shim` | `none` |
| `jump_quest` | `shim` | `none` |
| `nova_defense` | `shim` | `responds` |
| `first` | `a` | `video` |
| `av_probe` | `a` | `video` |
| `shim_cart_v219` | `none` | `build-blocker` |

### Per-rung counts

```
LADDER-COUNTS refused=1 admitted=5 video=3 changing=3 audio=4 responds=3 sustained=skip playable=skip
```

The counters cover all six selected titles, including the synthesized
`refused(build-blocker)` line for `shim_cart_v219`, so the aggregate agrees with
the per-title lines. `first` skips `audio` because its manifest declares
`audio = no`.

### Idempotency

Three full runs produced the same six `LADDER` lines and the same
`LADDER-COUNTS` line. No difference is recorded as a finding.

### Largest first-fault group

The largest first-fault group is `video`, with two titles: `first` and
`av_probe`. Both are the BLL diagnostic controls, and their `video:no` is an
**expected control stop, not an emulator first fault**: neither control
requests a frame stop, so the sweep observes no frame and the `video` rung
cannot be credited. `av_probe` still reaches `audio:yes` and `responds:yes`,
which confirms the run itself progressed; `first` is a boot-only control that
stops after its bounded RAM checks. This is a fixture property.

Among the real game titles the largest first-fault group is `responds`, with one
title (`nova_defense`). It reaches `admitted`, `video`, `changing` and `audio`
but does not differ from its no-input control under the shared generic input
script. That script is shared test input, not an emulator branch; changing it to
suit one title would be tuning, which the phase's locked decisions forbid.

### First-fault fix attempt

Not attempted. The largest group is an expected control stop (a fixture
property), so no emulator fix is needed and Task 2 is skipped per the plan. The
V2.19 build blocker is already named below.

## Limits

- `sustained` and `playable` are always `skip` in automated runs; the sweep makes
  no claim about either rung.
- The report is counts-only: per-rung counts, first-fault classes and aliases
  only, with no content bytes, frame hashes, absolute paths or private names.
- The sweep observes this project's own core for repeatability; it is not a
  hardware-accuracy claim and not a per-title ledger.
- The V2.19 fixture could not be built. Its row is a named blocker, not a
  measured result, and no V2.19 boot is claimed.

## V2.19 pin

The compat lane fetches cc65 V2.19 from the commit-pinned archive
`555282497c3ecf8b313d87d5973093af19c35bd5` (archive SHA-256
`62c77f00ef4141153a0ddecef06ca086c11c68f14d022beadeaf353d1d833ff1`) and
verifies the archive before unpacking. `make bin` and `make lib TARGETS=lynx`
both completed on this host.

## Named blockers

- **Fixture build (`cl65`)** — 2026-12-21, Darwin arm64. The V2.19
  `cl65 -t lynx` link fails for any Lynx program with `Unresolved external
  '__LOWCODE_SIZE__' referenced in: lynx/defdir.s(24)`. The failing stage is
  recorded as `shim-cart-v219: BLOCKER build cl65` in
  `build/toolchain/shim-cart-v219.build-blocker`, with the exact command, the
  exit status and the last 20 output lines. The V2.19 runtime's `defdir.s`
  imports `__LOWCODE_SIZE__`, which the V2.19 linker does not define when the
  optional `LOWCODE` segment is absent; the pinned newer cc65 rewrote that file
  to use `__BSS_LOAD__ - __STARTUP_LOAD__`. A minimal project-authored program
  fails identically, so this is a toolchain limitation, not a fixture defect.

This probe records that no V2.19 support is claimed. No V2.19 fixture manifest
exists; the signature acceptance proven in Plan 01 remains the only V2.19
evidence.
