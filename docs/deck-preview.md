# Lynxplosion Steam Deck preview

This Linux x86-64 build runs two project homebrew demos through RetroArch:
`av_probe.bll` (input and video marker) and `audio_probe.bll` (audible
midrange tone). It also ships `shim-cart.lnx`, a project-authored cc65
cartridge image that exercises the `.lnx` shim-tier load path. The `.bll`
demos use direct RAM load and the cartridge fixture uses the shim tier; none
require a BIOS. Saves and cheats are outside this preview.

## Already verified — no action needed

ES-DE launch, core loading, and the visible input marker (`av_probe.bll`
turns red while RetroPad A is held and green on release) passed on the Deck
on 2026-12-14 and are unchanged. Do not re-check launch or core loading.

## Audio check — the only manual step

Use the published preview archive:
[v0.1.0-preview.2](https://github.com/szTheory/lynxplosion/releases/tag/v0.1.0-preview.2).
It is built from the same checked commit by CI; a newer green commit's
`deck-preview` artifact can also be downloaded with
`gh run download RUN_ID -n deck-preview -D DEST`.

- Archive: `lynxplosion-linux-x86_64.tar.gz`
- Checksum: `lynxplosion-linux-x86_64.tar.gz.sha256` (in the same download)
- Inside: `lynxplosion/audio_probe.bll`, SHA-256
  `aed5952d34a50bacea6e986e98f0852b16e5b5583e44e4bb048379b15dfd9acf`,
  also listed in the archive's `SHA256SUMS`.

1. Extract the archive in Desktop Mode and run
   `sha256sum -c lynxplosion-linux-x86_64.tar.gz.sha256`.
2. In RetroArch, load the already-installed **Atari - Lynx (Lynxplosion
   Preview)** core, then **Load Content** and open `audio_probe.bll`. Load it
   the same way the passed ES-DE run loaded `av_probe.bll`; no launch result
   needs re-confirming.
3. Set **Settings → Audio → Audio Enabled** to ON, **Volume Level** to
   `0 dB`, and the output device to the Deck speakers. Raise the Deck's own
   volume to at least half.
4. Press and hold the face button at the **bottom** face position — the
   button printed **B** on the Deck, which is where an Xbox pad's **A**
   sits. This is RetroPad A under positional bindings. Steam Input,
   RetroArch controller profiles and remaps can move it.
5. Hold for about two seconds. The marker should turn **red**, and a steady
   **440 Hz** tone should be **plainly audible** through the speakers.
   Release: the marker returns to green and the tone stops completely.

A tone at this level is clearly audible if the speaker path works; it is not
a subtle high-frequency buzz.

## How to report the result

Reply with one of:

- **Tone heard** — the marker turned red and the tone was audible.
- **Red marker, no tone** — this is a real finding in the speaker or audio
  path, not a setup error. Say so exactly; do not retry indefinitely.
- **Marker did not turn red** — the press did not reach RetroPad A. Try the
  other face buttons or check RetroArch **Settings → Input → Port 1
  Binds**; do not report this as an audio failure.

## Launching from ES-DE

This route already passed; keep it for convenience. First verify the core
and demo in RetroArch. For ES-DE, use a separate custom system for `.bll`
demos so the existing Atari Lynx library keeps its current emulator. Put
`av_probe.bll` and `audio_probe.bll` in a `lynxplosion-preview` folder under
your ES-DE ROM directory. In the ES-DE application data directory, create
`custom_systems/es_systems.xml` with this system or add the `<system>` entry
to your existing file:

```xml
<systemList>
  <system>
    <name>lynxplosion-preview</name>
    <fullname>Lynxplosion Preview</fullname>
    <path>%ROMPATH%/lynxplosion-preview</path>
    <extension>.bll .BLL</extension>
    <command label="Lynxplosion">%EMULATOR_RETROARCH% -L %CORE_RETROARCH%/lynxplosion_libretro.so %ROM%</command>
    <platform>atarilynx</platform>
    <theme>atarilynx</theme>
  </system>
</systemList>
```

If ES-DE cannot find the installed core through `%CORE_RETROARCH%`, use its
quoted absolute path as seen by RetroArch. ES-DE documents the
[custom system fields and emulator placeholders](https://gitlab.com/es-de/emulationstation-de/-/blob/master/INSTALL.md#es_systemsxml).
The packaged smoke test exercises the libretro callbacks against both bundled
demos and the cartridge fixture. The Deck and ES-DE launch are separate
physical checks.

## Building another preview

On x86-64 Linux, run `sh scripts/check.sh` from a clean checkout, then run
`sh scripts/package-deck-preview.sh PATH_TO_EXISTING_OUTPUT_DIRECTORY`.
The package contains the library, core info, both original homebrew demos,
the `shim-cart.lnx` cartridge fixture, licence notices, checksums and the
source commit. After writing the archive the script verifies its sidecar, its
exact member list and `SHA256SUMS`, extracts it, and re-runs the extracted
`lynxplosion_libretro.so` against all three contents on Linux x86-64. The
Linux CI run on pull requests and main produces the same bundle after the full
gate; only the artifact upload is push-only. Use the artifact from the exact
checked commit when cutting a GitHub prerelease.

## Before publishing

Run `sh scripts/check-platform-gate.sh [COMMIT]` for the exact commit being
published. It refuses unless that commit has a successful `Platform gate` run
on main in which both the macOS and Windows jobs succeeded. Dispatch
`.github/workflows/platforms.yml` by hand if the nightly run has not reached
the commit yet. A Linux pull-request pass is not platform proof. See
[CI lanes](ci.md).
