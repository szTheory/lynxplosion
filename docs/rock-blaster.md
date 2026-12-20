# Rock Blaster build and provenance

Rock Blaster is a homebrew Atari Lynx game by geekychris. This note records how
the project rebuilds it reproducibly and which upstream commits and identities
the build is tied to. It ships inside the Deck release archive as
`ROCK-BLASTER-BUILD.md` at the payload root; it uses no repository-relative
links so the archive copy has none to break.

## Pinned sources

| Source | Commit | Archive SHA-256 |
|---|---|---|
| `geekychris/lynx_games` (game source) | `d2ed5fd8a4537d1a6443cb2c0b0fa07be153506e` | `44f038f6794903916cddef884c1fa5c78d71b0cf257ec6c4377fad99f4767edd` |
| `geekychris/lynxdev` (SDK) | `cd74e90795403c1dd367c305020e0ca33740b23b` | `3b24109142e1dab629d76cbaf87f7abe237c7ea5d8d76da672308d1255dd6f8b` |

The `lynx_games` commit is the submodule pin that the `lynxdev` build consumes.
The `lynx_games` repository also has a docs-only catalogue superset commit
`d1cb0f6` that builds the same `.lnx`; this project pins `d2ed5fd8` because that
is the commit the upstream build path names.

The guest toolchain is the project's pinned cc65 (commit
`eebf54af545f4ae52f8489a2f6d4d5f93e7942d2`, zlib licence).

## Build recipe

```sh
sh scripts/build-rock-blaster.sh
```

The script fetches both pinned archives with `scripts/fetch-pin.sh` (each
archive SHA-256 is verified before unpacking), verifies the upstream
`lynx_games` LICENSE, then runs:

```sh
env -i PATH="$cc65/bin:/usr/bin:/bin" HOME="$work" CC65_HOME="$cc65" \
  make -C "$work/pins/lynx_games/rock_blaster" RELEASE=1 \
    BUILD="$work/build" LYNX_SDK="$work/pins/lynxdev/sdk"
```

`RELEASE=1` is required: without it the upstream harness log is compiled in and
the image is 27,366 bytes with a different hash. The script verifies the exact
output and copies only the `.lnx` and `.lbl` into `build/toolchain`.

## Recorded identities

| Artifact | Size | SHA-256 |
|---|---:|---|
| `rock_blaster.lnx` | 24,801 | `8a5357efc66bddf12f558145516341b77f69e95e8c9fd25c517f42b84281b541` |
| `rock_blaster.lbl` | 35,058 | `e353cd38a76f77af734b750365f398dbe7bca4696b516c2ea8993fd6fa97c414` |
| upstream `lynx_games/LICENSE` | — | `2de4e47e7d765cb87e91d32a228999b2c902c2ae1afeaf46151a57a6a64c641d` |

Two clean builds from different absolute paths produce byte-identical `.lnx` and
`.lbl` files. The identity is recorded in
`fixtures/manifests/rock-blaster.manifest`.

## Licence

Rock Blaster and the `lynxdev` SDK are MIT, Copyright (c) 2026 Chris Collins.
The shipped notice is redacted: it keeps the copyright holder and the full MIT
permission text and omits the author's email address, which the repository PII
policy rejects; the upstream LICENSE SHA-256 above keeps the exact grant
verifiable. The wording is "MIT-licensed at the pinned upstream commits; no independent legal review".

## Play and audio evidence

The compat lane builds the pinned image, compiles the standalone harness and
runs it twice on each named profile:

```sh
sh scripts/check-compat.sh
```

The harness loads the `.lnx` through `lynx_load_lnx` and, on
`LYNX_ERR_LNX_NO_ENTRY`, through `lynx_load_lnx_shim`, then applies
`fixtures/rock-blaster/play-script.txt` one frame at a time. It reads the game's
own `.lbl` symbols (`gs_state`, `gs_score`, `gs_lives`, `gs_level`,
`gs_rock_count`, `ship_angle`, `bl_active`) at renderable frame boundaries.
Both profiles report the same identity:

```text
IDENTITY profile=lynx1 content_format=lnx startup_tier=shim entry_addr=0xfe00 object_len=24801 content_sha256=8a5357efc66bddf12f558145516341b77f69e95e8c9fd25c517f42b84281b541
```

Both profiles produced the same transition set. The selected `PLAY-EVIDENCE`
rows are (the `frame` value is the 1-based advance call index):

| frame | gs_state | gs_score | gs_lives | ship_angle | meaning |
|---:|---:|---:|---:|---:|---|
| 21 | 0 | 0 | 0 | 0 | title |
| 151 | 1 | 0 | 3 | 192 | A start: playing, level 1, 4 rocks |
| 201 | 1 | 0 | 3 | 189 | holding LEFT decreases `ship_angle` |
| 329 | 1 | 0 | 3 | 12 | LEFT released after the turn |
| 399 | 1 | 20 | 3 | 12 | a fired bullet hits a rock |
| 417 | 1 | 70 | 3 | 12 | score reaches 70 |
| 1789 | 2 | 70 | 2 | 12 | the ship is hit and loses a life |
| 1989 | 1 | 70 | 2 | 12 | respawn in the playing state |

The bounded B hold in the script is the thrust input; the run keeps rendering
after it. Both Mikey channel pairs are non-silent over the run's ordered
`after_output` events:

| channel pair | events | non-zero | RMS |
|---|---:|---:|---:|
| 0/1 | 15514 | 15483 | 59.829128 |
| 2/3 | 30506 | 30484 | 20.870400 |

The mixed stereo PCM carried 826,721 samples, 691,041 of them non-zero. The
recorded diagnostics are:

```text
FRAME-SHA256 380e0895eab9f37b46b97a0fe6d223b831c716759695624cc3bb5894deea8966
PCM-SHA256 e6e775857234a9ddb73aa080195d174b175eb14533aa3d150cecefa819bccb0b
PLAY-SEQUENCE-SHA256 1d65c076000cc0dc310438b939a1c4485a98987036149ea1f3f5394bf66b038d
```

Two runs of the same committed script on the same profile produced the same
`PLAY-EVIDENCE` line set and the same sequence, frame and PCM hashes. The
game seeds its RNG from `frame_count` at the A press, so the frame-indexed
script repeats.

The play-script parser is bounded and strict: it refuses a mask above `0x1ff`,
a duplicate or non-increasing frame, a frame above `20,000` (about 200 s at the
measured ~9.9 ms per emulated frame, inside the compat job's 30-minute budget),
more than 4,096 records, a missing
`# LYNX-PLAY 1` header, a final record without a terminating LF and trailing
bytes, each by name and before a machine is created or a mask is applied.

The play and audio claim rests on the game's own `.lbl` symbols and captured
PCM, not on a frame hash or an owner report. It is deterministic software
observation on the named profiles, not a hardware-accuracy claim.

## Distribution

The built `rock_blaster.lnx` is never committed to Git or added to the source
archive. It is produced locally, recorded by hash in the fixture manifest, and
shipped only as a release artifact alongside this note and the MIT notice.

## Closing evidence

The phase closes on the full local gate and the compat lane. Both commands were
run from a clean checkout:

```sh
sh scripts/check.sh
sh scripts/check-compat.sh --cc65 build/pins/cc65
```

The full gate exited 0 with `check: total 641s`. Every step passed:

| step | seconds |
|---|---:|
| identities | 0 |
| version | 0 |
| public-index | 0 |
| notices | 0 |
| claims | 0 |
| manifests | 1 |
| ratchet | 0 |
| pins | 0 |
| cc65 | 0 |
| probe | 0 |
| shim-fixtures | 1 |
| cpu-fixtures | 0 |
| diagnostic-fixtures | 0 |
| shellcheck | 4 |
| workflow | 433 |
| junit | 0 |
| artifacts | 33 |
| history | 169 |

The `workflow` step is the CMake configure, build and full test run. The
`cc65` and `pins` steps were cached from an earlier gate and report their
cached identities.

The compat lane exited 0 and printed `check-compat: ok (evidence at
build/compat/rock-blaster-evidence.txt)`. Its identity line is unchanged:

```text
IDENTITY profile=lynx1 content_format=lnx startup_tier=shim entry_addr=0xfe00 object_len=24801 content_sha256=8a5357efc66bddf12f558145516341b77f69e95e8c9fd25c517f42b84281b541
```

The run ends with score 70 and lives 2 after a rock hit on both profiles:

```text
PLAY-EVIDENCE frame=417 gs_state=1 gs_score=70 gs_lives=3 ship_angle=12
PLAY-EVIDENCE frame=1789 gs_state=2 gs_score=70 gs_lives=2 ship_angle=12
PLAY-EVIDENCE frame=1989 gs_state=1 gs_score=70 gs_lives=2 ship_angle=12
```

Both Mikey channel pairs are non-silent, and both profiles' two runs agree on
the evidence line set and the diagnostics:

```text
AUDIO-PAIR 0/1 events=15514 nonzero=15483 rms=59.829128
AUDIO-PAIR 2/3 events=30506 nonzero=30484 rms=20.870400
FRAME-SHA256 380e0895eab9f37b46b97a0fe6d223b831c716759695624cc3bb5894deea8966
PCM-SHA256 e6e775857234a9ddb73aa080195d174b175eb14533aa3d150cecefa819bccb0b
PLAY-SEQUENCE-SHA256 1d65c076000cc0dc310438b939a1c4485a98987036149ea1f3f5394bf66b038d
```

The release CI verifies the shipped archive with the game member set:

```sh
sh scripts/verify-deck-preview.sh --with-game lynxplosion-linux-x86_64.tar.gz
```

That extracted-core re-run is Linux x86-64 only. It is owned by the release
`publish` job and the scheduled compat lane; on a macOS development host it is
pending there, not a local pass.

