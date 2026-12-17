# Video, refresh and CPU bus policy

This document separates the source-backed bus rules from the project's
unverified schedule. It applies to the native Lynxplosion core and does not
describe calibrated Lynx hardware timing.

## Policy identities

The default `LEGACY_FLAT5` policy uses five-tick CPU cycles and leaves the
bus available to the CPU and Suzy without video or refresh grants. Select
`VIDEO_POLICY1` for single-byte DMA or `VIDEO_POLICY2` for display groups and
a wider CPU instruction stream. `SUZY1` is a separate opt-in identity that
composes the `VIDEO_POLICY2` behavior with a first resumable sprite-fetch path.
Each selection has its own timing identity.

`VIDEO_POLICY1` is a deterministic software schedule:

| Requester | Request schedule | Grant duration | Status |
|---|---|---:|---|
| Video | One byte per visible row, up to 80 bytes; the next byte is requested at the prior grant's release | 5 guest ticks | Unverified software choice |
| Refresh | One request at each 256-tick phase, with at most one pending request | 5 guest ticks | Unverified software choice |
| CPU | Existing posted micro-operation when its priced cycle is ready | Price is selected only when granted | Existing guest CPU operation |

Missed refresh phases coalesce into one pending request. After a delayed grant,
the next deadline remains on the original 256-tick phase grid and is the first
phase strictly after the grant. No burst of catch-up refreshes is generated.

## Exclusive arbitration

One guest-time scheduler arbitrates timer events and bus grants. The source
specification says one bus master owns the system bus at a time and orders
Video before Refresh before CPU. Equal-tick video and refresh requests therefore
grant video first; the refresh request stays due until the video grant releases
the bus. A video request that arrives during refresh waits for refresh release.
CPU requests remain posted with their address, data, flags and cycle kind while
another master owns the bus. `cpu_ready_at` describes only the end of the
priced CPU cycle; it does not include ownership delay. The private `bus_hold`
test seam remains a separate gate.

Every bus grant consumes its interval before another requester can start. The
video and refresh candidates wait until `cpu_ready_at` when an already granted
CPU cycle still owns the bus. Their relative priority applies at that release
tick, including when both requests became pending during the CPU interval.
This repairs the earlier scheduler's overlapping grants; it does not calibrate
the policy's numeric costs against hardware or the timer-suite expectation.
The half-open advance budget still excludes an event exactly at the target, while
timer work continues during video and refresh ownership. A one-shot watch is
reported only after the original CPU write completes. Disabling display DMA in
the middle of a row abandons that partial row and its remaining DMA requests;
re-enabling waits for the next Timer 0 row event. Already consumed guest time
and completed byte grants are not rolled back.

## CPU page-mode subset

`VIDEO_POLICY1` uses a same-page opcode mode. MAPCTL bit 7 must be clear, the request
must be an opcode fetch to CPU-mapped RAM in address page `$00`–`$FE`, and the
last successful CPU RAM access must have been in that same 256-byte page. Any
CPU RAM access records its page, including operands, data reads and writes; a
non-RAM CPU access clears the latch. The page `$FF` is excluded by this policy.

The Epyx CPU chapter says opcode decode and other system state can veto a
same-page opportunity, but does not list every eligible decode. To avoid
crediting all same-page fetches, this first software policy whitelists only the
standard `$EA` NOP opcode, which is common to both implemented CPU profiles.
That whitelist is an explicit conservative, unverified project choice, not a
source claim about the NOP decode. Other opcode fetches, operand/dummy cycles,
data reads and writes remain five ticks. An eligible NOP fetch costs four
ticks. Every video or refresh grant clears the saved page continuation before
the CPU is reconsidered; the next CPU RAM access establishes a new page.

The one-byte snapshot slot at payload offset 15 stores zero for no page or
`page + 1` for the prior page, in the format-8 payload. Legacy
flat5 and MAPCTL-disabled snapshots require zero there. Exact build identity
continues to govern snapshot compatibility.

## VIDEO_POLICY2

Video DMA reads ten eight-byte groups for each visible line. Group zero starts
at the first visible Timer 0 borrow. On later lines, the previous line can
prefetch group zero. The first regular group starts at the line borrow plus
`max(line_period - 1920, 0) + 10` guest ticks. Subsequent nominal requests are
192 ticks apart, including the following line's group zero. Actual grants
wait for the bus. Each group reads eight bytes and holds the bus for 40 ticks.
A new Timer 0 line cuts off any unfinished row. The frame reports partial
capture and keeps the fixed-size output tails zero.

The 192-tick cadence and initial prefetch follow the pinned MIT timing guide.
The 10-tick start offset is a fixed point inside the guide's observed 8–12
tick range. The 40-tick hold is a software choice of eight five-tick RAM
cycles. Refresh shares the existing phase grid and five-tick hold. With this
policy, DISPCTL supports the ordinary nonflipped four-bit color form, using
`$0C` for DMA off and `$0D` for DMA on.

A granted opcode or encoded operand fetch to CPU-mapped RAM can open the
instruction stream when MAPCTL bit 7 is clear. An open stream prices the
next qualifying fetch at four ticks except at addresses ending in `0`.
Data, pointer, stack and vector cycles close it. Direct absolute jumps,
untaken branches and taken zero-displacement branches preserve it. A
nonzero taken branch closes it after the displacement. The scheduler clears
the stream on each video or refresh grant. Lynx I MAPCTL reads return the
written latch under this policy. Lynx II reads return
`(written | $70) ^ $80`. Both reads use full data cycles.

Format 9 and guest digest v5 identify VIDEO_POLICY2 with UART selected
independently. The 32-byte video extension stores the CPU stream flag,
Timer 0 history, prefetch state and target ordinal, line period, most recent
Timer 0 borrow and reserved zero bytes. The established video record holds
the nominal request deadline, actual bus release, group cursor and captured
bytes. Both records are validated together before restore.

Sources for the group schedule, instruction stream and normal color mode.
[Pinned MIT video timing guide](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/lynx-video-timing.md),
[pinned MIT page-mode guide](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/lynx-page-mode.md),
[Epyx display chapter](https://www.monlynx.de/lynx/lynx5.html).

## SUZY1

`SUZY1` keeps the `VIDEO_POLICY2` display, DISPCTL and CPU page-mode rules.
It adds a fourth exclusive bus master for sprite fetch and paint. Video,
Refresh, CPU and sprite work keep their declared priority. An in-flight grant
holds its interval to release; pending higher-priority owners are reconsidered
at that boundary.

The sprite continuation stages the 11-byte SCB prefix, then reads the optional
8.8 size, stretch, tilt and palette fields selected by `SPRCTL1`. A skipped SCB
consumes its five-byte prefix and advances to its link. A row offset of 0 ends
the sprite image, 1 advances the quadrant, and values 2–255 describe the next
source-row address and its 1–254 bytes. Raw sprite reads and stores use indexed
16-bit RAM directly, including addresses numerically in the CPU MMIO range,
and wrap at `$FFFF`; these accesses do not invoke device registers or CPU write
watches. The first raw source fetch of each emitted destination row also
carries a 72-tick row-start price, so that read holds 77 ticks; each vertical
repeat re-processes the source record and pays it again. The price is the
measured warm-row base from the pinned MIT sprite guide, which gives a
one-pen expansion row as close to 72 plus twice its outputs. A measured W8
eight-output warm row was about 89 ticks.

The source describes horizontal and vertical size as 8.8 fixed point, with
`$0100` representing one destination unit. Literal rows derive source pixels
from bytes and bits per pixel; packed rows use their packet type and count.
Each decoded pixel advances bounded horizontal work; vertical size determines
the destination-line repeats. The decoded 4-bpp pen stream uses the SCB palette
for all eight sprite types, with the type's transparency, shadow, background,
or XOR behavior. Drawing is clipped to the 160 by 102 display and writes
nibbles at raw `VIDBAS + y*80 + x/2`, wrapping modulo 65,536. Full video-byte
writes cost five ticks; partial-byte updates cost ten ticks and preserve the
untouched nibble. A clipped or otherwise non-memory column costs one tick.
Types 0 and 1 write background pixels; type 1 is intrinsically noncolliding,
while type 0 can update collision memory with zero nibbles when collision is
enabled. Type 6 applies its XOR video operation to the prior byte.

Collidable types also update raw `COLLBAS + y*80 + x/2` bytes. A partial
collision-byte update costs ten ticks; a full-byte update costs five. The
global no-collision bit is `SPRSYS` bit 5; the SCB no-collision bit is control
byte 2 bit 5. The painter retains the greatest collision index it observes
and writes that value to the eligible SCB depository. `COLLOFF` is interpreted
as a signed offset from the SCB address when the SCB fetch completes; the
latched result wraps modulo 65,536. A depository write costs five ticks and
finishes before the staged next SCB is fetched. For a pixel that affects both
video and collision memory, video commits first, then collision memory.

Every raw-memory commit occurs when its grant starts, and the interval remains
reserved until its exclusive release. Its snapshot continuation validates the
committed bytes and resumes at that boundary without replay. The 32,768-grant
software ceiling bounds cyclic chains and maximum-scale rows; the counter is
checked before each new grant. A 160 by 102 background fill wrote all 8,160
video bytes in 16,345 grants, leaving 16,423 grants of headroom. A two-SCB
cyclic chain reached the ceiling at guest tick 167,645 on both profiles. Each
grant has a positive bounded price, from one tick for column work through 77
for a row-start source fetch, and non-grant geometry work is bounded to a
single step, so chains cannot spin without consuming the finite grant budget.
The measured fill is a software workload bound, not a physical timing claim.

The RAM prices and step ceiling are unverified software policy. The hardware
reference describes SCB fields, fixed-point scale, clipping, background video
stores, collision behavior and partial-byte preservation. [Epyx
Sprite/Collision](https://www.monlynx.de/lynx/lynx6.html)

Eligible equal-tick video and refresh requests retain their earlier priority,
followed by CPU and then sprite work. A raw sprite RAM grant clears the saved
CPU page continuation before CPU reconsideration, using the established
Video/Refresh invalidation rule. The scaled-column accounting step does not
read RAM. This is a bounded software schedule; the numeric cost and exact
physical grant timing have not been measured on hardware.

The saved continuation preserves fetch, column and paint grants across host
returns and snapshot restore. CPU write watches remain scoped to CPU writes.

Format 10 appends a fixed 176-byte sprite continuation to the unchanged
format-9 payload. It uses a new SUZY feature bit and guest digest v6 only when
`SUZY1` is selected. The existing optional UART record stays independently
controlled by the machine options; selecting `SUZY1` alone does not enable
UART.

The profile and timing identity report what the caller selected. A shared
video implementation may normalize `SUZY1` to `VIDEO_POLICY2` internally for
display scheduling without changing that configured identity.

## Evidence boundary

The Epyx Handy specification documents exclusive bus ownership, the
Video/Refresh/CPU priority, display DMA enable, and CPU page-mode constraints.
It does not define the complete DMA cadence, per-byte grant duration, refresh
period, or all ownership transition edges. Those numeric schedules above are
therefore explicit software policy, not hardware measurements. They must not
be tuned to match the pinned page-mode or timer-suite oracle.

The Epyx CPU chapter describes opcode-directed timing and full cycles
for data access. VIDEO_POLICY2 uses the pinned guide's observations for
encoded operand bytes and interruptions to the instruction stream.
[Pinned MIT page-mode guide](https://github.com/drhelius/lynx-tests/blob/b583dc43d532d3c41563a6fa35420614fbcead89/lynx-page-mode.md).

Primary references: Epyx, *Handy Hardware Specification*, [CPU/ROM chapter,
"RAM Page Mode" and "CPU Cycle Tick Summary"](https://www.monlynx.de/lynx/lynx4.html),
and [Appendix 1, "System Bus Interplay"](https://www.monlynx.de/lynx/lynx11.html).
The documentation establishes constraints and priority; it does not establish
the unverified schedule in `VIDEO_POLICY1`.
