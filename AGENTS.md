# Lynxplosion project instructions

Lynxplosion is the owner-selected working name for a new Atari Lynx emulator.
Use this file and project-owned GSD records as current policy. Bootstrap
research is dated input; recheck material claims before turning them into
requirements. The name is not trademark clearance.

## Owner direction and workflow

- Use Codex for OpenGSD until the owner requests another runtime switch
  (2026-12-11). Preserve both runtime model mappings in `.planning/config.json`.
  On a switch, update `runtime` and the shared `effort.routing_tier_defaults`
  for the selected runtime. Resolve the configured model and effort together
  when dispatching GSD agents.

  | Runtime | Light | Standard | Heavy |
  | --- | --- | --- | --- |
  | Codex | `gpt-6-luna` / `high` | `gpt-6-luna` / `xhigh` | `gpt-6.2-sol` / `high` |
  | Claude | `claude-haiku-5-5` / `xhigh` | `claude-sonnet-5-5` / `high` | `claude-opus-5-5` / `high` |
- OpenGSD uses an optional private checkout at `.planning/`. Run it from
  the Lynxplosion root. Root GSD metadata commits are disabled. When a
  workflow would commit planning changes, use `sh scripts/planning.sh save`.
  Use `sh scripts/planning.sh sync` when handing off or finishing authorized
  planning work. Commit code and deliberately publishable evidence from the
  public root. Keep owner-specific library inventories, per-machine paths,
  private test output and raw logs in the ignored root `.local/` or outside
  either checkout. See [Private planning](docs/private-planning.md).
- Aim for a high-quality, accurate and useful Atari Lynx emulator. A narrow
  first delivery is sequencing, not a permanent ceiling on the goal.
- The owner values broad console coverage, autonomous OpenGSD progress and
  useful lessons carried forward between emulator projects. Treat Lynx as an
  automation-first breadth/learning choice; do not describe it as a proven
  demand-led expansion.
- At every new milestone discussion, inspect current project-owned state,
  roadmap, prior decisions and lessons. Fan out across decision-relevant
  hardware, CPU/bus, graphics/video, sound, input, product, API/host,
  verification, security/licensing, performance and DevOps lenses. Use
  subagents when independent research saves time. Prefer primary and
  authoritative sources, compare options and failure modes, include an
  adversarial pass, and stop when more research no longer changes the
  recommendation or evidence plan. Produce one synthesized recommendation and
  keep a rolling roadmap.
- At every new milestone, refresh the rolling roadmap before scoping:
  immediate, near, mid and long-term goals plus milestone plans, recorded in
  `.planning/ROLLING-ROADMAP.md`. Then pick the highest-leverage next
  milestone. Do this upstream due diligence yourself — fan out subagents,
  prefer primary sources, run an adversarial pass, and synthesize one coherent
  recommendation to follow — so downstream phase work stays directionally
  correct without the owner re-prompting.
- Keep owner decisions, measured results, source observations, reports,
  inference, recommendations and unknowns distinct. Handoff research is dated;
  independently recheck mutable details and project stops.
- Proceed autonomously on routine, reversible work using the configured GSD
  workflow. Batch unavoidable questions. Ask only when an answer changes
  material scope, rights, authority, risk, cost or an irreversible action.
  Approval of a phase includes its planned implementation and required
  verification, reviews, fixes and bounded retests. Do not turn each command
  into another approval request.
- Keep implementation feedback short. Before planning, execution or closeout,
  apply the efficiency defaults in `.planning/AUTONOMY.md`; reuse current
  research and evidence, and batch review repairs and bookkeeping.
- Preserve explicit stops. This setup does not authorize public publication,
  use or distribution of copyrighted firmware/game content, or physical
  hardware testing. Seek a human decision where required by rights, authority,
  subjective judgment or external/physical evidence.

- Launch automated apps and tests in the background by default so the user
  can keep working on the shared computer. Use foreground only when the
  specific check genuinely requires it, explain that need before activation,
  and bound the foreground interval. Diagnose background failures within
  existing limits; a timeout alone is not a reason to take focus. Apply this
  preference across projects and future sessions.

## Engineering and evidence

- Keep deterministic machine behavior separate from host clocks, filesystems,
  physical controller discovery, A/V presentation and persistence policy.
  Define instance and buffer ownership, input sampling, guest-time bounds,
  reset/unload behavior, errors and refusal postconditions explicitly.
- Keep machine progress/time, logical input, raw video/palette, audio events or
  samples, and host presentation as separate observations. A shared-core hash
  establishes repeatability, not hardware accuracy.
- Verify specific Lynx I/II and CPU behavior profiles. Do not treat “Atari
  Lynx” as one already-specified CPU/model contract.
- Prefer a small, flat dependency tree and clear domain names. A small,
  understandable copied helper can be cheaper than a new dependency; add a
  meaningful dependency when its concrete benefit exceeds its lifetime and
  supply-chain cost.
- Treat BIOS images, commercial ROMs, saves, manuals, overlays and diagnostic
  assets as rights-bearing. Do not commit or redistribute them without
  documented permission. Record fixture source, build recipe, identity,
  license, notices and allowed use. A hash establishes identity, not rights.

## Verification, CI and milestone close

- Automate useful checks as early as they provide trustworthy feedback. Use
  deterministic input, fresh isolated machine state, semantic guest progress,
  exact test inventories and meaningful negative controls. Missing or skipped
  evidence must be visible.
- Establish one documented local command aligned with the fast PR gate. Add a
  CI check only when it catches a distinct recurring failure at a useful
  cost. Measure queue, setup, build and test time before changing caches,
  concurrency or matrix breadth.
- After every CI run, inspect the slowest critical-path jobs, duplicated work
  and low-risk efficiency improvements. Preserve each distinct failure class
  and proof while reducing demonstrated wait or cost.
- Benchmark named workloads and builds with correct outputs held constant.
  Separate emulator throughput, end-to-end latency/resource use and CI wall
  time. Optimize a measured bottleneck.
- At milestone close, keep main green, triage open PRs, update the rolling
  roadmap and lessons, and target a release from the exact tested commit when
  its contents, rights, qualification and authority are ready. GSD milestone
  numbers and software release versions are separate. A release blocked by a
  real gate remains pending with an owner and next action.

### Milestone-close release contract (owner direction, 2026-12-20)

A milestone is not done until all three are true: `main` is clean and pushed;
the required `check` status is green on `main`; the milestone's release is cut
and published from that exact commit. Then start the next milestone.

- Use GitHub pull requests for the work and GitHub Releases for the artifact.
  Reduce toil and shift left: automate the release path rather than repeating
  manual steps.
- Release shape: exact-tag gate → deterministic package → checksums and a build
  receipt → attach to a draft → re-download and verify the exact bytes →
  publish. Never publish from an unverified tree, and never build directly into
  a published release.
- Follow the conventions the owner already uses across repositories: full-SHA
  action pinning, `contents: read` by default with write scopes only on the
  publishing job, bounded job timeouts, Linux-only PR CI with one aggregate
  required check, and macOS/Windows as release and scheduled gates.
- If a step genuinely needs the owner (auth, a physical device, approving a
  bot-authored release PR), give the exact `gh` command or automate it in the
  browser instead of leaving it implicit.
- Re-check the release tooling's DNA against the owner's other repositories when
  it changes; the current reference implementations are `gabbaboy` (emulator
  draft/attach/publish) and `minibread` (milestone-close contract).

## Bootstrap boundary

From the mounted planning checkout, read `.planning/bootstrap/START-HERE.md`, `PROJECT-SEED.md` and
`EMULATOR-DNA.md` before project initialization. GSD should create the formal
project, requirements, roadmap and state. Do not create those generated files
or start phase planning as part of bootstrap setup.
