# Shim boot

This page documents the project-authored shim startup tier added in Phase 14:
what the tier is, where the shim is installed, how it recognizes a pinned-cc65
cartridge, what it refuses and what it does not claim. The tier is labelled
exactly `shim` and `cc65-stage1-substitute`. It is a signature-based stage-1
substitute, not a boot-ROM boot.

## The tier

`LYNX_STARTUP_SHIM` (= 3) is the startup tier reported by `lynx_get_identity`
after `lynx_load_lnx_shim`. `content_format` stays `LYNX_CONTENT_LNX`, the entry
address is `$FE00`, `content_addr` is zero and `content_len` is the bank0 data
length. Existing direct-load claims (`startup_tier = A`) and the cart tier are
untouched: the shim tier is additive.

The shim is project-authored 6502 assembly (`fixtures/shim/shim.s`) assembled by
the pinned `ca65`/`ld65` into a 512-byte image and checked in only as the text
header `core/shim_image.h`. A 512-byte binary is never written into the
repository or the build tree.

## Entry and window

`lynx_load_lnx_shim` copies the 512-byte shim into
`cart_image[capacity - 512]`. The existing MAPCTL ROM/vector overlay then
serves the shim at `$FE00-$FFF7` and `$FFFA-$FFFF`, and the reset vector comes
from the shim's own `$FFFC`/`$FFFD` bytes, which are `$FE00`. `$FFF8`/`$FFF9`
are not served by the overlay. The pinned cc65 `.lnx` supplies no reset vector
of its own, so the shim owns the top window for a shim run; a supplied image
byte in that window is refused rather than silently overwritten.

## Signature table and plaintext

The stage-1 region is 52 cartridge bytes: one count byte (`$FF`) followed by 51
encrypted bytes. The shim accepts an ordered table of two named entries:

| Entry | Signature source |
| --- | --- |
| `LYNX_SHIM_SIGNATURE_PINNED` | the pinned cc65 `libsrc/lynx/bootldr.s` |
| `LYNX_SHIM_SIGNATURE_CC65_V219` | the cc65 V2.19 `libsrc/lynx/bootldr.s` at commit `5552824` |

Each entry is compared strictly and in full, byte for byte, against all 52
cartridge bytes. A sequence that matches neither entry, including one that mixes
bytes from both, is refused with `LYNX_ERR_LNX_STAGE1`. On a match the shim
writes the documented 50 plaintext bytes to `$0200`: the 47 instruction bytes
plus 3 zeros. It is a signature-based substitute, never a decrypt. It does not
derive the plaintext from the cartridge bytes and does not use boot-ROM code.

`lynx_get_identity` reports the matched entry in `shim_signature_profile` as
`LYNX_SHIM_SIGNATURE_NONE`, `LYNX_SHIM_SIGNATURE_PINNED` or
`LYNX_SHIM_SIGNATURE_CC65_V219`; the field is zero unless a shim load matched.
`LYNX_API_VERSION` is 5 for that append-only field.

## Counter rule

Every granted `RCART0` read advances the cartridge offset counter on its
trailing edge. The guest loop reads each cart byte once and keeps one match bit
per table entry in zero page, so the counter is exactly 52 when the shim jumps
to `$0200` and the block stays 0. The shim never touches `SYSCTL1`, so it never
resets the counter. Stage 1 then reads its 151 bytes at offset 52 and the
secondary loader reads the directory at offset 203.

## Refusals

Every refusal leaves the instance byte-identical; the host checks run on the
caller bytes before hashing and before power-on.

| Refusal | Condition |
| --- | --- |
| `LYNX_ERR_LNX_NO_ENTRY` | `lynx_load_lnx` is given a zero cart reset vector |
| `LYNX_ERR_LNX_STAGE1` | the 52-byte signature is missing, truncated or modified |
| `LYNX_ERR_LNX_WINDOW` | a supplied image byte occupies the shim window |

A modified or unknown signature is refused explicitly; only the two named table
entries are accepted, and a mixed sequence matches neither. The guest shim
re-checks the same 52 bytes and writes the `$E1` failure marker to `$8000` on a
mismatch, so a guest-only mutation is still caught.

## Limits

The shim never uses boot-ROM, firmware or HLE bytes, never enters at `$FF80`
and never decrypts. Banking for 128-512 KiB and bank 1 is implemented in Phase
15. EEPROM devices and saves are implemented in Phase 16 and exercised by a
project-authored bit-bang guest built through the same shim; see
[EEPROM](eeprom.md).

## Evidence

| Test | What it shows |
| --- | --- |
| `api.lnx_shim_load` | each named signature loads, the guest reads 52 bytes, copies 50 and jumps, and the matched profile is reported |
| `api.lnx_shim_refusal` | signature and window refusals, including a mixed sequence, leave the instance unchanged |
| `api.lnx_shim_snapshot` | a shim snapshot round-trips and is refused after a direct load |
| `det.shim_lynx1`, `det.shim_lynx2` | two fresh processes per profile produce identical bundles |
| `det.shim_state` | the post-boot state is identical across fresh instances |
| `toolchain.shim_image`, `toolchain.shim_cart` | the shim image and cart fixture match their manifests |
| `docs.boot_claims` | a boot-ROM claim for a shim run is refused |

Repeatability is tier `R`: identical digests across fresh runs show the machine
is deterministic, not that it matches hardware. No accuracy claim is made.

The V2.19 signature acceptance is proven by the API tests above; the V2.19-built
fixture itself is not built. The cc65 V2.19 toolchain builds, but its `cl65 -t
lynx` cannot link any Lynx program, so no V2.19 fixture manifest exists and no
V2.19 boot is claimed. See [compat sweep](compat-sweep.md) for the named
blocker.

## Rights

The 47-byte stage-1 plaintext is zlib-licensed cc65 source, reproduced under
owner approval O2 in `fixtures/shim/shim.s` with the cc65 zlib notice. The
cc65 V2.19 52-byte signature is reproduced as fixture data under the same O2
approval. The exposure is recorded in `docs/policy/exposure-record.md`, and the
provenance is recorded in `docs/provenance.md`. It does not reproduce boot-ROM
or firmware content. No claim about rights is published while O6 remains a
draft.
