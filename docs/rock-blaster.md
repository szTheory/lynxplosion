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

## Distribution

The built `rock_blaster.lnx` is never committed to Git or added to the source
archive. It is produced locally, recorded by hash in the fixture manifest, and
shipped only as a release artifact alongside this note and the MIT notice.
