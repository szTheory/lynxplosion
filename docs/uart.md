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
load uses the same power-on path. UART register and frame state use guest time;
the host TX observation FIFO is a separate bounded part of the caller-owned
machine storage and is not part of guest state.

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

## Timer 4 transmit policy

When UART is selected, a granted CPU write to `$FD8D` loads the TX holding
register. A later write before the holding register empties replaces its byte.
Timer 4's natural borrow drives the transmitter's divide-by-eight phase, so a
bit lasts `8 × (backup + 1) × 16` guest ticks at Timer 4's one-microsecond
source. Stopping Timer 4 freezes the partial bit phase; restarting it resumes
that frame. Timer 4's interrupt behavior is unchanged.

The registered software timing choice starts an idle write after two bit
times, raises TXRDY when the holding byte moves into the shift stage, and
completes the standard 11-bit frame after its stop bit. A held byte can then
transfer directly into the shift stage. Parity is latched at that handoff.
With PAREN clear, PAREVEN is the ninth bit. With PAREN set, it selects even or
odd parity. The receiver checks the ninth bit against the selected parity.
RX parity checking remains enabled when PAREN is clear, as described in the
[Epyx UART chapter](https://www.monlynx.de/lynx/lynx8a.html).
This timing choice follows the pinned suite's described ordering. Its stages
remain unverified. The source predictions in `uart-source-predictions.md`
remain unchanged.

TXBRK holds the transmit stage in break while asserted. Releasing it produces
one completed break observation at the next bit boundary, then hands off any
held byte. TXOPEN selects the software open-collector shared-pin path. A local
echo appears at the registered end-of-tenth-bit stage before TXEMPTY. The
source's echo timing and electrical level remain unverified. If an external
receive frame or held break overlaps that stage, the receiver keeps the
external input, drops the local echo and sets FRAMERR. This also applies when
the external stop stage and local echo happen on the same Timer 4 borrow.

The receiver has one holding byte. RXRDY stays set until a granted CPU read of
SERDAT. `lynx_read_cpu_memory` and opcode peeks do not consume it. Reading the
byte clears RXRDY and retains the last byte, ninth-bit and received-break
indications until another frame completes. A new complete byte replaces an
unread byte and sets OVERRUN. PARERR, OVERRUN and FRAMERR remain set until a
SERCTL write with RESETERR. That strobe clears only the error latches.

## Receive timeline and IRQ

The host owns an ordered array of at most
`LYNX_UART_RX_TIMELINE_CAPACITY` rows and its cursor. Each 16-byte
`lynx_uart_rx_row` contains a guest tick, byte, flags and six zero reserved
bytes. Flags select the ninth bit, a framing error or a break. Break rows use
byte zero and the BREAK flag alone. A break holds the input line low until a
later non-break row releases it. The receiver recognizes it after 24 Timer 4
bit periods. A normal row completes after eleven matched Timer 4 bit periods.
These matched clocks and shared-pin rules are software policy.

`lynx_uart_validate_rx_timeline` checks the complete bounded span without
changing the machine or retaining the caller's buffer. Ticks must be at or
after the current guest tick, strictly increasing and inside scheduler
headroom. Flags and reserved bytes must be canonical. `lynx_uart_inject_rx`
accepts one row only when its tick equals the current guest tick. It refuses a
second row at the same tick or while a receive frame is active. A caller
replays by advancing to the row tick with the half-open scheduler, validating
the schedule, injecting the row once and resuming from its own cursor.
Malformed rows return `LYNX_ERR_ARGUMENT` or `LYNX_ERR_RANGE`. A duplicate row
or occupied receive lane returns `LYNX_ERR_STATE`. A disabled UART returns
`LYNX_ERR_UNAVAILABLE`.

TXINTEN and RXINTEN enable level-sensitive readiness sources. The serial IRQ
latch sets when enabled readiness is evaluated during a SERCTL write or a
Timer 4 borrow. INTRST bit 4 clears the serial latch, then immediately checks
the readiness level again. An active level therefore remains pending. A stale
serial latch stays pending after readiness ends until it is acknowledged.
FD80 and FD81 readback OR serial IRQ bit 4 with timer and software pending
bits. The CPU IRQ line and wake state include both sources. INTSET state stays
in the timer bank. INTRST clears each selected timer/software bit and UART bit
4 while preserving unrelated pending bits.

Completed byte observations enter a fixed 64-row FIFO. Each row reports the
completion guest tick and byte. Its flags include
`LYNX_UART_TX_FLAG_NINTH` or `LYNX_UART_TX_FLAG_BREAK`. Reserved row bytes are
zero. A full FIFO blocks only when a completed TX record is due. The scheduler
returns `LYNX_STOP_OUTPUT` before consuming that Timer 4 borrow. It also leaves
same-tick timer/audio, video, refresh, sample, and CPU work untouched. Earlier
ticks in the call may have completed. Drain space and retry to process that
exact completion once.

`lynx_uart_drain_tx` copies the available prefix in FIFO order without
advancing guest time. The entire requested output range and count must be
disjoint from one another and the machine, and address arithmetic must not
wrap. Invalid calls leave the machine, destination, and count unchanged. A
zero-capacity call with a null output is valid. Drain rows before saving when
the caller needs to retain observations: the FIFO is host-only and is omitted
from both snapshots and guest digests. A successful restore, reset, or content
load clears it; a refused restore preserves it.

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
6–7 are RX phase and divider; byte 8 is the last received byte, retained after
RXRDY clears; byte 9 contains RXRDY, ninth-bit and received-break flags; byte
10 contains parity, overrun
and framing errors; byte 11 is serial IRQ state; bytes 12–13 hold received
break progress as little-endian bit periods; byte 14 is the sampled
break-active state; byte 15 is the current-tick host-row guard; byte 16 is the
active RX byte; byte 17 contains active RX flags; bytes 18–25 hold its start
tick as little-endian u64. Bytes 26–63 are reserved zero. The TX and RX frame
phases encode idle as zero and active stages as 1–12 and 1–11 respectively.
Dividers are 0–7. Booleans are 0 or 1. Break progress is 0–24. The
format-9 video record is zero unless Video Policy 2 is selected. That policy
uses the slot for page-stream and display-group continuation.
[Video timing policies](bus-video-policy.md)

For TX, format-9 phase is zero while idle. It is one or two during the idle
start delay. Phase two through twelve represents an active frame when the
active-valid flag is set. The divider is the accepted Timer 4 borrow count
within the current bit, from zero through seven. The holding and active bytes,
their validity flags, latched ninth bit, and break state are validated as
named fields. Completed host output rows are never serialized. Draining them
leaves the saved bytes and v5 guest digest unchanged.

Snapshot encoding writes named fields little-endian, never C structure padding
or host observations. Restore checks the exact build and loaded-content
identity, format and payload size, whole-payload SHA-256, feature mask and
candidate state before applying anything. A format-8 blob cannot be restored
into a format-9 UART instance, and vice versa. A refused restore leaves the
machine unchanged. This document covers formats 8 and 9. Format 10 appends the
Suzy sprite continuation and selects guest digest `lynxplosion.guest-state.v6`
when `SUZY1` is enabled; see [Suzy snapshot continuation](snapshot-suzy.md).
