/* Lynxplosion public C API.

   One machine instance lives in memory the caller provides. The core never
   allocates, reads a clock, touches a file or starts a thread. Every function
   that can refuse input checks all of it first and leaves the machine
   byte-identical when it refuses.

   The machine runs a cycle-stepped 65C02-class CPU. It is real code but
   unqualified for the Lynx: its instruction sets and cycle counts come from
   other vendors' datasheets, a hardware-informed test and software-model
   vectors, and every cycle costs a PLACEHOLDER five master ticks. No profile
   is a baseline. Normal content starts from a strict BLL tier-A direct load.
   CPU accesses use MAPCTL's four overlays; mapped device, ROM, vector and
   MAPCTL-read routes without an implemented target stop as unavailable. */
#ifndef LYNXPLOSION_H
#define LYNXPLOSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status of every call that can fail. LYNX_OK is zero. */
typedef uint32_t lynx_status;
enum {
    LYNX_OK = 0,
    LYNX_ERR_ARGUMENT = 1,          /* NULL pointer, zero length or an invalid field */
    LYNX_ERR_SIZE = 2,              /* buffer smaller than lynx_machine_size() */
    LYNX_ERR_ALIGNMENT = 3,         /* buffer not aligned to lynx_machine_align() */
    LYNX_ERR_RANGE = 4,             /* register id or address range out of bounds */
    LYNX_ERR_STATE = 5,             /* machine state refuses the requested operation */
    LYNX_ERR_SNAPSHOT_INVALID = 6,  /* malformed, truncated or corrupted snapshot */
    LYNX_ERR_SNAPSHOT_VERSION = 7,  /* snapshot format version not supported */
    LYNX_ERR_SNAPSHOT_MISMATCH = 8, /* snapshot from another build, config or content */
    LYNX_ERR_CAPACITY = 9,          /* output buffer smaller than the snapshot */
    LYNX_ERR_UNAVAILABLE = 10,      /* requested mapped observation is unavailable */
    LYNX_ERR_LNX_MAGIC = 11,        /* .lnx magic is not "LYNX" */
    LYNX_ERR_LNX_VERSION = 12,      /* .lnx header version word is not 1 */
    LYNX_ERR_LNX_PAGE = 13,         /* .lnx block size is not 512, 1024 or 2048 */
    LYNX_ERR_LNX_SIZE = 14,         /* .lnx header or data length is out of bounds */
    LYNX_ERR_LNX_NO_ENTRY = 15,     /* the cart reset vector is zero; a pinned-cc65 image needs lynx_load_lnx_shim */
    LYNX_ERR_LNX_STAGE1 = 16,       /* the 52-byte stage-1 signature does not match */
    LYNX_ERR_LNX_WINDOW = 17,       /* the shim ROM window is not free */
    LYNX_ERR_LNX_1MB = 18,          /* the declared (page0 + page1) * 256 exceeds 512 KiB */
    LYNX_ERR_LNX_EEPROM = 19,       /* the .lnx byte-60 EEPROM selector is refused */
    LYNX_ERR_SAVE_KEY = 20          /* the caller key does not match the loaded content */
};

/* Why an advance returned. Frame and A/V calls can stop at FRAME. WATCH
   reports a completed matching CPU write. OUTPUT is bounded caller-span
   back-pressure; UNAVAILABLE leaves the pending CPU request uncompleted, for
   an unimplemented target or the terminal Suzy math headroom case described
   at lynx_advance. A busy Suzy math write is not a stop reason: it waits. */
typedef uint32_t lynx_stop_reason;
enum {
    LYNX_STOP_BUDGET = 0,   /* the half-open tick budget was used up */
    LYNX_STOP_FRAME = 1,    /* a timer-generated video frame completed */
    LYNX_STOP_WATCH = 2,    /* a matching CPU write completed */
    LYNX_STOP_HALT = 3,     /* reserved */
    LYNX_STOP_UNDEFINED = 4, /* profile NONE reached an opcode the Lynx profiles disagree on */
    LYNX_STOP_UNAVAILABLE = 5, /* the pending CPU bus route has no implemented target, or is a Suzy math command that cannot complete before the guest-time limit */
    LYNX_STOP_OUTPUT = 6 /* an A/V span or UART TX ring cannot accept the next complete record */
};

/* Hardware profile, fixed per instance at init. Ids are append-only and are
   never renumbered. NONE (the default) runs only what the LYNX1 and LYNX2
   instruction tables agree on and stops with LYNX_STOP_UNDEFINED before any
   other opcode. LYNX1 follows the 65SC02 instruction set ($x7/$xF are NOPs),
   LYNX2 the Rockwell R65C02 set (adds RMB, SMB, BBR, BBS). Neither is a
   baseline (owner decision O1 is open). */
enum { LYNX_PROFILE_NONE = 0, LYNX_PROFILE_LYNX1 = 1, LYNX_PROFILE_LYNX2 = 2 };

/* How RAM is filled at power-on and at reset. ZERO fills every byte with
   0x00 and is the default everywhere. SPLITMIX64 fills RAM from the
   SplitMix64 generator (public domain) started at ram_seed: eight bytes per
   output, least significant byte first, from address 0. */
enum { LYNX_RAM_POLICY_ZERO = 0, LYNX_RAM_POLICY_SPLITMIX64 = 1 };

/* The default legacy policy preserves flat five-tick CPU timing and performs
   no video or refresh grants. VIDEO_POLICY1 enables the bounded, unverified
   single-byte video grants. VIDEO_POLICY2 selects grouped video DMA and the
   wider CPU instruction-byte stream described by the frame API. SUZY1 keeps
   those video behaviors and adds a resumable, unverified sprite bus policy. */
enum {
    LYNX_TIMING_POLICY_LEGACY_FLAT5 = 0,
    LYNX_TIMING_POLICY_VIDEO_POLICY1 = 1,
    LYNX_TIMING_POLICY_VIDEO_POLICY2 = 2,
    LYNX_TIMING_POLICY_SUZY1 = 3
};

/* Register ids for lynx_read_register. P reads with bits 4 and 5 set.
   CPU_STATE packs the CPU's position inside an instruction:
     bits 0-7   interrupt and sequence latches
     bits 8-15  index of the pending cycle inside the instruction (0 at a boundary)
     bits 16-23 opcode of the instruction in progress (0 at a boundary)
     bits 24-31 remaining ticks in the currently priced bus cycle (ownership
       hold contributes no extra ticks, and a Suzy math write held until
       completion contributes none either: during the wait only what remains
       of the cycle before the held write is reported, then 0 until the held
       write is granted)
   CPU_LATCH packs the CPU's working values:
     bits 0-15  effective-address latch
     bits 16-23 temporary data latch
     bits 24-31 cycle cost model id (0 is the PLACEHOLDER flat model)
   MAPCTL reports the instance-owned byte written by guest code; it is host
   latch observation, not guest readback. Together the nine registers expose
   every non-RAM machine field a snapshot holds except guest time
   (lynx_guest_ticks). */
enum {
    LYNX_REG_PC = 0,
    LYNX_REG_A = 1,
    LYNX_REG_X = 2,
    LYNX_REG_Y = 3,
    LYNX_REG_S = 4,
    LYNX_REG_P = 5,
    LYNX_REG_CPU_STATE = 6,
    LYNX_REG_CPU_LATCH = 7,
    LYNX_REG_MAPCTL = 8,
    LYNX_REG_COUNT = 9
};

/* Size of the guest address space in bytes. */
#define LYNX_ADDRESS_SPACE 0x10000u

typedef struct lynx_config {
    uint32_t struct_size; /* must equal sizeof(lynx_config) */
    uint32_t profile;     /* LYNX_PROFILE_*; fixed for the life of the instance */
    uint32_t ram_policy;  /* LYNX_RAM_POLICY_* */
    uint32_t reserved;    /* must be zero */
    uint64_t ram_seed;    /* SplitMix64 start state; unused by the ZERO policy */
    uint32_t timing_policy; /* LYNX_TIMING_POLICY_*; immutable and in identity */
} lynx_config;

/* Optional machine features. Options are a separate exact-size input so the
   legacy lynx_config layout and its reserved/padding bytes never select a
   feature. Zero flags preserve the legacy machine behavior. */
typedef struct lynx_machine_options {
    uint32_t struct_size; /* must equal sizeof(lynx_machine_options) */
    uint32_t flags;       /* LYNX_MACHINE_* */
} lynx_machine_options;
enum { LYNX_MACHINE_UART = 1u << 0 };

/* Fills cfg with the defaults: profile NONE, RAM policy ZERO (fixed 0x00),
   seed 0, and LYNX_TIMING_POLICY_LEGACY_FLAT5. A NULL cfg is ignored. */
void lynx_config_default(lynx_config *cfg);

/* The stable name of a profile id ("none", "lynx1", "lynx2"), or NULL for an
   id this build does not define. The string is static; never free it. */
const char *lynx_profile_name(uint32_t profile);

/* Opaque machine instance. */
typedef struct lynx_machine lynx_machine;

/* Completed TX observations are held in a fixed host-owned FIFO. Draining
   them never advances guest time and never changes the guest digest. */
#define LYNX_UART_TX_CAPACITY 64u
enum {
    LYNX_UART_TX_FLAG_NINTH = 1u << 0,
    LYNX_UART_TX_FLAG_BREAK = 1u << 1
};
typedef struct lynx_uart_tx_row {
    uint64_t tick;
    uint8_t byte;
    uint8_t flags; /* LYNX_UART_TX_FLAG_NINTH or LYNX_UART_TX_FLAG_BREAK */
    uint8_t reserved[6]; /* always zero */
} lynx_uart_tx_row;

/* Host-owned receive timeline rows are applied at their exact guest_tick.
   The caller keeps the timeline and its cursor. No row buffer is retained. */
#define LYNX_UART_RX_TIMELINE_CAPACITY 64u
enum {
    LYNX_UART_RX_FLAG_NINTH = 1u << 0,
    LYNX_UART_RX_FLAG_FRAMING = 1u << 1,
    LYNX_UART_RX_FLAG_BREAK = 1u << 2
};
typedef struct lynx_uart_rx_row {
    uint64_t guest_tick;
    uint8_t byte;
    uint8_t flags; /* NINTH, FRAMING, and/or BREAK */
    uint8_t reserved[6]; /* must be zero */
} lynx_uart_rx_row;

/* Size and alignment of the memory lynx_machine_init needs. Both are
   constant for a given build. */
size_t lynx_machine_size(void);
size_t lynx_machine_align(void);

/* Builds a machine in place in mem, which must hold at least
   lynx_machine_size() bytes and be aligned to lynx_machine_align(). On
   success *out points at the machine (the same address as mem). A refusal
   returns a status and writes nothing to mem or *out; an unknown profile id
   is refused with LYNX_ERR_ARGUMENT. The config is copied: changing *cfg
   afterwards has no effect. Instances share no mutable state. */
lynx_status lynx_machine_init(void *mem, size_t size, const lynx_config *cfg,
                              lynx_machine **out);

/* Extended initializer with explicit additive machine features. options must
   be non-NULL, exact-size and contain only supported flags. Configuration
   fields retain the same validation and meaning as lynx_machine_init. Every
   refusal leaves mem and *out unchanged. */
lynx_status lynx_machine_init_ex(void *mem, size_t size, const lynx_config *cfg,
                                 const lynx_machine_options *options,
                                 lynx_machine **out);

/* Drain the available TX observation prefix in FIFO order. count is required
   and receives the number of rows copied. A zero capacity with out == NULL is
   valid and copies no rows. The full requested output span and count must be
   disjoint from each other and the machine; wrapped/overlapping spans are
   refused atomically. A disabled UART returns UNAVAILABLE. Draining is host
   observation only, is not snapshotted or digested, and should be done before
   saving a snapshot when the caller needs to retain already completed rows. */
lynx_status lynx_uart_drain_tx(lynx_machine *m, lynx_uart_tx_row *out,
                               size_t capacity, size_t *count);

/* Validate up to LYNX_UART_RX_TIMELINE_CAPACITY future/current host rows.
   Rows must be strictly increasing and carry only supported flags. An empty
   schedule is valid. The input span must be disjoint from the machine. */
lynx_status lynx_uart_validate_rx_timeline(const lynx_machine *m,
                                           const lynx_uart_rx_row *rows,
                                           size_t count);

/* Apply one row at the current guest tick. The caller advances to the row tick
   with the half-open scheduler, validates its schedule, injects once and then
   resumes from its cursor. Active receive frames and a second row at the same
   current tick are refused with LYNX_ERR_STATE. */
lynx_status lynx_uart_inject_rx(lynx_machine *m, const lynx_uart_rx_row *row);

/* Marks the machine unusable. A NULL or already deinitialised machine is
   ignored. The caller still owns the memory. */
void lynx_machine_deinit(lynx_machine *m);

/* Returns the machine to the declared power-on state: RAM filled by the
   configured policy and seed, the CPU at its declared power-on values (A, X,
   Y zero, S 0xFD, P 0x34; unverified for the Lynx), guest time zero, no
   content loaded. The profile is kept. The result is byte-identical to a
   fresh lynx_machine_init with the same config. The host reloads content
   after a reset. A NULL or
   deinitialised machine returns a status and changes nothing. This is a
   Phase 1 choice: reset clears loaded content, and a later phase may add a
   startup-state reset beside it. */
lynx_status lynx_reset(lynx_machine *m);

/* Content format and startup strategy recorded in lynx_identity. Value 1 is
   reserved for the private CPU-vector test lane and is not publicly loadable.
   LYNX_CONTENT_LNX is a strict .lnx cartridge image. Startup tier 3 is the
   project-authored shim, labelled exactly shim and cc65-stage1-substitute; it
   is a signature-based stage-1 substitute, never a boot-ROM boot. */
enum {
    LYNX_CONTENT_NONE = 0,
    LYNX_CONTENT_BS93 = 2,
    LYNX_CONTENT_LNX = 3
};
enum {
    LYNX_STARTUP_NONE = 0,
    LYNX_STARTUP_A = 1,
    LYNX_STARTUP_CART = 2,
    LYNX_STARTUP_SHIM = 3
};

/* The stage-1 signature profile matched by lynx_load_lnx_shim. The value is
   reported in lynx_identity.shim_signature_profile and is zero unless a shim
   load matched a named entry. The ids are append-only and never renumbered. */
enum {
    LYNX_SHIM_SIGNATURE_NONE = 0,
    LYNX_SHIM_SIGNATURE_PINNED = 1,
    LYNX_SHIM_SIGNATURE_CC65_V219 = 2
};

/* Load a complete BS93/BLL tier-A object. The strict accepted subset has a
   10-byte header: 80 08, big-endian load address, big-endian total object
   length including the header, and BS93. The payload must be non-empty, its
   declared and supplied lengths must match exactly, and its address range
   must fit in 64 KiB. The CPU starts at the payload address after the declared
   power-on state is applied. The core hashes the complete object and copies
   only its payload into owned RAM. Every refusal leaves the full instance
   byte-identical. */
lynx_status lynx_load_bll(lynx_machine *m, const uint8_t *bytes, size_t len);

/* Load a strict .lnx cartridge image. The accepted subset is the pinned-cc65
   container: a 64-byte header whose magic is "LYNX", whose header version word
   is 1, whose bank0 block size is 512, 1024 or 2048 bytes and whose bank1
   block size is zero or one of those values. The declared bank0 capacity is
   page0 * 256 and the declared bank1 capacity is page1 * 256; a page1 of zero
   means bank 1 is absent. The data length is len - 64 and must not exceed
   capacity0 + capacity1; the complete image must not exceed 64 + 512 KiB. A
   nonzero page1 accepts bank-1 data, whose base is capacity0 (bank 0 must be
   fully populated before bank-1 bytes follow). The core copies the accepted
   data bytes into instance-owned storage and never retains the caller pointer,
   so the caller may free its buffer immediately. The normalized-payload
   SHA-256 covers the canonical LNX1 descriptor (tag, declared bank0 capacity,
   actual bank0 data length, actual bank1 data length, then the bank0 data
   bytes followed by the bank1 data bytes); content_sha256 covers the complete
   image. The CPU starts at the cart reset vector fetched from the top of bank
   0 (capacity0 - 4 / capacity0 - 3), so a banked image still boots. A zero
   vector is refused with LYNX_ERR_LNX_NO_ENTRY and starts no CPU, because the
   pinned cc65 .lnx supplies no reset vector; a pinned-cc65 image is loaded
   through lynx_load_lnx_shim, declared below. Refusals are distinct: a NULL,
   zero-length or aliasing argument is LYNX_ERR_ARGUMENT, an uninitialised
   instance is LYNX_ERR_STATE, an image over 64 + 512 KiB is LYNX_ERR_RANGE,
   the header and length failures use LYNX_ERR_LNX_MAGIC, LYNX_ERR_LNX_VERSION,
   LYNX_ERR_LNX_PAGE and LYNX_ERR_LNX_SIZE, a declared total over 512 KiB is
   LYNX_ERR_LNX_1MB, and a zero cart reset vector is LYNX_ERR_LNX_NO_ENTRY.
   Every refusal leaves the full instance byte-identical. */
lynx_status lynx_load_lnx(lynx_machine *m, const uint8_t *bytes, size_t len);

/* Load a strict .lnx image through the project-authored shim. The accepted
   container is the same subset as lynx_load_lnx, including the bank split and
   the LYNX_ERR_LNX_1MB declared-total refusal. The image must also be a named
   cc65 image whose first 52 data bytes equal one of the accepted stage-1
   signatures in full: the pinned cc65 signature or the cc65 V2.19 signature.
   The top 512 bytes of bank 0 (capacity0 - 512 through
   capacity0) must be free: any supplied image byte there that is nonzero is
   refused, because the shim is installed there. The core validates the
   signature and the window with side-effect-free reads of the caller bytes,
   then hashes, powers on, copies the data, installs the 512-byte shim into the
   top of bank 0, and starts the CPU at 0xFE00.

   The guest shim consumes exactly 52 RCART0 reads, tracks a match bit per named
   signature in one pass, copies the documented 50 plaintext bytes to $0200,
   leaves the cart offset counter at 52, writes the reached marker $53 to $8000
   and jumps to $0200. On a guest mismatch (no signature matches in full) it
   writes $E1 to $8000 and spins. It is a signature-based substitute, not a
   decrypt and not a boot-ROM boot. startup_tier is LYNX_STARTUP_SHIM,
   entry_addr is 0xFE00 and shim_signature_profile names the matched entry.
   Refusals are LYNX_ERR_LNX_STAGE1 for a missing, truncated, mixed or unknown
   signature and LYNX_ERR_LNX_WINDOW for an occupied shim window, plus the same
   argument, state, range, magic, version, page and size refusals as
   lynx_load_lnx. Every refusal leaves the full instance byte-identical. */
lynx_status lynx_load_lnx_shim(lynx_machine *m, const uint8_t *bytes, size_t len);

/* Host-owned cartridge-port serial EEPROM saves. The device is selected by
   `.lnx` byte 60 at load: 0 means no EEPROM, 1/3/5 select 93C46/66/86 in the
   16-bit organization and 0x81/0x83/0x85 select the same devices in the 8-bit
   organization; every other value is refused with LYNX_ERR_LNX_EEPROM before
   hashing and power-on. The core owns a 2,048-byte working array and both save
   directions copy: no caller pointer is retained and no file is opened.

   len is exactly 128, 512 or 2048 for 93C46, 93C66 and 93C86. A length that is
   not the selected device's size is LYNX_ERR_ARGUMENT; a NULL pointer or an
   output/input span that overlaps the instance is LYNX_ERR_ARGUMENT; an
   uninitialised machine is LYNX_ERR_STATE; a machine with no EEPROM device is
   LYNX_ERR_UNAVAILABLE; a key that does not match the loaded content is
   LYNX_ERR_SAVE_KEY. lynx_eeprom_load is accepted only while the device is
   idle (not busy and not mid-command) and zero-fills the working array before
   copying; a refused load changes nothing. lynx_eeprom_save is allowed while
   busy and never changes the device.

   The key is SHA-256("lynxplosion.save-key.v1" || payload_sha256 || config),
   where payload_sha256 is the normalized-payload digest and config is the
   accepted byte-60 selector. It is one-way once released: a save written under
   one key is never returned under another, and a cosmetic header edit (name or
   manufacturer) keeps the key while a byte-60 change alters it. */
lynx_status lynx_eeprom_key(const lynx_machine *m, uint8_t out[32]);
lynx_status lynx_eeprom_load(lynx_machine *m, const uint8_t key[32],
                             const uint8_t *bytes, size_t len);
lynx_status lynx_eeprom_save(const lynx_machine *m, const uint8_t key[32],
                             uint8_t *out, size_t len);

/* Runs the machine for at most budget master ticks (16 MHz). *consumed is the
   number of ticks actually used and never exceeds budget. *stop says why the
   call returned. Needs loaded content.

   Budgets are half-open intervals of guest time: advancing to T = start +
   budget performs every bus cycle that can start before T. A cycle that
   starts before T is performed even if its duration extends past T; the next
   call resumes when it ends. A cycle due exactly at T is not started.
   *consumed equals budget unless the run stops with LYNX_STOP_UNDEFINED or
   the guest-time limit is reached, so a BUDGET stop may fall in the middle
   of an instruction; the registers then show the state after the last
   performed cycle (PC is the next byte to fetch, not the instruction start).
   Splitting a run into any sequence of budgets gives the same state at the
   same guest time. A budget of 0 changes nothing.

   Under profile NONE the run stops with LYNX_STOP_UNDEFINED at an instruction
   boundary whose opcode the Lynx profiles define differently, once the
   previous cycle has ended, without fetching it: nothing further is consumed
   or changed, and a repeated call stops at the same place with *consumed 0.

   A public BLL machine stops with LYNX_STOP_UNAVAILABLE when a due CPU request
   maps to an unimplemented Suzy/Mikey target, absent ROM/vector content, or a
   MAPCTL read. Only writes to the MAPCTL latch are implemented there. The
   unavailable request is not completed: its CPU request and backing bytes are
   preserved at the grant. *consumed includes prior completed cycles in the
   call; a repeated non-zero-budget call at the same request returns
   LYNX_OK/LYNX_STOP_UNAVAILABLE with *consumed 0. This stop takes precedence
   over LYNX_STOP_UNDEFINED for an unavailable opcode fetch. It is a project
   limitation, not a claim about physical readback or bus electrical values.

   A CPU write to a Suzy math backing register, or a repeat multiply or divide
   command, while a Suzy math operation is busy is not an unavailable target.
   The math write wait holds that one bus cycle until the operation's
   completion tick while other guest time continues (timers, audio, video and
   interrupt assertion), then performs the write in program order against the
   idle device. It is an unverified software scheduling policy, not a hardware
   claim, and adds no stop reason, snapshot state or digest change; see
   docs/suzy-math.md. While guest time is below the limit described below, a
   repeated call across a held write makes progress. The wait adds no
   remaining ticks to LYNX_REG_CPU_STATE, which reports only what is left of
   the cycle before the held write until that cycle ends, then 0 for the rest
   of the wait. An interrupt asserted during the wait is taken after the held
   store, so its latency is stretched by up to the remaining operation time (at
   most 400 ticks).

   One math case is terminal. A multiply or divide command write, including a
   held repeat command performed at the old deadline, whose new operation
   could not complete within the guest-time limit is not performed:
   lynx_advance returns LYNX_OK with LYNX_STOP_UNAVAILABLE and keeps the
   request, and every repeated call returns LYNX_STOP_UNAVAILABLE with
   *consumed 0, so this case makes no progress. It happens while guest time is
   still below the limit, which makes it different from the LYNX_STOP_BUDGET
   return with *consumed 0 that the next paragraph describes at the limit
   itself, and a host loop must treat either return as the end of usable guest
   time. No other math state can stop a run: an active operation whose
   completion tick has already passed is refused by snapshot restore and
   cannot arise through the API.

   Guest time never wraps: no cycle is started whose end could come within
   65,536 ticks of the 64-bit limit (guest time never exceeds UINT64_MAX -
   65,536). At that limit lynx_advance is not an error and has no stop reason
   of its own: it returns LYNX_OK with LYNX_STOP_BUDGET and a *consumed below
   budget, and *consumed is 0 once the limit is reached. A host loop that
   subtracts *consumed from a remaining budget must therefore treat a
   LYNX_STOP_BUDGET return with *consumed 0 and a non-zero budget as the end
   of guest time, not as progress to retry. */
lynx_status lynx_advance(lynx_machine *m, uint64_t budget, uint64_t *consumed,
                         lynx_stop_reason *stop);

/* Logical pressed levels. A/B and Option 1/2 are independent bits; unknown
   bits are refused. A and B map to JOYSTICK bits 0 and 1, Option 1 and 2 to
   bits 3 and 2, and Pause to SWITCHES bit 0. Direction pairs swap when
   SPRSYS.Lefthand is set. These are deterministic project mappings; physical
   polarity and controller discovery are outside the core. */
enum {
    LYNX_INPUT_UP = 1u << 0, LYNX_INPUT_DOWN = 1u << 1,
    LYNX_INPUT_LEFT = 1u << 2, LYNX_INPUT_RIGHT = 1u << 3,
    LYNX_INPUT_A = 1u << 4, LYNX_INPUT_B = 1u << 5,
    LYNX_INPUT_OPTION1 = 1u << 6, LYNX_INPUT_OPTION2 = 1u << 7,
    LYNX_INPUT_PAUSE = 1u << 8, LYNX_INPUT_MASK = 0x1ffu
};

/* Replaces all nine logical input levels at the current guest tick. A valid
   initialized instance needs no loaded content. Unknown bits return
   LYNX_ERR_ARGUMENT; NULL returns LYNX_ERR_ARGUMENT; a deinitialized machine
   returns LYNX_ERR_STATE. A refusal changes neither machine nor guest time.
   Successful reset/load clears the levels to released. */
lynx_status lynx_set_input(lynx_machine *m, uint32_t pressed_mask);

enum {
    LYNX_FRAME_WIDTH = 160,
    LYNX_FRAME_ROW_BYTES = 80,
    LYNX_FRAME_MAX_ROWS = 102,
    LYNX_FRAME_PENS_CAPACITY = 8160,
    LYNX_FRAME_PALETTE_CAPACITY = 3264,
    LYNX_FRAME_LINE_TICKS_CAPACITY = 102,
    LYNX_FRAME_PARTIAL = 1u /* at least one captured row ended before 80 bytes */
};

typedef struct lynx_frame_buffers {
    uint32_t struct_size;
    uint32_t reserved;
    uint8_t *pens;
    size_t pens_capacity;
    uint8_t *palettes;
    size_t palettes_capacity;
    uint64_t *line_ticks;
    size_t line_ticks_capacity;
} lynx_frame_buffers;

typedef struct lynx_frame_result {
    uint32_t struct_size;
    lynx_stop_reason stop;
    uint64_t ticks_consumed;
    uint64_t frame_start_tick;
    uint64_t frame_end_tick;
    uint64_t sequence;
    uint32_t row_count;
    uint32_t flags;
} lynx_frame_result;

/* Advances until one Timer 2 frame event or the half-open budget ends.
   Select VIDEO_POLICY1 or VIDEO_POLICY2. Legacy flat5 returns
   LYNX_ERR_UNAVAILABLE and preserves the instance and outputs. Timer work
   precedes video DMA, refresh and CPU grants. VIDEO_POLICY1 grants a byte
   for five guest ticks. VIDEO_POLICY2 grants an eight-byte group for 40
   guest ticks. Both use the 256-tick refresh schedule with five-tick grants.
   CPU cycle pricing and bus ownership are separate software policies.

   Both descriptors must have exact struct_size values; buffers.reserved must
   be zero. All three buffers are required with capacities of at least the
   declared maxima, line_ticks must meet uint64_t alignment, and the descriptor,
   result, buffers and machine must have pairwise disjoint address ranges. The
   full declared capacities are checked for wrap and overlap before progress.
   Any invalid span/alignment/capacity or API error leaves the machine,
   result and buffers unchanged. The call retains no caller pointer.

   On LYNX_OK, result reports FRAME, BUDGET or the same CPU stop as
   lynx_advance. FRAME copies all fixed-capacity arrays exactly once; a
   non-FRAME stop leaves the three data buffers untouched. A first zero-row
   synchronization frame is returned as FRAME with sequence 0 and is not a
   renderable image. Later frame sequences increase from 1. frame_start_tick
   names the preceding Timer 2 boundary, frame_end_tick the completing
   boundary. row_count is 0..102; partial rows are included and flagged with
   LYNX_FRAME_PARTIAL. Unused capture bytes are zero.

   Pens are raw 4-bit register indices, two per 80-byte row, high nibble first
   in display order; rows are 160 pixels wide, without host rotation. Per-row
   palettes are 32 raw bytes in GREEN0..GREEN15 then BLUERED0..BLUERED15 order;
   line_ticks has one guest line-start tick per row. Palette sampling at a row
   boundary is project policy and does not establish intra-line color
   accuracy. PBKUP is retained as a guest register latch; this slice does not
   transform raw output on the host. Calls on one instance must be
   caller-serialized; independent instances share no mutable state. */
lynx_status lynx_advance_frame(lynx_machine *m, uint64_t budget,
                              const lynx_frame_buffers *buffers,
                              lynx_frame_result *result);

enum {
    LYNX_AUDIO_POLICY_DIGITAL_1 = 1,
    LYNX_AUDIO_CHANNELS = 4,
    LYNX_AUDIO_RATE_NUM = 40000,
    LYNX_AUDIO_RATE_DEN = 1,
    LYNX_AUDIO_PCM_CHANNELS = 2,
    LYNX_AUDIO_PCM_BITS = 16,
    /* The sample lattice produces at most one complete stereo frame at a
       guest tick; even a zero-budget capture must provide one slot. */
    LYNX_AV_MIN_PCM_CAPACITY = 1,
    /* Four ordinary channel roots, up to eight bounded ring visits, and one
       CPU register write/strobe may emit events at one guest tick. */
    LYNX_AV_MIN_EVENT_CAPACITY = 13
};

enum {
    LYNX_AUDIO_EVENT_WRITE = 1,
    LYNX_AUDIO_EVENT_CLOCK = 2
};

typedef struct lynx_audio_event {
    uint64_t tick;
    uint32_t sequence;
    uint8_t channel;
    uint8_t cause;
    int8_t before_output;
    int8_t after_output;
} lynx_audio_event;

typedef struct lynx_pcm_frame {
    int16_t left;
    int16_t right;
} lynx_pcm_frame;

typedef struct lynx_av_buffers {
    uint32_t struct_size;
    uint32_t reserved;
    lynx_frame_buffers frame;
    lynx_pcm_frame *pcm;
    size_t pcm_capacity;
    lynx_audio_event *events;
    size_t event_capacity;
} lynx_av_buffers;

typedef struct lynx_av_result {
    uint32_t struct_size;
    lynx_stop_reason stop;
    uint64_t ticks_consumed;
    uint64_t frame_start_tick;
    uint64_t frame_end_tick;
    uint64_t frame_sequence;
    uint32_t row_count;
    uint32_t frame_flags;
    uint64_t first_sample_ordinal;
    uint64_t next_sample_ordinal;
    uint32_t pcm_count;
    uint32_t event_count;
} lynx_av_result;

/* Advances on the shared guest clock and returns at most one completed raw
   frame plus fixed-rate PCM and ordered channel events in caller-owned spans.
   Select VIDEO_POLICY1 or VIDEO_POLICY2. The digital software audio
   lattice samples ordinal 0 at tick 400 and then every 400 ticks, for
   40,000/1 frames per second. Timer/audio/video/refresh device work precedes sampling, which
   precedes the CPU grant; work at the half-open target remains pending.

   Both descriptors require exact sizes and zero reserved fields. All frame,
   PCM and event pointers are required: this API has no disabled-capture mode,
   so NULL never means to drop an observation. The declared capacities are
   checked for arithmetic wrap, alignment where required, and pairwise overlap
   across the full spans with the descriptors, result and machine before
   progress. Frame capacities meet the fixed maxima. PCM capacity is at least
   LYNX_AV_MIN_PCM_CAPACITY; event capacity is at least
   LYNX_AV_MIN_EVENT_CAPACITY entries, the bounded device/link/sample event
   envelope. A device/link/sample tick is reserved before any work at that
   tick; if it cannot fit, OUTPUT stops at the preceding committed frontier.
   A later CPU-triggered register write is a separate ordered group and is
   reserved before the write. OUTPUT is a valid partial-progress stop and
   resumes at the exact pending record. Validation errors, including a
   capacity below either minimum, leave the machine, result and every caller
   byte unchanged. The core retains no caller pointers. Calls on one instance
   must be caller-serialized.

   On LYNX_OK, result reports FRAME, BUDGET, OUTPUT, or the same CPU stop as
   lynx_advance. A zero budget consumes no guest time and publishes no record.
   For a non-FRAME stop, frame arrays are untouched; for every stop, only the
   PCM/event prefixes named by their result counts are defined and unused
   tails are untouched. A FRAME stop copies the complete frame once and
   retains already published PCM/events from the committed prefix. Validation
   precedes state checks after a live machine/content check; no-content or
   deinitialized instances return STATE without touching outputs. Reset or
   load clears guest A/V state through the existing unload path; refused
   reset/load and deinit/reinit operations do not retain prior span pointers.
   The guest-time headroom stop and a repeated zero-progress OUTPUT return do
   not consume or discard the pending sample/event group; retry with fresh
   spans to continue. */
lynx_status lynx_advance_av(lynx_machine *m, uint64_t budget,
                            const lynx_av_buffers *buffers,
                            lynx_av_result *result);

/* A one-shot write-watch event. hit is 1 when a CPU bus write matched the
   configured range; otherwise all fields are zero. hit_tick is the access
   sample tick (currently the grant tick), and return_tick is one tick later. */
typedef struct lynx_watch_event {
    uint32_t hit;
    uint32_t address;
    uint32_t value; /* low 8 bits contain the written byte */
    uint64_t hit_tick;
    uint64_t return_tick;
} lynx_watch_event;

/* Configure one bounded, non-empty, half-open watched range [addr, addr+len),
   clear the prior event, and arm it for the next matching actual CPU write.
   A hit returns LYNX_STOP_WATCH only after the bus write, CPU request
   completion and next-ready tick are committed. The return tick is grant+1,
   even when the cycle's remaining duration is later; consumed never exceeds
   the half-open budget. A request due exactly at the budget target is not
   started. A hit disarms the watch but preserves its event until reconfigure
   or clear. Configure and clear do not advance guest time.

   Calls on one instance must be caller-serialized. Watches are per-instance
   host observation: they are not guest state, guest digests or snapshots. A
   successful reset or load clears watch state; a refused operation preserves
   it. There are no callbacks and no caller pointers are retained. */
lynx_status lynx_watch_configure(lynx_machine *m, uint32_t addr, size_t len);
lynx_status lynx_watch_clear(lynx_machine *m);
/* Copy the last event, or an all-zero event when no hit is pending. out must
   not overlap any byte of the machine instance. */
lynx_status lynx_watch_get(const lynx_machine *m, lynx_watch_event *out);

/* Opt-in trace ring. v1 records every completed CPU bus access (opcode/operand
   fetch, data read, and write) in a caller-owned ring. It is host observation:
   it never changes guest state, snapshot bytes or the state digest, and it
   never advances guest time.

   Kinds are append-only ids and are never renumbered. */
enum {
    LYNX_TRACE_KIND_CPU_FETCH = 1, /* opcode or operand fetch */
    LYNX_TRACE_KIND_BUS_READ = 2,  /* completed CPU data read */
    LYNX_TRACE_KIND_BUS_WRITE = 3  /* completed CPU write */
};

/* One trace record: a frozen 16-byte layout. tick is the grant tick (the same
   convention as lynx_watch_event.hit_tick). addr is the 16-bit CPU address,
   value the written byte or the read/fetched byte. flags is zero in v1 and
   readers must ignore unknown bits. reserved is always zero. */
typedef struct lynx_trace_record {
    uint64_t tick;
    uint16_t addr;
    uint8_t value;
    uint8_t flags;
    uint8_t kind;        /* LYNX_TRACE_KIND_* */
    uint8_t reserved[3]; /* always zero */
} lynx_trace_record;

/* Ring status. total_written is monotonic; a full ring overwrites the oldest
   record and counts it in overwritten, so a drop is never silent. Invariant:
   total_written == total_drained + queued + overwritten. */
typedef struct lynx_trace_state {
    uint32_t armed;         /* 1 while recording, 0 after disarm or before configure */
    uint32_t capacity;      /* records the caller buffer holds; 0 before configure */
    uint32_t queued;        /* records waiting to be drained */
    uint64_t total_written; /* every record ever appended */
    uint64_t total_drained; /* every record ever copied out */
    uint64_t overwritten;   /* records lost to overwrite-oldest */
} lynx_trace_state;

/* Arm the trace over a caller-owned record buffer. The caller owns the buffer
   for as long as the ring is configured; the core never allocates and retains
   no other pointer. A zero capacity, a NULL buffer, or a buffer span that
   overlaps the machine instance or wraps is refused and leaves the instance
   and prior trace configuration unchanged. Capacity is bounded by the 32-bit
   ring index; a larger capacity is a RANGE refusal. Configure discards any
   records still queued. A successful reset or load clears the configuration
   and counters through the host-observation section.

   Only CPU masters are traced in v1. Non-CPU bus masters (DMA, refresh and
   Suzy sprite grants) are out of v1 and are intentionally not recorded. */
lynx_status lynx_trace_configure(lynx_machine *m, lynx_trace_record *buffer,
                                 size_t capacity);

/* Stop recording. Already-queued records stay drainable; a later configure
   discards them. Does not advance guest time. */
lynx_status lynx_trace_disarm(lynx_machine *m);

/* Copy the queued records oldest first, up to capacity, into out and set
   *count to the number copied. A zero capacity with out == NULL copies
   nothing and is valid. Drain never advances guest time. The full output span
   and *count must be disjoint from each other and from the machine instance;
   wrapped or overlapping spans are refused before any byte is copied. Draining
   an unconfigured ring is a STATE refusal; drained ring slots are zeroed.
   Draining is host observation only and is not snapshotted or digested. */
lynx_status lynx_trace_drain(lynx_machine *m, lynx_trace_record *out,
                             size_t capacity, size_t *count);

/* Copy the current ring status. out must not overlap the machine instance.
   Before the first configure every field is zero. After a disarm it reports
   armed = 0 while capacity, queued and the counters remain, so already-queued
   records stay drainable. It is always a valid query on a live instance. */
lynx_status lynx_trace_status(const lynx_machine *m, lynx_trace_state *out);

/* Inspect functions never change machine state or guest time. Output ranges
   must not overlap any byte of the machine instance. lynx_read_memory reads
   the underlying raw 64 KiB RAM, separately from the CPU bus view. */
lynx_status lynx_read_register(const lynx_machine *m, uint32_t reg, uint32_t *value);
lynx_status lynx_read_memory(const lynx_machine *m, uint32_t addr, uint8_t *out, size_t len);

/* Side-effect-free CPU-mapped peek. The entire range and output ownership
   are checked before any byte is copied. NULL pointers or a zero length
   return ARGUMENT. An out-of-range request returns RANGE. Routes without a
   CPU-view peek return UNAVAILABLE. A refusal preserves the full output
   range, machine state and guest time. Successful peeks do not complete a
   CPU bus cycle. */
lynx_status lynx_read_cpu_memory(const lynx_machine *m, uint32_t addr, uint8_t *out,
                                 size_t len);

/* Guest time in master ticks since power-on or the last load. */
lynx_status lynx_guest_ticks(const lynx_machine *m, uint64_t *ticks);

/* Run identity: what this instance was configured with and what it holds.
   content_sha256 is computed inside the core from the complete accepted input
   object; the host never supplies it. payload_sha256 is the normalized-payload
   SHA-256, zero unless content_format is LYNX_CONTENT_LNX. For BS93,
   content_addr/content_len identify the payload in RAM. For LNX, content_addr
   is 0 because the cartridge image is not RAM-resident.
   content_len is the total supplied cartridge data length
   (bank 0 followed by bank 1), and object_len is the complete image length
   including the 64-byte header. entry_addr is the first CPU address. Before
   any load, the content and startup fields are zero. reserved is always zero.
   shim_signature_profile is the LYNX_SHIM_SIGNATURE_* matched by a shim load,
   and is zero unless a shim load matched a named entry. timing_policy is the
   immutable LYNX_TIMING_POLICY_* chosen at initialization. */
typedef struct lynx_identity {
    uint32_t profile;    /* LYNX_PROFILE_* */
    uint32_t ram_policy; /* LYNX_RAM_POLICY_* */
    uint64_t ram_seed;
    uint32_t has_content;
    uint32_t content_addr;
    uint32_t content_len;
    uint32_t reserved;
    uint8_t content_sha256[32];
    uint32_t content_format; /* LYNX_CONTENT_* */
    uint32_t startup_tier;   /* LYNX_STARTUP_* */
    uint32_t entry_addr;
    uint32_t object_len;
    uint32_t timing_policy; /* LYNX_TIMING_POLICY_* */
    uint32_t audio_policy; /* LYNX_AUDIO_POLICY_*; immutable output policy */
    uint32_t audio_rate_num;
    uint32_t audio_rate_den;
    uint32_t audio_channels;
    uint32_t audio_bits;
    uint8_t payload_sha256[32]; /* normalized-payload SHA-256; zero unless LNX */
    uint32_t shim_signature_profile; /* LYNX_SHIM_SIGNATURE_*; zero unless a shim load */
} lynx_identity;

/* Side-effect-free inspect. NULL m or out gives LYNX_ERR_ARGUMENT; a
   machine that is not initialised gives LYNX_ERR_STATE. *out is written only
   on success. */
lynx_status lynx_get_identity(const lynx_machine *m, lynx_identity *out);

/* Read-only SHA-256 of canonical guest state. The 32-byte result is stable for
   identical guest state and excludes immutable machine identity, struct
   padding, derived CPU requests, host watches and replay scripts. Its
   versioned order is CPU state, MAPCTL/page latch, guest time/readiness, RAM,
   timer records/current-tick event bit, bus hold, then video/input/capture and
   audio state. A machine with a loaded cartridge uses the v7 digest domain and
   additionally hashes the format-11 continuation: the feature mask, UART,
   Video Policy 2 and sprite records, the cart record and the EEPROM region.
   The immutable audio observation policy/rate/channel/bit fields
   are reported by lynx_get_identity.
   NULL arguments or an output span that wraps or overlaps the machine return
   ARGUMENT; an uninitialised machine returns STATE. Refusal writes no output
   bytes. Calls on one instance must be caller-serialized. */
lynx_status lynx_state_digest(const lynx_machine *m, uint8_t out[32]);

/* The public API version. It is an integer independent of the package semver
   (the project VERSION used by the installed config and version files): it
   changes only for an incompatible public API change, is append-only, and is
   never renumbered. A consumer may assert it at compile time and compare it
   with lynx_api_version() at run time. Version 5 appends shim_signature_profile
   to lynx_identity. */
#define LYNX_API_VERSION 5u
uint32_t lynx_api_version(void);

/* Identity of this core build, as a NUL-terminated string of the form
   "git=<rev>[+dirty] cc=<id>-<version> sys=<name>-<processor>" (git=nogit
   when the build had no git checkout). Fixed at configure time, shorter than
   128 bytes, with no path, date or clock time. Two calls return the same
   pointer. A snapshot restores only into an identical build id. */
const char *lynx_build_id(void);

/* Snapshots. A snapshot is a versioned blob: a header that names the build,
   profile, RAM policy, seed, timing policy and loaded content, then machine
   state with a SHA-256 of that state. All integers in it are little-endian.
   Format 3 added content format, startup tier, entry, object length and
   MAPCTL. Format 4 adds timer/IRQ state, the current-tick event cursor and
   CPU bus hold. Format 5 adds logical input, video registers, DMA/refresh cursors
   and the bounded capture. The posted request and wake state are derived. It
   is documented beside its code in core/snapshot.c; versions 1 through 4 are
   refused.

   A snapshot restores only into an instance of the same build (the full
   lynx_build_id string), with the same profile, RAM policy, seed, timing
   policy and the same loaded content (same bytes at the same address).
   Anything else is refused, so no snapshot from an older or different build
   is ever accepted.

   lynx_snapshot_size gives the exact size of every snapshot of this build; it
   needs only an initialised machine. lynx_snapshot_save writes that many
   bytes to buf and sets *written to the count; it needs loaded content, a buf
   of at least cap bytes with cap at least the size, and a buf that does not
   overlap the machine. Neither call changes the machine. A refused save
   writes nothing to buf and nothing to *written.

   lynx_snapshot_restore checks everything before it writes anything: the
   exact length, the header, the identity against this instance, the payload
   hash, then every field value. Only then does it apply the state. A refused
   restore leaves the machine byte-identical. LYNX_ERR_SNAPSHOT_INVALID means
   malformed or corrupted, LYNX_ERR_SNAPSHOT_VERSION an unsupported format
   version, LYNX_ERR_SNAPSHOT_MISMATCH another build or identity. A state no
   run reaches is malformed: a CPU field combination real execution never
   produces, or a guest time above UINT64_MAX - 65,536 (the lynx_advance
   limit), is refused as LYNX_ERR_SNAPSHOT_INVALID. */
lynx_status lynx_snapshot_size(const lynx_machine *m, size_t *size);
lynx_status lynx_snapshot_save(const lynx_machine *m, uint8_t *buf, size_t cap, size_t *written);
lynx_status lynx_snapshot_restore(lynx_machine *m, const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* LYNXPLOSION_H */
