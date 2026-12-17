# Lynxplosion Steam Deck preview

This Linux x86-64 build runs the included project homebrew `av_probe.bll`
through RetroArch. The demo uses direct RAM load and requires no BIOS.
Cartridge formats such as `.lnx`, saves and cheats are outside this preview.

1. Extract the archive in Desktop Mode. Check its download with
   `sha256sum -c lynxplosion-linux-x86_64.tar.gz.sha256`.
2. In RetroArch, check **Settings → Directory** for the **Cores** and **Core
   Info** folders. Copy `lynxplosion_libretro.so` and
   `lynxplosion_libretro.info` to those folders. Use a location your
   RetroArch installation can read and, when copying, that you can write.
3. Select **Load Core** and choose **Atari - Lynx (Lynxplosion Preview)**.
   Use **Load Content** to open `av_probe.bll`. Hold RetroPad **A**.
   The small display marker changes color and a tone plays while held.
   Check both the release and the next press. RetroArch's input mapping
   controls which physical button acts as RetroPad A.

## Launching from ES-DE

First verify the core and demo in RetroArch. For ES-DE, use a separate custom
system for `.bll` demos so the existing Atari Lynx library keeps its current
emulator. Put `av_probe.bll` in a `lynxplosion-preview` folder under your
ES-DE ROM directory. In the ES-DE application data directory, create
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
The packaged smoke test exercises the libretro callbacks against the bundled
demo. The Deck and ES-DE launch are separate physical checks.

## Building another preview

On x86-64 Linux, run `sh scripts/check.sh` from a clean checkout, then run
`sh scripts/package-deck-preview.sh PATH_TO_EXISTING_OUTPUT_DIRECTORY`.
The package contains the library, core info, original homebrew, licence
notices, checksums and the source commit. The Linux CI run on main produces
the same bundle after the full gate. Use the artifact from the exact checked
commit when cutting a GitHub prerelease.

## Before publishing

Run `sh scripts/check-platform-gate.sh [COMMIT]` for the exact commit being
published. It refuses unless that commit has a successful `Platform gate` run
on main in which both the macOS and Windows jobs succeeded. Dispatch
`.github/workflows/platforms.yml` by hand if the nightly run has not reached
the commit yet. A Linux pull-request pass is not platform proof. See
[CI lanes](ci.md).
