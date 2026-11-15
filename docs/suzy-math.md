# Suzy math register policy

This note records the project’s deterministic software policy for the mapped
Suzy math registers. It separates source observations from selected behavior
and leaves hardware accuracy unqualified.

## Source observations and limits

The [Epyx math chapter](https://www.monlynx.de/lynx/lynx9.html) and
[address appendix](https://www.monlynx.de/lynx/hardware.html) describe paired
operand, product, quotient and remainder registers; signed and accumulated
multiplication; divide; and the SPRSYS math flags. They describe 44 ticks for
plain multiplication, 54 ticks for signed or accumulated multiplication, and
176 plus 14 ticks per leading zero in the 16-bit divisor for division. These
are document observations, not measurements on Lynx hardware.

The pinned Math diagnostic has eight cases. Cases 1–7 check meaningful result
bytes at offsets 0–13. Case 5 contains the expected remainder comparison but
comments out its branch, so it cannot establish general remainder behavior.
Case 8 observes timer deltas at offsets 14–15 and leaves 16–17 reserved. The
pinned Memio diagnostic has three cases whose meaningful result ranges end at
offsets 3, 7 and 12; later result bytes are reserved. These source files are
unchanged, and their comments are not treated as hardware measurements.

The source-built math observation completes all eight groups on both selected
profiles with 14/14 scoped arithmetic bytes accepted. Its timing status and
diagnostic bytes remain separately visible and are not a complete latency
trace. The memio source observation exposed and now checks the Green palette
register's four-bit readback; Blue/Red registers preserve their full byte.
These source results agree with the current deterministic software behavior,
not with a physical unit or the complete SUZ-02 contract.

The math/memio evidence validator re-reads all 18 raw bytes, every meaningful
source row, the group classification and the separate strict/scoped verdicts.
Fault controls corrupt each arithmetic and register group, reject absent
completion and altered profile/build identity, and independently mutate math
timing bytes 14 and 15. A timing-only mutation keeps the 14/14 scoped result
but the strict-record validator fails with the exact source mismatch. These
are validation controls over copied or captured software records, not new
measurements or exceptions to source agreement.

The selected timing constants below are deterministic guest-time policy. No
row-based parameter fitting was performed. No emulator implementation source,
BIOS, firmware, commercial ROM or diagnostic payload is included in this
project’s implementation. Full SUZ-02 agreement, the existing EVD-02 timing
gap and physical hardware qualification remain open.

## Mapped register and alias behavior

The backing window has 48 bytes. CPU accesses at `FC00..FC2F` and `FC40..FC6F`
use `address & 0x3F`; the latter range mirrors the former. `FC30..FC3F`,
`FC70..FC7F` and other unsupported Suzy addresses remain unavailable. Reads
and writes do not fall through to hidden RAM. The existing `FC92` SPRSYS,
`FCB0` JOYSTICK and `FCB1` SWITCHES path remains owned by `core/input.c`; input
sampling still occurs at the granted CPU read edge.

| Mirror address | Software meaning |
| --- | --- |
| `FC52..FC53` | CD low/high bytes; an explicit high write at `FC53` updates the CD sign latch in signed mode |
| `FC54..FC55` | AB low/high bytes; an explicit high write at `FC55` updates the AB sign latch and starts multiply |
| `FC56..FC57` | NP divisor low/high |
| `FC60..FC63` | EFGH input/output bytes, little-endian by ascending address; explicit write at `FC63` starts divide |
| `FC6C..FC6F` | JKLM accumulator/remainder bytes, little-endian by ascending address; explicit write at `FC6C` clears warning |
| `FC92` | Composed SPRSYS status and supported math/input controls |

An even low-byte write clears the paired high byte in either view. That
storage effect does not start an operation or update a sign latch. Command,
sign-conversion and warning-clear actions belong only to the named mirror
ports in `FC40..FC6F`; corresponding base-window writes are ordinary storage
writes. In particular, a write to base `FC15` or `FC23` does not start
multiplication or division.

In signed mode, an explicit high-byte write converts a value greater than
`8000` to its unsigned magnitude and latches a negative sign. `8000` remains
positive under the selected software interpretation. Explicit high writes of
zero retain a negative-zero sign latch; a zero product is not negated and does
not set carry. Low-byte auto-clearing and mode-only SPRSYS writes preserve
existing sign latches. For `FFFD * 0005`, the selected result is
`FFFFFFF1`; a later low-only CD write can therefore use the stale negative CD
sign. These quirks are software policy based on the pinned diagnostic’s
observed cases, not a complete electrical model.

SPRSYS reads expose busy (`80`), warning (`40`), carry (`20`), the existing
lefthand input orientation (`08`) and math unsafe (`04`). Writes accept signed
(`80`), accumulate (`40`), lefthand (`08`), clear unsafe (`04`) and ignored
bit zero (`01`). Unsupported sprite-control bits are rejected atomically.
During an operation, valid SPRSYS mode, clear-unsafe and orientation changes
remain accepted; the pending arithmetic uses its captured mode. Input
orientation still passes through the existing input writer.

While a math operation is busy, a CPU write to math backing index `12..17`,
`20..23` or `2C..2F` (hex) through either view, including a repeat `FC55` or
`FC63` command, does not stop the run and does not disturb the pending
operation. The machine holds that write's bus cycle until the operation's
deadline while other guest time continues, then performs the write in program
order against the idle device. An even low-byte write still clears its paired
high byte, a command port starts a new operation at that tick, and `FC15` and
`FC23` remain storage only. Ordinary SCB backing outside those ranges remains
writable. Reads and valid SPRSYS writes remain available. Completion sets
unsafe; SPRSYS bit `04` clears it. Warning is sticky until the explicit `FC6C`
write or reset.

The wait is an unverified software scheduling policy, not a hardware claim. The
Epyx math chapter says only that the hardware "is not re-entrant", that once
started a multiply or divide "can not be messed with", and that software
should poll for completion or wait (54 ticks for a multiply, 400 ticks at most
for a divide). It is silent on stalling, dropping or corrupting a write made
while an operation runs. The chapter's Qbert Root sequence, which writes `E`
right after starting a multiply, and its interrupt-routine save and restore
hazard are not modelled: here the multiply completes, then the write starts a
divide. This policy supersedes the refusal chosen in Phase 7 D-13 (item 3 of
its named policies), under which such a write ended `lynx_advance` with
`LYNX_STOP_UNAVAILABLE` and then made no further progress.

Four alternatives were rejected. Accepting the write into backing storage would
force changes to the `lynx__suzy_valid` and snapshot validators, and completion
would overwrite the guest write. Dropping the write with a flag would need new
state, snapshot format 9, digest domain v5 and every golden rewritten. A
non-terminal refusal (`LYNX_STOP_UNAVAILABLE` once) would change the stop-reason
contract and break host loops. Keeping the refusal and documenting it would
leave the livelock that this policy closes. The direct `lynx__suzy_write`
refusal of a busy math backing write remains as defense in depth: it is
unreachable from the CPU for any reachable state, and a forged state whose
deadline is stale degrades to it instead of a silent no-op. One refusal stays
terminal by design: a multiply or divide command whose new operation cannot
complete within the guest-time headroom is not performed, and the run stops
`LYNX_STOP_UNAVAILABLE` with no progress on every repeat.

## Arithmetic and status software policy

Unsigned multiplication uses 16-by-16-bit unsigned operands and publishes the
32-bit result at `FC60..FC63`. A signed operation multiplies the magnitudes
captured by explicit high writes and applies two’s-complement negation only
when exactly one latched sign is negative and the product is nonzero. With
accumulation enabled, the signed or unsigned product is added to the captured
32-bit JKLM value modulo 2³². Carry then reports overflow of that unsigned
addition; without accumulation, carry reports a nonzero signed negation.
Overflow sets warning, while a non-overflowing operation does not clear an
existing warning. A write to `FC6C` clears warning and preserves carry.

Division is unsigned regardless of the signed or accumulate controls. The
software result is quotient `EFGH / NP` at `ABCD` and the mathematical
unsigned remainder at `JKLM`. A nonzero remainder sets carry. Division by
zero produces quotient `FFFFFFFF`, remainder zero, warning and carry. The
general remainder rule is an explicit deterministic software choice; the
pinned diagnostic’s disabled remainder branch cannot establish hardware
correctness.

The selected guest-time schedule is 44 ticks for plain multiplication and 54
ticks when signed or accumulation mode is active. Division takes 176 plus 14
times `clz16(NP)` ticks, with `clz16(0) = 16`. No CPU, video or refresh bus
ownership is taken. A held math write is a derived CPU wait, not ownership:
video, refresh, timers and audio continue, and the wait adds no remaining ticks
to `LYNX_REG_CPU_STATE`: it reports only what is left of the cycle before the
held write, so it can read a few ticks for the first ticks after the write
becomes pending and reads 0 for the rest of the wait. Once the held write is
granted, the register shows that write cycle's own remainder like any granted
cycle. An interrupt asserted during the wait is taken after the held store,
stretching its latency by up to the remaining operation time (at most 400
ticks). At an advance target equal to the deadline, the operation remains busy;
the next positive advance applies the pending event before CPU work at that
tick.

## Snapshot and digest continuity

Snapshot format 8 keeps its 88-byte canonical Suzy record at payload offset
`78108`, within the existing `78196`-byte payload. The record still contains
the 48 register bytes, sign and mode flags, operation kind, latched operands,
controls, dividend, accumulator, signs, start and deadline ticks. The record, offset and payload size are
those of format 8 and digest domain `lynxplosion.guest-state.v4`, which entered
with the first Suzy plan and agree across the core, API and diagnostic readers. Active multiply and divide restore
requires a reachable operation kind, canonical mode/operand latches, exact
checked deadline and a current tick between start and deadline. Pending
results are recomputed from captured inputs rather than trusted from serialized
outputs. Candidate validation completes before any machine state is applied. A
snapshot taken while a write is held restores into the same wait, because the
wait is derived from the reposted CPU request and the Suzy deadline and adds no
serialized state.

The canonical guest-state digest domain is
`lynxplosion.guest-state.v4`. The skeleton golden moved from
`4118959d3b07f1b1786e84dfb8f5f584e8e8e493bb8d955cdd019a3df2250342` to
`7cd1222c5491855a8e7f50b5bc44dbd42871acd04bfc54ceaf69e2fe48221898` when the
domain moved from v3 to v4 in Phase 7; its workload issues no math writes, so
the busy-write wait leaves it as it is. Suzy sensitivity continues to cover
every serialized operation latch as well as all 48 backing bytes, without
treating host observations as guest state. `det.suzy_paths` compares coarse,
one-tick, irregular, interleaved-instance and restored continuations for plain,
signed, accumulated and division operations under both Lynx profiles.

`suzy.lifecycle` checks each selected multiply timing class and division
`clz16` boundaries 0, 1, 15 and 16 at the half-open deadline. It also aligns a
pending CPU status read with completion, and verifies reset/load cancellation
plus whole-instance preservation after a refused load. `suzy.snapshot_refusal`
rehashes malformed operation, sign, mode, idle, deadline, start and backing
register candidates before restore; each refusal preserves every instance
byte, including host watch state. A reachable snapshot exactly at its deadline
remains busy and completes on the next positive advance. A control change made
while busy survives save/restore without changing the operation's captured
mode.

## Early integration record

The updated skeleton observation digest is
`7cd1222c5491855a8e7f50b5bc44dbd42871acd04bfc54ceaf69e2fe48221898` on both
native Clang and the exact GNU checkout. Before it was accepted,
`det.suzy_sensitivity` passed, and the pre-update golden produced a different
digest in each environment because it matched the old state format. The
two-run, two-instance, golden, golden self-test, claim-template and
claim-template self-test checks passed after the refresh.

The early native full inventory found two API self-test expectation drifts
after Suzy became mapped: the map-route mutant now first fails the RAM route
sentinel, and the raw-read mutant now first fails the raw backing-RAM value.
Both controls name those semantic failures, and the native API and memory
groups passed 72/72 after repair. The early GNU checkout built and passed all
252 registered tests with the two declared page-mode observation skips, using
ASan and UBSan with non-recovering sanitizers. Final qualification, including
the effective GNU flags, is in `07-QUALIFICATION.md`.

## Evidence boundary

`suzy.tracer`, `suzy.snapshot_tracer`, `suzy.registers`, `suzy.arithmetic` and
`suzy.flags` exercise mapped guest writes and public mapped reads on Lynx1 and
Lynx2. Arithmetic checks compare edge and deterministic seeded unsigned
vectors with a test-owned `uint64_t` model, plus hand-derived signed,
accumulation and divide cases. The phase’s later lifecycle and copied-source
fault controls add boundary, forged-snapshot and mutation evidence. The four
fault controls independently disable the mapped command action, flip one
product bit, delay completion by one tick and flip the saved active sign while
keeping the candidate reachable; each mutant fails only its named semantic
assertion between clean baseline runs.

`suzy.busy_wait` pins the math write wait as a software outcome: the exact 28
blocked addresses, each held write landing after the deadline, slicing,
snapshot, interrupt, A/V back-pressure and reset equivalence on both profiles,
RAM-routed and flat-content controls that do not wait, and the terminal
headroom stop. A fifth fault control, `suzy.fault.wait`, removes the one wait
line and fails only its named held-until-completion assertion between clean
baseline runs.

These checks establish only the stated deterministic software contract. They
do not establish full Suzy behavior, sprite behavior, general remainder
hardware behavior, Lynx timing accuracy or hardware accuracy. Rights, physical
testing, release and EVD-02 stops remain unchanged.
