/* The cartridge substrate: the strict .lnx container parser, the normalized
   LNX1 descriptor, and the instance-owned copy of the accepted image.

   Boundary rules for everything under core/: no allocation, no file-scope
   writable data, no host clock, file, thread or network access, and integer
   arithmetic only. The only libc calls are memcpy and memset. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "internal.h"
#include "cpu.h"
#include "sha256.h"
#include "shim_image.h"

/* The checked-in text image is the source of the guest shim. The three sizeof
   references keep every table used in this translation unit. */
_Static_assert(sizeof lynx__shim_image == LYNX__CART_ROM_WINDOW,
               "the shim image fills the cart ROM window");
_Static_assert(sizeof lynx__shim_signature == LYNX__SHIM_SIGNATURE_LEN,
               "the shim signature is 52 bytes");
_Static_assert(sizeof lynx__shim_signature_v219 == LYNX__SHIM_SIGNATURE_LEN,
               "the cc65 V219 shim signature is 52 bytes");
_Static_assert(sizeof lynx__shim_plaintext == LYNX__SHIM_PLAINTEXT_LEN,
               "the shim plaintext is 50 bytes");

/* The accepted stage-1 signatures, named and ordered with the pinned cc65
   entry first so the pinned image's behavior and refusal order are unchanged.
   Each entry is compared in full; a sequence that mixes bytes from two entries
   matches neither. */
typedef struct lynx__shim_signature_entry {
    uint32_t profile;     /* LYNX_SHIM_SIGNATURE_* */
    const uint8_t *bytes; /* LYNX__SHIM_SIGNATURE_LEN bytes */
} lynx__shim_signature_entry;

static const lynx__shim_signature_entry lynx__shim_signatures[] = {
    {LYNX_SHIM_SIGNATURE_PINNED, lynx__shim_signature},
    {LYNX_SHIM_SIGNATURE_CC65_V219, lynx__shim_signature_v219},
};

/* machine_valid and ranges_overlap are static in core/machine.c. The load
   path keeps its own copies rather than reaching into another translation
   unit. */
static bool cart_machine_valid(const lynx_machine *m)
{
    return m->magic == LYNX__MAGIC;
}

/* Range test by subtraction: neither pointer plus length can wrap. */
static int cart_ranges_overlap(const void *a, size_t alen, const void *b, size_t blen)
{
    const uintptr_t ua = (uintptr_t)a;
    const uintptr_t ub = (uintptr_t)b;
    if (ua >= ub) {
        return (ua - ub) < blen;
    }
    return (ub - ua) < alen;
}

static void put_be32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void put_le16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void put_le32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

static void put_le64(uint8_t *out, uint64_t value)
{
    for (size_t i = 0u; i < 8u; i++) {
        out[i] = (uint8_t)(value >> (8u * i));
    }
}

static uint16_t get_le16(const uint8_t *in)
{
    return (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
}

static uint32_t get_le32(const uint8_t *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

static uint64_t get_le64(const uint8_t *in)
{
    uint64_t value = 0u;
    for (size_t i = 0u; i < 8u; i++) {
        value |= (uint64_t)in[i] << (8u * i);
    }
    return value;
}

static bool cart_bytes_zero(const uint8_t *bytes, size_t count)
{
    for (size_t i = 0u; i < count; i++) {
        if (bytes[i] != 0u) {
            return false;
        }
    }
    return true;
}

void lynx__cart_reset(struct lynx_machine *m)
{
    memset(&m->cart, 0, sizeof m->cart);
    m->cart.cost_ticks = (uint8_t)LYNX__CART_COST_DEFAULT;
    m->cart.read_addr = LYNX__CART_READ_ADDR_NONE;
    memset(m->cart_image, 0, sizeof m->cart_image);
    lynx__eeprom_reset(m);
}

/* The four Mikey cartridge registers are cart-backed I/O: available only when
   a cartridge is present, matching the other cart-backed devices. A machine
   with no cartridge refuses them, so its latches can never change and no
   format-8/9/10 snapshot can lose them. */
bool lynx__cart_io_available(const struct lynx_machine *m, uint16_t addr)
{
    if (m == NULL || m->cart.present == 0u) {
        return false;
    }
    return addr == LYNX__CART_AUDIN || addr == LYNX__CART_SYSCTL1 ||
           addr == LYNX__CART_IODIR || addr == LYNX__CART_IODAT;
}

/* Read-only view. A peek never shifts the block register, resets the offset
   counter or latches a write. */
uint8_t lynx__cart_io_peek(const struct lynx_machine *m, uint16_t addr)
{
    if (m == NULL) {
        return 0u;
    }
    if (addr == LYNX__CART_IODIR) return m->cart.iodir;
    if (addr == LYNX__CART_IODAT) return lynx__eeprom_iodat_peek(m);
    if (addr == LYNX__CART_SYSCTL1) return m->cart.sysctl1;
    /* AUDIN is a read-only placeholder until Phase 16. */
    return 0u;
}

bool lynx__cart_io_write(struct lynx_machine *m, uint16_t addr, uint8_t value)
{
    if (m == NULL) {
        return false;
    }
    if (addr == LYNX__CART_IODIR) {
        m->cart.iodir = value;
        return true;
    }
    if (addr == LYNX__CART_IODAT) {
        m->cart.iodat = value;
        lynx__eeprom_pins(m, (uint8_t)((m->cart.counter >> 7) & 1u),
                          (uint8_t)((m->cart.counter >> 1) & 1u),
                          (uint8_t)((value >> 4) & 1u), m->guest_ticks);
        return true;
    }
    if (addr == LYNX__CART_AUDIN) {
        /* Read-only placeholder: accept the write and change nothing. */
        return true;
    }
    if (addr != LYNX__CART_SYSCTL1) {
        return false;
    }
    /* SYSCTL1 stores its bits. Any change of bit 0 resets the 11-bit offset
       counter; a falling edge (1 -> 0) shifts IODAT bit 1 into the 8-bit block
       register, MSB first. */
    m->cart.sysctl1 = value;
    const uint8_t edge = (uint8_t)(value & 0x01u);
    if (edge != m->cart.chip_enable_edge) {
        m->cart.counter = 0u;
        if (m->cart.chip_enable_edge != 0u && edge == 0u) {
            m->cart.block = (uint8_t)(((uint32_t)m->cart.block << 1) |
                                      ((uint32_t)(m->cart.iodat >> 1) & 1u));
        }
        lynx__eeprom_pins(m, 0u, 0u, (uint8_t)((m->cart.iodat >> 4) & 1u),
                          m->guest_ticks);
    }
    m->cart.chip_enable_edge = edge;
    return true;
}

/* The block-size-dependent data-port address. block is 8 bits and block_size
   is at most 2048, so a bank-0 result is at most 524287 and always inside the
   512 KiB image. A fixed (block << 11) would be correct only for a 2048-byte
   block and would misaddress the common 1024-byte cc65 cart. Bank 1 is based
   at bank 0's capacity and uses its own block size (page1). */
static uint32_t cart_composed_address(const lynx__cart_state *cart, bool bank1)
{
    if (bank1) {
        return cart->capacity + (uint32_t)cart->block * cart->block_size1 +
               ((uint32_t)cart->counter & (cart->block_size1 - 1u));
    }
    return (uint32_t)cart->block * cart->block_size +
           ((uint32_t)cart->counter & (cart->block_size - 1u));
}

/* The supplied bank-0 length and the absolute end of the supplied bank-1
   bytes. A read at or beyond these bounds returns open bus and latches no
   image address. The bank-1 end deliberately carries data_len1, not
   block * block_size1, so the bank-1 composition prefix stays unique. */
static uint32_t cart_bank0_supplied_len(const lynx__cart_state *cart)
{
    return cart->data_len - cart->data_len1;
}

static uint32_t cart_bank1_supplied_end(const lynx__cart_state *cart)
{
    return cart->capacity + cart->data_len1;
}

bool lynx__cart_data_available(const struct lynx_machine *m, uint16_t addr)
{
    if (m == NULL || m->cart.present == 0u) {
        return false;
    }
    return addr == LYNX__CART_RCART0 || addr == LYNX__CART_RCART1;
}

/* Read-only view of the composed byte. A peek never advances the counter,
   latches read data, arms the hold or touches any tick. */
bool lynx__cart_peek(const struct lynx_machine *m, uint16_t addr, uint8_t *result)
{
    if (result == NULL || !lynx__cart_data_available(m, addr)) {
        return false;
    }
    const bool bank1 = addr == LYNX__CART_RCART1;
    if (bank1 && m->cart.capacity1 == 0u) {
        *result = LYNX__CART_OPEN_BUS;
        return true;
    }
    const uint32_t composed = cart_composed_address(&m->cart, bank1);
    const uint32_t supplied_end = bank1 ? cart_bank1_supplied_end(&m->cart)
                                        : cart_bank0_supplied_len(&m->cart);
    if (composed < supplied_end) {
        *result = m->cart_image[composed];
    } else {
        *result = LYNX__CART_OPEN_BUS;
    }
    return true;
}

/* The only mutating cart data-port entry point. A granted read latches the
   composed byte and a granted write is blind (it returns the written data and
   keeps the cart's own byte). Both set read_pending and the release tick; the
   write also arms the 12-tick no-Suzy hold. The counter advances only when
   lynx__cart_event applies the trailing edge. */
bool lynx__cart_access(struct lynx_machine *m, uint16_t addr, uint8_t data,
                       bool write, uint64_t end_tick, uint8_t *result)
{
    if (result == NULL || !lynx__cart_data_available(m, addr)) {
        return false;
    }
    m->cart.read_pending = 1u;
    m->cart.release_tick = end_tick;
    if (write) {
        m->cart.blind_write = 1u;
        m->cart.ready_tick = end_tick > UINT64_MAX - LYNX__CART_HOLD_TICKS ?
                                 UINT64_MAX : end_tick + LYNX__CART_HOLD_TICKS;
        *result = data;
        return true;
    }
    const bool bank1 = addr == LYNX__CART_RCART1;
    if (bank1 && m->cart.capacity1 == 0u) {
        m->cart.read_addr = LYNX__CART_READ_ADDR_NONE;
        m->cart.read_data = LYNX__CART_OPEN_BUS;
        *result = LYNX__CART_OPEN_BUS;
        return true;
    }
    const uint32_t composed = cart_composed_address(&m->cart, bank1);
    const uint32_t supplied_end = bank1 ? cart_bank1_supplied_end(&m->cart)
                                        : cart_bank0_supplied_len(&m->cart);
    if (composed >= supplied_end) {
        m->cart.read_addr = LYNX__CART_READ_ADDR_NONE;
        m->cart.read_data = LYNX__CART_OPEN_BUS;
        *result = LYNX__CART_OPEN_BUS;
        return true;
    }
    m->cart.read_addr = composed;
    m->cart.read_data = m->cart_image[composed];
    *result = m->cart.read_data;
    return true;
}

/* The trailing edge of a granted access. The release advances the 11-bit
   counter, clears read_pending and zeros release_tick, so a snapshot taken
   after any granted access round-trips through the format-11 validator. The
   hold expiry clears blind_write and zeros ready_tick. */
void lynx__cart_event(struct lynx_machine *m, uint64_t tick)
{
    if (m == NULL) {
        return;
    }
    if (m->cart.read_pending != 0u && m->cart.release_tick == tick) {
        m->cart.counter = (uint16_t)((m->cart.counter + 1u) & LYNX__CART_COUNTER_MASK);
        m->cart.read_pending = 0u;
        m->cart.release_tick = 0u;
        lynx__eeprom_pins(m, (uint8_t)((m->cart.counter >> 7) & 1u),
                          (uint8_t)((m->cart.counter >> 1) & 1u),
                          (uint8_t)((m->cart.iodat >> 4) & 1u), tick);
    }
    if (m->cart.blind_write != 0u && m->cart.ready_tick == tick) {
        m->cart.blind_write = 0u;
        m->cart.ready_tick = 0u;
    }
}

uint64_t lynx__cart_hold_until(const struct lynx_machine *m)
{
    if (m == NULL) {
        return 0u;
    }
    uint64_t hold = 0u;
    if (m->cart.read_pending != 0u) {
        hold = m->cart.release_tick;
    }
    if (m->cart.blind_write != 0u && m->cart.ready_tick > hold) {
        hold = m->cart.ready_tick;
    }
    return hold;
}

/* Format-11 cart record wire offsets. The record carries guest cart state
   only: the composed read address, never an image byte. Restore recomputes
   read_data from the loaded image at that address. */
enum {
    CR_BLOCK = 0,
    CR_IODIR = 1,
    CR_IODAT = 2,
    CR_SYSCTL1 = 3,
    CR_AUDIN = 4,
    CR_CHIP_ENABLE_EDGE = 5,
    CR_READ_PENDING = 6,
    CR_BLIND_WRITE = 7,
    CR_COUNTER = 8,
    CR_READ_ADDRESS = 10,
    CR_RESERVED_1 = 14,
    CR_RELEASE_TICK = 16,
    CR_READY_TICK = 24,
    CR_RESERVED_2 = 32,
    CR_END = 128
};

_Static_assert(CR_RESERVED_1 + 2 == CR_RELEASE_TICK,
               "format-11 cart record reserved bytes precede the release tick");
_Static_assert(CR_READY_TICK + 8 == CR_RESERVED_2,
               "format-11 cart record ready tick precedes the reserved tail");
_Static_assert(CR_END == LYNX__SNAPSHOT_CART_RECORD_LEN,
               "format-11 cart record is exactly 128 bytes");

void lynx__cart_snapshot_write(uint8_t out[LYNX__SNAPSHOT_CART_RECORD_LEN],
                               const struct lynx_machine *m)
{
    memset(out, 0, LYNX__SNAPSHOT_CART_RECORD_LEN);
    if (m == NULL) {
        return;
    }
    const lynx__cart_state *cart = &m->cart;
    out[CR_BLOCK] = cart->block;
    out[CR_IODIR] = cart->iodir;
    out[CR_IODAT] = cart->iodat;
    out[CR_SYSCTL1] = cart->sysctl1;
    out[CR_AUDIN] = cart->audin;
    out[CR_CHIP_ENABLE_EDGE] = cart->chip_enable_edge;
    out[CR_READ_PENDING] = cart->read_pending;
    out[CR_BLIND_WRITE] = cart->blind_write;
    put_le16(out + CR_COUNTER, cart->counter);
    put_le32(out + CR_READ_ADDRESS, cart->read_addr);
    put_le64(out + CR_RELEASE_TICK, cart->release_tick);
    put_le64(out + CR_READY_TICK, cart->ready_tick);
}

/* The canonical field rules. A read_pending release is the current priced
   cycle's trailing tick, so it must equal cpu_ready_at; a blind write keeps
   its 12-tick hold, so its ready tick is bounded by the cost plus the hold
   rather than an equality (a read may follow the write before the hold
   expires). */
bool lynx__cart_valid(const struct lynx__cart_state *cart, uint64_t ticks,
                      uint64_t cpu_ready_at, uint8_t cost_ticks)
{
    if (cart == NULL) {
        return false;
    }
    if (cart->read_pending > 1u || cart->blind_write > 1u) {
        return false;
    }
    if (cart->counter > LYNX__CART_COUNTER_MASK) {
        return false;
    }
    /* The composed read address must stay inside the supplied image so restore
       can recompute read_data without reading outside the instance region. The
       bound is the supplied data length, not the declared capacity: a banked
       cart may declare a bank 1 larger than the bytes actually supplied, and a
       read in that unpopulated tail is a state the guest could never latch. */
    if (cart->read_addr != LYNX__CART_READ_ADDR_NONE &&
        (cart->read_addr >= cart->data_len ||
         cart->read_addr >= LYNX__CART_IMAGE_MAX)) {
        return false;
    }
    if (cart->chip_enable_edge != (uint8_t)(cart->sysctl1 & 1u)) {
        return false;
    }
    if (cart->audin != 0u) {
        return false;
    }
    if (cart->read_pending != 0u) {
        if (cart->release_tick < ticks || cart->release_tick != cpu_ready_at) {
            return false;
        }
    } else if (cart->release_tick != 0u) {
        return false;
    }
    if (cart->blind_write != 0u) {
        const uint64_t extra = (uint64_t)cost_ticks + (uint64_t)LYNX__CART_HOLD_TICKS;
        const uint64_t bound = ticks > UINT64_MAX - extra ? UINT64_MAX : ticks + extra;
        if (cart->ready_tick < ticks || cart->ready_tick > bound) {
            return false;
        }
    } else if (cart->ready_tick != 0u) {
        return false;
    }
    return true;
}

bool lynx__cart_snapshot_read(struct lynx__cart_state *cart,
                              const uint8_t in[LYNX__SNAPSHOT_CART_RECORD_LEN],
                              uint64_t ticks, uint64_t cpu_ready_at,
                              uint8_t cost_ticks)
{
    if (cart == NULL || in == NULL) {
        return false;
    }
    if (!cart_bytes_zero(in + CR_RESERVED_1,
                         CR_RELEASE_TICK - CR_RESERVED_1) ||
        !cart_bytes_zero(in + CR_RESERVED_2, CR_END - CR_RESERVED_2)) {
        return false;
    }
    lynx__cart_state candidate = *cart;
    candidate.block = in[CR_BLOCK];
    candidate.iodir = in[CR_IODIR];
    candidate.iodat = in[CR_IODAT];
    candidate.sysctl1 = in[CR_SYSCTL1];
    candidate.audin = in[CR_AUDIN];
    candidate.chip_enable_edge = in[CR_CHIP_ENABLE_EDGE];
    candidate.read_pending = in[CR_READ_PENDING];
    candidate.blind_write = in[CR_BLIND_WRITE];
    candidate.counter = get_le16(in + CR_COUNTER);
    candidate.read_addr = get_le32(in + CR_READ_ADDRESS);
    candidate.release_tick = get_le64(in + CR_RELEASE_TICK);
    candidate.ready_tick = get_le64(in + CR_READY_TICK);
    if (!lynx__cart_valid(&candidate, ticks, cpu_ready_at, cost_ticks)) {
        return false;
    }
    *cart = candidate;
    return true;
}

/* The MAPCTL overlay serves the top 512 bytes of the cartridge image at the
   CPU's ROM ($FE00-$FFF7) and vector ($FFFA-$FFFF) windows. An absent
   cartridge keeps the named refusal; $FFF8/$FFF9 are not part of the window. */
bool lynx__cart_overlay_available(const struct lynx_machine *m, uint16_t addr)
{
    if (m == NULL || m->cart.present == 0u) {
        return false;
    }
    /* addr is a uint16_t, so the vector window's upper bound is implicit. */
    return (addr >= 0xFE00u && addr <= 0xFFF7u) || addr >= 0xFFFAu;
}

bool lynx__cart_overlay_peek(const struct lynx_machine *m, uint16_t addr,
                             uint8_t *result)
{
    if (m == NULL || result == NULL || !lynx__cart_overlay_available(m, addr)) {
        return false;
    }
    /* The window starts at the cartridge's own ROM, never the boot ROM. The
       address delta is at most 0x1FF and capacity is at least 131072, so the
       index stays below capacity and below LYNX__CART_IMAGE_MAX. */
    const uint32_t index = m->cart.capacity - LYNX__CART_ROM_WINDOW +
                           (uint32_t)(addr - 0xFE00u);
    if (index >= LYNX__CART_IMAGE_MAX) {
        return false;
    }
    *result = m->cart_image[index];
    return true;
}

lynx_status lynx_load_lnx(lynx_machine *m, const uint8_t *bytes, size_t len)
{
    if (m == NULL || bytes == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!cart_machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    /* Reject aliasing before inspecting the input or resetting the instance.
       Include padding and every other instance-owned field in this range. */
    if (cart_ranges_overlap(bytes, len, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    if (len > 64u + (size_t)LYNX__CART_IMAGE_MAX) {
        return LYNX_ERR_RANGE;
    }
    if (len < 64u) {
        return LYNX_ERR_LNX_SIZE;
    }

    /* Complete container validation precedes hashing and all state changes. */
    if (bytes[0] != 'L' || bytes[1] != 'Y' || bytes[2] != 'N' || bytes[3] != 'X') {
        return LYNX_ERR_LNX_MAGIC;
    }
    const uint32_t page0 = (uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8);
    const uint32_t page1 = (uint32_t)bytes[6] | ((uint32_t)bytes[7] << 8);
    const uint32_t version = (uint32_t)bytes[8] | ((uint32_t)bytes[9] << 8);
    if (version != 1u) {
        return LYNX_ERR_LNX_VERSION;
    }
    const bool page0_valid = page0 == LYNX__CART_BLOCK_SIZE_MIN ||
                             page0 == 1024u || page0 == LYNX__CART_BLOCK_SIZE_MAX;
    const bool page1_valid = page1 == 0u || page1 == LYNX__CART_BLOCK_SIZE_MIN ||
                             page1 == 1024u || page1 == LYNX__CART_BLOCK_SIZE_MAX;
    if (!page0_valid || !page1_valid) {
        return LYNX_ERR_LNX_PAGE;
    }
    const size_t data_len = len - 64u;
    const uint32_t capacity0 = page0 * 256u;
    const uint32_t capacity1 = page1 * 256u;
    /* A declared total over 512 KiB is 1 MB/AUDIN second-strobe banking, which
       is refused explicitly rather than implemented. The check runs in the
       page/size block, before the zero-vector check, so a small image that
       declares 1 MB is a named 1 MB refusal, not a zero-vector refusal. */
    if (capacity0 + capacity1 > LYNX__CART_IMAGE_MAX) {
        return LYNX_ERR_LNX_1MB;
    }
    if (data_len > (size_t)(capacity0 + capacity1)) {
        return LYNX_ERR_LNX_SIZE;
    }
    const uint32_t bank0_len = data_len <= capacity0 ? (uint32_t)data_len : capacity0;
    const uint32_t bank1_len = (uint32_t)data_len - bank0_len;

    /* The `.lnx` byte-60 selector chooses the cartridge-port EEPROM: 0 means no
       device, 1/3/5 select 93C46/66/86 and 0x81/0x83/0x85 select the 8-bit
       organization. The check runs before hashing and power-on, so a refused
       selector leaves the whole instance byte-identical and creates no device. */
    const uint8_t eeprom_config = bytes[60];
    if (eeprom_config != 0u && !lynx__eeprom_config_valid(eeprom_config)) {
        return LYNX_ERR_LNX_EEPROM;
    }

    /* A zero cart reset vector would start the CPU at 0 with no program. The
       pinned cc65 .lnx supplies no reset vector, so a vector that lies beyond
       the supplied bytes reads as zero and is refused. The vector stays at the
       top of bank 0 (capacity0), so a banked image still boots. The check runs
       before hashing and before lynx__power_on, so a refusal leaves the whole
       instance byte-identical. */
    const size_t vector_offset = 64u + (size_t)capacity0 - 4u;
    const uint8_t entry_lo = (len > vector_offset) ? bytes[vector_offset] : 0u;
    const uint8_t entry_hi =
        (len > vector_offset + 1u) ? bytes[vector_offset + 1u] : 0u;
    if (entry_lo == 0u && entry_hi == 0u) {
        return LYNX_ERR_LNX_NO_ENTRY;
    }

    uint8_t image_sha256[32];
    lynx__sha256 image_hash;
    lynx__sha256_init(&image_hash);
    lynx__sha256_update(&image_hash, bytes, len);
    lynx__sha256_final(&image_hash, image_sha256);

    /* The normalized payload is the canonical LNX1 descriptor: the tag, the
       declared bank0 capacity, the actual bank0 data length, the actual bank1
       data length, then the bank0 bytes and, when present, the bank1 bytes.
       Magic, version, name, manufacturer, rotation and spare are excluded. */
    uint8_t descriptor[16];
    descriptor[0] = 'L';
    descriptor[1] = 'N';
    descriptor[2] = 'X';
    descriptor[3] = '1';
    put_be32(descriptor + 4u, capacity0);
    put_be32(descriptor + 8u, bank0_len);
    put_be32(descriptor + 12u, bank1_len);
    uint8_t payload_sha256[32];
    lynx__sha256 payload_hash;
    lynx__sha256_init(&payload_hash);
    lynx__sha256_update(&payload_hash, descriptor, sizeof descriptor);
    lynx__sha256_update(&payload_hash, bytes + 64u, bank0_len);
    if (bank1_len != 0u) {
        lynx__sha256_update(&payload_hash, bytes + 64u + capacity0, bank1_len);
    }
    lynx__sha256_final(&payload_hash, payload_sha256);

    lynx__power_on(m);
    lynx__eeprom_configure(m, eeprom_config);
    memcpy(m->cart_image, bytes + 64u, data_len);
    m->cart.present = 1u;
    m->cart.block_size = page0;
    m->cart.capacity = capacity0;
    m->cart.data_len = (uint32_t)data_len;
    m->cart.block_size1 = page1;
    m->cart.capacity1 = capacity1;
    m->cart.data_len1 = bank1_len;
    m->has_content = 1u;
    /* The cartridge image is not RAM-resident, so content_addr is zero and
       content_len is the total supplied cartridge data length; bank 1 follows
       bank 0 at capacity0. */
    m->content_addr = 0u;
    m->content_len = (uint32_t)data_len;
    m->content_format = LYNX_CONTENT_LNX;
    m->startup_tier = LYNX_STARTUP_CART;
    m->object_len = (uint32_t)len;
    memcpy(m->content_sha256, image_sha256, sizeof m->content_sha256);
    memcpy(m->payload_sha256, payload_sha256, sizeof m->payload_sha256);
    const uint32_t vector = (uint32_t)m->cart_image[capacity0 - 4u] |
                            ((uint32_t)m->cart_image[capacity0 - 3u] << 8);
    m->entry_addr = vector;
    lynx__cpu_start_at(&m->cpu, lynx__cpu_table(m->cpu.profile), (uint16_t)vector);
    return LYNX_OK;
}

lynx_status lynx_load_lnx_shim(lynx_machine *m, const uint8_t *bytes, size_t len)
{
    if (m == NULL || bytes == NULL || len == 0u) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!cart_machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (cart_ranges_overlap(bytes, len, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    if (len > 64u + (size_t)LYNX__CART_IMAGE_MAX) {
        return LYNX_ERR_RANGE;
    }
    if (len < 64u) {
        return LYNX_ERR_LNX_SIZE;
    }

    /* The container validation is the same pinned-cc65 subset as the plain
       .lnx loader and runs before hashing and all state changes. */
    if (bytes[0] != 'L' || bytes[1] != 'Y' || bytes[2] != 'N' || bytes[3] != 'X') {
        return LYNX_ERR_LNX_MAGIC;
    }
    const uint32_t page0 = (uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8);
    const uint32_t page1 = (uint32_t)bytes[6] | ((uint32_t)bytes[7] << 8);
    const uint32_t version = (uint32_t)bytes[8] | ((uint32_t)bytes[9] << 8);
    if (version != 1u) {
        return LYNX_ERR_LNX_VERSION;
    }
    const bool page0_valid = page0 == LYNX__CART_BLOCK_SIZE_MIN ||
                             page0 == 1024u || page0 == LYNX__CART_BLOCK_SIZE_MAX;
    const bool page1_valid = page1 == 0u || page1 == LYNX__CART_BLOCK_SIZE_MIN ||
                             page1 == 1024u || page1 == LYNX__CART_BLOCK_SIZE_MAX;
    if (!page0_valid || !page1_valid) {
        return LYNX_ERR_LNX_PAGE;
    }
    const size_t data_len = len - 64u;
    const uint32_t capacity0 = page0 * 256u;
    const uint32_t capacity1 = page1 * 256u;
    /* The same declared-total refusal as the plain loader, before the stage-1
       signature check, so a small image that declares 1 MB is a named 1 MB
       refusal rather than LYNX_ERR_LNX_STAGE1. */
    if (capacity0 + capacity1 > LYNX__CART_IMAGE_MAX) {
        return LYNX_ERR_LNX_1MB;
    }
    if (data_len > (size_t)(capacity0 + capacity1)) {
        return LYNX_ERR_LNX_SIZE;
    }
    const uint32_t bank0_len = data_len <= capacity0 ? (uint32_t)data_len : capacity0;
    const uint32_t bank1_len = (uint32_t)data_len - bank0_len;

    /* The same byte-60 selector check as the plain loader, before the stage-1
       signature and window checks, so a refused selector is a named EEPROM
       refusal rather than a stage-1 or window refusal. */
    const uint8_t eeprom_config = bytes[60];
    if (eeprom_config != 0u && !lynx__eeprom_config_valid(eeprom_config)) {
        return LYNX_ERR_LNX_EEPROM;
    }

    /* The accepted stage-1 signature is the first 52 data bytes. A truncated
       region is a signature refusal, not a size refusal: the container is well
       formed but cannot be a named image. Each table entry is compared in full
       with memcmp, so a mixed sequence matches neither entry. */
    if (len < 64u + (size_t)LYNX__SHIM_SIGNATURE_LEN) {
        return LYNX_ERR_LNX_STAGE1;
    }
    uint32_t matched_profile = LYNX_SHIM_SIGNATURE_NONE;
    for (size_t i = 0u;
         i < sizeof lynx__shim_signatures / sizeof lynx__shim_signatures[0]; i++) {
        if (memcmp(bytes + 64u, lynx__shim_signatures[i].bytes,
                   LYNX__SHIM_SIGNATURE_LEN) == 0) {
            matched_profile = lynx__shim_signatures[i].profile;
            break;
        }
    }
    if (matched_profile == LYNX_SHIM_SIGNATURE_NONE) {
        return LYNX_ERR_LNX_STAGE1;
    }

    /* The shim owns the top 512 bytes of bank 0 (capacity0). Refuse when the
       supplied data still holds cartridge bytes there; a byte beyond data_len
       reads as the zero-filled tail, so it is free. */
    const size_t window_start = (size_t)capacity0 - LYNX__CART_ROM_WINDOW;
    for (size_t i = 0u; i < LYNX__CART_ROM_WINDOW; i++) {
        const size_t index = window_start + i;
        if (index < data_len && bytes[64u + index] != 0u) {
            return LYNX_ERR_LNX_WINDOW;
        }
    }

    uint8_t image_sha256[32];
    lynx__sha256 image_hash;
    lynx__sha256_init(&image_hash);
    lynx__sha256_update(&image_hash, bytes, len);
    lynx__sha256_final(&image_hash, image_sha256);

    uint8_t descriptor[16];
    descriptor[0] = 'L';
    descriptor[1] = 'N';
    descriptor[2] = 'X';
    descriptor[3] = '1';
    put_be32(descriptor + 4u, capacity0);
    put_be32(descriptor + 8u, bank0_len);
    put_be32(descriptor + 12u, bank1_len);
    uint8_t payload_sha256[32];
    lynx__sha256 payload_hash;
    lynx__sha256_init(&payload_hash);
    lynx__sha256_update(&payload_hash, descriptor, sizeof descriptor);
    lynx__sha256_update(&payload_hash, bytes + 64u, bank0_len);
    if (bank1_len != 0u) {
        lynx__sha256_update(&payload_hash, bytes + 64u + capacity0, bank1_len);
    }
    lynx__sha256_final(&payload_hash, payload_sha256);

    lynx__power_on(m);
    lynx__eeprom_configure(m, eeprom_config);
    memcpy(m->cart_image, bytes + 64u, data_len);
    memcpy(m->cart_image + capacity0 - LYNX__CART_ROM_WINDOW, lynx__shim_image,
           LYNX__CART_ROM_WINDOW);
    m->cart.present = 1u;
    m->cart.block_size = page0;
    m->cart.capacity = capacity0;
    m->cart.data_len = (uint32_t)data_len;
    m->cart.block_size1 = page1;
    m->cart.capacity1 = capacity1;
    m->cart.data_len1 = bank1_len;
    m->has_content = 1u;
    m->content_addr = 0u;
    m->content_len = (uint32_t)data_len;
    m->content_format = LYNX_CONTENT_LNX;
    m->startup_tier = LYNX_STARTUP_SHIM;
    m->object_len = (uint32_t)len;
    m->shim_signature_profile = matched_profile;
    memcpy(m->content_sha256, image_sha256, sizeof m->content_sha256);
    memcpy(m->payload_sha256, payload_sha256, sizeof m->payload_sha256);
    m->entry_addr = LYNX__SHIM_ENTRY;
    lynx__cpu_start_at(&m->cpu, lynx__cpu_table(m->cpu.profile),
                       (uint16_t)LYNX__SHIM_ENTRY);
    return LYNX_OK;
}
