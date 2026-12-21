# Lynxplosion

Lynxplosion is an Atari Lynx emulator core in early development. The current
software checkpoint includes explicit CPU profiles, the CPU memory map,
direct-load startup tier A, timers, raw video, logical input and four-channel
digital stereo audio. A public-only consumer replays an original source-built
homebrew against recorded guest-tick input and writes separate frames, PCM,
channel events and WAV output. These deterministic software observations do
not qualify physical Lynx behavior.

## Current scope and claims

- `startup=A` means direct RAM load from the project's measured BS93/BLL
  subset. It is not BIOS or cartridge boot evidence.
- `startup=shim` is the project-authored 512-byte shim for cc65 `.lnx` images,
  labelled `cc65-stage1-substitute`. It accepts a two-entry signature table: the
  pinned cc65 stage-1 signature and the cc65 V2.19 stage-1 signature. It is a
  signature-based stage-1 substitute, not a boot-ROM boot; see
  [shim boot](docs/shim-boot.md). The cc65 V2.19 toolchain cannot yet link a Lynx
  program, so no V2.19 boot is claimed; see
  [compat sweep](docs/compat-sweep.md) for the named blocker.
- `none` is the default CPU profile. `lynx1` and `lynx2` are explicit
  profiles, and every claim names the profile used to collect its evidence.
- The pinned headless CPU suite has complete 18-byte software observations for
  both explicit profiles. The timer guest also completes for both profiles,
  with 15 of 16 source comparisons agreed and the owner-approved D-10 row still
  pending (`0c` observed, unchanged source `0d`). The strict timer comparison
  continues to fail on that row; these software results do not qualify hardware
  profiles. See [suite evidence](docs/public-suites.md).
- The sourced MAPCTL decoder selects RAM behind the Suzy, Mikey, ROM and vector
  windows. Missing ROM and unimplemented device routes refuse explicitly; the
  implemented Suzy math registers are described in
  [docs/suzy-math.md](docs/suzy-math.md). Remaining device behavior and flat
  five-tick timing are provisional.
- The diagnostic consumer emits an unscaled 8x8 P3 `SNAPSHOT` using a
  diagnostic-owned palette and an 800-sample silence WAV labelled as
  placeholder audio. These are not a video frame, hardware scanout or real
  audio output. The separate A/V replay mode captures the input-responsive
  homebrew's non-silent audio and full frames; see [A/V replay](docs/av-replay.md).
- The Phase 5 consumer records packed 4-bpp pens, one raw palette snapshot per
  visible line, guest line ticks, and rendered PPM output as separate evidence.
  Its input timeline is a canonical file of logical masks applied at exact
  guest ticks and sampled by guest CPU reads. The guest fixture, bus timing,
  page-mode behavior, palette boundary, refresh cadence and raster output are
  software policies or observations; none is physical hardware qualification.
- `LEGACY_FLAT5` remains the default timing policy. In its no-DMA, zero-counter
  timer environment, the only pending D-10 row is result index 14 (`0c`
  observed versus unchanged source `0d`). The separate `VIDEO_POLICY1`
  observation reports `0f` versus `0d` at that index and retains a strict
  mismatch with no pending exception. Both environments agree on the other
  15 of 16 timer rows. The hardware timing discrepancy remains open. See the [timer
  revisit](docs/timer-video-revisit.md).
- The pinned page-mode source and oracle build are recorded, and both exact
  profile observations execute under `VIDEO_POLICY2` with UART enabled and
  display DMA disabled, recording six result bytes per profile. Both reach the
  completion watch (Lynx I with five source matches, Lynx II with six); the
  Lynx I NOP-on byte remains a software-model disagreement. These observations
  are software timing evidence, not source agreement or profile qualification.
  See [page-mode observations](docs/page-mode-observations.md) and
  [suite evidence](docs/public-suites.md).
- Four digital channels expose integer stereo PCM at a fixed 400-guest-tick
  sample interval and tick-stamped channel events. LFSR, integration, reload,
  links, stereo routes and continuation have automated controls; audio/audio2
  source observations are recorded for both explicit profiles. The digital
  policy and source agreement do not establish analog or hardware accuracy.
- Matching digests across runs or compilers establish repeatability only. They
  do not establish hardware accuracy.

## Rights

Project-owned work is licensed under [Apache-2.0](LICENSE). Third-party
material retains its original licences. See the [provenance and notices](docs/provenance.md).
Contributions require documented permission for any firmware or game content.

## Documents

- [Steam Deck libretro preview](docs/deck-preview.md)
- [Memory map, direct-load startup and consumer demo](docs/memory-startup.md)
- [Shim boot](docs/shim-boot.md)
- [Clean-room policy](docs/policy/clean-room.md) (draft, pending owner
  decision O6)
- [Exposure record](docs/policy/exposure-record.md)
- [Provenance notice](docs/provenance.md)
- [CPU profiles](docs/cpu-profiles.md)
- [Raw video and input](docs/video-input.md)
- [Bus and video software policies](docs/bus-video-policy.md)
- [Input replay](docs/input-replay.md)
- [Video snapshot state](docs/snapshot-video.md)
- [Digital audio policy](docs/audio.md)
- [Public A/V replay and output bundle](docs/av-replay.md)
- [Audio snapshot state](docs/snapshot-audio.md)
- [Audio fault evidence](docs/audio-faults.md)
- [Named workload and separate CI costs](docs/performance.md)
- [Video and input fault evidence](docs/video-faults.md)
- [Claim template](docs/claims/claim.template)

A claim is bound to the exact test inventory: it records the SHA-256 of
`tests/inventory/fast.txt`, and a check fails when the inventory changes
without the claim being regenerated.

## Running the checks

OpenGSD contributors can mount the optional [private planning checkout](docs/private-planning.md).

```sh
sh scripts/check.sh
```

This one command is also what CI runs. It prints tool versions, lints the shell
scripts, then runs `cmake --workflow --preset check` (configure, build with
warnings as errors and sanitizers, test), and reports each step's wall time.

The reviewed audio/playable software checkpoint passed the canonical command
on native macOS, the existing self-contained GNU/Linux clone and hosted CI.
[Qualification evidence](https://github.com/szTheory/lynxplosion/blob/a6d86f5fd73042a9f35e72eb9b44e83891ebbcc7/.planning/phases/06-audio-and-playable-checkpoint/06-QUALIFICATION.md)
records the exact source and environments. The strict timer disagreements
above remain unresolved; these checks do not qualify hardware behavior.

Prerequisites: a C17 compiler, CMake 3.25 or newer, Ninja, shellcheck, make,
curl, git and iconv.

The 3.25 floor is the oldest CMake that supports workflow presets. CI runs a
newer CMake; the floor was verified in a container.
