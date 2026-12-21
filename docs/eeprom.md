# EEPROM: 93C46/66/86 devices and host-owned saves

This document specifies the cartridge-port serial EEPROM model added in Phase
16: the pin attach, the Microwire command frame, the busy policy, the device
selector, the host-owned save surface and the format-11 snapshot region. It is a
deterministic software model, not hardware accuracy. Every claim in
`docs/claims/eeprom-*.claim` is tier `R` (repeatability), profile `none`,
startup tier `shim` and boot path `shim`.

## Scope and evidence tier

The model implements the 93C46, 93C66 and 93C86 in both the 16-bit and 8-bit
organizations, selected only by `.lnx` byte 60. It implements READ, WRITE,
ERASE, EWEN and EWDS. It does not implement ERAL or WRAL, and it refuses the
93C56 and 93C76 selectors rather than treating them as another part. The
evidence is a project-authored bit-bang guest, an independent trace decoder, a
committed datasheet transcript and a two-process snapshot round trip; all of it
is a deterministic software model, not hardware accuracy. No timing, endurance
or physical-device measurement is claimed.

## Pin attach

The EEPROM is clocked by the cartridge offset counter, not by a dedicated
register:

| Signal | Source |
| --- | --- |
| CS | cart counter bit 7 (`A7`), raised after 128 `RCART0` increments |
| CLK | cart counter bit 1 (`A1`) |
| DI/DO | `IODAT` bit 4, gated by `IODIR` bit 4 |

`$FD86` `AUDIN` is not the EEPROM pin and is not used; it stays a read-only
placeholder returning zero with writes accepted and ignored. The pinned cc65
driver header says `DI/DO = AUDIN`, but its code samples and drives `IODAT` bit
4; the model follows the code.

The counter is a binary counter, so `A1` is high for two consecutive counts and
low for two. A full CLK cycle therefore costs four `RCART0` accesses. The pinned
drivers' paired `stz RCART0` are the two increments of one half-cycle, not two
separate clocks. A model that treats each access as one edge sees two clocks per
bit and corrupts the command stream.

Every counter mutation, `SYSCTL1` reset and `IODAT`/`IODIR` write hands the new
CS/CLK/DI levels to the device, which reacts only to transitions. A CS falling
edge aborts the frame and returns the device to idle.

## Command frame

A frame begins on a CS rising edge with the start bit `1`, followed by a
two-bit opcode and the address field:

| Opcode | Command |
| --- | --- |
| `10` | READ |
| `01` | WRITE |
| `11` | ERASE |

The address width is 6 bits for the 93C46, 8 for the 93C66 and 10 for the 93C86
in the 16-bit organization, and one bit wider (7/9/11) in the 8-bit
organization. Data is 16 bits in the 16-bit organization and 8 bits in the 8-bit
organization. ERASE writes all ones to the addressed unit. A zero start bit or
an unknown opcode is ignored until CS falls.

The EWEN/EWDS pair is opcode `00` with the top two address bits `11` to enable
and `00` to disable; the remaining address bits are ignored. This datasheet rule
accepts the pinned 93C46 driver's `110000` field and the pinned 93C66/93C86
all-ones field. The discrepancy is recorded rather than silently resolved: the
pinned 93C46 driver sends `110000` while the strict datasheet form is `11` plus
don't-care, and the model accepts both. ERAL and WRAL are ignored as a
documented limit.

## Busy policy

A committed WRITE or ERASE sets
`busy_until = commit tick + LYNX__EEPROM_BUSY_TICKS`, a named nonzero software
policy. DO reads low while `now < busy_until`, and the absolute tick is carried
in the snapshot. Guest ticks only are used, never a host clock. A CS rising edge
while busy sets a busy-ignore latch so commands are ignored until CS falls; only
DO is gated low. The window length is an unverified software policy, not a hardware measurement.

## Device selection

Both `.lnx` loaders read byte 60 before hashing and power-on:

| Byte 60 | Meaning |
| --- | --- |
| `0` | no EEPROM device |
| `1`, `3`, `5` | 93C46, 93C66, 93C86 in the 16-bit organization |
| `0x81`, `0x83`, `0x85` | the same devices in the 8-bit organization |
| `2`, `4` | refused: 93C56 and 93C76 |
| any other value, including bit 6 | refused |

A refusal returns `LYNX_ERR_LNX_EEPROM` before hashing and power-on, leaves the
whole instance byte-identical and creates no device. There is no public override
in this phase; the project-authored fixture sets byte 60.

## Host-owned saves

The core owns a 2,048-byte working array. The public calls are
`lynx_eeprom_key`, `lynx_eeprom_load(key, bytes, len)` and
`lynx_eeprom_save(key, out, len)`, with `len` 128, 512 or 2048 for the 93C46,
93C66 and 93C86. Both directions copy; no caller pointer is retained and no core
path opens a file. A load is accepted only while the device is idle and zero-fills
the working array first.

The save key is:

```
SHA-256("lynxplosion.save-key.v1" || payload_sha256 || eeprom_config)
```

The literal `lynxplosion.save-key.v1` is 23 bytes with no NUL, `payload_sha256`
is the normalized descriptor digest carried by the instance, and
`eeprom_config` is the single accepted byte-60 selector. The key therefore uses
the normalized payload identity, not the whole image: a cosmetic header edit
keeps the save, and a byte-60 change moves it. The key is one-way once released.
A caller key that does not match the loaded content is refused with
`LYNX_ERR_SAVE_KEY`; a save written under one key is never returned under
another.

A 16-bit word at unit address `a` is stored little-endian: `data[2a]` is the low
byte and `data[2a+1]` the high byte. The 8-bit organization stores `data[a]`.
The unused tail beyond the device size is zero.

## Snapshot region

Format 11 carries a 2,176-byte EEPROM region: 2,048 data bytes, a 64-byte
validated device-state record and 64 spare zero bytes. The header organization
field at offset 296 stores the raw accepted selector and distinguishes absent
from present. The region adds no further feature bit or format bump: it rides
the existing CART feature bit `0x08`, snapshot format 11 and digest v7, which
already reserve it. Phase 13 blobs (organization 0, zero region) still restore
into no-EEPROM machines, and an organization mismatch is
`LYNX_ERR_SNAPSHOT_MISMATCH`.

The device-state record carries the config, phase, bit count, shift register,
address, EWEN latch, pin levels and `busy_until`. Restore validates every state
field, requires the pin levels to agree with the cart record's counter and
`IODAT`, and validates the unused data tail and spare bytes as zero. A refused
restore leaves the instance byte-identical.

EEPROM save bytes are carried in the snapshot as EEP-04 requires, so a snapshot
may contain the caller's own save data. No third-party content byte is carried.

## Evidence

- `scripts/build-eeprom-guest.sh` builds six project-authored guest images with
  the pinned `cl65`, and `toolchain.eeprom_guest` verifies their manifest-bound
  SHA-256s: 93C46/66/86 in both organizations. The guest does not link the cc65
  EEPROM library.
- `det.eeprom_transcript` replays the caller-owned trace ring through an
  independent decoder and matches the committed 93C46 datasheet transcript byte
  for byte, then asserts the RAM readback and final save image for all six
  variants.
- `det.eeprom_transcript.self_test` seeds five mutants that prove the transcript
  edge, the 93C46 EWEN field, the busy window and the key/config direction.
- `det.eeprom_fresh` saves and restores the snapshot and save bytes through two
  fresh processes; a wrong-content restore is refused with no output.
- `api.eeprom_commands`, `api.eeprom_select`, `api.eeprom_save`,
  `api.eeprom_snapshot` and `api.eeprom_snapshot_refusal` prove the device
  matrix, the selector refusals, the host-owned save surface and the snapshot
  round trip.

The claims are tier `R`: identical results across fresh runs show that the
machine is deterministic. They do not show that it matches physical hardware.

## Limits

- The 93C56 and 93C76 are refused by name, never silently treated as another
  part.
- ERAL and WRAL are ignored.
- The busy window is a named software policy, not a hardware measurement.
- No public device override exists in this phase.
- No endurance, retention or physical timing behavior is claimed. The model is a
  deterministic software model, not hardware accuracy.
- Save storage is the host's responsibility. The shipped-artifact round trip
  landed in Phase 17. Save-RAM exposure stays empty by design: the core returns
  no `RETRO_MEMORY_SAVE_RAM` bytes, because RetroArch names `.srm` files by
  content path and offers no core-chosen key. The host save layer writes one
  identity-and-config-keyed `.lsv` file instead; see `docs/host-save.md` for the
  format, the atomic write, the hardening and the flush points.
