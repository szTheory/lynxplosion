/* Core-internal declarations. Not part of the public API.
   External names here start with lynx__ (two underscores). */
#ifndef LYNX_INTERNAL_H
#define LYNX_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bus.h"
#include "cpu.h"
#include "lynxplosion.h"

/* Format 8 is the byte-for-byte legacy layout; format 9 appends the fixed
   UART and Video Policy 2 extension. Format 10 adds the fixed Suzy sprite
   continuation after the unchanged format-9 prefix. */
#define LYNX__SNAPSHOT_MAGIC "LYNXSNAP" /* 8 bytes, no terminating NUL in the blob */
#define LYNX__SNAPSHOT_MAGIC_LEN 8u
#define LYNX__SNAPSHOT_FORMAT 8u
#define LYNX__SNAPSHOT_FORMAT_EXTENDED 9u
#define LYNX__SNAPSHOT_FORMAT_SUZY 10u
#define LYNX__SNAPSHOT_FEATURE_UART 0x00000001u
#define LYNX__SNAPSHOT_FEATURE_VIDEO_POLICY2 0x00000002u
#define LYNX__SNAPSHOT_FEATURE_SUZY 0x00000004u
#define LYNX__SNAPSHOT_FEATURE_MASK_LEN 4u
#define LYNX__UART_SNAPSHOT_LEN 64u
#define LYNX__VIDEO_POLICY2_SNAPSHOT_LEN 32u
#define LYNX__SUZY_SPRITE_SNAPSHOT_LEN 176u
#define LYNX__SUZY_SPRITE_SCB_PREFIX_BYTES 11u
#define LYNX__SUZY_SPRITE_SCB_BYTES 27u
#define LYNX__SUZY_SPRITE_STEP_LIMIT 32768u
#define LYNX__BUILD_ID_FIELD 128u
#define LYNX__SNAPSHOT_HEADER_LEN 256u  /* prior header + timing-policy identity */
#define LYNX__VIDEO_CAPTURE_PENS 8160u
#define LYNX__VIDEO_CAPTURE_PALETTES 3264u
#define LYNX__VIDEO_CAPTURE_TICKS 102u
#define LYNX__VIDEO_DMA_TICKS 5u
#define LYNX__VIDEO_REFRESH_PERIOD 256u
#define LYNX__VIDEO_POLICY2_GROUP_BYTES 8u
#define LYNX__VIDEO_POLICY2_GROUPS_PER_LINE 10u
#define LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS 192u
#define LYNX__VIDEO_POLICY2_GROUP_OFFSET_TICKS 10u
#define LYNX__VIDEO_POLICY2_GROUP_HOLD_TICKS \
    (LYNX__VIDEO_POLICY2_GROUP_BYTES * LYNX__VIDEO_DMA_TICKS)
#define LYNX__VIDEO_POLICY2_ACTIVE_TICKS \
    (LYNX__VIDEO_POLICY2_GROUPS_PER_LINE * LYNX__VIDEO_POLICY2_GROUP_PERIOD_TICKS)
#define LYNX__VIDEO_POLICY2_PREFETCH_NONE 0u
#define LYNX__VIDEO_POLICY2_PREFETCH_PENDING 1u
#define LYNX__VIDEO_POLICY2_PREFETCH_READY 2u
#define LYNX__VIDEO_SNAPSHOT_HEADER 72u
#define LYNX__VIDEO_SNAPSHOT_LEN (LYNX__VIDEO_SNAPSHOT_HEADER + 32u + LYNX__VIDEO_CAPTURE_PENS + LYNX__VIDEO_CAPTURE_PALETTES + 8u * LYNX__VIDEO_CAPTURE_TICKS)
#define LYNX__AUDIO_CHANNEL_COUNT 4u
#define LYNX__AUDIO_RING_NODE_COUNT 8u
#define LYNX__AUDIO_RING_VISIT_LIMIT 8u
#define LYNX__AUDIO_RING_HIGH_BITS 4u
#define LYNX__AUDIO_RING_HIGH_MASK 0x0Fu
#define LYNX__AUDIO_RING_HIGH_STORAGE_BYTES 4u
#define LYNX__AUDIO_DEVICE_APPLIED 0x80u
#define LYNX__AUDIO_RING_VISIT_MASK 0x0Fu
#define LYNX__AUDIO_RING_RESERVED_MASK 0x70u
#define LYNX__AUDIO_MAX_EVENTS_PER_TICK 13u
#define LYNX__AUDIO_SNAPSHOT_LEN 160u
#define LYNX__SUZY_SNAPSHOT_LEN 88u
#define LYNX__SNAPSHOT_PAYLOAD_LEN \
    (65604u + LYNX__VIDEO_SNAPSHOT_LEN + LYNX__AUDIO_SNAPSHOT_LEN + LYNX__SUZY_SNAPSHOT_LEN)
#define LYNX__SNAPSHOT_EXTENDED_PAYLOAD_LEN \
    (LYNX__SNAPSHOT_PAYLOAD_LEN + LYNX__SNAPSHOT_FEATURE_MASK_LEN + \
     LYNX__UART_SNAPSHOT_LEN + LYNX__VIDEO_POLICY2_SNAPSHOT_LEN)
#define LYNX__SNAPSHOT_FEATURE_OFFSET LYNX__SNAPSHOT_PAYLOAD_LEN
#define LYNX__SNAPSHOT_UART_OFFSET \
    (LYNX__SNAPSHOT_FEATURE_OFFSET + LYNX__SNAPSHOT_FEATURE_MASK_LEN)
#define LYNX__SNAPSHOT_VIDEO_POLICY2_OFFSET \
    (LYNX__SNAPSHOT_UART_OFFSET + LYNX__UART_SNAPSHOT_LEN)
#define LYNX__SNAPSHOT_SUZY_OFFSET \
    (LYNX__SNAPSHOT_VIDEO_POLICY2_OFFSET + LYNX__VIDEO_POLICY2_SNAPSHOT_LEN)
#define LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN \
    (LYNX__SNAPSHOT_EXTENDED_PAYLOAD_LEN + LYNX__SUZY_SPRITE_SNAPSHOT_LEN)

/* Format 11 carries cartridge identity only: the unchanged 78,472-byte
   format-10 payload prefix followed by a 128-byte cart record and a
   2,176-byte reserved EEPROM region. The header grows to 320 bytes with a
   64-byte extension holding the normalized-payload digest, the cart image
   length, cart presence, EEPROM organization and the cart cost. The CART
   feature bit (0x08) selects it and does not imply SUZY. The fixed
   81,096-byte total is the rights posture: no cartridge image byte is ever
   carried; the cart record stores the composed read address and restore
   recomputes the latched byte from the loaded image. */
#define LYNX__SNAPSHOT_FORMAT_CART 11u
#define LYNX__SNAPSHOT_FEATURE_CART 0x00000008u
#define LYNX__SNAPSHOT_HEADER_LEN_CART 320u
#define LYNX__SNAPSHOT_CART_RECORD_LEN 128u
#define LYNX__SNAPSHOT_EEPROM_LEN 2176u
#define LYNX__SNAPSHOT_CART_OFFSET 78472u
#define LYNX__SNAPSHOT_EEPROM_OFFSET 78600u
#define LYNX__SNAPSHOT_CART_PAYLOAD_LEN 80776u
#define LYNX__SNAPSHOT_CART_TOTAL 81096u

/* The sprite policy has an independent identity even though its video
   behavior composes the existing Video Policy 2 implementation. */

/* The payload layout belongs to the format number: a layout change without a
   format bump stops the build. */
_Static_assert(LYNX__SNAPSHOT_FORMAT != 8u || LYNX__SNAPSHOT_PAYLOAD_LEN == 78196u,
               "snapshot format 8 has a 78196-byte payload; bump the format to change it");
_Static_assert(LYNX__SNAPSHOT_FORMAT_EXTENDED != 9u ||
                   LYNX__SNAPSHOT_EXTENDED_PAYLOAD_LEN == 78296u,
               "snapshot format 9 has a 78296-byte payload; bump the format to change it");
_Static_assert(LYNX__SNAPSHOT_FORMAT_SUZY != 10u ||
                   LYNX__SNAPSHOT_SUZY_OFFSET == 78296u,
               "snapshot format 10 appends Suzy after the format-9 payload");
_Static_assert(LYNX__SNAPSHOT_FORMAT_SUZY != 10u ||
                   LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN == 78472u,
               "snapshot format 10 has a 78472-byte payload");
/* Format 11 appends the cart record and EEPROM region after the unchanged
   format-10 prefix. The total is the identity-only rights posture. */
_Static_assert(LYNX__SNAPSHOT_CART_OFFSET == LYNX__SNAPSHOT_SUZY_PAYLOAD_LEN,
               "format 11 appends the cart record after the format-10 payload");
_Static_assert(LYNX__SNAPSHOT_EEPROM_OFFSET ==
                   LYNX__SNAPSHOT_CART_OFFSET + LYNX__SNAPSHOT_CART_RECORD_LEN,
               "format 11 EEPROM region follows the cart record");
_Static_assert(LYNX__SNAPSHOT_CART_PAYLOAD_LEN ==
                   LYNX__SNAPSHOT_EEPROM_OFFSET + LYNX__SNAPSHOT_EEPROM_LEN,
               "format 11 has an 80776-byte payload");
_Static_assert(LYNX__SNAPSHOT_HEADER_LEN_CART + LYNX__SNAPSHOT_CART_PAYLOAD_LEN ==
                   LYNX__SNAPSHOT_CART_TOTAL,
               "format 11 is exactly 81096 bytes");

/* Build identity string baked at configure time (core/build_id.c.in). */
extern const char lynx__build_id[];

/* Cartridge substrate (Phase 13). The accepted image is a strict .lnx
   container; the instance owns a zero-filled 512 KiB image region. The block
   register is 8 bits and the offset counter is a named 11-bit constant; the
   counter width is an open evidence item, never a silent guess. */
#define LYNX__CART_IMAGE_MAX 524288u
#define LYNX__CART_BLOCK_SIZE_MIN 512u
#define LYNX__CART_BLOCK_SIZE_MAX 2048u
#define LYNX__CART_COUNTER_BITS 11u
#define LYNX__CART_COUNTER_MASK ((1u << LYNX__CART_COUNTER_BITS) - 1u)
#define LYNX__CART_COST_DEFAULT 5u
#define LYNX__CART_HOLD_TICKS 12u
#define LYNX__CART_ROM_WINDOW 512u
/* No granted read has latched an address yet; the record stores this sentinel
   instead of an image byte. */
#define LYNX__CART_READ_ADDR_NONE 0xFFFFFFFFu

/* A recorded unverified software policy, not a hardware measurement: an absent
   CS1 (an RCART1 access with page1 == 0) reads as open bus 0x00, and the same
   constant covers a read beyond the supplied bank data. */
#define LYNX__CART_OPEN_BUS 0x00u

/* Cartridge-port serial EEPROM (Phase 16). The device is clocked by the cart
   counter: CS is counter bit 7, CLK is counter bit 1, and DI/DO is IODAT bit 4
   gated by IODIR bit 4. Because bit 1 is high for two consecutive counts and
   low for two, one full clock cycle costs four RCART0 accesses. The accepted
   `.lnx` byte-60 selector is 0 (no device), 1/3/5 (93C46/66/86, 16-bit) or
   0x81/0x83/0x85 (the same devices in the 8-bit organization); every other
   value is refused with LYNX_ERR_LNX_EEPROM before hashing and power-on. The
   busy window is a named, unverified software policy measured in guest ticks,
   never a host clock. */
#define LYNX__EEPROM_DATA_MAX 2048u
#define LYNX__EEPROM_BUSY_TICKS 1000u
#define LYNX__EEPROM_PHASE_IDLE 0u
#define LYNX__EEPROM_PHASE_COMMAND 1u
#define LYNX__EEPROM_PHASE_READ 2u
#define LYNX__EEPROM_PHASE_WRITE_DATA 3u
#define LYNX__EEPROM_93C46 1u
#define LYNX__EEPROM_93C66 3u
#define LYNX__EEPROM_93C86 5u
#define LYNX__EEPROM_ORG8 0x80u

/* Format-11 EEPROM region layout (Plan 16-02). The 2,176-byte region is 2,048
   data bytes, a 64-byte validated device-state record and 64 spare zero bytes.
   The state record carries the accepted config, the phase, the bit count, the
   busy-ignore latch, the shift register, the unit address, the EWEN latch, the
   CS/CLK/DI levels and the raw busy_until tick. A no-device machine writes the
   whole region zero, so every Phase 13 blob still restores. */
#define LYNX__EEPROM_SNAPSHOT_DATA_OFFSET 0u
#define LYNX__EEPROM_SNAPSHOT_STATE_OFFSET 2048u
#define LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET 2112u
#define LYNX__EEPROM_SNAPSHOT_STATE_LEN 64u
#define LYNX__EEPROM_SNAPSHOT_SPARE_LEN 64u

/* Device-state record byte offsets, relative to the state record. */
#define EE_S_CONFIG 0u
#define EE_S_PHASE 1u
#define EE_S_BIT_COUNT 2u
#define EE_S_BUSY_IGNORE 3u
#define EE_S_SHIFT 4u
#define EE_S_ADDRESS 6u
#define EE_S_EWEN 8u
#define EE_S_CS 9u
#define EE_S_CLK 10u
#define EE_S_DI 11u
#define EE_S_RESERVED_1 12u
#define EE_S_BUSY_UNTIL 16u
#define EE_S_RESERVED_2 24u
#define EE_S_END 64u

_Static_assert(LYNX__EEPROM_SNAPSHOT_DATA_OFFSET == 0u,
               "the EEPROM data starts at region offset 0");
_Static_assert(LYNX__EEPROM_SNAPSHOT_STATE_OFFSET == LYNX__EEPROM_DATA_MAX,
               "the EEPROM state record follows the 2,048 data bytes");
_Static_assert(LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET ==
                   LYNX__EEPROM_SNAPSHOT_STATE_OFFSET + LYNX__EEPROM_SNAPSHOT_STATE_LEN,
               "the EEPROM spare follows the 64-byte state record");
_Static_assert(EE_S_END == LYNX__EEPROM_SNAPSHOT_STATE_LEN,
               "the EEPROM state record is exactly 64 bytes");
_Static_assert(LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET + LYNX__EEPROM_SNAPSHOT_SPARE_LEN ==
                   LYNX__SNAPSHOT_EEPROM_LEN,
               "the EEPROM region is data, state and spare");

/* The project-authored shim installed by lynx_load_lnx_shim. The stage-1
   signature is 52 cart bytes (one count byte plus 51 encrypted bytes) and the
   documented plaintext is 50 bytes: the 47 instruction bytes plus 3 zeros. The
   guest shim performs exactly 52 granted RCART0 reads before it jumps, so the
   cart offset counter is 52 when stage 1 runs. The entry is the shim's own
   $FFFC vector. */
#define LYNX__SHIM_SIGNATURE_LEN 52u
#define LYNX__SHIM_PLAINTEXT_LEN 50u
#define LYNX__SHIM_READ_COUNT 52u
#define LYNX__SHIM_ENTRY 0xFE00u

_Static_assert(LYNX__SHIM_SIGNATURE_LEN == 52u, "the shim signature is 52 bytes");
_Static_assert(LYNX__SHIM_PLAINTEXT_LEN == 50u, "the shim plaintext is 50 bytes");
_Static_assert(LYNX__SHIM_READ_COUNT == LYNX__SHIM_SIGNATURE_LEN,
               "the shim reads one cart byte per signature byte");

/* Mikey cartridge I/O registers. IODIR and IODAT are storage latches reset to
   0; SYSCTL1 is storage plus the strobe behaviour; AUDIN is a read-only
   placeholder returning 0 and ignoring writes until Phase 16. These registers
   live in Mikey space and are available on every initialised instance. */
#define LYNX__CART_AUDIN 0xFD86u
#define LYNX__CART_SYSCTL1 0xFD87u
#define LYNX__CART_IODIR 0xFD8Au
#define LYNX__CART_IODAT 0xFD8Bu

/* Suzy-space cartridge data port. RCART0 selects bank 0 and RCART1 selects
   bank 1; both share the block register and the 11-bit counter. With
   page1 == 0 an RCART1 read returns LYNX__CART_OPEN_BUS and latches no
   address. The block-size-dependent address lives in core/cart.c. They
   already decode to the Suzy route, so the cart predicate runs before the
   Suzy one. */
#define LYNX__CART_RCART0 0xFCB2u
#define LYNX__CART_RCART1 0xFCB3u

_Static_assert(LYNX__CART_IMAGE_MAX == 524288u, "cart image bound is 512 KiB");
_Static_assert(LYNX__CART_COUNTER_MASK == 0x7FFu, "cart offset counter is 11 bits");

/* Cartridge device state. The load/reset path is Plan 13-01, the Mikey I/O
   and MAPCTL overlay are Plan 13-02, and the Suzy-space data port, cost and
   hold are Plan 13-03. The snapshot record and the EEPROM region arrive in
   Plan 13-04. Phase 15 adds the bank split: capacity and data_len are the
   bank 0 capacity and the total supplied data length, while block_size1,
   capacity1 and data_len1 are the bank 1 block size, capacity and actual
   supplied length. These are load-time identity in the C struct, never cart
   record fields. */
typedef struct lynx__cart_state {
    uint8_t present;
    uint32_t block_size;
    uint32_t capacity;      /* bank 0 capacity: block_size * 256 */
    uint32_t data_len;      /* total supplied data length: bank 0 then bank 1 */
    uint32_t block_size1;   /* bank 1 block size (page1); zero when absent */
    uint32_t capacity1;     /* bank 1 capacity: block_size1 * 256 */
    uint32_t data_len1;     /* actual supplied bank 1 length */
    uint8_t block;
    uint16_t counter;
    uint8_t iodir;
    uint8_t iodat;
    uint8_t sysctl1;
    uint8_t audin;
    uint8_t chip_enable_edge;
    uint8_t read_pending;
    uint8_t blind_write;
    uint8_t read_data;
    uint32_t read_addr; /* composed address of the last granted read, or NONE */
    uint8_t cost_ticks;
    uint64_t release_tick;
    uint64_t ready_tick;
} lynx__cart_state;

/* Serial EEPROM state. The data array is the instance-owned working copy: the
   public calls copy bytes in and out and never retain a caller pointer or open
   a file. The pin levels are the last levels handed to the edge model. */
typedef struct lynx__eeprom_state {
    uint8_t config;       /* accepted byte-60 selector; 0 means no device */
    uint8_t phase;        /* LYNX__EEPROM_PHASE_* */
    uint8_t bit_count;    /* bits sampled/presented in the current phase */
    uint8_t ewen;         /* write-enable latch */
    uint8_t busy_ignore;  /* a CS-high window started while busy */
    uint8_t cs;
    uint8_t clk;
    uint8_t di;
    uint16_t shift;       /* command frame, READ data unit or WRITE data bits */
    uint16_t address;     /* decoded unit address */
    uint64_t busy_until;  /* absolute guest tick, 0 when ready */
    uint8_t data[LYNX__EEPROM_DATA_MAX];
} lynx__eeprom_state;

#define LYNX__MAGIC 0x4C594E58u

/* No bus cycle starts whose end could come within this many ticks of the
   64-bit guest-time limit. Larger than any cycle cost (costs are uint8_t). */
#define LYNX__TICK_HEADROOM 0x10000u

#define LYNX__TIMER_COUNT 8u
#define LYNX__TIMER_IMPLEMENTED_COUNT LYNX__TIMER_COUNT
#define LYNX__TIMER_PHASE_FIXED_ZERO_1 1u

typedef struct lynx__timer {
    uint8_t backup;
    uint8_t count;
    uint8_t control_a;
    uint8_t control_b;
} lynx__timer;

/* The event cursor is canonical only for the current guest tick. Advancing
   guest time clears it; snapshots store the current-tick bit and reconstruct
   its timestamp from guest_ticks instead of preserving historical CPU ticks. */
typedef struct lynx__timer_bank {
    lynx__timer timers[LYNX__TIMER_COUNT];
    uint8_t pending;
    uint8_t phase_policy;
    uint8_t last_event_valid;
    uint64_t last_event_tick;
} lynx__timer_bank;

typedef struct lynx__audio_channel {
    uint8_t volume;
    uint8_t backup;
    uint8_t count;
    uint8_t control_a;
    uint8_t control_b;
    uint8_t feedback;
    uint16_t shift;
    int8_t output;
    int8_t integrator;
} lynx__audio_channel;

/* Ring debt is a 68-bit count per node: eight little-endian u64 lows and one
   packed high nibble per node. The cursor's low nibble stores visits this
   tick; bit 7 records that natural audio roots were applied. */
typedef struct lynx__audio_state {
    lynx__audio_channel channels[LYNX__AUDIO_CHANNEL_COUNT];
    uint8_t stereo_disable;
    /* MPAN ($FD44): the stereo multiplexer panning byte the pinned cc65
       runtime writes during its Mikey init. It is mixer configuration, stored
       and snapshotted so a guest write is never silently dropped. */
    uint8_t mpan;
    uint8_t ring_cursor;
    uint64_t ring_debt[LYNX__AUDIO_RING_NODE_COUNT];
    uint32_t ring_debt_high;
    uint8_t ring_defer_valid;
    uint64_t ring_defer_tick;
    uint8_t same_tick_device_cursor;
    uint8_t same_tick_sample_cursor;
    uint8_t event_cursor_valid;
    uint32_t event_sequence;
    uint64_t event_tick;
    uint64_t next_sample_tick;
    uint64_t next_sample_ordinal;
} lynx__audio_state;

typedef struct lynx__audio_event_sink {
    lynx_audio_event *events;
    size_t capacity;
    size_t count;
} lynx__audio_event_sink;

typedef enum lynx__work_status {
    LYNX__WORK_OK = 0,
    LYNX__WORK_OUTPUT = 1,
    LYNX__WORK_CAPACITY = 2
} lynx__work_status;

/* Private scheduler ordering contract. The comparator is shared with the
   scheduler-order test so traversal permutations exercise production logic. */
typedef struct lynx__machine_event {
    uint64_t tick;
    uint8_t priority;
    uint8_t sequence;
} lynx__machine_event;

enum {
    LYNX__MACHINE_EVENT_TIMER_PRIORITY = 0u,
    LYNX__MACHINE_EVENT_AUDIO_PRIORITY = 1u,
    LYNX__MACHINE_EVENT_VIDEO_PRIORITY = 2u,
    LYNX__MACHINE_EVENT_REFRESH_PRIORITY = 3u,
    LYNX__MACHINE_EVENT_SAMPLE_PRIORITY = 4u,
    LYNX__MACHINE_EVENT_CART_PRIORITY = 5u,
    LYNX__MACHINE_EVENT_SUZY_PRIORITY = 6u,
    LYNX__MACHINE_EVENT_CPU_PRIORITY = 7u,
    LYNX__MACHINE_EVENT_SPRITE_PRIORITY = 8u,
    LYNX__MACHINE_EVENT_SEQUENCE = 0u,
};

typedef struct lynx__video_state {
    uint8_t dispctl, pbkup, frame_synced, line_ordinal;
    uint8_t row_active, capture_rows, dma_cursor, capture_partial;
    uint16_t dispaddr, backup_addr, input_mask;
    uint8_t lefthand, timing_policy;
    uint8_t policy2_timer0_seen, policy2_prefetch_state, policy2_prefetch_ordinal;
    uint64_t policy2_line_period_ticks, policy2_last_timer0_tick;
    uint64_t dma_next_tick, dma_busy_until;
    uint64_t refresh_next_tick, refresh_busy_until;
    uint64_t frame_start_tick, frame_end_tick, frame_sequence;
    uint8_t palette[32];
    uint8_t pens[LYNX__VIDEO_CAPTURE_PENS];
    uint8_t palettes[LYNX__VIDEO_CAPTURE_PALETTES];
    uint64_t line_ticks[LYNX__VIDEO_CAPTURE_TICKS];
} lynx__video_state;

typedef struct lynx__suzy_state {
    uint8_t registers[48];
    uint8_t sign_ab, sign_cd;
    uint8_t mode;
    uint8_t warning, carry, unsafe;
    uint8_t operation;
    uint8_t latched_modes;
    uint16_t latched_ab, latched_cd, latched_np;
    uint32_t latched_dividend, latched_accumulator;
    uint8_t latched_sign_ab, latched_sign_cd;
    uint64_t start_tick, deadline_tick;
} lynx__suzy_state;

/* Guest-owned UART register and frame state. Host TX observations live in the
   separate host_observation record; caller-owned RX schedules are never kept. */
typedef struct lynx__uart_state {
    uint8_t control;          /* stable SERCTL write bits, RESETERR excluded */
    uint8_t tx_holding;
    uint8_t tx_active;
    uint8_t tx_flags;         /* holding-valid, active-valid, ninth bit, TX break */
    uint8_t tx_phase;         /* 0 idle, 1 idle-start delay, 2..12 active frame */
    uint8_t tx_divider;       /* 0..7 Timer-4 divide-by-eight phase */
    uint8_t rx_phase;         /* 0 idle, 1..11 matched-clock receive stage */
    uint8_t rx_divider;       /* 0..7 Timer-4 divide-by-eight phase */
    uint8_t rx_byte;          /* last completed byte, retained after RXRDY clears */
    uint8_t rx_flags;         /* ready, ninth bit, received break */
    uint8_t errors;           /* parity, overrun, framing */
    uint8_t irq;
    uint16_t break_progress;  /* shared-pin low bit periods, saturated at 24 */
    uint8_t break_active;     /* receiver's last Timer-4 sampled line level */
    uint8_t rx_injected_tick_valid; /* one host row accepted at guest_ticks */
    uint8_t rx_active_byte;
    uint8_t rx_active_flags; /* incoming ninth, framing, or break */
    uint64_t rx_started_tick;
} lynx__uart_state;

/* Resumable software sprite engine. The fixed-width scalar fields are
   encoded individually by the format-10 codec; this C layout is never copied
   into a snapshot. grant_kind marks the occupied RAM interval, while phase
   marks the next raw-RAM or scaled-column operation after that interval
   releases. Capacities are fixed for Phase 10: 32 staged SCB bytes, a
   254-byte row stream, 8 packed source bytes, 16 pen values, 8 ordered output
   bytes, one pending pixel and one pending collision operation. Literal
   background writes use the active grant fields. Unused painter fields must
   remain zero on restore. */
typedef struct lynx__sprite_state {
    uint8_t busy, bus_enabled, stop_requested, done_pending;
    uint8_t cpu_sleeping, collision_inhibit, grant_kind, phase;
    uint16_t grant_addr;
    uint8_t grant_data, read_latch, scb_cursor, scb_length;
    uint8_t quadrant, bit_count;
    uint64_t grant_start_tick, grant_release_tick;
    uint16_t scb, next_scb, source, destination;
    uint16_t collision, depository, row, column;
    uint16_t horizontal_scale, vertical_scale, stretch, tilt;
    int16_t x, y;
    uint16_t row_end, row_source_start;
    int32_t horizontal_accumulator, vertical_accumulator;
    int32_t stretch_accumulator, tilt_accumulator;
    uint32_t decoder_shift, chain_counter;
    uint8_t scb_staging[32], pens[16];
    uint8_t packed_source_latch[8], output_latch[8];
    uint8_t input_cursor, input_length, output_cursor, output_length;
    uint8_t pending_pixel_value, collision_data, collision_mask, pending_operation;
    uint16_t pending_pixel_address, pending_collision_address;
    uint16_t quadrant_origin_x, quadrant_origin_y;
    uint16_t row_repeat_count, row_source_length;
    uint8_t sprinit, latched_mode_bits;
    uint8_t row_end_seen, reserved; /* row_end_seen is a decoder flag byte */
} lynx__sprite_state;

enum {
    LYNX__SPRITE_RAM_TICKS = 5u,
    /* Measured exposed row-start frontier for a warm destination row. The
       pinned MIT sprite-performance guide gives a one-pen expansion row as
       close to 72 + 2 * outputs ticks, with a measured W8 (8-output) warm
       row of about 89 ticks. The grant model already prices this probe's
       source fetch and four full video bytes, so the row-start grant adds
       the published 72-tick base. */
    LYNX__SPRITE_ROW_TICKS = 72u,
    LYNX__SPRITE_GRANT_READ = 1u,
    LYNX__SPRITE_GRANT_COLUMN = 2u,
    LYNX__SPRITE_GRANT_WRITE = 3u,
    LYNX__SPRITE_GRANT_RMW = 4u,
    LYNX__SPRITE_GRANT_COLLISION_RMW = 5u,
    LYNX__SPRITE_GRANT_COLLISION_WRITE = 6u,
    LYNX__SPRITE_GRANT_DEPOSITORY = 7u
};

enum {
    LYNX__SPRITE_DECODER_ROW_END = 0x01u,
    LYNX__SPRITE_DECODER_LITERAL_PACKET = 0x02u,
    LYNX__SPRITE_DECODER_REPEAT_PACKET = 0x04u
};

static inline uint8_t lynx__sprite_palette_offset(uint8_t control1)
{
    const uint8_t reload = (uint8_t)((control1 >> 4) & 0x03u);
    uint8_t offset = LYNX__SUZY_SPRITE_SCB_PREFIX_BYTES;
    if (reload >= 1u) offset = (uint8_t)(offset + 4u);
    if (reload >= 2u) offset = (uint8_t)(offset + 2u);
    if (reload >= 3u) offset = (uint8_t)(offset + 2u);
    return offset;
}

typedef struct lynx__sprite_paint_operation {
    uint8_t kind;
    uint8_t columns;
    uint16_t address;
    uint8_t value;
    uint8_t old_value;
    uint16_t collision_address;
    uint8_t collision_mask;
    uint8_t collision_data;
    uint8_t collision_detect;
} lynx__sprite_paint_operation;

static inline int32_t lynx__sprite_signed_word(uint16_t raw)
{
    return raw <= INT16_MAX ? (int32_t)raw : -(int32_t)(0x10000u - raw);
}

static inline uint16_t lynx__sprite_suzy_word(const lynx__suzy_state *suzy,
                                               uint8_t index)
{
    return (uint16_t)((uint16_t)suzy->registers[index] |
                      ((uint16_t)suzy->registers[(uint8_t)(index + 1u)] << 8));
}

static inline uint8_t lynx__sprite_bits_per_pixel(const lynx__sprite_state *sprite)
{
    return (uint8_t)(((sprite->scb_staging[0] >> 6) & 0x03u) + 1u);
}

/* Literal rows carry bpp-bit pens, most significant bit first, followed by a
   single stop bit at the end of the declared row bytes. The pinned source
   comments call that stop bit the line end bit and do not count it as a pen,
   so the row holds (8 * input_length - 1) / bpp pens. */
static inline uint32_t lynx__sprite_literal_pen_count(uint8_t input_length,
                                                      uint8_t bpp)
{
    const uint32_t bits = (uint32_t)input_length * 8u;
    return bits == 0u ? 0u : (bits - 1u) / bpp;
}

/* Pen index of literal column `column` within the source byte group that has
   just been fetched. Group bounds come from complete pens only, so a pen that
   straddles into an unfetched byte is not selected yet. */
static inline uint8_t lynx__sprite_literal_pen(const lynx__sprite_state *sprite,
                                               uint8_t bpp, uint32_t scale,
                                               uint32_t column)
{
    if (sprite->input_cursor == 0u) return 0u;
    const uint32_t group_start =
        (8u * (uint32_t)(sprite->input_cursor - 1u)) / bpp;
    const uint32_t total =
        lynx__sprite_literal_pen_count(sprite->input_length, bpp);
    uint32_t group_end = (8u * (uint32_t)sprite->input_cursor) / bpp;
    if (group_end > total) group_end = total;
    if (group_start >= group_end) return 0u;
    uint32_t pen = group_start;
    for (uint32_t candidate = group_start; candidate < group_end; candidate++) {
        if (((candidate * scale) >> 8) <= column) pen = candidate;
        else break;
    }
    const uint32_t bit = pen * bpp;
    const uint32_t byte = bit / 8u;
    const uint32_t bit_in_byte = bit % 8u;
    const uint32_t raw = ((uint32_t)sprite->packed_source_latch[byte & 7u] << 8) |
                         sprite->packed_source_latch[(byte + 1u) & 7u];
    const uint32_t shift = 16u - bit_in_byte - bpp;
    const uint32_t mask = (UINT32_C(1) << bpp) - 1u;
    return (uint8_t)((raw >> shift) & mask);
}

static inline uint8_t lynx__sprite_pen_index_for_column(
    const lynx__sprite_state *sprite, bool packed, uint32_t scale,
    uint32_t first, uint32_t middle, uint32_t column)
{
    if (!packed) {
        (void)first;
        (void)middle;
        return lynx__sprite_literal_pen(sprite, lynx__sprite_bits_per_pixel(sprite),
                                        scale, column);
    }
    const uint32_t packed_first_index = (uint32_t)sprite->column -
                                        sprite->output_cursor;
    for (uint8_t pen_index = 0u; pen_index < sprite->output_cursor; pen_index++) {
        const uint32_t source_pen = packed_first_index + pen_index;
        const uint32_t pen_first = (source_pen * scale) >> 8;
        const uint32_t pen_end = ((source_pen + 1u) * scale) >> 8;
        if (column >= pen_first && column < pen_end) {
            const uint8_t packed_pens = sprite->output_latch[pen_index / 2u];
            return (pen_index & 1u) != 0u ? (uint8_t)(packed_pens & 0x0Fu) :
                                           (uint8_t)(packed_pens >> 4);
        }
    }
    return 0u;
}

static inline bool lynx__sprite_collision_disabled(const lynx__sprite_state *sprite)
{
    return sprite->collision_inhibit != 0u ||
           (sprite->scb_staging[2] & 0x20u) != 0u;
}

static inline bool lynx__sprite_collision_type(uint8_t type)
{
    return type == 2u || type == 3u || type == 4u || type == 6u || type == 7u;
}

static inline bool lynx__sprite_can_deposit(const lynx__sprite_state *sprite)
{
    const uint8_t type = (uint8_t)(sprite->scb_staging[0] & 0x07u);
    return (sprite->scb_staging[1] & 0x04u) == 0u &&
           !lynx__sprite_collision_disabled(sprite) &&
           (lynx__sprite_collision_type(type) ||
            (sprite->latched_mode_bits & 0x04u) != 0u);
}

/* Pure pixel calculation shared by grant issuance and format-10 reachability
   checks. `remaining` is the work count before this operation. */
static inline bool lynx__sprite_pixel_operation(
    const lynx__sprite_state *sprite, const lynx__suzy_state *suzy,
    uint32_t remaining, uint8_t old_value,
    lynx__sprite_paint_operation *operation)
{
    operation->kind = LYNX__SPRITE_GRANT_COLUMN;
    operation->columns = 1u;
    operation->address = 0u;
    operation->value = 0u;
    operation->old_value = 0u;
    operation->collision_address = 0u;
    operation->collision_mask = 0u;
    operation->collision_data = 0u;
    operation->collision_detect = 0u;
    if (sprite->row == 0u) return false;

    const bool packed = (sprite->scb_staging[1] & 0x80u) == 0u;
    const uint32_t scale = sprite->horizontal_scale;
    uint32_t first = 0u;
    uint32_t middle = 0u;
    uint32_t end = 0u;
    uint32_t packed_first_index = 0u;
    if (packed) {
        if (sprite->output_cursor == 0u || sprite->column < sprite->output_cursor)
            return false;
        packed_first_index = (uint32_t)sprite->column - sprite->output_cursor;
        first = (packed_first_index * scale) >> 8;
        end = ((packed_first_index + sprite->output_cursor) * scale) >> 8;
    } else {
        if (sprite->input_cursor == 0u) return false;
        const uint8_t bpp = lynx__sprite_bits_per_pixel(sprite);
        const uint32_t group_start =
            (8u * (uint32_t)(sprite->input_cursor - 1u)) / bpp;
        const uint32_t total =
            lynx__sprite_literal_pen_count(sprite->input_length, bpp);
        uint32_t group_end = (8u * (uint32_t)sprite->input_cursor) / bpp;
        if (group_end > total) group_end = total;
        if (group_start >= group_end) return false;
        first = (group_start * scale) >> 8;
        middle = first;
        end = (group_end * scale) >> 8;
    }
    const uint32_t width = end - first;
    if (width == 0u || remaining > width) return false;

    const uint32_t column = first + width - remaining;
    const uint8_t control0 = sprite->scb_staging[0];
    const bool quadrant_left = sprite->quadrant == 1u || sprite->quadrant == 2u;
    const bool quadrant_up = sprite->quadrant >= 2u;
    const int32_t x_direction = (((control0 & 0x20u) != 0u) != quadrant_left) ? -1 : 1;
    const int32_t y_direction = (((control0 & 0x10u) != 0u) != quadrant_up) ? -1 : 1;
    const int32_t x_origin = lynx__sprite_signed_word(sprite->quadrant_origin_x) -
        lynx__sprite_signed_word(lynx__sprite_suzy_word(suzy, 0x04u));
    const int32_t y_origin = lynx__sprite_signed_word(sprite->quadrant_origin_y) -
        lynx__sprite_signed_word(lynx__sprite_suzy_word(suzy, 0x06u));
    const uint16_t tilt_raw = (uint16_t)sprite->tilt_accumulator;
    int32_t tilt_pixels = (int32_t)(tilt_raw >> 8);
    if (tilt_pixels >= 128) tilt_pixels -= 256;
    const int32_t x = x_origin + tilt_pixels + x_direction * (int32_t)column;
    const int32_t y = y_origin + y_direction * (int32_t)(sprite->row - 1u);
    if (x < 0 || x >= 160 || y < 0 || y >= 102) return true;

    const uint16_t address = (uint16_t)((uint32_t)lynx__sprite_suzy_word(suzy, 0x08u) +
                                        (uint32_t)y * 80u + (uint32_t)x / 2u);
    const uint8_t type = (uint8_t)(control0 & 0x07u);
    const uint8_t index = lynx__sprite_pen_index_for_column(
        sprite, packed, scale, first, middle, column);
    const uint8_t color = sprite->pens[index];
    const bool low_nibble = ((uint32_t)x & 1u) != 0u;
    const int32_t next_x = x + x_direction;
    const bool can_pair = column + 1u < end && next_x >= 0 && next_x < 160 &&
        (next_x / 2) == (x / 2);
    const uint8_t next_index = can_pair ? lynx__sprite_pen_index_for_column(
        sprite, packed, scale, first, middle, column + 1u) : 0u;
    const uint8_t next = sprite->pens[next_index];
    const uint8_t type_second = can_pair ? next : 0u;
    const uint8_t count = can_pair ? 2u : 1u;
    operation->columns = count;
    operation->address = address;
    const bool background = type == 0u || type == 1u;
    const bool xor_video = type == 6u;
    const uint8_t second_x = (uint8_t)(low_nibble ? 0u : 1u);
    uint8_t video_mask = 0u;
    uint8_t video_data = 0u;
    uint8_t collision_mask = 0u;
    uint8_t collision_data = 0u;
    bool collision_detect = false;
    for (uint8_t pixel = 0u; pixel < count; pixel++) {
        const uint8_t pixel_x = pixel == 0u ? (uint8_t)(x & 1) : second_x;
        const uint8_t pen = pixel == 0u ? color : type_second;
        const bool opaque = background || ((type == 2u || type == 3u) ?
            (pen != 0u && pen != 0x0Fu) : pen != 0u);
        /* Pen E preserves existing collision data for the types that expose a
           shadow pen; the first/second collidable pen decides the write. */
        const bool shadow_e = pen == 0x0Eu &&
            (type == 2u || type == 6u || type == 7u || type == 0u);
        if (opaque) {
            const uint8_t nibble_mask = pixel_x == 0u ? 0xF0u : 0x0Fu;
            const uint8_t nibble = (uint8_t)(pixel_x == 0u ? (pen << 4) : pen);
            video_mask |= nibble_mask;
            video_data = (uint8_t)((video_data & (uint8_t)~nibble_mask) | nibble);
        }
        if (!lynx__sprite_collision_disabled(sprite) && !shadow_e) {
            /* Background pens replace the collision nibble with this sprite's
               collision ID without detecting. Boundary-shadow and boundary
               treat pen 0 as fully transparent; boundary-shadow also keeps
               pen F collision-active while it stays video-transparent. */
            const bool collision_background = type == 0u;
            const bool detect = lynx__sprite_collision_type(type);
            const bool collidable = collision_background ||
                (detect && (type == 3u ? pen != 0u :
                  type == 2u ? (pen != 0u && pen != 0x0Eu) :
                  type == 4u ? pen != 0u :
                  pen != 0u && pen != 0x0Eu));
            if (collidable) {
                collision_mask |= pixel_x == 0u ? 1u : 2u;
                const uint8_t collision_nibble =
                    (uint8_t)(sprite->scb_staging[2] & 0x0Fu);
                if (pixel_x == 0u)
                    collision_data = (uint8_t)((collision_data & 0x0Fu) |
                                                ((uint32_t)collision_nibble << 4));
                else
                    collision_data = (uint8_t)((collision_data & 0xF0u) |
                                                collision_nibble);
                collision_detect = detect;
            }
        }
    }
    if (video_mask != 0u) {
        const bool full_byte = video_mask == 0xFFu && !xor_video;
        if (full_byte) {
            operation->kind = LYNX__SPRITE_GRANT_WRITE;
            operation->value = video_data;
        } else {
            operation->kind = LYNX__SPRITE_GRANT_RMW;
            operation->old_value = old_value;
            operation->value = xor_video ? (uint8_t)(old_value ^ video_data) :
                (uint8_t)((old_value & (uint8_t)~video_mask) | video_data);
        }
    }
    if (collision_mask != 0u) {
        operation->collision_address = (uint16_t)(
            (uint32_t)lynx__sprite_suzy_word(suzy, 0x0Au) +
            (uint32_t)y * 80u + (uint32_t)x / 2u);
        operation->collision_mask = (uint8_t)(collision_mask |
                                                (count == 2u ? 0x80u : 0u));
        operation->collision_data = collision_data;
        operation->collision_detect = collision_detect ? 1u : 0u;
    }
    (void)packed_first_index;
    return true;
}

/* Host-side watch and UART output observations are deliberately separate
   from guest machine state. Snapshots and guest digests omit this object. */
typedef struct lynx__host_observation {
    uint32_t watch_armed;
    uint32_t watch_addr;
    uint32_t watch_len;
    lynx_watch_event watch_event;
    lynx_uart_tx_row uart_tx[LYNX_UART_TX_CAPACITY];
    uint32_t uart_tx_head;
    uint32_t uart_tx_count;
    /* Opt-in caller-owned trace ring. Only host observation; never digested. */
    lynx_trace_record *trace_buffer;
    uint32_t trace_capacity;
    uint32_t trace_head;
    uint32_t trace_queued;
    uint32_t trace_armed;
    uint64_t trace_total_written;
    uint64_t trace_total_drained;
    uint64_t trace_overwritten;
} lynx__host_observation;

/* One machine instance. The caller's buffer is the only mutable state.
   Init zero-fills the whole struct, so padding bytes are always zero. */
struct lynx_machine {
    uint32_t magic;
    lynx_config cfg;
    uint32_t feature_flags; /* immutable LYNX_MACHINE_* selections */
    uint8_t ram[LYNX_ADDRESS_SPACE];
    lynx__cpu cpu;
    uint8_t cost_model; /* LYNX__COST_*: prices every bus cycle; flat5 after power-on */
    uint32_t has_content, content_addr, content_len;
    uint32_t content_format, startup_tier, entry_addr, object_len;
    uint32_t shim_signature_profile; /* LYNX_SHIM_SIGNATURE_*; zero unless a shim load */
    uint8_t content_sha256[32]; /* SHA-256 of the accepted image bytes; zero before a load */
    uint8_t mapctl; /* provisional byte latch; all written bits are retained */
    uint8_t cpu_page_latch; /* zero invalid; page+1 for the latest eligible RAM access */
    uint8_t cpu_page_stream_open; /* VIDEO_POLICY2 mapped instruction fetch stream */
    uint8_t bus_hold; /* private deterministic grant gate; no public sleep claim */
    uint8_t wake_pending; /* pending IRQ requests wake independently of CPU I */
    uint64_t guest_ticks;       /* the only clock */
    uint64_t cpu_ready_at;      /* end of the currently priced cycle, not an ownership delay */
    lynx__timer_bank timer_bank;
    lynx__audio_state audio;
    lynx__video_state video;
    lynx__suzy_state suzy;
    lynx__sprite_state sprite;
    lynx__uart_state uart;
    lynx__cart_state cart;
    lynx__eeprom_state eeprom;
    uint8_t cart_image[LYNX__CART_IMAGE_MAX];
    uint8_t payload_sha256[32]; /* normalized-payload SHA-256; zero unless LNX */
    lynx__host_observation host_observation;
};

/* Applies the configured RAM power-on policy, puts the CPU in its declared
   power-on state, resets the cost model to flat5 and clears guest time and
   the content fields. Used by init and by load. */
void lynx__power_on(lynx_machine *m);

/* Test seam: select the cycle cost model of an initialised instance. An id
   this build does not define (or a NULL or uninitialised machine) is refused
   with LYNX_ERR_ARGUMENT and nothing is written. Reset and load return the
   model to flat5. */
lynx_status lynx__machine_set_cost_model(struct lynx_machine *m, uint32_t model);

/* Test seam: the price of one cart data access. A NULL or uninitialised
   machine, or ticks outside [1, UINT8_MAX], is refused with LYNX_ERR_ARGUMENT
   and nothing is written. Reset and load return the cost to
   LYNX__CART_COST_DEFAULT. */
lynx_status lynx__machine_set_cart_cost(struct lynx_machine *m, uint32_t ticks);

/* Private deterministic ownership seam. Values other than 0 or 1, NULL, and
   uninitialised instances are refused without changing the machine. */
lynx_status lynx__machine_set_bus_hold(struct lynx_machine *m, uint32_t hold);

void lynx__timer_init(lynx__timer_bank *bank);
bool lynx__timer_next(const lynx__timer_bank *bank, uint64_t now, uint64_t *tick);
uint8_t lynx__timer_apply(lynx__timer_bank *bank, uint64_t tick);
bool lynx__timer_audio_next(const lynx__audio_state *audio, uint64_t now, uint64_t *tick);
bool lynx__audio_ring_debt_valid(const lynx__audio_state *audio, uint64_t ticks);
bool lynx__audio_ring_state_valid(const lynx__audio_state *audio, uint64_t ticks);
lynx__work_status lynx__timer_audio_apply(lynx__timer_bank *bank,
                                           lynx__audio_state *audio, uint64_t tick,
                                           uint64_t current_tick,
                                           bool timer_due, bool audio_due,
                                           lynx__audio_event_sink *sink,
                                           uint8_t *borrow_mask);
lynx__work_status lynx__timer_audio_preview_borrows(lynx__timer_bank *bank,
                                                      lynx__audio_state *audio,
                                                      uint64_t tick,
                                                      uint64_t current_tick,
                                                      bool timer_due,
                                                      bool audio_due,
                                                      uint8_t *borrow_mask);
lynx__work_status lynx__timer_audio_write(lynx__timer_bank *bank,
                                           lynx__audio_state *audio, uint16_t addr,
                                           uint8_t value, uint64_t tick,
                                           lynx__audio_event_sink *sink);
void lynx__timer_mark_tick(lynx__timer_bank *bank, uint64_t tick);
void lynx__timer_audio_expire_status(lynx__timer_bank *bank, lynx__audio_state *audio);
bool lynx__timer_available(uint16_t addr);
uint8_t lynx__timer_peek(const lynx__timer_bank *bank, uint16_t addr);
bool lynx__timer_write(lynx__timer_bank *bank, uint16_t addr, uint8_t value);
void lynx__audio_init(lynx__audio_state *audio);
bool lynx__audio_next(const lynx__audio_state *audio, uint64_t now, uint64_t *tick);
size_t lynx__audio_apply(lynx__audio_state *audio, uint64_t tick,
                         lynx__audio_event_sink *sink);
bool lynx__audio_clock_root(lynx__audio_state *audio, uint8_t channel,
                            uint64_t tick, bool incoming_link,
                            lynx__audio_event_sink *sink, bool *borrowed_out);
bool lynx__audio_sample(const lynx__audio_state *audio, uint64_t tick,
                        lynx_pcm_frame *out);
bool lynx__audio_available(uint16_t addr);
uint8_t lynx__audio_peek(const lynx__audio_state *audio, uint16_t addr);
bool lynx__audio_write(lynx__audio_state *audio, uint16_t addr, uint8_t value,
                       uint64_t tick, lynx__audio_event_sink *sink);
void lynx__audio_mark_sample(lynx__audio_state *audio);
uint64_t lynx__audio_advance_sample_phase_before(lynx__audio_state *audio,
                                                 uint64_t before_tick);
bool lynx__machine_event_before(lynx__machine_event a, lynx__machine_event b);
void lynx__video_init(lynx__video_state *video, uint32_t timing_policy);
bool lynx__video_dispctl_valid(uint32_t timing_policy, uint8_t value);
bool lynx__timing_policy_video2_compatible(uint32_t timing_policy);
uint64_t lynx__video_policy2_active_offset(uint64_t line_period_ticks);
bool lynx__video_available(uint16_t addr);
uint8_t lynx__video_peek(const lynx__video_state *video, uint16_t addr);
bool lynx__video_write(lynx__video_state *video, uint16_t addr, uint8_t value);
bool lynx__video_next_dma(const lynx__video_state *video, uint64_t now, uint64_t *tick);
bool lynx__video_next_refresh(const lynx__video_state *video, uint64_t now, uint64_t *tick);
void lynx__video_dma_apply(lynx__video_state *video, const uint8_t *ram, uint64_t tick);
void lynx__video_refresh_apply(lynx__video_state *video, uint64_t tick);
bool lynx__video_timer_apply(lynx__video_state *video, uint8_t borrow_mask, uint64_t tick);
void lynx__suzy_init(lynx__suzy_state *suzy);
bool lynx__suzy_available(uint16_t addr);
uint8_t lynx__suzy_peek(const lynx__suzy_state *suzy, uint16_t addr);
bool lynx__suzy_write(lynx__suzy_state *suzy, uint16_t addr, uint8_t value, uint64_t tick);
bool lynx__suzy_math_write_blocked(const lynx__suzy_state *suzy, uint16_t addr);
bool lynx__suzy_next(const lynx__suzy_state *suzy, uint64_t now, uint64_t *tick);
void lynx__suzy_apply(lynx__suzy_state *suzy, uint64_t tick);
bool lynx__suzy_valid(const lynx__suzy_state *suzy, uint64_t ticks);
void lynx__suzy_snapshot_write(uint8_t out[LYNX__SUZY_SNAPSHOT_LEN],
                               const lynx__suzy_state *suzy);
void lynx__suzy_snapshot_read(lynx__suzy_state *suzy,
                              const uint8_t in[LYNX__SUZY_SNAPSHOT_LEN]);
void lynx__uart_snapshot_write(uint8_t out[LYNX__UART_SNAPSHOT_LEN],
                               const lynx__uart_state *uart);
bool lynx__uart_snapshot_read(lynx__uart_state *uart,
                              const uint8_t in[LYNX__UART_SNAPSHOT_LEN]);
bool lynx__uart_valid(const lynx__uart_state *uart, uint64_t ticks);
bool lynx__uart_available(const lynx_machine *m, uint16_t addr);
uint8_t lynx__uart_peek(const lynx_machine *m, uint16_t addr);
uint8_t lynx__uart_read(lynx_machine *m, uint16_t addr);
void lynx__uart_write(lynx_machine *m, uint16_t addr, uint8_t value);
void lynx__uart_apply_timer_borrows(lynx_machine *m, uint64_t tick,
                                    uint8_t borrow_mask);
void lynx__uart_ack_irq(lynx_machine *m, uint8_t mask);
uint8_t lynx__uart_irq_pending(const lynx_machine *m);
void lynx__uart_tick_advanced(lynx_machine *m, uint64_t tick);
bool lynx__uart_tx_completion_pending(const lynx_machine *m);
void lynx__uart_clear_tx_ring(lynx_machine *m);
/* Clears the cartridge device state and the instance-owned image region. The
   read/port functions arrive in Plans 13-02 and 13-03. */
void lynx__cart_reset(struct lynx_machine *m);

/* Mikey cartridge I/O. The registers are cart-backed: available only when a
   cartridge is present, independent of timing policy. A machine with no
   cartridge refuses them, so its latches cannot change and formats 8/9/10 have
   no cart latch state to lose. A peek is side-effect free; only
   lynx__cart_io_write latches or strobes. */
bool lynx__cart_io_available(const struct lynx_machine *m, uint16_t addr);
uint8_t lynx__cart_io_peek(const struct lynx_machine *m, uint16_t addr);
bool lynx__cart_io_write(struct lynx_machine *m, uint16_t addr, uint8_t value);

/* MAPCTL ROM/vector overlay. Available only when a cartridge is present; the
   bytes are the cartridge's own ROM, never the boot ROM. $FFF8 and $FFF9 are
   excluded because the decoder handles them first. */
bool lynx__cart_overlay_available(const struct lynx_machine *m, uint16_t addr);
bool lynx__cart_overlay_peek(const struct lynx_machine *m, uint16_t addr,
                             uint8_t *result);

/* Suzy-space cartridge data port. Availability requires a present cartridge.
   The composed address is block * block_size + (counter & (block_size - 1)).
   The peek is const and changes no cart field; only lynx__cart_access mutates.
   A granted read latches the composed byte and a granted write is blind; both
   arm a release at the cycle's trailing tick, and the write arms the 12-tick
   no-Suzy hold. lynx__cart_event applies the pending release and hold expiry;
   lynx__cart_hold_until reports the pending hold, or 0 when none is pending. */
bool lynx__cart_data_available(const struct lynx_machine *m, uint16_t addr);
bool lynx__cart_peek(const struct lynx_machine *m, uint16_t addr, uint8_t *result);
bool lynx__cart_access(struct lynx_machine *m, uint16_t addr, uint8_t data,
                       bool write, uint64_t end_tick, uint8_t *result);
void lynx__cart_event(struct lynx_machine *m, uint64_t tick);
uint64_t lynx__cart_hold_until(const struct lynx_machine *m);

/* Cartridge-port serial EEPROM. lynx__eeprom_pins is the pin-edge entry point:
   every cart-counter mutation, SYSCTL1 counter reset and IODAT write hands the
   new CS/CLK/DI levels and the current guest tick to the device. A no-device
   machine (config 0) ignores them. lynx__eeprom_iodat_peek merges the device
   output into IODAT bit 4 without mutating any state. The configure call resets
   the device and adopts the accepted selector; the loader calls it only on the
   success path, after power-on. */
void lynx__eeprom_reset(struct lynx_machine *m);
void lynx__eeprom_configure(struct lynx_machine *m, uint8_t config);
void lynx__eeprom_pins(struct lynx_machine *m, uint8_t cs, uint8_t clk,
                       uint8_t di, uint64_t tick);
uint8_t lynx__eeprom_iodat_peek(const struct lynx_machine *m);
void lynx__eeprom_key(const struct lynx_machine *m, uint8_t out[32]);
bool lynx__eeprom_config_valid(uint8_t config);
uint32_t lynx__eeprom_data_size(uint8_t config);
uint8_t lynx__eeprom_addr_bits(uint8_t config);
uint8_t lynx__eeprom_data_bits(uint8_t config);

/* Format-11 EEPROM region codec. The writer fills the 2,176-byte region from
   the device state (all zero when config is 0). The reader zeroes the
   candidate, decodes the data and the 64-byte state record, and validates every
   field against the accepted config and the restored cart record; on any
   violation it leaves the candidate unchanged and returns false. */
void lynx__eeprom_snapshot_write(uint8_t out[LYNX__SNAPSHOT_EEPROM_LEN],
                                 const struct lynx_machine *m);
bool lynx__eeprom_snapshot_read(struct lynx__eeprom_state *state,
                                const uint8_t in[LYNX__SNAPSHOT_EEPROM_LEN],
                                uint8_t config,
                                const struct lynx__cart_state *cart,
                                uint64_t ticks);

/* Canonical format-11 cart record codec. The record carries guest cart state
   only: the composed read address, never a cartridge image byte, and restore
   recomputes the latched read_data from the loaded image.
   lynx__cart_snapshot_write emits the 128-byte wire record;
   lynx__cart_snapshot_read decodes it into a candidate and validates every
   field, and lynx__cart_valid applies the same field rules to an in-memory
   state. On any violation the read leaves the candidate unchanged. */
void lynx__cart_snapshot_write(uint8_t out[LYNX__SNAPSHOT_CART_RECORD_LEN],
                               const struct lynx_machine *m);
bool lynx__cart_snapshot_read(struct lynx__cart_state *cart,
                              const uint8_t in[LYNX__SNAPSHOT_CART_RECORD_LEN],
                              uint64_t ticks, uint64_t cpu_ready_at,
                              uint8_t cost_ticks);
bool lynx__cart_valid(const struct lynx__cart_state *cart, uint64_t ticks,
                      uint64_t cpu_ready_at, uint8_t cost_ticks);
void lynx__video_copy_frame(const lynx__video_state *video, const lynx_frame_buffers *buffers);
void lynx__video_discard_frame(lynx__video_state *video, uint64_t next_start_tick);
lynx_status lynx__input_set(lynx__video_state *video, uint32_t mask);
bool lynx__input_available(uint16_t addr);
uint8_t lynx__input_peek(const lynx__video_state *video, uint16_t addr);
bool lynx__input_write(lynx__video_state *video, uint16_t addr, uint8_t value);

#endif /* LYNX_INTERNAL_H */
