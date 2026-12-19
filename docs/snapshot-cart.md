# Cartridge snapshots: format 11 and digest v7

Snapshot format 11 carries cartridge identity and guest cart state only. It
never carries the cartridge image: a restore is a continuation of a specific
loaded `.lnx`, so the caller must load the same cartridge first. The total is
fixed at 81,096 bytes regardless of the image length.

## Compatibility

| Snapshot format | Guest digest domain | Header length | Payload length | Selected features |
| --- | --- | ---: | ---: | --- |
| 8 | `lynxplosion.guest-state.v4` | 256 | 78,196 | none |
| 9 | `lynxplosion.guest-state.v5` | 256 | 78,296 | UART and/or Video Policy 2 |
| 10 | `lynxplosion.guest-state.v6` | 256 | 78,472 | SUZY1 and Video Policy 2 |
| 11 | `lynxplosion.guest-state.v7` | 320 | 80,776 | CART present; UART, Video Policy 2 and Suzy independently optional |

The CART feature bit is `0x08`. It selects format 11 and does not imply the
Suzy feature. Formats 8/9/10 keep their 256-byte header, payload bytes and
digest domains unchanged.

Format 11 is the unchanged 78,472-byte format-10 payload prefix followed by a
128-byte cart record at payload offset 78,472 and a 2,176-byte EEPROM region
at payload offset 78,600. The header grows to 320 bytes. Total:
`320 + 78,472 + 128 + 2,176 = 81,096`.

## Header extension (absolute offsets 256-319)

| Offset | Width | Field | Meaning |
| ---: | ---: | --- | --- |
| 256 | 32 | normalized payload digest | The instance's `payload_sha256` (the `LNX1` descriptor hash). |
| 288 | 4 | cart image length | The accepted `.lnx` file length (`object_len`), little-endian u32. |
| 292 | 4 | cart present | 1, little-endian u32. |
| 296 | 4 | EEPROM organization | 0 while the EEPROM feature is absent; any other value is refused. |
| 300 | 1 | cart cost | The priced cart access cost (`cart_cost_ticks`), stored as identity. |
| 301 | 19 | reserved | Must be zero. |

The cart cost occupies the first reserved byte because the locked decision
stores and validates it as snapshot identity; a restore into a different cost
is refused rather than silently repriced.

## Cart record (128 bytes, payload offset 78,472)

| Offset | Width | Field | Meaning and restore constraint |
| ---: | ---: | --- | --- |
| 0 | 1 | `block` | 8-bit block shift register. |
| 1 | 1 | `iodir` | Mikey `IODIR` latch. |
| 2 | 1 | `iodat` | Mikey `IODAT` latch. |
| 3 | 1 | `sysctl1` | Mikey `SYSCTL1` latch. |
| 4 | 1 | `audin` | Mikey `AUDIN` latch; must be zero while it is a placeholder. |
| 5 | 1 | `chip_enable_edge` | Last `SYSCTL1` bit 0; must equal `sysctl1 & 1`. |
| 6 | 1 | `read_pending` | 0 or 1. |
| 7 | 1 | `blind_write` | 0 or 1. |
| 8 | 2 | `counter` | 11-bit offset counter, little-endian u16; at most `0x7FF`. |
| 10 | 4 | `read_address` | Composed cartridge address of the last granted read, little-endian u32; `0xFFFFFFFF` when no read has latched. Restore recomputes the latched byte from the loaded image. |
| 14 | 2 | reserved | Must be zero. |
| 16 | 8 | `release_tick` | Pending release tick, little-endian u64. |
| 24 | 8 | `ready_tick` | Blind-write hold expiry, little-endian u64. |
| 32 | 96 | reserved | Must be zero; banking is load-time identity and `CS1` is per-access stateless, so no bank field is stored here. |

The read address is guest state, not image content: it must be either
`0xFFFFFFFF` or below the supplied data length (the loader's `data_len`,
which is `capacity0 + data_len1` for a banked image). A declared bank 1 may
be larger than the bytes actually supplied; an address in that unpopulated
tail is refused because the access path would have returned open bus and
latched no address. Restore recomputes the latched `read_data` byte from
this instance's image, which the content identity already proved identical,
so a blob never carries an image byte.

With `read_pending = 1`, `release_tick` must be at least the guest tick and
must equal the saved `cpu_ready_at`; with `read_pending = 0` it must be zero.
With `blind_write = 1`, `ready_tick` must be at least the guest tick and at
most `guest_tick + cart_cost + 12`; a read may follow a write before the hold
expires, so the write's own release tick is not retained and the bound is used
instead of an equality. With `blind_write = 0` it must be zero.

## EEPROM region (2,176 bytes, payload offset 78,600)

The region is sized for a 93C86: 2,048 data bytes, 64 device-state bytes and
64 spare bytes. While the EEPROM feature is absent it is written zero and
validated zero. EEPROM save bytes are carried in this reserved region as
EEP-04 requires, so a future snapshot may contain the caller's own save data;
no third-party content bytes are ever carried.

## Digest v7

A CART-feature machine uses the domain `lynxplosion.guest-state.v7`. The
digest hashes the existing v6 fields (CPU state, MAPCTL/page latch, guest
time/readiness, RAM, timer records, bus hold, video/audio/Suzy records) plus
the complete 2,580-byte format-11 continuation: the feature mask, the UART
record, the Video Policy 2 record, the 176-byte sprite record (zero when Suzy
is absent), the cart record and the EEPROM region. The v4/v5/v6 domains and
all format-8/9/10 bytes are unchanged.

## Restore validation

Restore validates the whole blob before the single apply step. A refused
restore leaves the instance byte-identical.

| Check | Status |
| --- | --- |
| Exact length, magic, header length | `LYNX_ERR_SNAPSHOT_INVALID` |
| Format other than the instance's expected format | `LYNX_ERR_SNAPSHOT_VERSION` |
| Build id, profile, RAM policy/seed, content identity, startup tier, entry/object length, timing policy | `LYNX_ERR_SNAPSHOT_MISMATCH` |
| Payload length, payload hash | `LYNX_ERR_SNAPSHOT_INVALID` |
| Cart cost | `LYNX_ERR_SNAPSHOT_MISMATCH` |
| Feature mask | `LYNX_ERR_SNAPSHOT_MISMATCH` |
| Normalized payload digest | `LYNX_ERR_SNAPSHOT_INVALID` |
| Cart image length, cart presence, EEPROM organization | `LYNX_ERR_SNAPSHOT_MISMATCH` |
| Header-extension reserved bytes, nonzero EEPROM bytes, a nonzero sprite record when CART is set without SUZY, an active sprite grant together with a pending cart access, and every cart-record field rule | `LYNX_ERR_SNAPSHOT_INVALID` |

A valid-length blob whose format field is 10 restored into a cart machine, or
whose format field is 11 restored into a BLL machine, is a
`LYNX_ERR_SNAPSHOT_VERSION` refusal. A wrong-sized blob is
`LYNX_ERR_SNAPSHOT_INVALID` because the exact length is checked first.

## Rights posture

Format 11 is identity-only: the cart record carries guest state, including
the composed read address, and the header carries identity, but no cartridge
image byte is ever written. Restore recomputes the latched read byte from the
already-loaded image. The fixed 81,096-byte size and a content-byte scan that
proves a distinctive cartridge marker never appears in the blob, including
after a granted read, together pin this posture.
