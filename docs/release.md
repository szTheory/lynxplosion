# Releases

This document is the release path: version identity, the local rehearsal, the
pull-request gate, the tag, and the automated GitHub Release pipeline. A release
is produced by `.github/workflows/release.yml`; there is no manual upload step.

The pipeline follows the owner's repository conventions: top-level
`permissions: contents: read` with `contents: write` only on the publishing job,
actions pinned by full commit SHA, bounded job timeouts, and a release
`concurrency` group that never cancels an in-flight run. It never runs on a pull
request.

## Release shape

```
local rehearsal -> pull request with check green -> merge -> tag vX.Y.Z
  -> release.yml
       gate      exact tag: version identity + scripts/check.sh + platform gate
       compat    pinned game build, play harness, --with-game package control
                 and check-compat-sweep.sh content sweep
       package   deterministic Deck archive with the game + source archive
       publish   draft -> re-download and verify the exact bytes -> publish
```

## Version identity

`scripts/check-version.sh` requires the CMake
`project(... VERSION X.Y.Z)`, the committed `.info` `display_version` and
`.release-please-manifest.json` (when it exists) to agree. When
`GITHUB_REF_TYPE=tag` it also requires `GITHUB_REF_NAME` to be `vX.Y.Z`, so a
tag can never publish a different version. The `version` step of
`scripts/check.sh` runs it immediately after `identities`, so a mismatch fails
in milliseconds locally and in CI, before the long build.

Bump every recorded value in the same commit, and add
`docs/release-notes/vX.Y.Z.md` at that commit. The publish job refuses to create
a release without the notes file.

## Notices

`THIRD-PARTY-NOTICES.md` is generated, never edited by hand:

```sh
sh scripts/generate-notices.sh        # rewrite the tracked file
sh scripts/generate-notices.sh --check # fail when the tracked copy is stale
```

The generator emits exactly seven components in a fixed order: Lynxplosion
(Apache-2.0), muhtari (MIT), `libretro.h` (MIT), cc65 (zlib), lynx-tests (MIT),
SingleStepTests/65x02 (MIT) and Rock Blaster (geekychris/lynx_games) (MIT). It
reads the committed licence copies under `docs/licenses/` and the `libretro.h`
header, and it takes the cc65 and lynx-tests pins from `pins.txt`, the
SingleStepTests commit from `docs/provenance.md` and the Rock Blaster pin from
`fixtures/pins/rock-blaster.pins`. The output contains no timestamps, host names, absolute
paths, current dates or generated hashes, so the same tree produces the same
bytes.

The `notices` step of `scripts/check.sh` runs `--check` on every gate. A stale
or partial tracked file fails the step; the check needs no network.

## Local rehearsal

```sh
out=$(mktemp -d)
sh scripts/release-dry-run.sh --offline "$out"   # no network, no platform gate
sh scripts/release-dry-run.sh "$out"             # default: platform gate required
```

The optional second argument selects the commit; it must be the full 40-hex
commit and must equal `git rev-parse HEAD`.

The dry run has two modes:

- **Default (platform gate required).** Before archiving, it calls
  `scripts/check-platform-gate.sh <sha>` exactly once and fails closed. That
  gate runs `command -v gh`, `git fetch origin main` and read-only `gh api`
  queries against this repository's `platforms.yml` workflow runs. It therefore
  needs `gh` on `PATH`, an authenticated GitHub session, and network access to
  github.com. It only reads workflow state; it uploads and publishes nothing.
- **Offline (`--offline` or `LYNX_RELEASE_OFFLINE=1`).** It skips the platform
  gate entirely and makes no network call at all. Use this for a purely local
  dry run; it neither proves nor claims a passing Platform gate.

Neither mode uploads, publishes or distributes anything. Both are local
verification only. The release workflow runs the offline mode in its `package`
job, where the platform gate has already run as its own job.

The dry run asserts, in order:

1. The output directory exists.
2. It runs inside a Git repository.
3. `git status --porcelain` is empty — the tested-tree-to-commit proof.
4. The commit is 40 lowercase hex digits and equals `git rev-parse HEAD`.
5. In default mode only, the platform gate accepts the commit (see below);
   offline mode skips this step.
6. The archive's file members equal `git ls-tree -r --name-only` for that
   commit, after stripping the `lynxplosion/` prefix (directory entries are
   not file members).
7. No member is under `build/`, `.planning/`, `.local/` or `.gsd/`.
8. `LICENSE`, `THIRD-PARTY-NOTICES.md` and `README.md` are members.
9. `SOURCE-COMMIT` holds the full SHA and `<archive>.sha256` holds its SHA-256.

The archive is `lynxplosion-src-<sha>.tar.gz`, built with
`git archive --format=tar --prefix=lynxplosion/` and `gzip -n`, so the same
commit yields the same bytes. Every precondition and assertion runs before
anything is moved into the output directory: a refusal leaves no archive.

The script calls no upload path: no release API, no `gh` write and no network
tool that uploads. The default mode is local-write but reads GitHub workflow
state through `gh`; the offline mode uses no network.

## Pull request and merge

Open a pull request with the version bump and the release notes. The required
`check` context runs `scripts/check.sh` on Linux and must be green. Merge to
`main`; do not tag a commit that has not passed the gate. A milestone is not
closed until `main` is clean and pushed, `check` is green on `main`, and the
milestone's release is cut and published from that exact commit.

## Tag

```sh
git tag -a v0.2.0 -m "v0.2.0"
git push origin v0.2.0
```

The tag push starts `release.yml`. For an existing tag, dispatch the workflow by
hand:

```sh
gh workflow run release.yml -f tag=v0.2.0
gh workflow run release.yml -f tag=v0.2.0 -f dry_run=true   # stop at a draft
```

`dry_run` builds, attaches and verifies everything but leaves the release as a
draft. A tag push always publishes after verification.

## The release workflow

| Job | Runs | Proves |
|---|---|---|
| `gate` | checkout the tag; `scripts/check-version.sh` with the tag in the environment; `scripts/check.sh`; upload the verified cc65 toolchain | The exact tagged tree passes the single gate and names its own version |
| `platforms` | calls `platforms.yml` with the tag and `force: true` | macOS and Windows pass at the exact tag; a skipped job is not proof |
| `compat` | restores the gate's cc65 toolchain; `check-compat.sh --cc65 build/pins/cc65 --package`; `check-compat-sweep.sh`; uploads the two game files at the `rock-blaster` artifact root and the evidence as `rock-blaster-evidence` | The pinned game builds, plays on both profiles and the real `--with-game` packager passes at the exact tag, and the six-title content sweep records a startup tier for every fixture |
| `package` | restores the gate's cc65 toolchain; downloads the game files into `build/toolchain` and the evidence into `build/compat`; `package-deck-preview.sh --with-game`; `release-dry-run.sh --offline`; uploads both | The deterministic Deck archive with the game, its receipt and the game-free source archive |
| `publish` | `contents: write`; downloads both artifacts; verifies `SHA256SUMS`, the sidecar, the receipt, the extracted payload with `--with-game` and the source archive; creates or updates a draft; compares an existing asset byte for byte; undrafts unless `dry_run` | The bytes attached to the release are the bytes the gate produced |

The `package` job consumes the `verdict` output of the platform gate and
refuses anything but `passed`, and it depends on `compat`. The publish job
refuses to modify an already published release, so a retry either updates the
same draft with byte-identical assets or fails visibly.

## Deterministic package and receipt

`scripts/package-deck-preview.sh` builds the Deck archive from the commit
timestamp:

- `SOURCE_DATE_EPOCH=$(git show -s --format=%ct HEAD)`;
- `tar --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner`;
- `gzip -n`, so the compressed stream carries no member name or mtime.

The same tagged tree therefore produces the same bytes. The script writes
`build-receipt.json` beside the archive:

```json
{"schema":1,"source_sha":"<full sha>","version":"<version>","archive_sha256":"<sha of the tar.gz>","info_display_version":"<value>","payload":["<sorted member names>"]}
```

The receipt is a release sidecar, not an archive member: a file cannot carry
the SHA-256 of the archive that contains it. It is listed with the archive in a
top-level `SHA256SUMS`. The archive's own `<archive>.sha256` sidecar and its
inner `SHA256SUMS` keep their existing meaning. The package script refuses a
receipt whose `archive_sha256` does not match the archive it just wrote, and the
publish job re-checks the receipt against the downloaded sidecar, source commit
and release version.

`--with-game` is opt-in. It verifies the fixture manifest's game size and
SHA-256 values, then adds `rock_blaster.lnx`, `rock_blaster.lbl`,
`rock-blaster-MIT.txt`, `cc65-zlib.txt` and `ROCK-BLASTER-BUILD.md` to the
payload and its inner `SHA256SUMS`; the verifier expects the 16 members and runs
the extracted `.so` on `rock_blaster.lnx`. The built `.lnx` is never committed,
so the source archive stays game-free: `release-dry-run.sh` archives only
`git archive` members, and no `build/` path can enter it.

`docs/release-notes/vX.Y.Z.md` carries a `{{SOURCE_COMMIT}}` placeholder. The
publish job replaces it with the full tagged commit before creating the draft,
and fails if the placeholder remains.

## Platform gate

`scripts/check-platform-gate.sh <sha>` requires a successful Platform gate
workflow run (`platforms.yml`) at the exact commit in which both the macOS and
Windows jobs succeeded; a pull-request `check` run never counts. It is the
default-mode preflight of `release-dry-run.sh`.

The release workflow does not call this script: it calls `platforms.yml`
directly with `force: true` at the tag, so the release itself produces the
platform proof rather than reusing a nightly run. The script remains the local
preflight and the audit tool. `LYNX_PLATFORM_GATE` exists only so the planted
control in `tests/gates/release_dry_run_controls.sh` can substitute a stub, and
production runs leave it unset.

## Release notes for the game

The release notes for the tag that ships Rock Blaster are written at milestone close
from `docs/rock-blaster.md`; a published release's notes are never edited.
`release.yml` reads notes only from `docs/release-notes/$TAG.md` and refuses to
modify an already published release, so editing the tracked `v0.2.0` notes
cannot change that release and would falsely claim the game is in it.

## Owner-stop boundary

This procedure does not authorize:

- publishing a release, a package or a prerelease outside the pipeline above;
- distributing source, binaries or content outside the repository;
- using or distributing copyrighted firmware, game content or other
  rights-bearing assets;
- physical-hardware testing or qualification.

Those remain owner decisions. A release proves that the exact tested commit can
be archived reproducibly and that its member policy and notices are complete; it
makes no distribution claim beyond the rights recorded in the repository.
