# Cartridge substrate

This document specifies the strict `.lnx` loader, the pin-level cartridge port,
banking and the MAPCTL ROM/vector overlay. It is a software model of the
cartridge interface, not a boot-ROM or firmware claim. The cartridge ROM
region is the cartridge's own ROM and is never the boot ROM; O3 and O4 remain
closed.

## Strict `.lnx` subset

The loader accepts a 64-byte header followed by the cartridge data:

| Offset | Width | Field | Accepted values |
| ---: | ---: | --- | --- |
| 0 | 4 | magic | `LYNX` |
| 4 | 2 | bank0 block size (little-endian) | 512, 1024 or 2048 bytes |
| 6 | 2 | bank1 block size (little-endian) | 0, or a valid 512/1024/2048 value |
| 8 | 2 | header version (little-endian) | 1 |
| 10 | 32 | cart name | ignored by the normalized descriptor |
| 42 | 16 | manufacturer | ignored by the normalized descriptor |
| 58 | 1 | rotation | ignored by the normalized descriptor |
| 59 | 5 | spare | ignored by the normalized descriptor |

A nonzero `page1` accepts bank-1 data. The declared total `(page0 + page1) *
256` must not exceed 512 KiB or the load is refused with `LYNX_ERR_LNX_1MB`.
The size class is the declared `page0`, never the file length: a 128 KiB file
that declares 2048 is a 512 KiB cartridge with only 128 KiB populated. The
data length is `file_len - 64` and must not exceed `capacity0 + capacity1`,
where `capacity0 = page0 * 256` and `capacity1 = page1 * 256`. A `page1 != 0`
image whose data length is at or below `capacity0` is accepted with an empty
bank 1, and bank-1 reads then return open bus. The data need not equal the
capacity: real pinned-cc65 output is unpadded. A file over 64 + 512 KiB is
refused with `LYNX_ERR_RANGE`; a short header or over-capacity data is refused
with `LYNX_ERR_LNX_SIZE`; a bad magic, version or block size is refused with
its named status. Every refusal leaves the instance byte-identical.

The accepted data bytes are copied into an instance-owned, zero-filled 512 KiB
region. The caller may free its buffer immediately; the loader never retains a
caller pointer. `content_addr` is zero because the cartridge image is not
RAM-resident, and `content_len` is the total supplied data length (bank 0 plus
bank 1).

## Two-part identity

`lynx_get_identity` reports two SHA-256 digests:

- `content_sha256` is the hash of the complete accepted file, header included.
- `payload_sha256` is the hash of the canonical `LNX1` normalized descriptor:
  the four-byte tag `LNX1`, a big-endian u32 declared bank0 capacity, a
  big-endian u32 actual bank0 data length, a big-endian u32 actual bank1 data
  length, then the bank0 data bytes followed by the bank1 data bytes. Magic,
  version, name, manufacturer, rotation and spare are excluded, so a cosmetic
  header change moves only the whole-image digest.

A bank-0-only image's payload digest is unchanged from Phase 13. The descriptor
does not carry the declared bank-1 capacity, so two images with different
`page1` and no bank-1 data share a normalized digest while their whole-image
digests differ; the collision is behaviorally harmless because both bank-1
reads return open bus.

The identity is populated at load and carried in the snapshot; a restore
compares it and never recomputes it.

## Cartridge port

### Block shift register and offset counter

The block register is 8 bits and the offset counter is a named 11-bit
constant. A write to `SYSCTL1` (`$FD87`) stores the byte; any change of bit 0
resets the offset counter, and a falling edge (1 to 0) shifts `IODAT` bit 1
into the block register, most significant bit first. The 12-bit hobbyist
counter claim is a recorded open evidence item and is not implemented; a
width change is a constant change with a refusal control, not a snapshot
format bump.

### Mikey I/O latches

| Address | Register | Behavior |
| --- | --- | --- |
| `$FD8A` | `IODIR` | storage latch, resets to 0 |
| `$FD8B` | `IODAT` | storage latch, resets to 0; bit 1 feeds the shift register |
| `$FD87` | `SYSCTL1` | storage plus the bit-0 strobe behavior, resets to 0 |
| `$FD86` | `AUDIN` | read-only placeholder returning 0; writes are accepted and ignored |

The four registers are cart-backed: available only when a cartridge is
present, matching the other cart devices. A machine with no cartridge refuses
them on every CPU path, so its latches can never change and formats 8/9/10
have no cart latch state to lose. A cartridge machine uses format 11, whose
cart record carries the latches. A peek is side-effect free; only a granted
bus write latches or strobes.

The EEPROM uses `IODAT` bit 4 gated by `IODIR` bit 4; `AUDIN` is not the EEPROM
pin. See [EEPROM](eeprom.md).

### Data port

`RCART0`/`RCART1` (`$FCB2`/`$FCB3`) decode to the Suzy route; a cartridge
predicate runs before the Suzy predicate in all four CPU paths. The block
register and the 11-bit counter are shared by both ports. `RCART0` selects
bank 0 and composes

```
block * page0 + (counter & (page0 - 1))
```

`RCART1` selects bank 1 and composes

```
capacity0 + block * page1 + (counter & (page1 - 1))
```

where `page0`/`page1` are the header's declared block sizes and
`capacity0 = page0 * 256`. A fixed `block << 11` is correct only for a
2048-byte block and would misaddress the common 1024-byte cc65 cart.

An absent `CS1` (`page1 == 0`) makes an `RCART1` read return the named
`LYNX__CART_OPEN_BUS` value (`0x00`), latch no image address and still advance
the 11-bit counter. A read beyond the supplied bank data returns the same
constant and latches no address. A write to `RCART1` keeps the blind-write and
12-tick hold path. The open-bus value is a recorded unverified software
policy, not a hardware measurement.

A read latches the composed byte; a write is blind (it returns the written
data and keeps the cart's own byte). Both set a pending release and advance
the 11-bit counter on the trailing edge; the write also arms a 12-tick no-Suzy
hold, and the sprite grant issuance clamps to it. Cart side effects occur only
in a granted access, never in a peek or precheck.

The cart access is priced through a named `cart_cost_ticks` parameter
(default 5, an unverified software placeholder) that overrides the flat-5
price only for `$FCB2`/`$FCB3`. It is stored and validated as part of the
snapshot identity, so a restore into a different cost is refused rather than
silently repriced.

## MAPCTL ROM/vector overlay

When a cartridge is present, the existing ROM and vector routes serve the top
512 bytes of bank 0: `$FE00-$FFF7` and `$FFFA-$FFFF`. `$FFFC`/`$FFFD` return
the reset vector little-endian from `cart_image[capacity0 - 4]`/
`[capacity0 - 3]`, and the loader starts the CPU there. `$FFF8`/`$FFF9` stay
with the decoder. An absent cartridge keeps the existing named refusal in
every CPU path.

A real pinned-cc65 `.lnx` has zeros in that top window, so
`lynx_load_lnx_shim` supplies the labelled shim startup tier
(`LYNX_STARTUP_SHIM` = 3) and installs a 512-byte project-authored shim into
the top of bank 0 (`capacity0`). The shim owns that window for a shim run and
supplies the `$FE00` entry; a supplied image byte there is refused.
`LYNX_STARTUP_CART` (= 2) remains the cart's own reset-vector boot. See
[Shim boot](shim-boot.md).

## Open evidence items

- The 12-bit offset counter claim is recorded and refused, never silently
  implemented.
- The absent-`CS1` open-bus value `LYNX__CART_OPEN_BUS` (`0x00`) is a recorded
  unverified software policy, not a hardware measurement.
- 1 MB/`AUDIN` second-strobe banking is refused with `LYNX_ERR_LNX_1MB` and is
  never implemented; `AUDIN` stays a zero placeholder.
- EEPROM devices and saves are implemented in Phase 16; see [EEPROM](eeprom.md).

## Rights

The cartridge ROM region is the cartridge's own ROM, never the boot ROM. The
core carries no firmware, BIOS or third-party game content. A snapshot is
identity-only and never carries cartridge image bytes; see
[Cartridge snapshots](snapshot-cart.md). O3 and O4 remain closed.
