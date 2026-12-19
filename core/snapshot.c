/* Snapshot save and restore, legacy format 8, feature format 9, Suzy
   continuation format 10 and cartridge format 11.

   A snapshot is a header followed by a payload. Every integer is
   little-endian and is written and read one field at a time, never by copying
   a struct, so padding bytes and host byte order never reach the blob.

   Header (256 bytes for formats 8, 9 and 10), in order:
     0    magic          8 bytes  "LYNXSNAP"
     8    format_version u32      8
     12   header_len     u32      256
     16   build_id       128      lynx__build_id, NUL-padded to 128
     144  profile        u32
     148  ram_policy     u32
     152  ram_seed       u64
     160  content_sha256 32
     192  content_addr   u32
     196  content_len    u32
     200  content_format u32
     204  startup_tier   u32
     208  entry_addr     u32
     212  object_len     u32
     216  payload_len    u32      78196
     220  payload_sha256 32       SHA-256 of the payload
     252  timing_policy  u32
   Format 11 grows the header to 320 bytes: the unchanged 256-byte prefix
   followed by a 64-byte identity extension at offsets 256-319:
     256  normalized payload SHA-256 32  the instance's LNX1 descriptor hash
     288  cart image length u32          the accepted .lnx file length
     292  cart present      u32          1
     296  EEPROM organization u32        0 while EEPROM is absent
     300  cart cost         u8           priced cart access cost
     301  reserved          19           zero
   Legacy payload (78196 bytes), offsets relative to its start:
     0  pc u16        2  a      3  x      4  y      5  s
     6  p (bits 4 and 5 set)    7  cpu latches (lynx__cpu.flags)
     8  opcode        9  step (cycle index inside the instruction)
     10 ea u16        12 tmp    13 cost_model     14 mapctl u8
     15 CPU page latch: zero invalid, otherwise prior 256-byte RAM page + 1
     16 guest_ticks u64         24 cpu_ready_at u64
     32 ram 65536 bytes
     65568 eight timer records (backup, count, CTLA, CTLB) in timer order
     65600 timer pending IRQ bits
     65601 fixed timer phase policy
     65602 event-already-applied-at-guest-tick (0 or 1)
     65603 bus ownership hold (0 or 1)
     65604 video/input runtime header and bounded raw capture (format 5 layout)
     77948 audio state: fieldwise 160-byte envelope documented in
       docs/snapshot-audio.md
     78108 Suzy state: fieldwise 88-byte record
   Format 9 appends 100 bytes to that payload: u32 feature mask, 64-byte UART
   record, and 32-byte Video Policy 2 record. Format 10 retains that prefix
   and appends the fixed 176-byte Suzy continuation. Format 11 retains the
   unchanged format-10 prefix and appends the 128-byte cart record and the
   2,176-byte EEPROM region, for an 80,776-byte payload and an 81,096-byte
   total. All fields are little-endian; every unassigned byte is zero and
   validated as zero. The fixed extensions keep prior formats stable as
   selected features gain state.
   The profile is not in the payload: it is part of the header identity. The
   CPU request and wake_pending are derived state and are never stored; restore
   recomputes them from CPU state, timer pending bits and the serial IRQ latch.
   Divider phase and candidate deadlines derive from guest_ticks and timer
   controls. The event
   cursor stores only whether an event at the current tick was already applied;
   its tick is reconstructed from guest_ticks. Older cursor timestamps are
   incidental bus history and are normalized away as guest time advances.

   Restore accepts a blob only for an instance with the identical build id,
   profile, RAM policy, seed and loaded content: the identity comes from the
   instance, so a blob cannot assert its own compatibility. It validates in a
   fixed order, all before the first write, and then applies in one step that
   cannot fail. A refused restore leaves the instance byte-identical. After
   that guest-state apply succeeds, host-only watch configuration and hit
   reporting are cleared; callers must explicitly rearm after restore.
   Formats 1 through 7 are refused as version errors.

   Reversibility: each format requires the same build and matching feature
   selection. Format 8 is accepted only for legacy machines; formats 9, 10
   and 11 are accepted only for machines whose selected feature mask matches
   the blob. No migration is attempted between formats or builds. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "internal.h"
#include "sha256.h"

/* Header field offsets. */
enum {
    OFF_MAGIC = 0,
    OFF_FORMAT = 8,
    OFF_HEADER_LEN = 12,
    OFF_BUILD_ID = 16,
    OFF_PROFILE = OFF_BUILD_ID + (int)LYNX__BUILD_ID_FIELD,
    OFF_POLICY = OFF_PROFILE + 4,
    OFF_SEED = OFF_POLICY + 4,
    OFF_CONTENT_SHA = OFF_SEED + 8,
    OFF_CONTENT_ADDR = OFF_CONTENT_SHA + 32,
    OFF_CONTENT_LEN = OFF_CONTENT_ADDR + 4,
    OFF_CONTENT_FORMAT = OFF_CONTENT_LEN + 4,
    OFF_STARTUP_TIER = OFF_CONTENT_FORMAT + 4,
    OFF_ENTRY_ADDR = OFF_STARTUP_TIER + 4,
    OFF_OBJECT_LEN = OFF_ENTRY_ADDR + 4,
    OFF_PAYLOAD_LEN = OFF_OBJECT_LEN + 4,
    OFF_PAYLOAD_SHA = OFF_PAYLOAD_LEN + 4,
    OFF_TIMING_POLICY = OFF_PAYLOAD_SHA + 32,
    OFF_END = OFF_TIMING_POLICY + 4,
    /* Format 11 grows the header to 320 bytes. The 64-byte extension carries
       the normalized-payload digest and the cart identity; its first 44 bytes
       are named, the remaining 20 stay zero. */
    OFF_CART_NORMALIZED_SHA = 256,
    OFF_CART_IMAGE_LEN = OFF_CART_NORMALIZED_SHA + 32,
    OFF_CART_PRESENT = OFF_CART_IMAGE_LEN + 4,
    OFF_CART_EEPROM_ORG = OFF_CART_PRESENT + 4,
    OFF_CART_COST = OFF_CART_EEPROM_ORG + 4,
    OFF_CART_END = LYNX__SNAPSHOT_HEADER_LEN_CART
};

/* Payload field offsets, relative to the start of the payload. */
enum {
    P_PC = 0,
    P_A = 2,
    P_X = 3,
    P_Y = 4,
    P_S = 5,
    P_P = 6,
    P_FLAGS = 7,
    P_OPCODE = 8,
    P_STEP = 9,
    P_EA = 10,
    P_TMP = 12,
    P_COST_MODEL = 13,
    P_MAPCTL = 14,
    P_PAGE_LATCH = 15,
    P_TICKS = 16,
    P_READY_AT = 24,
    P_RAM = 32,
    P_TIMERS = P_RAM + (int)LYNX_ADDRESS_SPACE,
    P_TIMER_PENDING = P_TIMERS + (int)(LYNX__TIMER_COUNT * 4u),
    P_TIMER_PHASE_POLICY = P_TIMER_PENDING + 1,
    P_TIMER_EVENT_APPLIED = P_TIMER_PHASE_POLICY + 1,
    P_BUS_HOLD = P_TIMER_EVENT_APPLIED + 1,
    P_VIDEO = P_BUS_HOLD + 1,
    P_AUDIO = P_VIDEO + (int)LYNX__VIDEO_SNAPSHOT_LEN,
    P_SUZY = P_AUDIO + (int)LYNX__AUDIO_SNAPSHOT_LEN,
    P_END = P_SUZY + (int)LYNX__SUZY_SNAPSHOT_LEN
};

_Static_assert(OFF_END == (int)LYNX__SNAPSHOT_HEADER_LEN, "snapshot header length");
_Static_assert(OFF_CART_NORMALIZED_SHA == 256, "format-11 extension starts at 256");
_Static_assert(OFF_CART_IMAGE_LEN == 288, "format-11 cart image length offset");
_Static_assert(OFF_CART_PRESENT == 292, "format-11 cart present offset");
_Static_assert(OFF_CART_EEPROM_ORG == 296, "format-11 EEPROM organization offset");
_Static_assert(OFF_CART_COST == 300, "format-11 cart cost offset");
_Static_assert(OFF_CART_END == 320, "format-11 header extension ends at 320");
_Static_assert(P_END == (int)LYNX__SNAPSHOT_PAYLOAD_LEN, "snapshot payload length");
_Static_assert(P_PAGE_LATCH + 1 == P_TICKS, "snapshot byte fields meet the clock fields");
_Static_assert(P_TIMERS == 65568, "timer bank follows RAM without padding");
_Static_assert(P_SUZY == 78108, "Suzy snapshot follows the audio envelope");

/* Format-10 Suzy continuation byte offsets. Keep this table independent of
   the private C struct so each wire field remains explicit and stable. */
enum {
    S_BUSY = 0, S_BUS_ENABLED = 1, S_STOP_REQUESTED = 2, S_DONE_PENDING = 3,
    S_CPU_SLEEPING = 4, S_COLLISION_INHIBIT = 5, S_GRANT_KIND = 6, S_PHASE = 7,
    S_GRANT_ADDRESS = 8, S_GRANT_DATA = 10, S_READ_LATCH = 11,
    S_SCB_CURSOR = 12, S_SCB_LENGTH = 13, S_QUADRANT = 14, S_BIT_COUNT = 15,
    S_GRANT_START_TICK = 16, S_GRANT_RELEASE_TICK = 24,
    S_SCB = 32, S_NEXT_SCB = 34, S_SOURCE = 36, S_DESTINATION = 38,
    S_COLLISION = 40, S_DEPOSITORY = 42, S_ROW = 44, S_COLUMN = 46,
    S_HORIZONTAL_SCALE = 48, S_VERTICAL_SCALE = 50, S_STRETCH = 52, S_TILT = 54,
    S_X = 56, S_Y = 58, S_ROW_END = 60, S_ROW_SOURCE_START = 62,
    S_HORIZONTAL_ACCUMULATOR = 64, S_VERTICAL_ACCUMULATOR = 68,
    S_STRETCH_ACCUMULATOR = 72, S_TILT_ACCUMULATOR = 76,
    S_DECODER_SHIFT = 80, S_CHAIN_COUNTER = 84,
    S_SCB_STAGING = 88, S_PENS = 120, S_PACKED_SOURCE_LATCH = 136,
    S_OUTPUT_LATCH = 144,
    S_INPUT_CURSOR = 152, S_INPUT_LENGTH = 153, S_OUTPUT_CURSOR = 154,
    S_OUTPUT_LENGTH = 155, S_PENDING_PIXEL_VALUE = 156, S_COLLISION_DATA = 157,
    S_COLLISION_MASK = 158, S_PENDING_OPERATION = 159,
    S_PENDING_PIXEL_ADDRESS = 160, S_PENDING_COLLISION_ADDRESS = 162,
    S_QUADRANT_ORIGIN_X = 164, S_QUADRANT_ORIGIN_Y = 166,
    S_ROW_REPEAT_COUNT = 168, S_ROW_SOURCE_LENGTH = 170,
    S_SPRINIT = 172, S_LATCHED_MODE_BITS = 173, S_RESERVED = 174,
    S_END = 176
};

_Static_assert(S_GRANT_START_TICK + 8 == S_GRANT_RELEASE_TICK,
               "format-10 grant timestamps are adjacent u64 fields");
_Static_assert(S_ROW_SOURCE_START + 2 == S_HORIZONTAL_ACCUMULATOR &&
                   S_CHAIN_COUNTER + 4 == S_SCB_STAGING,
               "format-10 SCB, row and accumulator fields are contiguous");
_Static_assert(S_SCB_STAGING + 32 == S_PENS && S_PENS + 16 == S_PACKED_SOURCE_LATCH,
               "format-10 SCB and pen capacities are fixed");
_Static_assert(S_PACKED_SOURCE_LATCH + 8 == S_OUTPUT_LATCH &&
                   S_OUTPUT_LATCH + 8 == S_INPUT_CURSOR,
               "format-10 data latches meet cursor fields");
_Static_assert(S_PENDING_OPERATION + 1 == S_PENDING_PIXEL_ADDRESS &&
                   S_RESERVED + 2 == S_END && S_END == LYNX__SUZY_SPRITE_SNAPSHOT_LEN,
               "format-10 continuation has exactly 176 bytes");

#define SNAPSHOT_TOTAL ((size_t)LYNX__SNAPSHOT_HEADER_LEN + (size_t)LYNX__SNAPSHOT_PAYLOAD_LEN)

static int bytes_zero(const uint8_t *bytes, size_t count);
static uint32_t selected_features(const lynx_machine *m);
static size_t snapshot_payload_size(const lynx_machine *m);
static size_t header_len_for(const lynx_machine *m);

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_u64(uint8_t *p, uint64_t v)
{
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p);

static int16_t get_i16(const uint8_t *p)
{
    const uint16_t raw = get_u16(p);
    if (raw <= INT16_MAX) return (int16_t)raw;
    return (int16_t)(-(int32_t)(0x10000u - raw));
}

static int32_t get_i32(const uint8_t *p)
{
    const uint32_t raw = get_u32(p);
    if (raw <= INT32_MAX) return (int32_t)raw;
    return (int32_t)(-(int64_t)(UINT64_C(0x100000000) - raw));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t get_u64(const uint8_t *p)
{
    return (uint64_t)get_u32(p) | ((uint64_t)get_u32(p + 4) << 32);
}

/* Format-9 UART wire record, relative to the UART record start:
   0 control (0xD7 stable write bits), 1 TX holding byte, 2 TX active byte,
   3 TX flags (holding-valid, active-valid, active ninth-bit latched, active
   break), 4 TX
   frame phase (0 idle, 1..2 idle-start delay or stage 2..12 of an active
   frame), 5 TX Timer-4 /8 divider (0..7),
   6 RX phase (0 idle, otherwise 1..11), 7 RX divider (0..7), 8 last RX byte,
   9 RX flags (ready, ninth bit, received break), 10 errors (parity, overrun,
   framing), 11 serial IRQ state (0 or 1), 12..13 received-break progress
   in bit periods (little-endian, 0..24), 14 break-active (0 or 1), and
   15 current-tick host-row guard, 16 active RX byte, 17 active RX flags,
   18..25 active receive start tick, and 26..63 reserved zero. */
void lynx__uart_snapshot_write(uint8_t out[LYNX__UART_SNAPSHOT_LEN],
                               const lynx__uart_state *uart)
{
    memset(out, 0, LYNX__UART_SNAPSHOT_LEN);
    out[0] = uart->control;
    out[1] = uart->tx_holding;
    out[2] = uart->tx_active;
    out[3] = uart->tx_flags;
    out[4] = uart->tx_phase;
    out[5] = uart->tx_divider;
    out[6] = uart->rx_phase;
    out[7] = uart->rx_divider;
    out[8] = uart->rx_byte;
    out[9] = uart->rx_flags;
    out[10] = uart->errors;
    out[11] = uart->irq;
    put_u16(out + 12, uart->break_progress);
    out[14] = uart->break_active;
    out[15] = uart->rx_injected_tick_valid;
    out[16] = uart->rx_active_byte;
    out[17] = uart->rx_active_flags;
    put_u64(out + 18, uart->rx_started_tick);
}

bool lynx__uart_snapshot_read(lynx__uart_state *uart,
                              const uint8_t in[LYNX__UART_SNAPSHOT_LEN])
{
    lynx__uart_state candidate;
    memset(&candidate, 0, sizeof candidate);
    candidate.control = in[0];
    candidate.tx_holding = in[1];
    candidate.tx_active = in[2];
    candidate.tx_flags = in[3];
    candidate.tx_phase = in[4];
    candidate.tx_divider = in[5];
    candidate.rx_phase = in[6];
    candidate.rx_divider = in[7];
    candidate.rx_byte = in[8];
    candidate.rx_flags = in[9];
    candidate.errors = in[10];
    candidate.irq = in[11];
    candidate.break_progress = get_u16(in + 12);
    candidate.break_active = in[14];
    candidate.rx_injected_tick_valid = in[15];
    candidate.rx_active_byte = in[16];
    candidate.rx_active_flags = in[17];
    candidate.rx_started_tick = get_u64(in + 18);

    if ((candidate.control & (uint8_t)~0xD7u) != 0u ||
        (candidate.tx_flags & (uint8_t)~0x0Fu) != 0u ||
        candidate.tx_phase > 12u || candidate.tx_divider > 7u ||
        candidate.rx_phase > 11u || candidate.rx_divider > 7u ||
        (candidate.rx_flags & (uint8_t)~0x07u) != 0u ||
        (candidate.errors & (uint8_t)~0x07u) != 0u || candidate.irq > 1u ||
        candidate.break_progress > 24u || candidate.break_active > 1u ||
        candidate.rx_injected_tick_valid > 1u ||
        (candidate.rx_active_flags & (uint8_t)~0x07u) != 0u ||
        ((candidate.rx_active_flags & LYNX_UART_RX_FLAG_BREAK) != 0u &&
         candidate.rx_active_flags != LYNX_UART_RX_FLAG_BREAK) ||
        ((candidate.tx_flags & 0x02u) == 0u &&
         (candidate.tx_active != 0u || (candidate.tx_phase == 0u &&
          (candidate.tx_flags & 0x01u) != 0u) ||
          (candidate.tx_phase != 0u && (candidate.tx_flags & 0x01u) == 0u) ||
          (candidate.tx_phase > 2u) ||
          (candidate.tx_phase == 0u && candidate.tx_divider != 0u) ||
          (candidate.tx_flags & 0x0Cu) != 0u)) ||
        ((candidate.tx_flags & 0x01u) == 0u && candidate.tx_holding != 0u) ||
        ((candidate.tx_flags & 0x02u) != 0u &&
         (candidate.tx_phase < 2u || candidate.tx_phase > 12u ||
          ((candidate.tx_flags & 0x08u) != 0u &&
           (candidate.tx_active != 0u || (candidate.tx_flags & 0x04u) != 0u)))) ||
        (candidate.rx_phase == 0u && candidate.break_active == 0u &&
         candidate.rx_divider != 0u) ||
        (candidate.rx_phase != 0u &&
         (candidate.rx_active_flags & LYNX_UART_RX_FLAG_BREAK) != 0u) ||
        (candidate.rx_phase == 0u &&
         (candidate.rx_active_flags & LYNX_UART_RX_FLAG_BREAK) == 0u &&
         (candidate.rx_active_byte != 0u || candidate.rx_active_flags != 0u ||
          candidate.rx_started_tick != 0u)) ||
        ((candidate.rx_active_flags & LYNX_UART_RX_FLAG_BREAK) != 0u &&
         candidate.rx_active_byte != 0u) ||
        (candidate.break_active == 0u && candidate.break_progress != 0u) ||
        !bytes_zero(in + 26, LYNX__UART_SNAPSHOT_LEN - 26u)) {
        return false;
    }
    *uart = candidate;
    return true;
}

bool lynx__uart_valid(const lynx__uart_state *uart, uint64_t ticks)
{
    const bool enabled_tx_ready = (uart->control & 0x80u) != 0u &&
                                  (uart->tx_flags & 0x01u) == 0u;
    const bool enabled_rx_ready = (uart->control & 0x40u) != 0u &&
                                  (uart->rx_flags & 0x01u) != 0u;
    if (uart->rx_started_tick > ticks) return false;
    if (uart->rx_phase != 0u && uart->rx_phase > 11u) return false;
    if (uart->rx_injected_tick_valid != 0u) {
        if (uart->rx_started_tick != ticks || uart->rx_divider > 1u) return false;
        const bool normal_frame = uart->rx_phase == 1u &&
            (uart->rx_active_flags & LYNX_UART_RX_FLAG_BREAK) == 0u;
        const bool external_break = uart->rx_phase == 0u &&
            uart->rx_active_flags == LYNX_UART_RX_FLAG_BREAK &&
            uart->break_progress == 0u;
        if (!normal_frame && !external_break) return false;
    }
    if ((enabled_tx_ready || enabled_rx_ready) && uart->irq == 0u) return false;
    if (uart->rx_phase == 0u && uart->break_active == 0u && uart->rx_divider != 0u) {
        return false;
    }
    return true;
}

static void snapshot_extension_write(uint8_t out[LYNX__SNAPSHOT_CART_PAYLOAD_LEN -
                                                   LYNX__SNAPSHOT_PAYLOAD_LEN],
                                     const lynx_machine *m)
{
    memset(out, 0, snapshot_payload_size(m) - (size_t)LYNX__SNAPSHOT_PAYLOAD_LEN);
    put_u32(out, selected_features(m));
    lynx__uart_snapshot_write(out + LYNX__SNAPSHOT_FEATURE_MASK_LEN, &m->uart);
    if (lynx__timing_policy_video2_compatible(m->cfg.timing_policy)) {
        uint8_t *video = out + LYNX__SNAPSHOT_FEATURE_MASK_LEN + LYNX__UART_SNAPSHOT_LEN;
        video[0] = m->cpu_page_stream_open;
        video[1] = m->video.policy2_timer0_seen;
        video[2] = m->video.policy2_prefetch_state;
        video[3] = m->video.policy2_prefetch_ordinal;
        put_u64(video + 4u, m->video.policy2_line_period_ticks);
        put_u64(video + 12u, m->video.policy2_last_timer0_tick);
    }
    if (m->cfg.timing_policy == LYNX_TIMING_POLICY_SUZY1) {
        uint8_t *sprite = out + LYNX__SNAPSHOT_SUZY_OFFSET - LYNX__SNAPSHOT_FEATURE_OFFSET;
        const lynx__sprite_state *s = &m->sprite;
        sprite[S_BUSY] = s->busy; sprite[S_BUS_ENABLED] = s->bus_enabled;
        sprite[S_STOP_REQUESTED] = s->stop_requested;
        sprite[S_DONE_PENDING] = s->done_pending;
        sprite[S_CPU_SLEEPING] = s->cpu_sleeping;
        sprite[S_COLLISION_INHIBIT] = s->collision_inhibit;
        sprite[S_GRANT_KIND] = s->grant_kind; sprite[S_PHASE] = s->phase;
        put_u16(sprite + S_GRANT_ADDRESS, s->grant_addr);
        sprite[S_GRANT_DATA] = s->grant_data; sprite[S_READ_LATCH] = s->read_latch;
        sprite[S_SCB_CURSOR] = s->scb_cursor; sprite[S_SCB_LENGTH] = s->scb_length;
        sprite[S_QUADRANT] = s->quadrant; sprite[S_BIT_COUNT] = s->bit_count;
        put_u64(sprite + S_GRANT_START_TICK, s->grant_start_tick);
        put_u64(sprite + S_GRANT_RELEASE_TICK, s->grant_release_tick);
        put_u16(sprite + S_SCB, s->scb); put_u16(sprite + S_NEXT_SCB, s->next_scb);
        put_u16(sprite + S_SOURCE, s->source); put_u16(sprite + S_DESTINATION, s->destination);
        put_u16(sprite + S_COLLISION, s->collision); put_u16(sprite + S_DEPOSITORY, s->depository);
        put_u16(sprite + S_ROW, s->row); put_u16(sprite + S_COLUMN, s->column);
        put_u16(sprite + S_HORIZONTAL_SCALE, s->horizontal_scale);
        put_u16(sprite + S_VERTICAL_SCALE, s->vertical_scale);
        put_u16(sprite + S_STRETCH, s->stretch); put_u16(sprite + S_TILT, s->tilt);
        put_u16(sprite + S_X, (uint16_t)s->x); put_u16(sprite + S_Y, (uint16_t)s->y);
        put_u16(sprite + S_ROW_END, s->row_end);
        put_u16(sprite + S_ROW_SOURCE_START, s->row_source_start);
        put_u32(sprite + S_HORIZONTAL_ACCUMULATOR, (uint32_t)s->horizontal_accumulator);
        put_u32(sprite + S_VERTICAL_ACCUMULATOR, (uint32_t)s->vertical_accumulator);
        put_u32(sprite + S_STRETCH_ACCUMULATOR, (uint32_t)s->stretch_accumulator);
        put_u32(sprite + S_TILT_ACCUMULATOR, (uint32_t)s->tilt_accumulator);
        put_u32(sprite + S_DECODER_SHIFT, s->decoder_shift);
        put_u32(sprite + S_CHAIN_COUNTER, s->chain_counter);
        memcpy(sprite + S_SCB_STAGING, s->scb_staging, sizeof s->scb_staging);
        memcpy(sprite + S_PENS, s->pens, sizeof s->pens);
        memcpy(sprite + S_PACKED_SOURCE_LATCH, s->packed_source_latch,
               sizeof s->packed_source_latch);
        memcpy(sprite + S_OUTPUT_LATCH, s->output_latch, sizeof s->output_latch);
        sprite[S_INPUT_CURSOR] = s->input_cursor;
        sprite[S_INPUT_LENGTH] = s->input_length;
        sprite[S_OUTPUT_CURSOR] = s->output_cursor;
        sprite[S_OUTPUT_LENGTH] = s->output_length;
        sprite[S_PENDING_PIXEL_VALUE] = s->pending_pixel_value;
        sprite[S_COLLISION_DATA] = s->collision_data;
        sprite[S_COLLISION_MASK] = s->collision_mask;
        sprite[S_PENDING_OPERATION] = s->pending_operation;
        put_u16(sprite + S_PENDING_PIXEL_ADDRESS, s->pending_pixel_address);
        put_u16(sprite + S_PENDING_COLLISION_ADDRESS, s->pending_collision_address);
        put_u16(sprite + S_QUADRANT_ORIGIN_X, s->quadrant_origin_x);
        put_u16(sprite + S_QUADRANT_ORIGIN_Y, s->quadrant_origin_y);
        put_u16(sprite + S_ROW_REPEAT_COUNT, s->row_repeat_count);
        put_u16(sprite + S_ROW_SOURCE_LENGTH, s->row_source_length);
        sprite[S_SPRINIT] = s->sprinit;
        sprite[S_LATCHED_MODE_BITS] = s->latched_mode_bits;
        sprite[S_RESERVED] = s->row_end_seen;
        sprite[S_RESERVED + 1u] = s->reserved;
    }
    /* Format 11 writes the 128-byte cart record and the 2,176-byte EEPROM
       region after the unchanged format-10 prefix. Both are written only for a
       present cartridge: formats 8/9/10 and the Suzy extension buffer are too
       small for the region. A no-device machine writes the region zero. */
    if (m->cart.present != 0u) {
        uint8_t *record = out + (LYNX__SNAPSHOT_CART_OFFSET - LYNX__SNAPSHOT_FEATURE_OFFSET);
        lynx__cart_snapshot_write(record, m);
        lynx__eeprom_snapshot_write(
            out + (LYNX__SNAPSHOT_EEPROM_OFFSET - LYNX__SNAPSHOT_FEATURE_OFFSET), m);
    }
}

static void sprite_snapshot_read(lynx__sprite_state *s, const uint8_t *in)
{
    memset(s, 0, sizeof *s);
    s->busy = in[S_BUSY]; s->bus_enabled = in[S_BUS_ENABLED];
    s->stop_requested = in[S_STOP_REQUESTED]; s->done_pending = in[S_DONE_PENDING];
    s->cpu_sleeping = in[S_CPU_SLEEPING];
    s->collision_inhibit = in[S_COLLISION_INHIBIT];
    s->grant_kind = in[S_GRANT_KIND]; s->phase = in[S_PHASE];
    s->grant_addr = get_u16(in + S_GRANT_ADDRESS);
    s->grant_data = in[S_GRANT_DATA]; s->read_latch = in[S_READ_LATCH];
    s->scb_cursor = in[S_SCB_CURSOR]; s->scb_length = in[S_SCB_LENGTH];
    s->quadrant = in[S_QUADRANT]; s->bit_count = in[S_BIT_COUNT];
    s->grant_start_tick = get_u64(in + S_GRANT_START_TICK);
    s->grant_release_tick = get_u64(in + S_GRANT_RELEASE_TICK);
    s->scb = get_u16(in + S_SCB); s->next_scb = get_u16(in + S_NEXT_SCB);
    s->source = get_u16(in + S_SOURCE); s->destination = get_u16(in + S_DESTINATION);
    s->collision = get_u16(in + S_COLLISION); s->depository = get_u16(in + S_DEPOSITORY);
    s->row = get_u16(in + S_ROW); s->column = get_u16(in + S_COLUMN);
    s->horizontal_scale = get_u16(in + S_HORIZONTAL_SCALE);
    s->vertical_scale = get_u16(in + S_VERTICAL_SCALE);
    s->stretch = get_u16(in + S_STRETCH); s->tilt = get_u16(in + S_TILT);
    s->x = get_i16(in + S_X); s->y = get_i16(in + S_Y);
    s->row_end = get_u16(in + S_ROW_END);
    s->row_source_start = get_u16(in + S_ROW_SOURCE_START);
    s->horizontal_accumulator = get_i32(in + S_HORIZONTAL_ACCUMULATOR);
    s->vertical_accumulator = get_i32(in + S_VERTICAL_ACCUMULATOR);
    s->stretch_accumulator = get_i32(in + S_STRETCH_ACCUMULATOR);
    s->tilt_accumulator = get_i32(in + S_TILT_ACCUMULATOR);
    s->decoder_shift = get_u32(in + S_DECODER_SHIFT);
    s->chain_counter = get_u32(in + S_CHAIN_COUNTER);
    memcpy(s->scb_staging, in + S_SCB_STAGING, sizeof s->scb_staging);
    memcpy(s->pens, in + S_PENS, sizeof s->pens);
    memcpy(s->packed_source_latch, in + S_PACKED_SOURCE_LATCH,
           sizeof s->packed_source_latch);
    memcpy(s->output_latch, in + S_OUTPUT_LATCH, sizeof s->output_latch);
    s->input_cursor = in[S_INPUT_CURSOR]; s->input_length = in[S_INPUT_LENGTH];
    s->output_cursor = in[S_OUTPUT_CURSOR]; s->output_length = in[S_OUTPUT_LENGTH];
    s->pending_pixel_value = in[S_PENDING_PIXEL_VALUE];
    s->collision_data = in[S_COLLISION_DATA];
    s->collision_mask = in[S_COLLISION_MASK];
    s->pending_operation = in[S_PENDING_OPERATION];
    s->pending_pixel_address = get_u16(in + S_PENDING_PIXEL_ADDRESS);
    s->pending_collision_address = get_u16(in + S_PENDING_COLLISION_ADDRESS);
    s->quadrant_origin_x = get_u16(in + S_QUADRANT_ORIGIN_X);
    s->quadrant_origin_y = get_u16(in + S_QUADRANT_ORIGIN_Y);
    s->row_repeat_count = get_u16(in + S_ROW_REPEAT_COUNT);
    s->row_source_length = get_u16(in + S_ROW_SOURCE_LENGTH);
    s->sprinit = in[S_SPRINIT]; s->latched_mode_bits = in[S_LATCHED_MODE_BITS];
    s->row_end_seen = in[S_RESERVED];
    s->reserved = in[S_RESERVED + 1u];
}

static uint8_t sprite_expected_scb_length(uint8_t control1)
{
    if ((control1 & 0x04u) != 0u) return 5u;
    const uint8_t reload = (uint8_t)((control1 >> 4) & 0x03u);
    uint8_t length = LYNX__SUZY_SPRITE_SCB_PREFIX_BYTES;
    if (reload >= 1u) length = (uint8_t)(length + 4u);
    if (reload >= 2u) length = (uint8_t)(length + 2u);
    if (reload >= 3u) length = (uint8_t)(length + 2u);
    if ((control1 & 0x08u) == 0u) length = (uint8_t)(length + 8u);
    return length;
}

static uint8_t sprite_collision_byte_mask(uint8_t mask)
{
    return (uint8_t)(((mask & 0x01u) != 0u ? 0xF0u : 0u) |
                     ((mask & 0x02u) != 0u ? 0x0Fu : 0u));
}

static int sprite_paint_operation_at(const lynx__sprite_state *s,
                                     const lynx__suzy_state *suzy,
                                     uint32_t columns, uint8_t old_value,
                                     lynx__sprite_paint_operation *operation)
{
    if (s->stretch_accumulator < 0 ||
        (uint32_t)s->stretch_accumulator > UINT32_MAX - columns) return 0;
    return lynx__sprite_pixel_operation(s, suzy,
        (uint32_t)s->stretch_accumulator + columns, old_value, operation) ? 1 : 0;
}

static int sprite_paint_grant_matches(const lynx__sprite_state *s,
                                      const lynx__suzy_state *suzy,
                                      const uint8_t *ram)
{
    for (uint32_t columns = 1u; columns <= 2u; columns++) {
        lynx__sprite_paint_operation operation;
        if (!sprite_paint_operation_at(s, suzy, columns, s->read_latch,
                                       &operation) ||
            operation.columns != columns || operation.kind != s->grant_kind ||
            operation.kind == LYNX__SPRITE_GRANT_COLUMN ||
            operation.address != s->grant_addr || operation.value != s->grant_data ||
            operation.old_value != s->read_latch || ram[s->grant_addr] != operation.value)
            continue;
        const uint8_t expected_mask = operation.collision_mask;
        if (s->collision_mask != expected_mask ||
            s->collision_data != operation.collision_data ||
            s->pending_collision_address != operation.collision_address) return 0;
        return 1;
    }
    return 0;
}

static int sprite_collision_grant_matches(const lynx__sprite_state *s,
                                           const lynx__suzy_state *suzy,
                                           const uint8_t *ram)
{
    for (uint32_t columns = 1u; columns <= 2u; columns++) {
        lynx__sprite_paint_operation operation;
        if (!sprite_paint_operation_at(s, suzy, columns, 0u, &operation) ||
            operation.columns != columns || operation.collision_mask == 0u ||
            operation.collision_address != s->pending_collision_address ||
            operation.collision_data != s->collision_data) continue;
        const bool video_preceded = operation.kind == LYNX__SPRITE_GRANT_WRITE ||
                                    operation.kind == LYNX__SPRITE_GRANT_RMW;
        const uint8_t expected_stage_mask = (uint8_t)(operation.collision_mask |
            (video_preceded ? 0x40u : 0u));
        const uint8_t mask = sprite_collision_byte_mask(s->collision_mask);
        const bool detect = operation.collision_detect != 0u;
        const uint8_t expected_kind = !detect && mask == 0xFFu ?
            LYNX__SPRITE_GRANT_COLLISION_WRITE : LYNX__SPRITE_GRANT_COLLISION_RMW;
        const uint8_t expected_data = (uint8_t)((s->read_latch & (uint8_t)~mask) |
                                                 (s->collision_data & mask));
        if (s->collision_mask != expected_stage_mask ||
            (s->grant_kind != LYNX__SPRITE_GRANT_COLLISION_RMW &&
             s->grant_kind != LYNX__SPRITE_GRANT_COLLISION_WRITE) ||
            s->grant_kind != expected_kind || s->grant_addr != s->pending_collision_address ||
            s->grant_data != expected_data || ram[s->grant_addr] != s->grant_data ||
            (expected_kind == LYNX__SPRITE_GRANT_COLLISION_WRITE && s->read_latch != 0u) ||
            (detect && s->collision < ((s->collision_mask & 0x01u) != 0u ?
                (uint8_t)(s->read_latch >> 4) : 0u)) ||
            (detect && s->collision < ((s->collision_mask & 0x02u) != 0u ?
                (uint8_t)(s->read_latch & 0x0Fu) : 0u)) ||
            s->destination != 0u || s->pending_pixel_address != 0u ||
            s->pending_pixel_value != 0u) return 0;
        return 1;
    }
    return 0;
}

static int sprite_pending_collision_matches(const lynx__sprite_state *s,
                                            const lynx__suzy_state *suzy,
                                            const uint8_t *ram)
{
    if (s->collision_mask == 0u) {
        return s->collision_data == 0u && s->pending_collision_address == 0u;
    }
    if ((s->collision_mask & 0x3Cu) != 0u ||
        (s->collision_mask & 0x03u) == 0u) return 0;
    const uint32_t columns = (s->collision_mask & 0x80u) != 0u ? 2u : 1u;
    lynx__sprite_paint_operation operation;
    if (!sprite_paint_operation_at(s, suzy, columns, 0u, &operation) ||
        operation.columns != columns || operation.collision_mask == 0u ||
        operation.collision_address != s->pending_collision_address ||
        operation.collision_data != s->collision_data) return 0;
    const bool video_preceded = operation.kind == LYNX__SPRITE_GRANT_WRITE ||
                                operation.kind == LYNX__SPRITE_GRANT_RMW;
    if (video_preceded != ((s->collision_mask & 0x40u) != 0u) ||
        (uint8_t)(operation.collision_mask | (video_preceded ? 0x40u : 0u)) !=
            s->collision_mask) return 0;
    if (video_preceded) {
        if (s->pending_pixel_address != operation.address ||
            s->destination != operation.address ||
            s->pending_pixel_value != ram[operation.address]) return 0;
    } else if (s->pending_pixel_address != 0u || s->destination != 0u ||
               s->pending_pixel_value != 0u) {
        return 0;
    }
    return 1;
}

static uint8_t sprite_output_index(const lynx__sprite_state *s, uint8_t index)
{
    const uint8_t pair = s->output_latch[index / 2u];
    return (index & 1u) != 0u ? (uint8_t)(pair & 0x0Fu) :
                               (uint8_t)(pair >> 4);
}

static int sprite_packed_output_valid(const lynx__sprite_state *s)
{
    const uint8_t flags = s->row_end_seen;
    const uint8_t bpp = (uint8_t)(((s->scb_staging[0] >> 6) & 0x03u) + 1u);
    const bool row_end = (flags & LYNX__SPRITE_DECODER_ROW_END) != 0u;
    const bool literal_packet =
        (flags & LYNX__SPRITE_DECODER_LITERAL_PACKET) != 0u;
    const bool repeat_packet =
        (flags & LYNX__SPRITE_DECODER_REPEAT_PACKET) != 0u;
    const uint8_t mask = (uint8_t)((1u << bpp) - 1u);
    if ((flags & (uint8_t)~0x07u) != 0u ||
        (literal_packet && repeat_packet)) return 0;
    if (row_end) {
        return !literal_packet && !repeat_packet && s->bit_count == 0u &&
               s->output_cursor == 0u && s->output_length == 0u &&
               bytes_zero(s->output_latch, sizeof s->output_latch);
    }
    if (!literal_packet && !repeat_packet) {
        return s->output_cursor == 0u && s->output_length == 0u &&
               bytes_zero(s->output_latch, sizeof s->output_latch);
    }
    if (literal_packet) {
        if (s->output_length > 64u || s->output_length % bpp != 0u ||
            (s->output_cursor == 0u && s->output_length == 0u)) return 0;
    } else {
        if (s->output_cursor == 0u ||
            (s->output_length != 0u && s->output_length != bpp)) return 0;
        if (s->output_length == bpp &&
            !bytes_zero(s->output_latch, sizeof s->output_latch)) return 0;
    }
    for (uint8_t index = 0u; index < 16u; index++) {
        const uint8_t pen = sprite_output_index(s, index);
        if (index < s->output_cursor) {
            if (pen > mask) return 0;
            if (repeat_packet && index != 0u &&
                pen != sprite_output_index(s, 0u)) return 0;
        } else if (pen != 0u) {
            return 0;
        }
    }
    if (repeat_packet && s->output_length == 0u && s->output_cursor == 0u)
        return 0;
    return 1;
}

static int sprite_state_valid(const lynx__sprite_state *s, uint64_t ticks,
                              int irq_pending, const uint8_t *wire,
                              const uint8_t *ram, const lynx__suzy_state *suzy)
{
    const bool read_grant = s->grant_kind == 1u;
    const bool column_grant = s->grant_kind == 2u;
    const bool write_grant = s->grant_kind == LYNX__SPRITE_GRANT_WRITE;
    const bool rmw_grant = s->grant_kind == LYNX__SPRITE_GRANT_RMW;
    const bool collision_rmw_grant =
        s->grant_kind == LYNX__SPRITE_GRANT_COLLISION_RMW;
    const bool collision_write_grant =
        s->grant_kind == LYNX__SPRITE_GRANT_COLLISION_WRITE;
    const bool deposit_grant = s->grant_kind == LYNX__SPRITE_GRANT_DEPOSITORY;
    const bool paint_grant = write_grant || rmw_grant;
    const bool collision_grant = collision_rmw_grant || collision_write_grant;
    const bool grant_active = s->grant_kind != 0u;
    const bool painter_state = s->busy != 0u && s->phase >= 2u;
    const uint8_t expected_scb_length = sprite_expected_scb_length(s->scb_staging[1]);
    const uint64_t grant_ticks = column_grant ? 1u :
        (rmw_grant || collision_rmw_grant ?
             2u * LYNX__SPRITE_RAM_TICKS : LYNX__SPRITE_RAM_TICKS);
    /* A read grant fetches one raw byte. The first fetch of an emitted
       destination row also carries the measured row-start frontier, so a
       legitimate read continuation has one of two positive durations. */
    const uint64_t max_grant_ticks = read_grant ?
        LYNX__SPRITE_RAM_TICKS + LYNX__SPRITE_ROW_TICKS : grant_ticks;
    if (s->busy > 1u || s->bus_enabled > 1u || s->stop_requested > 1u ||
        s->done_pending > 1u || s->cpu_sleeping > 1u || s->collision_inhibit > 1u ||
        s->grant_kind > LYNX__SPRITE_GRANT_DEPOSITORY || s->phase > 5u || s->scb_length > 32u ||
        s->scb_cursor > s->scb_length || s->quadrant > 4u || s->bit_count > 31u ||
        s->input_cursor > s->input_length || s->output_cursor > 16u ||
        s->output_length > 64u ||
        (painter_state && (s->scb_staging[1] & 0x80u) == 0u ?
            !sprite_packed_output_valid(s) : s->row_end_seen > 1u) ||
        s->reserved != 0u ||
        s->pending_operation > LYNX__SPRITE_GRANT_DEPOSITORY ||
        (s->latched_mode_bits & (uint8_t)~0x14u) != 0u ||
        (s->scb_length != 0u &&
         (s->scb_length < 5u ||
          s->scb_length > LYNX__SUZY_SPRITE_SCB_BYTES)) ||
        s->row_source_length > 254u || s->collision > 0x0Fu ||
        /* The runtime refuses at the step limit (core/machine.c), so no run
           can store a counter above it. A larger value is an unreachable
           state and must be refused, not applied. */
        s->chain_counter > LYNX__SUZY_SPRITE_STEP_LIMIT ||
        s->horizontal_accumulator < 0 || s->horizontal_accumulator > 255 ||
        s->vertical_accumulator < 0 || s->vertical_accumulator > 255 ||
        s->stretch_accumulator < 0 || s->tilt_accumulator < 0 ||
        s->tilt_accumulator > UINT16_MAX ||
        (!painter_state && s->tilt_accumulator != 0) ||
        s->row_repeat_count > 256u ||
        (s->collision_mask & 0x3Cu) != 0u ||
        ((s->collision_mask & 0x03u) == 0u && s->collision_mask != 0u) ||
        (s->collision_mask == 0u &&
         (s->collision_data != 0u || s->pending_collision_address != 0u)) ||
        ((painter_state && (s->scb_staging[1] & 0x80u) == 0u) ? 0 :
         !bytes_zero(s->output_latch, sizeof s->output_latch)) ||
        (s->cpu_sleeping != 0u && (s->busy == 0u || s->bus_enabled == 0u ||
                                   irq_pending || s->done_pending != 0u)) ||
        wire[S_RESERVED + 1u] != 0u ||
        !bytes_zero(wire + S_SCB_STAGING + LYNX__SUZY_SPRITE_SCB_BYTES,
                    S_PENS - (S_SCB_STAGING + LYNX__SUZY_SPRITE_SCB_BYTES)) ||
        (s->bit_count < 32u && (s->decoder_shift >> s->bit_count) != 0u)) {
        return 0;
    }
    if (painter_state) {
        const uint8_t palette_offset = lynx__sprite_palette_offset(
            s->scb_staging[1]);
        for (uint8_t index = 0u; index < 16u; index++) {
            if (s->pens[index] > 0x0Fu) return 0;
            if ((s->scb_staging[1] & 0x08u) == 0u) {
                const uint8_t pair = s->scb_staging[palette_offset + index / 2u];
                const uint8_t expected_pen = (index & 1u) != 0u ?
                    (uint8_t)(pair & 0x0Fu) : (uint8_t)(pair >> 4);
                if (s->pens[index] != expected_pen) return 0;
            }
        }
        if (s->quadrant_origin_x != (uint16_t)s->x ||
            s->quadrant_origin_y != (uint16_t)s->y) return 0;
        if (!lynx__sprite_can_deposit(s) && s->depository != 0u) {
            return 0;
        }
    } else if (s->destination != 0u || s->pending_pixel_value != 0u ||
               s->pending_pixel_address != 0u || s->quadrant_origin_x != 0u ||
               s->quadrant_origin_y != 0u || s->collision != 0u || s->depository != 0u ||
               s->collision_data != 0u || s->collision_mask != 0u ||
               s->pending_collision_address != 0u ||
               ((s->phase != 1u || s->busy == 0u) &&
                !bytes_zero(s->pens, sizeof s->pens))) {
        return 0;
    }
    if (s->busy != 0u && s->phase == 1u) {
        for (uint8_t index = 0u; index < 16u; index++)
            if (s->pens[index] > 0x0Fu) return 0;
    }
    if (s->busy != 0u) {
        if (s->phase == 0u || s->scb == 0u) return 0;
        if (s->phase == 1u) {
            if (s->scb_cursor >= s->scb_length ||
                (s->scb_cursor < 2u &&
                 s->scb_length != LYNX__SUZY_SPRITE_SCB_PREFIX_BYTES) ||
                (s->scb_cursor >= 2u && s->scb_length != expected_scb_length)) return 0;
            if (!bytes_zero(s->scb_staging + s->scb_cursor,
                            s->scb_length - s->scb_cursor)) return 0;
        } else if (s->scb_cursor != 0u || s->scb_length != expected_scb_length) {
            return 0;
        }
    } else if (s->phase != 0u || s->stop_requested != 0u) {
        return 0;
    }
    if (s->phase == 3u || s->phase == 4u) {
        if (s->input_length == 0u || s->input_cursor > s->input_length ||
            s->input_length != s->row_source_length ||
            (s->phase == 3u && s->input_cursor >= s->input_length) ||
            (s->phase == 4u && s->stretch_accumulator == 0 &&
             !column_grant && !paint_grant && !collision_grant &&
             s->collision_mask == 0u)) return 0;
        const bool literal = (s->scb_staging[1] & 0x80u) != 0u;
        const uint8_t bpp = (uint8_t)((s->scb_staging[0] >> 6) + 1u);
        if (literal) {
            if (s->bit_count >= bpp || s->output_cursor != 0u ||
                s->output_length != 0u || s->row_end_seen != 0u) return 0;
        } else {
            /* A new byte is requested only once fewer than five header bits
               remain. Column work may suspend decoding just after a header
               and at least one payload bit were consumed from that refill.
               Packed painter queues can retain seven trailing marker/pad bits
               after completing a one- to four-bit pen. */
            const uint8_t max_buffered_bits = painter_state && s->phase == 4u ?
                7u : (s->phase == 3u ? 4u : 6u);
            if (s->bit_count > max_buffered_bits) return 0;
            if ((s->row_end_seen & LYNX__SPRITE_DECODER_ROW_END) != 0u &&
                (s->phase != 3u || s->bit_count != 0u || s->output_cursor != 0u ||
                 s->output_length != 0u || s->stretch_accumulator != 0)) return 0;
        }
    } else if (s->input_cursor != 0u || s->input_length != 0u ||
               s->row_source_length != 0u || s->row_repeat_count != 0u ||
               s->stretch_accumulator != 0 || s->column != 0u ||
               s->bit_count != 0u || s->decoder_shift != 0u ||
               s->output_cursor != 0u || s->output_length != 0u ||
               s->row_end_seen != 0u) {
        return 0;
    }
    if (grant_active) {
        if (s->pending_operation != s->grant_kind ||
            s->grant_release_tick < ticks || s->grant_start_tick > ticks ||
            s->grant_start_tick > UINT64_MAX - max_grant_ticks ||
            (read_grant ?
                (s->grant_release_tick != s->grant_start_tick + LYNX__SPRITE_RAM_TICKS &&
                 s->grant_release_tick !=
                     s->grant_start_tick + LYNX__SPRITE_RAM_TICKS + LYNX__SPRITE_ROW_TICKS) :
                s->grant_release_tick != s->grant_start_tick + grant_ticks)) return 0;
        if (!paint_grant && (s->destination != 0u ||
                             s->pending_pixel_value != 0u ||
                             s->pending_pixel_address != 0u)) return 0;
        if (read_grant && s->grant_data != s->read_latch) return 0;
        if (column_grant && (s->grant_addr != 0u || s->grant_data != 0u ||
                             s->read_latch != 0u || s->phase != 4u)) return 0;
        if (paint_grant &&
            (!painter_state || s->phase != 4u ||
             s->input_cursor == 0u || s->row == 0u || s->row_repeat_count == 0u ||
             s->destination != s->grant_addr ||
             s->pending_pixel_address != s->grant_addr ||
             s->pending_pixel_value != s->grant_data ||
             s->grant_data != ram[s->grant_addr] ||
             !sprite_paint_grant_matches(s, suzy, ram) ||
             (write_grant && s->read_latch != 0u))) return 0;
        if (collision_grant &&
            (!painter_state || s->phase != 4u ||
             s->input_cursor == 0u || s->row == 0u || s->row_repeat_count == 0u ||
             !sprite_collision_grant_matches(s, suzy, ram))) return 0;
        if (deposit_grant &&
            (!painter_state || s->phase != 5u || !lynx__sprite_can_deposit(s) ||
             s->grant_addr != s->depository ||
             s->grant_data != (uint8_t)s->collision || s->read_latch != 0u ||
             s->grant_data != ram[s->grant_addr] || s->collision_mask != 0u ||
             s->collision_data != 0u || s->pending_collision_address != 0u ||
             s->destination != 0u || s->pending_pixel_value != 0u ||
             s->pending_pixel_address != 0u)) return 0;
        if (!read_grant && !column_grant && !paint_grant &&
            !collision_grant && !deposit_grant) return 0;
        if ((read_grant || column_grant || deposit_grant) &&
            (s->collision_mask != 0u || s->collision_data != 0u ||
             s->pending_collision_address != 0u)) return 0;
    } else if (s->grant_addr != 0u || s->grant_data != 0u || s->read_latch != 0u ||
               s->grant_start_tick != 0u || s->grant_release_tick != 0u ||
               s->pending_operation != 0u) {
        return 0;
    }
    if (!grant_active && s->collision_mask != 0u) {
        if (!painter_state || s->phase != 4u || (s->collision_mask & 0x40u) == 0u ||
            s->input_cursor == 0u || s->row == 0u || s->row_repeat_count == 0u ||
            !sprite_pending_collision_matches(s, suzy, ram)) return 0;
    } else if (!grant_active &&
               (s->collision_data != 0u || s->pending_collision_address != 0u ||
                s->destination != 0u || s->pending_pixel_value != 0u ||
                s->pending_pixel_address != 0u)) {
        return 0;
    }
    return 1;
}

/* The build id, NUL-padded to the 128-byte header field. The configure step
   refuses an id of 128 characters or more, and the copy is bounded here too. */
static void padded_build_id(uint8_t field[LYNX__BUILD_ID_FIELD])
{
    memset(field, 0, LYNX__BUILD_ID_FIELD);
    for (size_t i = 0u; i + 1u < LYNX__BUILD_ID_FIELD && lynx__build_id[i] != '\0'; i++) {
        field[i] = (uint8_t)lynx__build_id[i];
    }
}

/* True when [a, a+alen) and [b, b+blen) share no byte. Subtraction form, so
   no sum of an address and a length can wrap. */
static int ranges_disjoint(const void *a, size_t alen, const void *b, size_t blen)
{
    uintptr_t ua = (uintptr_t)a;
    uintptr_t ub = (uintptr_t)b;
    if (ua >= ub) {
        return (ua - ub) >= blen;
    }
    return (ub - ua) >= alen;
}

static int machine_ok(const lynx_machine *m)
{
    return m->magic == LYNX__MAGIC;
}

static uint32_t selected_features(const lynx_machine *m)
{
    uint32_t features = 0u;
    if ((m->feature_flags & (uint32_t)LYNX_MACHINE_UART) != 0u) {
        features |= LYNX__SNAPSHOT_FEATURE_UART;
    }
    if (lynx__timing_policy_video2_compatible(m->cfg.timing_policy)) {
        features |= LYNX__SNAPSHOT_FEATURE_VIDEO_POLICY2;
    }
    if (m->cfg.timing_policy == LYNX_TIMING_POLICY_SUZY1) {
        features |= LYNX__SNAPSHOT_FEATURE_SUZY;
    }
    /* A present cartridge selects the identity-only format-11 continuation.
       CART does not imply SUZY; the feature bits are independent. */
    if (m->cart.present != 0u) {
        features |= LYNX__SNAPSHOT_FEATURE_CART;
    }
    return features;
}

static bool extended_snapshot(const lynx_machine *m)
{
    return selected_features(m) != 0u;
}

static size_t snapshot_payload_size(const lynx_machine *m)
{
    if ((selected_features(m) & LYNX__SNAPSHOT_FEATURE_CART) != 0u) {
        return (size_t)LYNX__SNAPSHOT_CART_PAYLOAD_LEN;
    }
    if ((selected_features(m) & LYNX__SNAPSHOT_FEATURE_SUZY) != 0u) {
        return (size_t)LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN;
    }
    return extended_snapshot(m) ? (size_t)LYNX__SNAPSHOT_EXTENDED_PAYLOAD_LEN :
                                  (size_t)LYNX__SNAPSHOT_PAYLOAD_LEN;
}

static size_t header_len_for(const lynx_machine *m)
{
    return (selected_features(m) & LYNX__SNAPSHOT_FEATURE_CART) != 0u ?
               (size_t)LYNX__SNAPSHOT_HEADER_LEN_CART :
               (size_t)LYNX__SNAPSHOT_HEADER_LEN;
}

static size_t snapshot_size_for(const lynx_machine *m)
{
    return header_len_for(m) + snapshot_payload_size(m);
}

static uint32_t snapshot_format_for(const lynx_machine *m)
{
    if ((selected_features(m) & LYNX__SNAPSHOT_FEATURE_CART) != 0u) {
        return LYNX__SNAPSHOT_FORMAT_CART;
    }
    if ((selected_features(m) & LYNX__SNAPSHOT_FEATURE_SUZY) != 0u) {
        return LYNX__SNAPSHOT_FORMAT_SUZY;
    }
    return extended_snapshot(m) ? LYNX__SNAPSHOT_FORMAT_EXTENDED : LYNX__SNAPSHOT_FORMAT;
}

/* Timer-next only needs to know whether the current edge was already applied.
   Clear a local copy to derive whether a timer edge would otherwise be emitted
   at this exact guest tick; no deadline or historical bus tick is serialized. */
static int timer_edge_due_now(const lynx__timer_bank *bank, uint64_t now)
{
    lynx__timer_bank unmarked = *bank;
    uint64_t next = 0u;
    unmarked.last_event_valid = 0u;
    unmarked.last_event_tick = 0u;
    return lynx__timer_next(&unmarked, now, &next) && next == now;
}

static int timer_link_supported(uint8_t index)
{
    return index == 1u || index == 2u || index == 3u || index == 4u ||
           index == 5u || index == 7u;
}

static int timer_bank_valid(const lynx__timer_bank *bank, uint64_t ticks,
                            uint8_t event_applied)
{
    if (bank->phase_policy != (uint8_t)LYNX__TIMER_PHASE_FIXED_ZERO_1 ||
        bank->last_event_valid > 1u || event_applied > 1u) {
        return 0;
    }
    for (uint8_t i = 0u; i < LYNX__TIMER_COUNT; i++) {
        const lynx__timer *timer = &bank->timers[i];
        const uint8_t source = (uint8_t)(timer->control_a & 0x07u);
        const uint8_t status = (uint8_t)(timer->control_b & 0x07u);
        if ((timer->control_b & 0xF0u) != 0u ||
            (status != 0u && status != 0x04u && status != 0x05u &&
             status != 0x06u && status != 0x07u) ||
            (source == 0x07u && (timer->control_a & 0x08u) != 0u &&
             !timer_link_supported(i))) {
            return 0;
        }
    }
    if (event_applied != 0u &&
        (ticks == 0u || bank->last_event_valid != 1u ||
         bank->last_event_tick != ticks || !timer_edge_due_now(bank, ticks))) {
        return 0;
    }
    if (event_applied == 0u && bank->last_event_valid != 0u) {
        return 0;
    }
    return 1;
}

static uint64_t max_public_ready_span(uint8_t cost_model, uint32_t timing_policy,
                                      uint8_t cart_cost_ticks)
{
    /* Every granted cycle returns after at least one tick has elapsed. The
       production video schedule uses at most five ticks; the legacy test
       table's largest price is test_skew=14. A cart cycle may be priced up to
       cart_cost_ticks, so its positive remaining span is that price minus the
       tick already elapsed. */
    uint64_t span;
    if (timing_policy == LYNX_TIMING_POLICY_VIDEO_POLICY1 ||
        lynx__timing_policy_video2_compatible(timing_policy)) {
        span = 4u;
    } else {
        switch (cost_model) {
        case LYNX__COST_FLAT5:
            span = 4u;
            break;
        case LYNX__COST_TEST_SKEW:
            span = 13u;
            break;
        default:
            span = 0u;
            break;
        }
    }
    if (cart_cost_ticks != 0u && (uint64_t)cart_cost_ticks - 1u > span) {
        span = (uint64_t)cart_cost_ticks - 1u;
    }
    return span;
}

static void video_snapshot_write(uint8_t *out, const lynx__video_state *video)
{
    out[0] = video->dispctl; out[1] = video->pbkup;
    out[2] = video->frame_synced; out[3] = video->line_ordinal;
    out[4] = video->row_active; out[5] = video->capture_rows;
    out[6] = video->dma_cursor; out[7] = video->capture_partial;
    put_u16(out + 8, video->dispaddr); put_u16(out + 10, video->backup_addr);
    put_u16(out + 12, video->input_mask);
    out[14] = video->lefthand; out[15] = video->timing_policy;
    put_u64(out + 16, video->dma_next_tick); put_u64(out + 24, video->dma_busy_until);
    put_u64(out + 32, video->refresh_next_tick); put_u64(out + 40, video->refresh_busy_until);
    put_u64(out + 48, video->frame_start_tick); put_u64(out + 56, video->frame_end_tick);
    put_u64(out + 64, video->frame_sequence);
    memcpy(out + LYNX__VIDEO_SNAPSHOT_HEADER, video->palette, sizeof video->palette);
    memcpy(out + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette,
           video->pens, sizeof video->pens);
    memcpy(out + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette + sizeof video->pens,
           video->palettes, sizeof video->palettes);
    uint8_t *ticks = out + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette +
                     sizeof video->pens + sizeof video->palettes;
    for (size_t i = 0u; i < LYNX__VIDEO_CAPTURE_TICKS; i++) put_u64(ticks + i * 8u, video->line_ticks[i]);
}

static void audio_snapshot_write(uint8_t *out, const lynx__audio_state *audio)
{
    memset(out, 0, LYNX__AUDIO_SNAPSHOT_LEN);
    for (size_t i = 0u; i < LYNX__AUDIO_CHANNEL_COUNT; i++) {
        const lynx__audio_channel *channel = &audio->channels[i];
        uint8_t *record = out + i * 10u;
        record[0] = channel->volume;
        record[1] = channel->backup;
        record[2] = channel->count;
        record[3] = channel->control_a;
        record[4] = channel->control_b;
        record[5] = channel->feedback;
        put_u16(record + 6, channel->shift);
        record[8] = (uint8_t)channel->output;
        record[9] = (uint8_t)channel->integrator;
    }
    out[40] = audio->stereo_disable;
    /* MPAN occupies the last byte of the former 114..117 reserved group. A
       pre-MPAN snapshot carries zero there, which is the reset value, so no
       format bump is needed and every existing snapshot restores unchanged. */
    out[117] = audio->mpan;
    out[41] = audio->ring_cursor;
    memcpy(out + 42, audio->ring_debt, sizeof audio->ring_debt);
    put_u32(out + 106, audio->ring_debt_high);
    out[110] = audio->ring_defer_valid;
    out[111] = audio->same_tick_device_cursor;
    out[112] = audio->same_tick_sample_cursor;
    out[113] = audio->event_cursor_valid;
    put_u32(out + 118, audio->event_sequence);
    put_u64(out + 122, audio->event_tick);
    put_u64(out + 130, audio->next_sample_tick);
    put_u64(out + 138, audio->next_sample_ordinal);
    put_u64(out + 146, audio->ring_defer_tick);
}

/* Stable guest-state digest encoding. This deliberately shares the snapshot's
   fieldwise video encoder, but excludes the snapshot header, build/content
   identity and historical timer cursor timestamp. Order: domain/version,
   CPU registers/latches, MAPCTL and page latch, guest tick/readiness, all RAM,
   timer records and current-tick event bit, bus hold, then the canonical video,
   audio and Suzy records. Format-9 feature machines append their canonical
   fixed extension. Struct padding, derived CPU requests/wake state and host
   observations never enter the hash. */
static void guest_state_digest_bytes(const lynx_machine *m, uint8_t out[32])
{
    static const uint8_t domain_v4[] = "lynxplosion.guest-state.v4";
    static const uint8_t domain_v5[] = "lynxplosion.guest-state.v5";
    static const uint8_t domain_v6[] = "lynxplosion.guest-state.v6";
    static const uint8_t domain_v7[] = "lynxplosion.guest-state.v7";
    uint8_t cpu[13];
    uint8_t timer_records[LYNX__TIMER_COUNT * 4u + 4u];
    uint8_t video[LYNX__VIDEO_SNAPSHOT_LEN];
    uint8_t audio[LYNX__AUDIO_SNAPSHOT_LEN];
    uint8_t suzy[LYNX__SUZY_SNAPSHOT_LEN];
    uint8_t extension[LYNX__SNAPSHOT_CART_PAYLOAD_LEN -
                      LYNX__SNAPSHOT_PAYLOAD_LEN];
    uint8_t digest[32];
    lynx__sha256 hash;
    const bool extended = extended_snapshot(m);
    const bool has_cart = (selected_features(m) & LYNX__SNAPSHOT_FEATURE_CART) != 0u;
    const bool has_sprite = (selected_features(m) & LYNX__SNAPSHOT_FEATURE_SUZY) != 0u;
    const uint8_t *domain = has_cart ? domain_v7 :
                            has_sprite ? domain_v6 :
                            (extended ? domain_v5 : domain_v4);
    const size_t domain_len = has_cart ? sizeof domain_v7 :
                              has_sprite ? sizeof domain_v6 :
                              (extended ? sizeof domain_v5 : sizeof domain_v4);

    put_u16(cpu, m->cpu.pc);
    cpu[2] = m->cpu.a;
    cpu[3] = m->cpu.x;
    cpu[4] = m->cpu.y;
    cpu[5] = m->cpu.s;
    cpu[6] = (uint8_t)(m->cpu.p | 0x30u);
    cpu[7] = m->cpu.flags;
    cpu[8] = m->cpu.opcode;
    cpu[9] = m->cpu.step;
    put_u16(cpu + 10, m->cpu.ea);
    cpu[12] = m->cpu.tmp;

    for (uint8_t i = 0u; i < LYNX__TIMER_COUNT; i++) {
        const lynx__timer *timer = &m->timer_bank.timers[i];
        uint8_t *record = timer_records + (size_t)i * 4u;
        record[0] = timer->backup;
        record[1] = timer->count;
        record[2] = timer->control_a;
        record[3] = timer->control_b;
    }
    timer_records[LYNX__TIMER_COUNT * 4u] = m->timer_bank.pending;
    timer_records[LYNX__TIMER_COUNT * 4u + 1u] = m->timer_bank.phase_policy;
    timer_records[LYNX__TIMER_COUNT * 4u + 2u] =
        (uint8_t)(m->timer_bank.last_event_valid == 1u &&
                  m->timer_bank.last_event_tick == m->guest_ticks &&
                  timer_edge_due_now(&m->timer_bank, m->guest_ticks));
    timer_records[LYNX__TIMER_COUNT * 4u + 3u] = m->bus_hold;
    video_snapshot_write(video, &m->video);
    audio_snapshot_write(audio, &m->audio);
    lynx__suzy_snapshot_write(suzy, &m->suzy);

    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, domain, domain_len);
    lynx__sha256_update(&hash, cpu, sizeof cpu);
    lynx__sha256_update(&hash, &m->mapctl, sizeof m->mapctl);
    lynx__sha256_update(&hash, &m->cpu_page_latch, sizeof m->cpu_page_latch);
    uint8_t clock[16];
    put_u64(clock, m->guest_ticks);
    put_u64(clock + 8, m->cpu_ready_at);
    lynx__sha256_update(&hash, clock, sizeof clock);
    lynx__sha256_update(&hash, m->ram, sizeof m->ram);
    lynx__sha256_update(&hash, timer_records, sizeof timer_records);
    lynx__sha256_update(&hash, video, sizeof video);
    lynx__sha256_update(&hash, audio, sizeof audio);
    lynx__sha256_update(&hash, suzy, sizeof suzy);
    if (extended) {
        snapshot_extension_write(extension, m);
        const size_t extension_len = has_cart ?
            (size_t)(LYNX__SNAPSHOT_CART_PAYLOAD_LEN - LYNX__SNAPSHOT_PAYLOAD_LEN) :
            has_sprite ?
                (size_t)(LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN - LYNX__SNAPSHOT_PAYLOAD_LEN) :
                (size_t)(LYNX__SNAPSHOT_EXTENDED_PAYLOAD_LEN - LYNX__SNAPSHOT_PAYLOAD_LEN);
        lynx__sha256_update(&hash, extension, extension_len);
    }
    lynx__sha256_final(&hash, digest);
    memcpy(out, digest, sizeof digest);
}

lynx_status lynx_state_digest(const lynx_machine *m, uint8_t out[32])
{
    uint8_t digest[32];
    const uintptr_t out_addr = (uintptr_t)out;
    if (m == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_ok(m)) {
        return LYNX_ERR_STATE;
    }
    if (out_addr > UINTPTR_MAX - 31u ||
        !ranges_disjoint(out, 32u, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    guest_state_digest_bytes(m, digest);
    memcpy(out, digest, sizeof digest);
    return LYNX_OK;
}

static void video_snapshot_read(lynx__video_state *video, const uint8_t *in)
{
    memset(video, 0, sizeof *video);
    video->dispctl = in[0]; video->pbkup = in[1];
    video->frame_synced = in[2]; video->line_ordinal = in[3];
    video->row_active = in[4]; video->capture_rows = in[5];
    video->dma_cursor = in[6]; video->capture_partial = in[7];
    video->dispaddr = get_u16(in + 8); video->backup_addr = get_u16(in + 10);
    video->input_mask = get_u16(in + 12);
    video->lefthand = in[14]; video->timing_policy = in[15];
    video->dma_next_tick = get_u64(in + 16); video->dma_busy_until = get_u64(in + 24);
    video->refresh_next_tick = get_u64(in + 32); video->refresh_busy_until = get_u64(in + 40);
    video->frame_start_tick = get_u64(in + 48); video->frame_end_tick = get_u64(in + 56);
    video->frame_sequence = get_u64(in + 64);
    memcpy(video->palette, in + LYNX__VIDEO_SNAPSHOT_HEADER, sizeof video->palette);
    memcpy(video->pens, in + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette, sizeof video->pens);
    memcpy(video->palettes, in + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette +
           sizeof video->pens, sizeof video->palettes);
    const uint8_t *ticks = in + LYNX__VIDEO_SNAPSHOT_HEADER + sizeof video->palette +
                           sizeof video->pens + sizeof video->palettes;
    for (size_t i = 0u; i < LYNX__VIDEO_CAPTURE_TICKS; i++) video->line_ticks[i] = get_u64(ticks + i * 8u);
}

static int8_t decode_i8(uint8_t value)
{
    const int16_t signed_value = value < 0x80u ? (int16_t)value : (int16_t)value - 256;
    return (int8_t)signed_value;
}

static void audio_snapshot_read(lynx__audio_state *audio, const uint8_t *in)
{
    memset(audio, 0, sizeof *audio);
    for (size_t i = 0u; i < LYNX__AUDIO_CHANNEL_COUNT; i++) {
        lynx__audio_channel *channel = &audio->channels[i];
        const uint8_t *record = in + i * 10u;
        channel->volume = record[0];
        channel->backup = record[1];
        channel->count = record[2];
        channel->control_a = record[3];
        channel->control_b = record[4];
        channel->feedback = record[5];
        channel->shift = get_u16(record + 6);
        channel->output = decode_i8(record[8]);
        channel->integrator = decode_i8(record[9]);
    }
    audio->stereo_disable = in[40];
    audio->mpan = in[117];
    audio->ring_cursor = in[41];
    memcpy(audio->ring_debt, in + 42, sizeof audio->ring_debt);
    audio->ring_debt_high = get_u32(in + 106);
    audio->ring_defer_valid = in[110];
    audio->same_tick_device_cursor = in[111];
    audio->same_tick_sample_cursor = in[112];
    audio->event_cursor_valid = in[113];
    audio->event_sequence = get_u32(in + 118);
    audio->event_tick = get_u64(in + 122);
    audio->next_sample_tick = get_u64(in + 130);
    audio->next_sample_ordinal = get_u64(in + 138);
    audio->ring_defer_tick = get_u64(in + 146);
}

static int bytes_zero(const uint8_t *bytes, size_t count)
{
    for (size_t i = 0u; i < count; i++) if (bytes[i] != 0u) return 0;
    return 1;
}

static int audio_state_valid(const lynx__audio_state *audio, const uint8_t *raw,
                             uint64_t ticks)
{
    if (audio->ring_cursor >= LYNX__AUDIO_RING_NODE_COUNT ||
        (audio->same_tick_device_cursor & LYNX__AUDIO_RING_RESERVED_MASK) != 0u ||
        (audio->same_tick_device_cursor & LYNX__AUDIO_RING_VISIT_MASK) >
            LYNX__AUDIO_RING_VISIT_LIMIT ||
        audio->same_tick_sample_cursor > 1u || audio->event_cursor_valid > 1u ||
        audio->ring_defer_valid > 1u ||
        audio->event_sequence > LYNX__AUDIO_MAX_EVENTS_PER_TICK ||
        !bytes_zero(raw + 114, 3u) || !bytes_zero(raw + 154, 6u)) return 0;
    for (size_t i = 0u; i < LYNX__AUDIO_CHANNEL_COUNT; i++) {
        const lynx__audio_channel *channel = &audio->channels[i];
        if (channel->shift > 0x0FFFu || (channel->control_b & 0xF0u) != 0u) {
            return 0;
        }
    }
    if (audio->event_cursor_valid != 0u) {
        if (audio->event_tick != ticks) return 0;
    } else if (audio->event_tick != 0u || audio->event_sequence != 0u) {
        return 0;
    }
    int has_ring_debt = audio->ring_debt_high != 0u;
    for (size_t i = 0u; i < LYNX__AUDIO_RING_NODE_COUNT; i++) {
        if (audio->ring_debt[i] != 0u) has_ring_debt = 1;
    }
    if ((has_ring_debt != 0) != (audio->ring_defer_valid != 0u) ||
        !lynx__audio_ring_state_valid(audio, ticks)) return 0;
    if (audio->same_tick_sample_cursor != 0u && (ticks == 0u || ticks % 400u != 0u)) return 0;
    if (audio->next_sample_ordinal >= UINT64_MAX / 400u) return 0;
    const uint64_t expected_next = (audio->next_sample_ordinal + 1u) * UINT64_C(400);
    if (audio->next_sample_tick != expected_next || audio->next_sample_tick < ticks ||
        audio->next_sample_tick - ticks > UINT64_C(400) ||
        (audio->same_tick_sample_cursor != 0u && audio->next_sample_tick == ticks)) return 0;
    return 1;
}

static int cpu_delays_video_request(const lynx__video_state *video, uint64_t ticks,
                                    uint64_t ready, uint64_t due)
{
    /* VIDEO_POLICY1 CPU cycles cost at most five ticks. A request arriving
       strictly inside the last cycle may still be pending at its exclusive
       release boundary. An intervening device owner cannot be a CPU delay. */
    return due < ticks && ready >= ticks && ready - due < 5u &&
           video->dma_busy_until < due && video->refresh_busy_until < due;
}

static int video_policy2_dma_valid(const lynx__video_state *video, uint64_t ticks)
{
    const uint8_t prefetch = video->policy2_prefetch_state;
    const uint8_t target = video->policy2_prefetch_ordinal;
    if (video->policy2_timer0_seen > 1u || video->policy2_last_timer0_tick > ticks ||
        video->policy2_line_period_ticks > video->policy2_last_timer0_tick ||
        (video->policy2_timer0_seen == 0u && video->policy2_last_timer0_tick != 0u) ||
        prefetch > LYNX__VIDEO_POLICY2_PREFETCH_READY ||
        video->dma_cursor % LYNX__VIDEO_POLICY2_GROUP_BYTES != 0u ||
        video->dma_cursor >= LYNX_FRAME_ROW_BYTES) return 0;

    if (prefetch == LYNX__VIDEO_POLICY2_PREFETCH_NONE && target != 0u) return 0;
    if ((prefetch != LYNX__VIDEO_POLICY2_PREFETCH_NONE || video->row_active != 0u) &&
        ((video->dispctl & 1u) == 0u || video->frame_synced == 0u ||
         video->policy2_timer0_seen == 0u || video->capture_rows >= LYNX_FRAME_MAX_ROWS)) return 0;
    if (prefetch != LYNX__VIDEO_POLICY2_PREFETCH_NONE &&
        (target < 4u || target > 104u || video->capture_rows == 0u ||
         target != video->line_ordinal + (video->row_active == 0u ? 1u : 0u))) return 0;

    if (video->row_active == 0u) {
        if (prefetch == LYNX__VIDEO_POLICY2_PREFETCH_READY) {
            return video->dma_cursor == LYNX__VIDEO_POLICY2_GROUP_BYTES && video->dma_next_tick == 0u;
        }
        if (video->dma_cursor != 0u) return 0;
        if (prefetch == LYNX__VIDEO_POLICY2_PREFETCH_NONE) return video->dma_next_tick == 0u;
        const uint64_t offset = lynx__video_policy2_active_offset(video->policy2_line_period_ticks) +
            LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS + (LYNX__VIDEO_POLICY2_GROUPS_PER_LINE - 1u) *
            LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS;
        return video->dma_next_tick > video->policy2_last_timer0_tick &&
               video->dma_next_tick - video->policy2_last_timer0_tick == offset;
    }

    if (video->line_ordinal < 3u || video->dma_next_tick == 0u ||
        video->line_ticks[video->capture_rows] != video->policy2_last_timer0_tick) return 0;
    if (prefetch == LYNX__VIDEO_POLICY2_PREFETCH_PENDING) {
        const uint64_t line_start = video->policy2_last_timer0_tick;
        /* The prior G9 has already been granted. A not-yet-granted G0
           can be overdue or less than one group period beyond this line edge. */
        return video->dma_cursor == 0u &&
               video->dma_next_tick > video->line_ticks[video->capture_rows - 1u] &&
               (video->dma_next_tick <= line_start ||
                video->dma_next_tick - line_start < LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS);
    }
    if (prefetch != LYNX__VIDEO_POLICY2_PREFETCH_NONE) return 0;
    if (video->dma_cursor == 0u) {
        return video->line_ordinal == 3u && video->dma_next_tick == video->policy2_last_timer0_tick;
    }
    const unsigned group = video->dma_cursor / LYNX__VIDEO_POLICY2_GROUP_BYTES;
    const uint64_t offset = lynx__video_policy2_active_offset(video->policy2_line_period_ticks) +
        LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS + (group - 1u) * LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS;
    return video->dma_next_tick > video->policy2_last_timer0_tick &&
           video->dma_next_tick - video->policy2_last_timer0_tick == offset;
}

static int video_state_valid(const lynx__video_state *video, uint64_t ticks, uint64_t ready,
                             uint32_t policy,
                             uint8_t mapctl, uint8_t cpu_page_latch)
{
    enum {
        DMA_GRANT_TICKS = LYNX__VIDEO_DMA_TICKS,
        REFRESH_PERIOD_TICKS = LYNX__VIDEO_REFRESH_PERIOD
    };
    const int policy2 = lynx__timing_policy_video2_compatible(policy);
    const uint32_t video_policy = policy == LYNX_TIMING_POLICY_SUZY1 ?
                                      LYNX_TIMING_POLICY_VIDEO_POLICY2 : policy;
    const uint64_t hold_ticks = policy2 ? LYNX__VIDEO_POLICY2_GROUP_HOLD_TICKS : DMA_GRANT_TICKS;
    if (video->timing_policy != video_policy || video->input_mask > LYNX_INPUT_MASK ||
        video->lefthand > 1u || !lynx__video_dispctl_valid(video_policy, video->dispctl) ||
        video->frame_synced > 1u || video->line_ordinal > 104u ||
        video->row_active > 1u || video->capture_rows > LYNX_FRAME_MAX_ROWS ||
        video->capture_partial > 1u || video->frame_end_tick != 0u ||
        video->frame_start_tick > ticks ||
        video->frame_sequence > ticks ||
        video->dma_busy_until > ticks + hold_ticks || video->refresh_busy_until > ticks + DMA_GRANT_TICKS ||
        (video->dma_busy_until != 0u && video->dma_busy_until < hold_ticks) ||
        (video->refresh_busy_until != 0u &&
         video->refresh_busy_until < DMA_GRANT_TICKS)) return 0;
    for (size_t entry = 0u; entry < 16u; entry++) {
        if ((video->palette[entry] & 0xF0u) != 0u) return 0;
    }
    if (policy == LYNX_TIMING_POLICY_LEGACY_FLAT5) {
        return video->frame_synced == 0u && video->line_ordinal == 0u &&
               video->row_active == 0u && video->capture_rows == 0u &&
               video->dma_next_tick == 0u && video->refresh_next_tick == 0u &&
               video->dma_busy_until == 0u && video->refresh_busy_until == 0u &&
               video->frame_start_tick == 0u && video->frame_sequence == 0u &&
               video->dispaddr == 0u && video->capture_partial == 0u &&
               bytes_zero(video->pens, sizeof video->pens) &&
               bytes_zero(video->palettes, sizeof video->palettes) &&
               bytes_zero((const uint8_t *)(const void *)video->line_ticks,
                          sizeof video->line_ticks);
    }

    /* Refresh deadlines stay on the original 256-tick phase grid. There is
       always one next phase in VIDEO_POLICY1; an overdue phase is valid only
       while a video grant is holding the bus, a DMA request is due now, or
       an already granted CPU cycle delays it through its release boundary. */
    if (video->refresh_next_tick == 0u ||
        video->refresh_next_tick % REFRESH_PERIOD_TICKS != 0u ||
        (video->refresh_next_tick > ticks &&
         video->refresh_next_tick - ticks > REFRESH_PERIOD_TICKS)) return 0;
    if (video->refresh_busy_until != 0u &&
        video->refresh_next_tick <= video->refresh_busy_until - DMA_GRANT_TICKS) return 0;
    if (video->refresh_next_tick < ticks &&
        video->dma_busy_until < ticks &&
        !(video->dma_next_tick != 0u && video->dma_next_tick <= ticks &&
          (video->row_active != 0u || (policy2 &&
            video->policy2_prefetch_state == LYNX__VIDEO_POLICY2_PREFETCH_PENDING))) &&
        !cpu_delays_video_request(video, ticks, ready, video->refresh_next_tick)) return 0;

    /* The bus is exclusive: after one grant starts, the other cannot have a
       future release at the same public return boundary. */
    if (video->dma_busy_until > ticks && video->refresh_busy_until > ticks) return 0;
    if (ready > ticks &&
        (video->dma_busy_until > ticks || video->refresh_busy_until > ticks)) return 0;
    if (cpu_page_latch != 0u &&
        (policy == LYNX_TIMING_POLICY_LEGACY_FLAT5 || (mapctl & 0x80u) != 0u ||
         video->dma_busy_until > ticks || video->refresh_busy_until > ticks)) return 0;

    if (policy2) {
        if (!video_policy2_dma_valid(video, ticks)) return 0;
    } else if (video->row_active != 0u) {
        if (video->frame_synced == 0u || video->dispctl == 0u ||
            video->capture_rows >= LYNX_FRAME_MAX_ROWS || video->dma_cursor >= LYNX_FRAME_ROW_BYTES ||
            video->line_ordinal < 3u || video->line_ordinal > 104u ||
            video->dma_next_tick == 0u ||
            video->dma_next_tick < video->line_ticks[video->capture_rows] ||
            video->dma_next_tick - video->line_ticks[video->capture_rows] < DMA_GRANT_TICKS ||
            (video->dma_next_tick < ticks && video->refresh_busy_until < ticks &&
             !cpu_delays_video_request(video, ticks, ready, video->dma_next_tick)) ||
            (video->dma_next_tick > ticks &&
             video->dma_next_tick - ticks > DMA_GRANT_TICKS)) return 0;
    } else if (video->dma_cursor != 0u || video->dma_next_tick != 0u) {
        return 0;
    }

    if (video->frame_synced == 0u &&
        (video->line_ordinal != 0u || video->capture_rows != 0u ||
         video->row_active != 0u || video->capture_partial != 0u ||
         video->frame_start_tick != 0u || video->frame_sequence != 0u ||
         video->dispaddr != 0u)) return 0;

    const size_t used_rows = (size_t)video->capture_rows + video->row_active;
    const size_t rows_reachable_at_ordinal = video->line_ordinal > 2u ?
        (size_t)(video->line_ordinal - 2u) : 0u;
    if (used_rows > LYNX_FRAME_MAX_ROWS ||
        used_rows > rows_reachable_at_ordinal ||
        (used_rows != 0u && video->frame_synced == 0u)) return 0;
    for (size_t row = 0u; row < used_rows; row++) {
        for (size_t entry = 0u; entry < 16u; entry++) {
            if ((video->palettes[row * 32u + entry] & 0xF0u) != 0u) return 0;
        }
    }
    const size_t prefetched_rows = policy2 && video->policy2_prefetch_state ==
                                                LYNX__VIDEO_POLICY2_PREFETCH_READY ? 1u : 0u;
    const size_t pen_rows = used_rows + prefetched_rows;
    if (pen_rows > LYNX_FRAME_MAX_ROWS ||
        !bytes_zero(video->pens + pen_rows * LYNX_FRAME_ROW_BYTES,
                    sizeof video->pens - pen_rows * LYNX_FRAME_ROW_BYTES) ||
        !bytes_zero(video->palettes + used_rows * 32u,
                    sizeof video->palettes - used_rows * 32u)) return 0;
    for (size_t i = 0u; i < LYNX__VIDEO_CAPTURE_TICKS; i++) {
        if (i < used_rows) {
            if (video->line_ticks[i] < video->frame_start_tick ||
                video->line_ticks[i] > ticks ||
                (i != 0u && video->line_ticks[i] <= video->line_ticks[i - 1u])) return 0;
        } else if (video->line_ticks[i] != 0u) {
            return 0;
        }
    }
    if (video->row_active != 0u || prefetched_rows != 0u) {
        const size_t tail = (size_t)video->capture_rows * LYNX_FRAME_ROW_BYTES + video->dma_cursor;
        if (!bytes_zero(video->pens + tail, LYNX_FRAME_ROW_BYTES - video->dma_cursor)) return 0;
    }
    return 1;
}

lynx_status lynx_snapshot_size(const lynx_machine *m, size_t *size)
{
    if (m == NULL || size == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_ok(m)) {
        return LYNX_ERR_STATE;
    }
    *size = snapshot_size_for(m);
    return LYNX_OK;
}

lynx_status lynx_snapshot_save(const lynx_machine *m, uint8_t *buf, size_t cap, size_t *written)
{
    if (m == NULL || buf == NULL || written == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_ok(m) || m->has_content == 0u) {
        return LYNX_ERR_STATE;
    }
    const size_t total = snapshot_size_for(m);
    const size_t payload_size = snapshot_payload_size(m);
    const size_t header_len = header_len_for(m);
    const uint32_t format = snapshot_format_for(m);
    if (cap < total) {
        return LYNX_ERR_CAPACITY;
    }
    if (!ranges_disjoint(buf, total, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }

    uint8_t *payload = buf + header_len;
    put_u16(payload + P_PC, m->cpu.pc);
    payload[P_A] = m->cpu.a;
    payload[P_X] = m->cpu.x;
    payload[P_Y] = m->cpu.y;
    payload[P_S] = m->cpu.s;
    payload[P_P] = (uint8_t)(m->cpu.p | 0x30u);
    payload[P_FLAGS] = m->cpu.flags;
    payload[P_OPCODE] = m->cpu.opcode;
    payload[P_STEP] = m->cpu.step;
    put_u16(payload + P_EA, m->cpu.ea);
    payload[P_TMP] = m->cpu.tmp;
    payload[P_COST_MODEL] = m->cost_model;
    payload[P_MAPCTL] = m->mapctl;
    payload[P_PAGE_LATCH] = m->cpu_page_latch;
    put_u64(payload + P_TICKS, m->guest_ticks);
    put_u64(payload + P_READY_AT, m->cpu_ready_at);
    memcpy(payload + P_RAM, m->ram, LYNX_ADDRESS_SPACE);
    for (uint8_t i = 0u; i < LYNX__TIMER_COUNT; i++) {
        const lynx__timer *timer = &m->timer_bank.timers[i];
        uint8_t *record = payload + P_TIMERS + (size_t)i * 4u;
        record[0] = timer->backup;
        record[1] = timer->count;
        record[2] = timer->control_a;
        record[3] = timer->control_b;
    }
    payload[P_TIMER_PENDING] = m->timer_bank.pending;
    payload[P_TIMER_PHASE_POLICY] = m->timer_bank.phase_policy;
    payload[P_TIMER_EVENT_APPLIED] =
        (uint8_t)(m->timer_bank.last_event_valid == 1u &&
                  m->timer_bank.last_event_tick == m->guest_ticks &&
                  timer_edge_due_now(&m->timer_bank, m->guest_ticks));
    payload[P_BUS_HOLD] = m->bus_hold;
    video_snapshot_write(payload + P_VIDEO, &m->video);
    audio_snapshot_write(payload + P_AUDIO, &m->audio);
    lynx__suzy_snapshot_write(payload + P_SUZY, &m->suzy);
    if (format >= LYNX__SNAPSHOT_FORMAT_EXTENDED) {
        snapshot_extension_write(payload + LYNX__SNAPSHOT_FEATURE_OFFSET, m);
    }

    memcpy(buf + OFF_MAGIC, LYNX__SNAPSHOT_MAGIC, LYNX__SNAPSHOT_MAGIC_LEN);
    put_u32(buf + OFF_FORMAT, format);
    put_u32(buf + OFF_HEADER_LEN, (uint32_t)header_len);
    padded_build_id(buf + OFF_BUILD_ID);
    put_u32(buf + OFF_PROFILE, m->cfg.profile);
    put_u32(buf + OFF_POLICY, m->cfg.ram_policy);
    put_u64(buf + OFF_SEED, m->cfg.ram_seed);
    memcpy(buf + OFF_CONTENT_SHA, m->content_sha256, sizeof m->content_sha256);
    put_u32(buf + OFF_CONTENT_ADDR, m->content_addr);
    put_u32(buf + OFF_CONTENT_LEN, m->content_len);
    put_u32(buf + OFF_CONTENT_FORMAT, m->content_format);
    put_u32(buf + OFF_STARTUP_TIER, m->startup_tier);
    put_u32(buf + OFF_ENTRY_ADDR, m->entry_addr);
    put_u32(buf + OFF_OBJECT_LEN, m->object_len);
    put_u32(buf + OFF_PAYLOAD_LEN, (uint32_t)payload_size);
    put_u32(buf + OFF_TIMING_POLICY, m->cfg.timing_policy);
    if (format == LYNX__SNAPSHOT_FORMAT_CART) {
        /* The 64-byte header extension carries identity only. The cart cost
           occupies the first reserved byte because the locked decision stores
           and validates it as snapshot identity; bytes 301..319 stay zero. */
        memset(buf + OFF_CART_NORMALIZED_SHA, 0,
               (size_t)OFF_CART_END - (size_t)OFF_CART_NORMALIZED_SHA);
        memcpy(buf + OFF_CART_NORMALIZED_SHA, m->payload_sha256,
               sizeof m->payload_sha256);
        put_u32(buf + OFF_CART_IMAGE_LEN, m->object_len);
        put_u32(buf + OFF_CART_PRESENT, 1u);
        put_u32(buf + OFF_CART_EEPROM_ORG, m->eeprom.config);
        buf[OFF_CART_COST] = m->cart.cost_ticks;
    }

    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, payload, payload_size);
    lynx__sha256_final(&hash, buf + OFF_PAYLOAD_SHA);

    *written = total;
    return LYNX_OK;
}

lynx_status lynx_snapshot_restore(lynx_machine *m, const uint8_t *buf, size_t len)
{
    /* 1. Arguments, instance state, overlap. */
    if (m == NULL || buf == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!machine_ok(m) || m->has_content == 0u) {
        return LYNX_ERR_STATE;
    }
    const size_t expected_size = snapshot_size_for(m);
    const size_t expected_payload_size = snapshot_payload_size(m);
    const size_t expected_header_len = header_len_for(m);
    const uint32_t expected_format = snapshot_format_for(m);
    const uint32_t expected_features = selected_features(m);
    if (!ranges_disjoint(buf, len, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    /* 2. Exact length: a truncated blob or one with trailing bytes. */
    if (len != expected_size) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* 3. Magic. */
    if (memcmp(buf + OFF_MAGIC, LYNX__SNAPSHOT_MAGIC, LYNX__SNAPSHOT_MAGIC_LEN) != 0) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* 4. Format version. */
    if (get_u32(buf + OFF_FORMAT) != expected_format) {
        return LYNX_ERR_SNAPSHOT_VERSION;
    }
    /* 5. Header length. */
    if (get_u32(buf + OFF_HEADER_LEN) != (uint32_t)expected_header_len) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* 6. The whole 128-byte build id field, padding included. */
    uint8_t build_field[LYNX__BUILD_ID_FIELD];
    padded_build_id(build_field);
    if (memcmp(buf + OFF_BUILD_ID, build_field, LYNX__BUILD_ID_FIELD) != 0) {
        return LYNX_ERR_SNAPSHOT_MISMATCH;
    }
    /* 7. Identity against this instance. */
    if (get_u32(buf + OFF_PROFILE) != m->cfg.profile ||
        get_u32(buf + OFF_POLICY) != m->cfg.ram_policy ||
        get_u64(buf + OFF_SEED) != m->cfg.ram_seed ||
        memcmp(buf + OFF_CONTENT_SHA, m->content_sha256, sizeof m->content_sha256) != 0 ||
        get_u32(buf + OFF_CONTENT_ADDR) != m->content_addr ||
        get_u32(buf + OFF_CONTENT_LEN) != m->content_len ||
        get_u32(buf + OFF_CONTENT_FORMAT) != m->content_format ||
        get_u32(buf + OFF_STARTUP_TIER) != m->startup_tier ||
        get_u32(buf + OFF_ENTRY_ADDR) != m->entry_addr ||
        get_u32(buf + OFF_OBJECT_LEN) != m->object_len ||
        get_u32(buf + OFF_TIMING_POLICY) != m->cfg.timing_policy) {
        return LYNX_ERR_SNAPSHOT_MISMATCH;
    }
    /* The cart cost is snapshot identity: it changes priced ticks, so a restore
       into a different cost is refused rather than silently repriced. It is
       read before the readiness-span check so a legitimate mid-cart-cycle
       state is not refused by the flat5 span. Formats 8/9/10 pass zero. */
    uint8_t cart_cost_ticks = 0u;
    if (expected_format == LYNX__SNAPSHOT_FORMAT_CART) {
        cart_cost_ticks = buf[OFF_CART_COST];
        if (cart_cost_ticks != m->cart.cost_ticks) {
            return LYNX_ERR_SNAPSHOT_MISMATCH;
        }
    }
    /* 8. Payload length. */
    if (get_u32(buf + OFF_PAYLOAD_LEN) != (uint32_t)expected_payload_size) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* 9. Payload hash. */
    const uint8_t *payload = buf + expected_header_len;
    uint8_t digest[32];
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, payload, expected_payload_size);
    lynx__sha256_final(&hash, digest);
    if (memcmp(digest, buf + OFF_PAYLOAD_SHA, sizeof digest) != 0) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* 10. Field values. The CPU fields are assembled into a candidate (a
       local, not the instance) and judged by the CPU's own reachability
       predicate under this instance's profile. Any PC is valid: the CPU may
       run anywhere in the address space. */
    lynx__cpu cand;
    memset(&cand, 0, sizeof cand);
    cand.pc = get_u16(payload + P_PC);
    cand.a = payload[P_A];
    cand.x = payload[P_X];
    cand.y = payload[P_Y];
    cand.s = payload[P_S];
    cand.p = payload[P_P];
    cand.flags = payload[P_FLAGS];
    cand.opcode = payload[P_OPCODE];
    cand.step = payload[P_STEP];
    cand.ea = get_u16(payload + P_EA);
    cand.tmp = payload[P_TMP];
    cand.profile = m->cpu.profile;
    const lynx__cpu_decode *table = lynx__cpu_table(cand.profile);
    if (!lynx__cpu_state_valid(&cand, table)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    const uint8_t cpu_page_latch = payload[P_PAGE_LATCH];
    if ((m->cfg.timing_policy != LYNX_TIMING_POLICY_VIDEO_POLICY1 ||
         (payload[P_MAPCTL] & 0x80u) != 0u) && cpu_page_latch != 0u) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* Every MAPCTL bit is stored as the deterministic provisional byte latch;
       reserved-bit electrical behavior remains unqualified. */
    /* The cost model is identity: it must be one this build defines and the
       one this instance uses. */
    if (!lynx__bus_cost_model_valid(payload[P_COST_MODEL]) ||
        payload[P_COST_MODEL] != m->cost_model) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* The largest possible positive remaining span is the maximum cycle
       price minus one tick already elapsed before a public return. */
    uint64_t ticks = get_u64(payload + P_TICKS);
    uint64_t ready = get_u64(payload + P_READY_AT);
    if (ready < ticks ||
        ready - ticks > max_public_ready_span(payload[P_COST_MODEL], m->cfg.timing_policy,
                                              cart_cost_ticks)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* Guest time never passes the limit lynx_advance enforces, so a state
       beyond it is one no run reaches: lynx_advance would report success with
       nothing consumed forever. ready may exceed the limit by the duration of
       the last cycle (a cycle granted just below it), which the span check
       above bounds; ticks itself may equal the limit. */
    if (ticks > UINT64_MAX - (uint64_t)LYNX__TICK_HEADROOM) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }

    /* The candidate bank is canonical guest state. Pending request and wake
       are reconstructed from CPU state and the IRQ latch after validation. */
    lynx__timer_bank timer_cand;
    memset(&timer_cand, 0, sizeof timer_cand);
    for (uint8_t i = 0u; i < LYNX__TIMER_COUNT; i++) {
        const uint8_t *record = payload + P_TIMERS + (size_t)i * 4u;
        timer_cand.timers[i].backup = record[0];
        timer_cand.timers[i].count = record[1];
        timer_cand.timers[i].control_a = record[2];
        timer_cand.timers[i].control_b = record[3];
    }
    timer_cand.pending = payload[P_TIMER_PENDING];
    timer_cand.phase_policy = payload[P_TIMER_PHASE_POLICY];
    const uint8_t event_applied = payload[P_TIMER_EVENT_APPLIED];
    const uint8_t bus_hold = payload[P_BUS_HOLD];
    if (bus_hold > 1u) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    timer_cand.last_event_valid = event_applied;
    timer_cand.last_event_tick = event_applied != 0u ? ticks : 0u;
    if (!timer_bank_valid(&timer_cand, ticks, event_applied)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    lynx__video_state video_cand;
    video_snapshot_read(&video_cand, payload + P_VIDEO);
    lynx__audio_state audio_cand;
    audio_snapshot_read(&audio_cand, payload + P_AUDIO);
    if (!audio_state_valid(&audio_cand, payload + P_AUDIO, ticks)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    lynx__suzy_state suzy_cand;
    lynx__suzy_snapshot_read(&suzy_cand, payload + P_SUZY);
    if (!lynx__suzy_valid(&suzy_cand, ticks)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }

    lynx__uart_state uart_cand;
    lynx__sprite_state sprite_cand;
    lynx__cart_state cart_cand = m->cart;
    lynx__eeprom_state eeprom_cand;
    uint8_t cpu_page_stream_open = 0u;
    memset(&uart_cand, 0, sizeof uart_cand);
    memset(&sprite_cand, 0, sizeof sprite_cand);
    memset(&eeprom_cand, 0, sizeof eeprom_cand);
    if (expected_format >= LYNX__SNAPSHOT_FORMAT_EXTENDED) {
        const uint8_t *extension = payload + LYNX__SNAPSHOT_FEATURE_OFFSET;
        if (get_u32(extension) != expected_features) {
            return LYNX_ERR_SNAPSHOT_MISMATCH;
        }
        if (expected_format == LYNX__SNAPSHOT_FORMAT_CART) {
            /* The format-11 header extension carries the normalized-payload
               digest and the cart identity. Every field is compared to the
               instance's load-time values; only the cart cost was already
               checked above. */
            if (memcmp(buf + OFF_CART_NORMALIZED_SHA, m->payload_sha256,
                       sizeof m->payload_sha256) != 0) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
            if (get_u32(buf + OFF_CART_IMAGE_LEN) != m->object_len ||
                get_u32(buf + OFF_CART_PRESENT) != 1u) {
                return LYNX_ERR_SNAPSHOT_MISMATCH;
            }
            /* The organization field carries the raw accepted byte-60
               selector, so a blob from a different device or organization is a
               content mismatch rather than a malformed region. */
            if (get_u32(buf + OFF_CART_EEPROM_ORG) != m->eeprom.config) {
                return LYNX_ERR_SNAPSHOT_MISMATCH;
            }
            if (!bytes_zero(buf + OFF_CART_COST + 1,
                            (size_t)OFF_CART_END - (size_t)OFF_CART_COST - 1u)) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
            const uint8_t *cart_record = payload + LYNX__SNAPSHOT_CART_OFFSET;
            if ((expected_features & LYNX__SNAPSHOT_FEATURE_SUZY) == 0u) {
                const uint8_t *sprite_record = payload + LYNX__SNAPSHOT_SUZY_OFFSET;
                if (!bytes_zero(sprite_record, LYNX__SUZY_SPRITE_SNAPSHOT_LEN)) {
                    return LYNX_ERR_SNAPSHOT_INVALID;
                }
            }
            if (!lynx__cart_snapshot_read(&cart_cand, cart_record, ticks, ready,
                                          cart_cost_ticks)) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
            /* The record carries the composed read address, never an image
               byte. Recompute the latched byte from this instance's loaded
               image, which the content identity above proved identical. */
            cart_cand.read_data = cart_cand.read_addr != LYNX__CART_READ_ADDR_NONE ?
                                      m->cart_image[cart_cand.read_addr] : 0u;
            /* The EEPROM region is validated against the accepted config and
               the restored cart record before the single apply step. A
               no-device machine requires the whole region zero, which preserves
               every Phase 13 blob. */
            if (!lynx__eeprom_snapshot_read(&eeprom_cand,
                                            payload + LYNX__SNAPSHOT_EEPROM_OFFSET,
                                            m->eeprom.config, &cart_cand, ticks)) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
        }
        const uint8_t *uart_record = extension + LYNX__SNAPSHOT_FEATURE_MASK_LEN;
        if (!lynx__uart_snapshot_read(&uart_cand, uart_record) ||
            !lynx__uart_valid(&uart_cand, ticks)) {
            return LYNX_ERR_SNAPSHOT_INVALID;
        }
        if ((expected_features & LYNX__SNAPSHOT_FEATURE_UART) == 0u) {
            lynx__uart_state zero_uart;
            memset(&zero_uart, 0, sizeof zero_uart);
            uint8_t zero_record[LYNX__UART_SNAPSHOT_LEN];
            lynx__uart_snapshot_write(zero_record, &zero_uart);
            if (memcmp(uart_record, zero_record, sizeof zero_record) != 0) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
        }
        const uint8_t *video_policy2_record =
            extension + LYNX__SNAPSHOT_FEATURE_MASK_LEN + LYNX__UART_SNAPSHOT_LEN;
        if ((expected_features & LYNX__SNAPSHOT_FEATURE_VIDEO_POLICY2) != 0u) {
            cpu_page_stream_open = video_policy2_record[0];
            video_cand.policy2_timer0_seen = video_policy2_record[1];
            video_cand.policy2_prefetch_state = video_policy2_record[2];
            video_cand.policy2_prefetch_ordinal = video_policy2_record[3];
            video_cand.policy2_line_period_ticks = get_u64(video_policy2_record + 4u);
            video_cand.policy2_last_timer0_tick = get_u64(video_policy2_record + 12u);
            if ((video_cand.policy2_timer0_seen != 0u &&
                 video_cand.policy2_last_timer0_tick == ticks && event_applied == 0u &&
                 timer_edge_due_now(&timer_cand, ticks)) ||
                cpu_page_stream_open > 1u ||
                (cpu_page_stream_open != 0u &&
                 ((payload[P_MAPCTL] & 0x80u) != 0u ||
                  video_cand.dma_busy_until > ticks || video_cand.refresh_busy_until > ticks)) ||
                !bytes_zero(video_policy2_record + 20u, LYNX__VIDEO_POLICY2_SNAPSHOT_LEN - 20u)) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
        } else if (!bytes_zero(video_policy2_record, LYNX__VIDEO_POLICY2_SNAPSHOT_LEN)) {
            return LYNX_ERR_SNAPSHOT_INVALID;
        }
        if ((expected_features & LYNX__SNAPSHOT_FEATURE_SUZY) != 0u) {
            const uint8_t *sprite_record =
                extension + LYNX__SNAPSHOT_SUZY_OFFSET - LYNX__SNAPSHOT_FEATURE_OFFSET;
            sprite_snapshot_read(&sprite_cand, sprite_record);
            const int irq_pending = timer_cand.pending != 0u || uart_cand.irq != 0u;
            if (!sprite_state_valid(&sprite_cand, ticks, irq_pending, sprite_record,
                                    payload + P_RAM, &suzy_cand)) {
                return LYNX_ERR_SNAPSHOT_INVALID;
            }
        } else if (expected_format == LYNX__SNAPSHOT_FORMAT_SUZY) {
            return LYNX_ERR_SNAPSHOT_MISMATCH;
        }
    }

    if (!video_state_valid(&video_cand, ticks, ready, m->cfg.timing_policy,
                           payload[P_MAPCTL], cpu_page_latch)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* Video/refresh and sprite grants share the same exclusive bus. Their
       release timestamps are enough to identify an overlap because every
       active sprite grant also carries its start tick. Equality is the legal
       adjacent boundary: the earlier owner releases as the next one starts. */
    if (sprite_cand.grant_kind != 0u &&
        (video_cand.dma_busy_until > sprite_cand.grant_start_tick ||
         video_cand.refresh_busy_until > sprite_cand.grant_start_tick ||
         (ready > ticks && sprite_cand.grant_start_tick < ready))) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* Production clamps sprite grant issuance to lynx__cart_hold_until and
       gives cart release/hold events lower priority than the sprite grant, so
       no run reaches an active sprite grant together with a pending cart
       access. A forged blob that claims both is malformed. */
    if (sprite_cand.grant_kind != 0u &&
        (cart_cand.read_pending != 0u || cart_cand.blind_write != 0u)) {
        return LYNX_ERR_SNAPSHOT_INVALID;
    }
    /* Apply: one step, field by field, no failure path. The pending bus
       request is recomputed from the restored state. */
    m->cpu.pc = cand.pc;
    m->cpu.a = cand.a;
    m->cpu.x = cand.x;
    m->cpu.y = cand.y;
    m->cpu.s = cand.s;
    m->cpu.p = cand.p;
    m->cpu.flags = cand.flags;
    m->cpu.opcode = cand.opcode;
    m->cpu.step = cand.step;
    m->cpu.ea = cand.ea;
    m->cpu.tmp = cand.tmp;
    lynx__cpu_repost(&m->cpu, table);
    m->guest_ticks = ticks;
    m->cpu_ready_at = ready;
    m->mapctl = payload[P_MAPCTL];
    m->cpu_page_latch = cpu_page_latch;
    m->cpu_page_stream_open = cpu_page_stream_open;
    memcpy(m->ram, payload + P_RAM, LYNX_ADDRESS_SPACE);
    m->timer_bank = timer_cand;
    m->audio = audio_cand;
    m->video = video_cand;
    m->suzy = suzy_cand;
    m->sprite = sprite_cand;
    m->uart = uart_cand;
    m->cart = cart_cand;
    m->eeprom = eeprom_cand;
    m->bus_hold = bus_hold;
    m->wake_pending = timer_cand.pending != 0u ||
                      lynx__uart_irq_pending(m) != 0u ? 1u : 0u;
    /* Every refusal check is above. Successful restore resumes guest state
       without carrying the host's previous debugger observation forward. */
    (void)lynx_watch_clear(m);
    lynx__uart_clear_tx_ring(m);
    return LYNX_OK;
}
