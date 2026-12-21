# CI lanes

Owner decision (2026-12-16): pull-request CI is Linux only. macOS and Windows
must pass before a release, and publishing depends on them.

| Lane | Trigger | Runs | Proves |
|---|---|---|---|
| `ci.yml` / `check` | pull request, push to `main`, `workflow_call` | `scripts/check.sh` on `ubuntu-24.04`; Deck preview package on pull request and push; artifact upload push-only | The full local gate: pins, cc65, fixtures, shellcheck, build, tests, inventory, artifacts, history |
| `platforms.yml` / `plan` | nightly, manual dispatch, `workflow_call` | unchanged-main test (skipped for a non-`main` ref or `force: true`) | Whether the platform jobs are needed at all |
| `platforms.yml` / `macos` | nightly or dispatch, only when `main` moved; always for a forced release call | `scripts/check.sh` on `macos-latest` | The same full gate under Apple clang |
| `platforms.yml` / `windows` | nightly or dispatch, only when `main` moved; always for a forced release call | MSVC configure + build of `lynx_core_plain` and `lynx-test-header`, then the header check | The core compiles under MSVC and the public API surface links |
| `platforms.yml` / `platform-gate` | same run | aggregate; exports a `verdict` output | One result naming the whole platform set |
| `release.yml` / `gate` | `v*` tag push, manual dispatch | version identity against the tag, then `scripts/check.sh` on `ubuntu-24.04`; uploads the verified cc65 toolchain | The exact tagged tree passes the single gate and names its own version |
| `release.yml` / `platforms` | same run | calls `platforms.yml` with the tag and `force: true` | Both platform jobs pass at the exact tag; the change gate is skipped |
| `release.yml` / `compat` | same run, after the gate | restores the gate's cc65 toolchain, runs `scripts/check-compat.sh --cc65 build/pins/cc65 --package` and `scripts/check-compat-sweep.sh`, uploads the two game files at the `rock-blaster` artifact root and the evidence as `rock-blaster-evidence` | The pinned game builds and plays at the exact tag, the real `--with-game` packager passes, and the six-title content sweep records a startup tier for every fixture |
| `release.yml` / `package` | same run, after both gates and compat | downloads the game files into `build/toolchain`, the evidence into `build/compat`, then the deterministic Deck archive with `--with-game`, build receipt and source archive | The exact artifact the release will publish, with the game in it |
| `release.yml` / `publish` | same run, after packaging | `contents: write`; re-downloads and verifies every asset, attaches to a draft, then undrafts | The published bytes are the gate's bytes |
| `compat.yml` / `compat` | weekly schedule, manual dispatch | `scripts/check.sh`, then `scripts/check-compat.sh --package` and `scripts/check-compat-sweep.sh` on `ubuntu-24.04`; uploads the game files, the compat evidence and the sweep evidence | The pinned game builds, plays on both profiles and packages with `--with-game`, and the six-title content sweep records a startup tier for every fixture, while the pull-request gate stays game-free |
| release preflight | local rehearsal | `sh scripts/check-platform-gate.sh [COMMIT]` | That commit has a green `platforms.yml` run with both platform jobs |

## Release lane

`release.yml` runs only on a `v*` tag push or an explicit dispatch; it never
runs on a pull request. Its order is gate (version identity plus
`scripts/check.sh`) -> platform gate (both platforms at the tag) -> compat (the
pinned game build, play harness, `--with-game` package control and six-title
content sweep) -> package
(deterministic Deck archive with the game plus source archive) -> publish
(draft, re-download and verify, then undraft). The `package` job consumes the
platform gate's `verdict` output and refuses anything but `passed`, and it
downloads the compat job's game files into `build/toolchain` so they resolve at
the exact path the packager reads. See [Releases](release.md).

The scheduled `compat.yml` lane runs the same game path weekly and on dispatch.
Neither the pull-request gate nor the source archive carries the game; the built
`.lnx` is an opt-in release payload only.

## Windows scope

The core and the public header are portable C17. The runner, the independent
consumer and the test harness are POSIX (`fork`, `unistd`, POSIX `mkdir`), and
the pinned cc65 build is a POSIX `make` recipe, so `scripts/check.sh` does not
run on Windows. The Windows job therefore proves compilation and link only. It
is a real gate for the core's portability, not a replacement for the Linux or
macOS evidence chain.

MSVC uses `/W4` without `/WX` until a green Windows run records which warnings
are real; tighten to `/WX` with named suppressions after that.

## Why the nightly run is change-gated

macOS runners are shared across the account and queue under load. The `plan`
job compares `main` with the last successful `platforms.yml` run and skips the
platform jobs when nothing moved. Reuse is allowed only from this workflow: a
Linux pull-request pass never counts as macOS or Windows proof.

## Branch protection

The repository ruleset `main CI - owner checked-main workflow` requires one
status check on `main`: the `check` context from GitHub Actions, with strict
up-to-date enforcement. Keep it that way.

### shellcheck version skew

`ubuntu-24.04` ships shellcheck 0.9.0; a Homebrew host may carry 0.11.0. They
disagree on some info-level checks (0.9.0 flagged `SC2015` on seven control
scripts the local 0.11.0 accepted). When the local gate passes but CI fails at
`step shellcheck`, read the CI version from the step's `shellcheck: version:`
line and run that version locally before changing the code. The gate prints the
version it used on every run for exactly this reason.

- Do **not** require `macos`, `windows` or `platform-gate`. They do not run on
  pull requests, so a required context naming them would block every PR.
- Keep the Linux job's name `check`. If it is ever renamed or split, change the
  required context in the same commit.
- If pull-request jobs are split into more than one job, add a single aggregator
  job and require that one context, never the individual jobs.
- The release gate is enforced by `release.yml`, not by branch protection: a
  tag runs the full gate and both platform jobs before publishing.
  `scripts/check-platform-gate.sh` remains the local preflight and audit tool.

## Efficiency

Inspect the slowest steps after each run before changing caches or concurrency.
The gate prints a wall time per step; the longest are usually build and the
evidence controls, not emulation itself. Do not add a CI check that does not
catch a distinct recurring failure.

The Deck preview package step now runs on pull requests; only the artifact
upload stays push-only. Its added wall time has not been measured on a local
macOS host because the package script requires Linux x86-64, so the first
pull-request run records it. The check job timeout is 30 minutes after the
919 s (15m19s) M5 Pro measurement; the added Deck package step is measured on
the first pull-request run, and the timeout is lowered only with that
measurement and enough headroom for slower CI runners.
