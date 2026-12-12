# UART selection, SERCTL and snapshot state

The UART is an additive machine feature. Existing callers use
`lynx_machine_init` and keep the legacy Mikey map, snapshot format 8 and guest
digest domain v4. A caller opts in with `lynx_machine_init_ex`, an exact-size
`lynx_machine_options`, and `LYNX_MACHINE_UART`. The options are separate from
`lynx_config`; config reserved bytes and C structure padding never select a
feature. A zero feature mask has the same machine bytes and behavior as the
legacy initializer for the same named config fields. Video timing and CPU
profile remain independent selections.

Every caller allocates the instance using the current build's
`lynx_machine_size()` and `lynx_machine_align()`. A refused extended init leaves
both the supplied storage and output pointer unchanged. Reset preserves the
feature selection and returns UART guest state to its empty reset condition;
load uses the same power-on path. No host pointer, clock or UART input/output
timeline is part of this guest state.

## SERCTL at `$FD8C`

The guest register is reachable only when UART was selected and MAPCTL routes
`$FD00`–`$FDFF` to Mikey. A RAM overlay wins through the existing decoder. The
legacy machine keeps `$FD8C` unavailable. `lynx_read_memory` continues to show
raw backing RAM, while `lynx_read_cpu_memory` peeks the mapped SERCTL value
without consuming or changing state. Only a granted CPU write/read performs a
guest bus access, and write watches report the completed store.

The register uses separate write configuration and calculated read status.
The write configuration stores `TXINTEN` (`$80`), `RXINTEN` (`$40`), `PAREN`
(`$10`), `TXOPEN` (`$04`), `TXBRK` (`$02`) and `PAREVEN` (`$01`). Bit 5 is
ignored. `RESETERR` (`$08`) is a write strobe that clears the error latches and
is not retained in the configuration. Thus the stable write mask is `$D7`.

Read bits report `TXRDY` (`$80`), `RXRDY` (`$40`), `TXEMPTY` (`$20`), parity
error (`$10`), overrun (`$08`), framing error (`$04`), received break (`$02`)
and the received ninth bit (`$01`). The declared software reset state has an
empty transmitter and receiver and no errors, so SERCTL reads `$A0`. This is a
software policy for the selected path, not a physical reset measurement.
SERDAT transfer timing, receive injection, TX observation and serial IRQ
progress are not implemented by this tracer; the internal state record has
canonical space for those later guest-time behaviors.

## Snapshot and digest identities

The 256-byte header and legacy 78,196-byte payload remain unchanged for
non-UART instances. These instances continue to use format 8 and the
`lynxplosion.guest-state.v4` digest domain.

Selected feature machines use format 9 with a 78,296-byte payload and the
`lynxplosion.guest-state.v5` digest domain. The payload keeps the exact format-8
prefix, then appends a fixed 100-byte extension:

| Payload offset | Length | Record |
| ---: | ---: | --- |
| 78,196 | 4 | Feature mask, little-endian u32 (`UART = 1`, `VIDEO_POLICY2 = 2`) |
| 78,200 | 64 | UART guest state |
| 78,264 | 32 | Video Policy 2 state |

The feature mask must match the initialized machine. For the format-9 UART
record, byte 0 is stable SERCTL write configuration; bytes 1–2 are TX holding
and active bytes; byte 3 contains holding-valid, active-valid and latched-ninth
flags; bytes 4–5 are TX frame phase and Timer 4 divide-by-eight phase; bytes
6–7 are corresponding RX phase and divider; byte 8 is RX data; byte 9 contains
RX-ready, ninth-bit and received-break flags; byte 10 contains parity, overrun
and framing errors; byte 11 is serial IRQ state; bytes 12–13 hold received
break progress as little-endian bit periods; byte 14 is break-active. Bytes
15–63 are reserved zero, with byte 15 reserved for a future current-tick RX
injection guard. The phase fields encode idle as zero and active stages as
1–15; dividers are 0–7; booleans are 0 or 1; break progress is 0–24. The
format-9 Video Policy 2 record is reserved and zero in this plan.

Snapshot encoding writes named fields little-endian, never C structure padding
or host observations. Restore checks the exact build and loaded-content
identity, format and payload size, whole-payload SHA-256, feature mask and
candidate state before applying anything. A format-8 blob cannot be restored
into a format-9 UART instance, and vice versa. A refused restore leaves the
machine unchanged. Format 10 and digest v6 remain reserved for Phase 9.
