# Content ladder compatibility sweep

This note records the cc65 V2.19 compatibility probe from the Phase 20 sweep:
the pinned source, the toolchain build result, and the named blocker that stands
in place of a V2.19 fixture identity. The counts-only ladder report is added by a
later plan.

## V2.19 pin

The compat lane fetches cc65 V2.19 from the commit-pinned archive
`555282497c3ecf8b313d87d5973093af19c35bd5` (archive SHA-256
`62c77f00ef4141153a0ddecef06ca086c11c68f14d022beadeaf353d1d833ff1`) and
verifies the archive before unpacking. `make bin` and `make lib TARGETS=lynx`
both completed on this host.

## Named blockers

- **Fixture build (`cl65`)** — 2026-12-21, Darwin arm64. The V2.19
  `cl65 -t lynx` link fails for any Lynx program with `Unresolved external
  '__LOWCODE_SIZE__' referenced in: lynx/defdir.s(24)`. The failing stage is
  recorded as `shim-cart-v219: BLOCKER build cl65` in
  `build/toolchain/shim-cart-v219.build-blocker`, with the exact command, the
  exit status and the last 20 output lines. The V2.19 runtime's `defdir.s`
  imports `__LOWCODE_SIZE__`, which the V2.19 linker does not define when the
  optional `LOWCODE` segment is absent; the pinned newer cc65 rewrote that file
  to use `__BSS_LOAD__ - __STARTUP_LOAD__`. A minimal project-authored program
  fails identically, so this is a toolchain limitation, not a fixture defect.

This probe records that no V2.19 support is claimed. No V2.19 fixture manifest
exists; the signature acceptance proven in Plan 01 remains the only V2.19
evidence.
