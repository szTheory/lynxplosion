# Release dry run and third-party notices

This document records the local release-preparation procedure. It is local
verification evidence, **not** authority to publish, publish a release or change
distribution. It is separate from the GitHub Deck preview workflow
(`.github/workflows/` and `scripts/package-deck-preview.sh`), which builds a
Linux preview package; the dry run below creates a source archive only.

## Notices

`THIRD-PARTY-NOTICES.md` is generated, never edited by hand:

```sh
sh scripts/generate-notices.sh        # rewrite the tracked file
sh scripts/generate-notices.sh --check # fail when the tracked copy is stale
```

The generator emits exactly six components in a fixed order: Lynxplosion
(Apache-2.0), muhtari (MIT), `libretro.h` (MIT), cc65 (zlib), lynx-tests (MIT)
and SingleStepTests/65x02 (MIT). It reads the committed licence copies under
`docs/licenses/` and the `libretro.h` header, and it takes the cc65 and
lynx-tests pins from `pins.txt` and the SingleStepTests commit from
`docs/provenance.md`. The output contains no timestamps, host names, absolute
paths, current dates or generated hashes, so the same tree produces the same
bytes.

The `notices` step of `scripts/check.sh` runs `--check` on every gate. A stale
or partial tracked file fails the step; the check needs no network.

## Dry run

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
verification only.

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
state through `gh`; the offline mode uses no network. Producing the archive is
not a publication and crosses no owner stop.

## Platform gate

In default mode, before archiving, the dry run calls
`scripts/check-platform-gate.sh <sha>` exactly once and fails closed. That gate
requires a successful Platform gate workflow run (`platforms.yml`) at the exact
commit in which both the macOS and Windows jobs succeeded; a pull-request
`check` run never counts.

This call is **procedural until a publish workflow exists**. There is no
automated release channel in this repository, so the gate protects a future
manual step rather than an existing pipeline. A production run uses the real
script; `LYNX_PLATFORM_GATE` exists only so the planted control in
`tests/gates/release_dry_run_controls.sh` can substitute a stub, and production
runs leave it unset. Pass `--offline` (or set `LYNX_RELEASE_OFFLINE=1`) to skip
this gate and run fully local.

## Owner-stop boundary

This procedure does not authorize:

- publishing a release, a package or a prerelease;
- distributing source, binaries or content outside the repository;
- using or distributing copyrighted firmware, game content or other
  rights-bearing assets;
- physical-hardware testing or qualification.

Those remain owner decisions. The dry run proves that the exact tested commit
can be archived reproducibly and that its member policy and notices are
complete; it makes no distribution claim.
