# Suzy Snapshot Continuation

This document specifies the fixed Suzy sprite continuation in snapshot format
10. It is a byte format, not a copy of the private C structure. The record
keeps the Phase 9 fetch and scheduler state together with fields reserved for
the Phase 10 painter, so adding painter behavior does not require a larger
record or a new digest encoder.

## Compatibility and composition

Every snapshot has a 256-byte header. The payload prefix through the original
Suzy arithmetic state is 78,196 bytes. The format and digest version depend on
the selected features:

| Snapshot format | Guest digest domain | Payload length | Selected features |
| --- | --- | ---: | --- |
| 8 | `lynxplosion.guest-state.v4` | 78,196 | No UART, Video Policy 2, or Suzy continuation feature |
| 9 | `lynxplosion.guest-state.v5` | 78,296 | UART and/or Video Policy 2; no Suzy continuation |
| 10 | `lynxplosion.guest-state.v6` | 78,472 | SUZY1 and Video Policy 2, with UART independently optional |

Format 9 appends the four-byte feature mask, 64-byte UART record and 32-byte
Video Policy 2 record to format 8. Format 10 keeps that exact prefix and appends
this 176-byte record. Its payload-relative offset is 78,296; its absolute
snapshot offset is 78,552. The final format-10 snapshot is 78,728 bytes.

SUZY1 always selects the Video Policy 2 and Suzy feature bits. Enabling UART
adds the UART bit without changing the record size or field order. Restore
requires the exact format, build, profile, RAM configuration, timing policy,
loaded content and feature selection expected by the target instance. It does not migrate
between formats or builds. Phase 8 outputs pin the format-8 payload and v4
digest, plus format-9 payloads and v5 digests for UART, Video Policy 2 and their
combination. The header build-id is intentionally outside those payload and
digest comparisons.

All integers in this record are little-endian. Signed values use two's-
complement encoding. One-byte flags and tags are unsigned bytes. Arrays are
literal byte sequences. No C padding is written. Bytes with no assigned field
are zero and validated as zero. Offsets in the table are relative to the start
of this 176-byte record.

## Format-10 field table

| Offset | Width | Field | Meaning and current restore constraints |
| ---: | ---: | --- | --- |
| 0 | 1 | `busy` | Boolean: sprite engine is active. |
| 1 | 1 | `bus_enabled` | Boolean: sprite requests may use the shared bus. |
| 2 | 1 | `stop_requested` | Boolean: stop after the current boundary; must be zero when inactive. |
| 3 | 1 | `done_pending` | Boolean sticky completion awaiting acknowledgement. It can remain set after the engine becomes idle. |
| 4 | 1 | `cpu_sleeping` | Boolean. If set, the engine must be busy and bus-enabled, with no timer/UART IRQ pending and no sticky completion. |
| 5 | 1 | `collision_inhibit` | Boolean copied from the Suzy system control. Collision output is not yet implemented. |
| 6 | 1 | `grant_kind` | Tag: `0` none, `1` raw-RAM read, `2` scaled-column work, `3` aligned full-byte literal paint, `4` partial-byte literal paint read-modify-write. |
| 7 | 1 | `phase` | Tag: `0` idle, `1` SCB fetch, `2` row-offset fetch, `3` row-data fetch, `4` scaled row work. Active state requires a nonzero phase and SCB address. |
| 8 | 2 | `grant_addr` | 16-bit raw RAM address for a read or paint grant. Zero for a column grant or no grant. |
| 10 | 1 | `grant_data` | Latched byte read from raw RAM, or the committed output byte for a literal paint grant. Zero for a column grant. |
| 11 | 1 | `read_latch` | Byte read for a raw read or the original byte for a partial-byte literal update. Zero when absent. |
| 12 | 1 | `scb_cursor` | Next byte index in the staged SCB; at most `scb_length`. |
| 13 | 1 | `scb_length` | Staged SCB byte count. The 11-byte prefix may be extended by the control byte; valid length is derived from the staged SCB control bits. |
| 14 | 1 | `quadrant` | Quadrant progress, from 0 through 4. |
| 15 | 1 | `bit_count` | Buffered source bits. Literal rows retain fewer than one pen index. Packed rows retain at most four bits before a refill and at most six during column work. |
| 16 | 8 | `grant_start_tick` | Absolute guest master tick when the current grant started. |
| 24 | 8 | `grant_release_tick` | Exclusive guest tick at which the grant releases the bus. A read or full write holds five ticks, a partial write holds ten, and column work holds one. At restore, start must not exceed guest time, release must not precede it, and the stored interval must match its tag. |
| 32 | 2 | `scb` | Current SCB raw RAM address. |
| 34 | 2 | `next_scb` | Chained SCB raw RAM address staged from the current SCB. |
| 36 | 2 | `source` | Current raw RAM source position; incremented as row bytes are read. |
| 38 | 2 | `destination` | Active literal paint address; must match `grant_addr`. Zero when no paint grant is active. |
| 40 | 2 | `collision` | Collision state/address slot for the painter. Must be zero in Phase 9 restore states. |
| 42 | 2 | `depository` | Painter depository address. Must be zero in Phase 9 restore states. |
| 44 | 2 | `row` | Row progress from the SCB stream. |
| 46 | 2 | `column` | Decoded source-column progress. |
| 48 | 2 | `horizontal_scale` | SCB scale word, interpreted by the current work counter with eight fractional bits. |
| 50 | 2 | `vertical_scale` | SCB scale word, interpreted by the current row-repeat counter with eight fractional bits. |
| 52 | 2 | `stretch` | Raw SCB stretch word, retained for painter continuation. |
| 54 | 2 | `tilt` | Raw SCB tilt word, retained for painter continuation. |
| 56 | 2 | `x` | Signed SCB X coordinate, two's complement. |
| 58 | 2 | `y` | Signed SCB Y coordinate, two's complement. |
| 60 | 2 | `row_end` | Raw RAM position immediately after the current row stream, with 16-bit wrap. |
| 62 | 2 | `row_source_start` | Raw RAM address of the current row's first data byte. |
| 64 | 4 | `horizontal_accumulator` | Signed work accumulator; currently validated in the range 0–255. |
| 68 | 4 | `vertical_accumulator` | Signed fixed-point remainder; currently validated in the range 0–255. |
| 72 | 4 | `stretch_accumulator` | Signed remaining scaled-column work. In phase 4 zero is legal while the final column or paint grant is still in flight. It is zero outside row-data/work phases. |
| 76 | 4 | `tilt_accumulator` | Signed painter work accumulator. Must be zero in Phase 9 restore states. |
| 80 | 4 | `decoder_shift` | Packed source bits, most-significant valid bits first; bits beyond `bit_count` must be zero. |
| 84 | 4 | `chain_counter` | Sprite work count; the runtime stops before issuing work at 4,096 steps. |
| 88 | 32 | `scb_staging` | Staged SCB bytes. Meaningful SCB length is at most 27 bytes; during phase 1 the unread tail is zero, and capacity bytes 27–31 are always zero. |
| 120 | 16 | `pens` | For an active supported literal painter, the 16 nibbles from its staged SCB palette, in index order. Otherwise zero. |
| 136 | 8 | `packed_source_latch` | Circular byte latch for packed row input. |
| 144 | 8 | `output_latch` | Ordered painter output bytes. Must be zero in Phase 9 restore states. |
| 152 | 1 | `input_cursor` | Bytes consumed from the current row input. |
| 153 | 1 | `input_length` | Bytes in the current row input; equals `row_source_length` in phases 3 and 4. |
| 154 | 1 | `output_cursor` | Current decoded packet's source-column count/bookkeeping; at most 16. |
| 155 | 1 | `output_length` | Current decoded packet's remaining payload bits; at most 64. |
| 156 | 1 | `pending_pixel_value` | Committed literal paint byte for an active paint grant; equals `grant_data`. Otherwise zero. |
| 157 | 1 | `collision_data` | Pending collision read-modify-write data. Must be zero in Phase 9 restore states. |
| 158 | 1 | `collision_mask` | Pending collision read-modify-write mask. Must be zero in Phase 9 restore states. |
| 159 | 1 | `pending_operation` | Outstanding operation tag. It must equal `grant_kind`. |
| 160 | 2 | `pending_pixel_address` | Address for an active literal paint grant; equals `grant_addr`. Otherwise zero. |
| 162 | 2 | `pending_collision_address` | Address for a pending collision update. Must be zero in Phase 9 restore states. |
| 164 | 2 | `quadrant_origin_x` | Raw signed SCB X reference retained for an active supported literal painter. Otherwise zero. |
| 166 | 2 | `quadrant_origin_y` | Raw signed SCB Y reference retained for an active supported literal painter. Otherwise zero. |
| 168 | 2 | `row_repeat_count` | Number of vertical repeats for the current row, from 0 through 256. |
| 170 | 2 | `row_source_length` | Row stream length in bytes, at most 254. |
| 172 | 1 | `sprinit` | Last mapped SPRINIT byte. |
| 173 | 1 | `latched_mode_bits` | Latched mode bits; only mask `$14` is accepted. |
| 174 | 1 | `row_end_seen` | Boolean indicating the packed decoder saw its row-end marker. |
| 175 | 1 | reserved | Must be zero. |

The SCB length is five bytes when control byte 1 has bit 2 set. Otherwise it
starts with the 11-byte prefix, adds 4 bytes for reload mode 1 or higher, 2
more for mode 2 or higher, and 2 more for mode 3, then adds 8 bytes when
control bit 3 is clear. The staged length must agree with those control bits.

## Candidate validation and ownership

Restore checks the whole snapshot candidate, including its feature mask and
payload checksum, before applying any machine state. A bad Suzy record returns
`LYNX_ERR_SNAPSHOT_INVALID` without changing the target instance or caller
bytes. The sprite validator also checks boolean and tag ranges, SCB/cursor
bounds, row-state consistency, decoder tail bits, canonical zero capacity,
grant duration and tick order, sleep/IRQ/completion relations, and the exact
pending-operation relationship. A live literal painter is limited to 4-bpp
literal REHV reload mode and the supported noncolliding background types:
type 0 requires global collision inhibit or the SCB no-collision bit;
type 1 is intrinsically noncolliding. Its staged pen array must match the SCB
palette, and its stored origin must match the signed SCB reference.

No bus owner can overlap another. For an active sprite grant, the Video DMA
and refresh release timestamps must be at or before `grant_start_tick`;
equality is the valid adjacent boundary because grant intervals are half-open.
A future `cpu_ready_at` cannot overlap an active sprite grant. These relations
are checked across the video, timer, CPU and sprite candidates before apply.
No grant is replayed by applying a validated record.

With no grant, its address, data, read latch, start tick, release tick and
pending-operation tag are all zero; destination and pending-pixel fields are
also zero. With a read grant, the saved byte and read latch agree. A column
grant has no RAM address or byte latch and is legal only in phase 4. An active
literal paint grant stores the same address and committed byte in the grant
and pending-pixel fields. Restore recomputes its operation through the shared
pure geometry and palette calculation, checks its grant kind and fixed
operation count, and verifies the committed raw RAM byte. For a partial-byte
update, the original byte latch must reproduce the committed byte while
preserving the untouched nibble. Applying a validated snapshot resumes at the
exclusive grant boundary; it never replays the committed write.

For phases 3 and 4, input length is nonzero and matches the row length; phase 3
has unread bytes, while phase 4 has positive remaining work. Outside those
phases the input and decoder continuation fields must be absent. An idle record
has phase 0 and no stop request; an active record has a valid SCB and a
non-idle phase. Completion may be sticky while the engine is idle.

## Phase 9 compatibility and Phase 10 literal coverage

The control-plane tests save and resume real read, scaled-column and paint grants,
including the exclusive release boundary, a sleeping scaled row, watched CPU
writes and repeated restores on Lynx I and Lynx II profiles. They compare
source and restored state at common guest ticks and through completion. The
refusal tests repair the payload checksum after independently corrupting tags,
cursor/length fields, absent bytes, sleep/IRQ relations and video/sprite bus
ownership. The Phase 10 literal guest adds real format-10 checkpoints at a
committed partial-byte update and in a later-quadrant transition. It resumes
fresh machines through coarse, sliced and watched execution, compares public
digest, registers and all raw RAM at common ticks, and checks completion. Its
repaired-checksum refusal probes cover an unreachable operation tag and a
palette that disagrees with the staged SCB. A separate codec fixture checks
the wire offset and digest sensitivity of each scalar and representative bytes
of the fixed arrays.

After a packed end marker, the decoder and pending packet are empty. The
row-data phase can still have declared padding to read, including while a
higher-priority owner holds the bus between sprite grants.

The painter fields feed the existing v6 digest through the same fieldwise
serializer. Unsupported painter fields, collision data and output arrays stay
zero. Keep the 176-byte record, field order and digest domain fixed; do not add
C-struct copies or a second serializer.

The five-tick raw RAM price and one-tick column price are deterministic
software prices. Physical Lynx/Suzy timing remains unverified.
