# Provenance and third-party notices

Where code, algorithms and pinned tools in this repository come from, and which
notices that creates. [Apache-2.0](../LICENSE) applies to project-owned work.
Third-party material keeps its original terms. The check `docs.provenance` fails when a code
file whose header says it was adapted from the owner's muhtari project is missing
from the list below.

## Adapted from the owner's muhtari project (MIT)

muhtari is an owner-authored project, licensed MIT, "Copyright (c) 2026 muhtari
contributors". The files below were adapted from it at commit `7fd0386`. Each file
keeps a header line naming the source and the commit. The permission notice of the
MIT licence applies to the adapted parts. [Full MIT notice](licenses/muhtari-MIT.txt).

- `cmake/Tests.cmake`
- `core/sha256.c`
- `core/sha256.h`
- `scripts/fetch-pin.sh`
- `scripts/hygiene.sh` (header names the project and the original script path; adapted, not copied verbatim)
- `tests/check.h`
- `tests/cmake/abi.cmake`
- `tests/cmake/check_junit.cmake`
- `tests/cmake/expect_fail.cmake`
- `tests/cmake/inventory_equal.cmake`
- `tests/cmake/no_float.cmake`
- `tests/cmake/no_skip.cmake`
- `tests/cmake/pins.cmake`

## Libretro API header (MIT)

`third_party/libretro/libretro.h` is the ABI header from
`libretro/libretro-common` at commit `ae22debd425c33fe355ac2e51d9a140d7e8b3fa6`.
The only local change removes a trailing space. The header carries the RetroArch team’s MIT notice. The preview package carries
that notice and ships the Lynxplosion core separately from the frontend.

## Algorithms and public specifications

- **SplitMix64** (S. Vigna, 2015, public domain): the seeded RAM fill policy in
  `core/machine.c`, with an independently written reference in the API tests.
- **SHA-256** as specified in FIPS 180-4: `core/sha256.c` and `core/sha256.h`
  (constants, padding and message schedule follow the standard; the code is the
  muhtari adaptation listed above).

## Third-party data committed with notice

- **SingleStepTests/65x02** (MIT, "Copyright (c) 2024 Thomas Harte et al"): per-opcode
  CPU test vectors, pinned at commit `2f6980a2d95757486c7bee24355c360e40e2a224`
  (2025-05-10). Only the `synertek65c02/v1` variant (profile `lynx1`) and the
  `rockwell65c02/v1` variant (profile `lynx2`) are used. What is committed under
  `fixtures/vectors/sst65x02/`: one sample container per variant (the first 32 objects
  of each of the 256 opcode files, upstream bytes verbatim), `upstream.sha256` (the
  SHA-256 of each of the 512 whole upstream files) and `LICENSE` (the upstream licence
  text, verbatim, which is the notice that travels with the data). The data is
  software-model test data (evidence tier T1), not hardware evidence, and it carries no
  BIOS, firmware or commercial ROM content.
- The two samples are recorded in `fixtures/manifests/sst65x02-synertek65c02.manifest`
  and `fixtures/manifests/sst65x02-rockwell65c02.manifest`; the synertek manifest also
  names the shared `LICENSE` and `upstream.sha256`.
- The sample is produced by `scripts/vectors-full.sh pin sample`, which downloads the
  files over https from the pinned commit, verifies each against `upstream.sha256` and
  fails closed on any error. That script, and the later full run of every vector in
  every file, is the only network use; it runs outside `scripts/check.sh` and CTest, so
  the check needs no network.
- Clean-room: the vector generator was not read. Only the repository README, the LICENSE
  and the committed data files were read; see `docs/policy/exposure-record.md`.
- The `.gitattributes` rule `fixtures/vectors/sst65x02/* -text` keeps line endings
  untouched so no client changes a SHA-256.
- **cc65 `libsrc/lynx/bootldr.s` stage-1 plaintext** (zlib, cc65 project): the
  47-byte stage-1 plaintext (47 instruction bytes plus 3 zeros) from the pinned
  cc65 `libsrc/lynx/bootldr.s` is reproduced as guest data in
  `fixtures/shim/shim.s` under owner approval O2. The existing cc65 runtime
  notice (`docs/licenses/cc65-zlib.txt`) covers it. It does not involve boot-ROM
  or firmware content. `docs/policy/exposure-record.md` records the exposure.
- **cc65 V2.19 `libsrc/lynx/bootldr.s` stage-1 signature** (zlib, cc65 project):
  the 52-byte V2.19 stage-1 signature is reproduced as fixture data in
  `fixtures/shim/shim.s` and the generated `core/shim_image.h`, under the same
  owner approval O2 as the pinned plaintext. The V2.19 source is pinned at commit
  `555282497c3ecf8b313d87d5973093af19c35bd5` and carries the zlib licence
  (`docs/licenses/cc65-zlib.txt`). It does not reproduce boot-ROM or firmware
  content, and no clean-room rights claim is published.
  `docs/policy/exposure-record.md` records the read and build exposure.

## Project-authored Phase 3 diagnostic fixture

- `fixtures/diagnostic/first.s`, `fixtures/diagnostic/bll.cfg` and
  `fixtures/diagnostic/first.hex` are original project test material. The
  source, pinned ca65/ld65 build recipe, complete BS93 object SHA-256, rights
  statement and allowed test use are recorded in
  `fixtures/manifests/first-diagnostic.manifest`. It is Apache-2.0 project-authored diagnostic content. It contains no BIOS, firmware or commercial game material. No code
  from an emulator implementation was copied into it.
- The generated BLL's exact bytes identify a complete accepted object,
  including its header.
- `lynx-consume` derives its P3 snapshot, manifest and placeholder WAV from
  that project-owned fixture. The diagnostic palette is project-authored; the
  WAV contains only zero-valued samples. These files are transient test/demo
  outputs and are not committed as fixtures or presented as video/audio
  captures of Lynx hardware. The demo recipe rebuilds the BLL and matching
  `-Ln` symbols into a temporary directory after `scripts/check.sh` finishes.

## Pinned external sources (fetched at check time, never committed)

- **cc65** (zlib licence): the guest toolchain, pinned in `pins.txt` by commit and
  SHA-256 of the source archive: commit `eebf54af545f4ae52f8489a2f6d4d5f93e7942d2`,
  archive SHA-256 `d3e4bfa57c5a40dd386d1a38b27fffad3bbc296950303f3c9017211465f5c8a1`.
  Its runtime is linked into guest test programs, so the zlib notice travels with
  any distributed guest binary.
- **lynx-tests** (MIT, Copyright (c) 2025 Ignacio Sanchez Gines): pinned in
  `pins.txt` at commit `b583dc43d532d3c41563a6fa35420614fbcead89`, archive SHA-256
  `a70edf382afa2e16fae7f46fb115fb8a9edec6a3850a00f51e9f075602fbab3e`; version
  1.4.9 is the upstream release it follows. `cpu/tests.s`, `timers/tests.s`,
  `audio/tests.s` and `audio2/tests.s` are used as local test assembly inputs.
  Their hashes and the project-authored wrapper recipes are recorded in the
  manifests under `fixtures/manifests/`. The complete MIT notice is included in
  `fixtures/suites/NOTICE` and copied verbatim beside generated outputs;
  host-local ca65/ld65 hashes are checked against the successful
  `.lynx-build-files` record and stored in each invocation build record.
  BLL/object/symbol files stay
  in invocation-owned scratch, and no upstream source or generated BLL is
  committed.

## Rock Blaster homebrew source (MIT)

- **geekychris/lynx_games** (MIT, Copyright (c) 2026 Chris Collins): Rock
  Blaster's source is pinned at commit
  `d2ed5fd8a4537d1a6443cb2c0b0fa07be153506e`, archive SHA-256
  `44f038f6794903916cddef884c1fa5c78d71b0cf257ec6c4377fad99f4767edd`. This is
  the submodule pin the `lynxdev` build consumes; the repository also has a
  docs-only catalogue superset commit `d1cb0f6` that builds the same `.lnx`.
- **geekychris/lynxdev** (MIT, Copyright (c) 2026 Chris Collins): the SDK is
  pinned at commit `cd74e90795403c1dd367c305020e0ca33740b23b`, archive SHA-256
  `3b24109142e1dab629d76cbaf87f7abe237c7ea5d8d76da672308d1255dd6f8b`. Only
  `sdk/`, `scripts/lib.sh` and documentation were used; the bundled emulator
  tree was not opened except the input-mapping files named in the Handy row
  above.
- The built game is never committed. `scripts/build-rock-blaster.sh` rebuilds
  it and `fixtures/manifests/rock-blaster.manifest` records its identity. The
  notice is the redacted `docs/licenses/rock-blaster-MIT.txt`; the upstream
  LICENSE SHA-256 is
  `2de4e47e7d765cb87e91d32a228999b2c902c2ae1afeaf46151a57a6a64c641d`.
- The original Rock Blaster lives in **geekychris/amiga_games** (MIT). Its
  README still says licensing is "TBD"; that wording is stale against the
  repository's explicit MIT LICENSE and the Lynx repository's MIT licence, and
  the Lynx repository licence governs this build.
- Clean-room: the exposure is recorded in `docs/policy/exposure-record.md`; no
  emulator implementation source was read beyond the named input-mapping files.

## Phase 4 suite-source boundary

The CPU and timer wrappers, BLL layout and build recipe under `fixtures/suites/`
are Apache-2.0 Lynxplosion test material. The upstream MIT sources are fetched
at the exact pin above and assembled into temporary outputs with their notice.

Phase 6 adds project-authored audio/audio2 returning wrappers beside the
existing tier-A suite layout. The unchanged upstream MIT sources are assembled as local
diagnostic inputs. The wrappers avoid the TGI CRT main, and no generated audio objects,
labels or raw source outputs are committed.

No emulator source (Gearlynx, MAME, Holani, Beetle) is copied, linked or vendored;
see `docs/policy/clean-room.md` and `docs/policy/exposure-record.md`.

## Phase 10 sprite-suite fixtures

The five sprite suites use the pinned MIT `lynx-tests` assembly, shared sprite
runner and copyright notice. `fixtures/suites/sprite-wrapper.s` is
project-authored Apache-2.0 code. `scripts/build-sprite-suite.sh` builds these
as local direct-load diagnostics, while `scripts/generate-sprite-oracle.sh`
parses the pinned C sources for ordered labels, video/collision CRCs and
observe-only timing windows. `fixtures/manifests/sprite-tests.manifest`
binds the source set, notice, wrapper and build recipe.

For `sprites2`, `scripts/derive-sprites2.sh` first verifies the original
`tests.s` hash, then applies the exact seven-row transform recorded in the
manifest and checks the fixed derivative hash. The linked guest must contain
seven four-byte descriptors and reserve exactly 28 result bytes before it is
eligible for execution. The eighth row remains withheld and unexecuted under
O7; neither its game-derived assembly bytes nor its C oracle values are copied
into generated evidence. All BLLs, linker labels, assembly listings and source
oracles remain in invocation-owned scratch beside a verified copy of the MIT
notice. The fixtures provide software-model observations only and carry no
hardware-accuracy, qualification or distribution claim.
