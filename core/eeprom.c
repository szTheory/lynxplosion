/* The cartridge-port serial EEPROM: a 93C46/66/86 Microwire device driven from
   the cart counter and IODAT/IODIR, plus the host-owned save surface.

   Boundary rules for everything under core/: no allocation, no file-scope
   writable data, no host clock, file, thread or network access, and integer
   arithmetic only. The only libc calls are memcpy, memset and memcmp.

   The pin seam (see core/cart.c): CS is cart-counter bit 7, CLK is bit 1 and
   DI/DO is IODAT bit 4 gated by IODIR bit 4. Bit 1 is high for two consecutive
   counts and low for two, so one full clock cycle costs four RCART0 accesses.
   The device compares the stored pin levels with each new level and reacts only
   to transitions; it never counts accesses. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "internal.h"
#include "sha256.h"

/* The save-key domain literal is 23 bytes with no terminating NUL. */
static const uint8_t eeprom_key_domain[] = "lynxplosion.save-key.v1";

/* machine_valid and ranges_overlap are static in core/machine.c. This module
   keeps its own copies rather than reaching into another translation unit. */
static bool eeprom_machine_valid(const lynx_machine *m)
{
    return m->magic == LYNX__MAGIC;
}

/* Range test by subtraction: neither pointer plus length can wrap. */
static int eeprom_ranges_overlap(const void *a, size_t alen, const void *b,
                                 size_t blen)
{
    const uintptr_t ua = (uintptr_t)a;
    const uintptr_t ub = (uintptr_t)b;
    if (ua >= ub) {
        return (ua - ub) < blen;
    }
    return (ub - ua) < alen;
}

/* Little-endian wire helpers, modeled on core/cart.c. */
static void eeprom_put_le16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
}

static void eeprom_put_le64(uint8_t *out, uint64_t value)
{
    for (size_t i = 0u; i < 8u; i++) {
        out[i] = (uint8_t)(value >> (8u * i));
    }
}

static uint16_t eeprom_get_le16(const uint8_t *in)
{
    return (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
}

static uint64_t eeprom_get_le64(const uint8_t *in)
{
    uint64_t value = 0u;
    for (size_t i = 0u; i < 8u; i++) {
        value |= (uint64_t)in[i] << (8u * i);
    }
    return value;
}

static bool eeprom_bytes_zero(const uint8_t *bytes, size_t count)
{
    for (size_t i = 0u; i < count; i++) {
        if (bytes[i] != 0u) {
            return false;
        }
    }
    return true;
}

bool lynx__eeprom_config_valid(uint8_t config)
{
    if (config == 0u) {
        return true;
    }
    if ((config & 0x78u) != 0u) {
        return false;
    }
    const uint8_t device = (uint8_t)(config & 0x07u);
    return device == LYNX__EEPROM_93C46 || device == LYNX__EEPROM_93C66 ||
           device == LYNX__EEPROM_93C86;
}

uint32_t lynx__eeprom_data_size(uint8_t config)
{
    switch (config & 0x07u) {
    case LYNX__EEPROM_93C46:
        return 128u;
    case LYNX__EEPROM_93C66:
        return 512u;
    case LYNX__EEPROM_93C86:
        return 2048u;
    default:
        return 0u;
    }
}

/* The 16-bit organization uses 6/8/10 address bits for 93C46/66/86; the 8-bit
   organization adds one address bit. */
uint8_t lynx__eeprom_addr_bits(uint8_t config)
{
    uint8_t bits;
    switch (config & 0x07u) {
    case LYNX__EEPROM_93C46:
        bits = 6u;
        break;
    case LYNX__EEPROM_93C66:
        bits = 8u;
        break;
    case LYNX__EEPROM_93C86:
        bits = 10u;
        break;
    default:
        return 0u;
    }
    if ((config & LYNX__EEPROM_ORG8) != 0u) {
        bits = (uint8_t)(bits + 1u);
    }
    return bits;
}

uint8_t lynx__eeprom_data_bits(uint8_t config)
{
    return (config & LYNX__EEPROM_ORG8) != 0u ? 8u : 16u;
}

void lynx__eeprom_reset(struct lynx_machine *m)
{
    memset(&m->eeprom, 0, sizeof m->eeprom);
}

void lynx__eeprom_configure(struct lynx_machine *m, uint8_t config)
{
    lynx__eeprom_reset(m);
    m->eeprom.config = config;
}

/* The READ output bit is derived from the current bit count. The command-final
   falling edge is a non-advancing dummy, so before the first read clock
   (bit_count 0) the MSB stays presented; after the first read-clock rising
   edge (bit_count 1) the same MSB is sampled. Each further rising edge advances
   the index, and once every data bit is presented the LSB remains. */
static uint8_t eeprom_read_output_bit(const lynx__eeprom_state *e)
{
    const uint8_t data_bits = lynx__eeprom_data_bits(e->config);
    uint32_t index;
    if (e->bit_count == 0u) {
        index = (uint32_t)data_bits - 1u;
    } else if (e->bit_count <= data_bits) {
        index = (uint32_t)data_bits - (uint32_t)e->bit_count;
    } else {
        index = 0u;
    }
    return (uint8_t)((e->shift >> index) & 1u);
}

/* A side-effect-free view of the IODAT read path. When a device is present and
   the guest has bit 4 set to input, the device output replaces the latch bit:
   low while busy, the current READ bit in the READ phase, high otherwise. */
uint8_t lynx__eeprom_iodat_peek(const struct lynx_machine *m)
{
    const lynx__eeprom_state *e = &m->eeprom;
    if (e->config == 0u || (m->cart.iodir & 0x10u) != 0u) {
        return m->cart.iodat;
    }
    uint8_t output;
    if (e->busy_until != 0u && m->guest_ticks < e->busy_until) {
        output = 0u;
    } else if (e->phase == LYNX__EEPROM_PHASE_READ) {
        output = eeprom_read_output_bit(e);
    } else {
        output = 1u;
    }
    return (uint8_t)((m->cart.iodat & 0xEFu) | (uint8_t)(output << 4));
}

/* SHA-256 over the save-key domain literal, payload_sha256 and config. The
   payload digest is the normalized descriptor digest, so a cosmetic header
   edit keeps the key; byte 60 is excluded from the digest, so the config byte
   enters the key separately. */
void lynx__eeprom_key(const struct lynx_machine *m, uint8_t out[32])
{
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, eeprom_key_domain, sizeof eeprom_key_domain - 1u);
    lynx__sha256_update(&hash, m->payload_sha256, sizeof m->payload_sha256);
    lynx__sha256_update(&hash, &m->eeprom.config, 1u);
    lynx__sha256_final(&hash, out);
}

static uint16_t eeprom_unit_read(const lynx__eeprom_state *e)
{
    if (lynx__eeprom_data_bits(e->config) == 8u) {
        return e->data[e->address];
    }
    const uint32_t low = (uint32_t)e->address * 2u;
    return (uint16_t)((uint16_t)e->data[low] |
                      ((uint16_t)e->data[low + 1u] << 8));
}

static void eeprom_unit_write(lynx__eeprom_state *e, uint16_t value)
{
    if (lynx__eeprom_data_bits(e->config) == 8u) {
        e->data[e->address] = (uint8_t)(value & 0xFFu);
        return;
    }
    const uint32_t low = (uint32_t)e->address * 2u;
    e->data[low] = (uint8_t)(value & 0xFFu);
    e->data[low + 1u] = (uint8_t)(value >> 8);
}

static void eeprom_unit_erase(lynx__eeprom_state *e)
{
    eeprom_unit_write(e, lynx__eeprom_data_bits(e->config) == 8u ? 0x00FFu
                                                                 : 0xFFFFu);
}

static uint64_t eeprom_busy_until(uint64_t tick)
{
    return tick > UINT64_MAX - LYNX__EEPROM_BUSY_TICKS
               ? UINT64_MAX
               : tick + LYNX__EEPROM_BUSY_TICKS;
}

/* Decode a completed command frame. shift holds start + two opcode bits +
   addr_bits address bits, most significant first. EWEN and EWDS are opcode 00
   distinguished by the top two address bits: 11 enables and 00 disables. That
   datasheet form accepts both the pinned 93C46 driver's 110000 field and the
   all-ones field the pinned 93C66/86 drivers send. Every other opcode-00
   address is ignored until CS falls. */
static void eeprom_decode_command(lynx__eeprom_state *e, uint64_t tick)
{
    const uint8_t addr_bits = lynx__eeprom_addr_bits(e->config);
    const uint32_t command_len = 1u + 2u + (uint32_t)addr_bits;
    const uint8_t start = (uint8_t)(((uint32_t)e->shift >> (command_len - 1u)) & 1u);
    const uint8_t opcode = (uint8_t)(((uint32_t)e->shift >> addr_bits) & 0x03u);
    const uint16_t address =
        (uint16_t)(e->shift & (uint16_t)((1u << addr_bits) - 1u));

    if (start == 0u) {
        e->phase = LYNX__EEPROM_PHASE_IDLE;
        e->bit_count = 0u;
        e->shift = 0u;
        return;
    }
    switch (opcode) {
    case 0x02u: /* READ: 10 */
        e->address = address;
        e->shift = eeprom_unit_read(e);
        e->bit_count = 0u;
        e->phase = LYNX__EEPROM_PHASE_READ;
        break;
    case 0x01u: /* WRITE: 01 */
        e->address = address;
        e->shift = 0u;
        e->bit_count = 0u;
        e->phase = LYNX__EEPROM_PHASE_WRITE_DATA;
        break;
    case 0x03u: /* ERASE: 11 */
        if (e->ewen != 0u) {
            eeprom_unit_erase(e);
            e->busy_until = eeprom_busy_until(tick);
        }
        e->phase = LYNX__EEPROM_PHASE_IDLE;
        e->bit_count = 0u;
        e->shift = 0u;
        break;
    default: { /* opcode 00: EWEN or EWDS */
        const uint8_t top_two =
            (uint8_t)((address >> (addr_bits - 2u)) & 0x03u);
        if (top_two == 0x03u) {
            e->ewen = 1u;
        } else if (top_two == 0x00u) {
            e->ewen = 0u;
        }
        e->phase = LYNX__EEPROM_PHASE_IDLE;
        e->bit_count = 0u;
        e->shift = 0u;
        break;
    }
    }
}

void lynx__eeprom_pins(struct lynx_machine *m, uint8_t cs, uint8_t clk,
                       uint8_t di, uint64_t tick)
{
    lynx__eeprom_state *e = &m->eeprom;
    if (e->config == 0u) {
        e->cs = cs;
        e->clk = clk;
        e->di = di;
        return;
    }
    if (e->busy_until != 0u && tick >= e->busy_until) {
        e->busy_until = 0u;
    }
    if (cs != 0u && e->cs == 0u) {
        /* CS rising starts a command frame. A frame raised while the device is
           still busy is ignored entirely until CS falls again. */
        e->phase = LYNX__EEPROM_PHASE_COMMAND;
        e->bit_count = 0u;
        e->shift = 0u;
        e->busy_ignore = (uint8_t)(e->busy_until != 0u ? 1u : 0u);
    } else if (cs == 0u && e->cs != 0u) {
        /* CS falling aborts a partial command and ends a busy window. */
        e->phase = LYNX__EEPROM_PHASE_IDLE;
        e->bit_count = 0u;
        e->shift = 0u;
        e->busy_ignore = 0u;
    } else if (cs != 0u && e->busy_ignore == 0u) {
        if (clk != 0u && e->clk == 0u) {
            /* CLK rising: sample DI in COMMAND and WRITE_DATA, advance the READ
               index. */
            if (e->phase == LYNX__EEPROM_PHASE_COMMAND ||
                e->phase == LYNX__EEPROM_PHASE_WRITE_DATA) {
                e->shift = (uint16_t)((e->shift << 1) | di);
                e->bit_count = (uint8_t)(e->bit_count + 1u);
                if (e->phase == LYNX__EEPROM_PHASE_COMMAND) {
                    const uint8_t addr_bits = lynx__eeprom_addr_bits(e->config);
                    const uint8_t command_len =
                        (uint8_t)(1u + 2u + addr_bits);
                    if (e->bit_count == command_len) {
                        eeprom_decode_command(e, tick);
                    }
                }
            } else if (e->phase == LYNX__EEPROM_PHASE_READ) {
                const uint8_t data_bits = lynx__eeprom_data_bits(e->config);
                if (e->bit_count < data_bits) {
                    e->bit_count = (uint8_t)(e->bit_count + 1u);
                }
            }
        } else if (clk == 0u && e->clk != 0u) {
            /* CLK falling: the command-final edge and every READ edge are
               non-advancing dummies; the WRITE data-end commits. */
            if (e->phase == LYNX__EEPROM_PHASE_WRITE_DATA) {
                const uint8_t data_bits = lynx__eeprom_data_bits(e->config);
                if (e->bit_count >= data_bits) {
                    if (e->ewen != 0u) {
                        eeprom_unit_write(e, e->shift);
                        e->busy_until = eeprom_busy_until(tick);
                    }
                    e->phase = LYNX__EEPROM_PHASE_IDLE;
                    e->bit_count = 0u;
                    e->shift = 0u;
                }
            }
        }
    }
    e->cs = cs;
    e->clk = clk;
    e->di = di;
}

/* The format-11 EEPROM region writer. A no-device machine (config 0) writes
   the whole region zero, which preserves every Phase 13 blob. busy_until is
   stored raw: the restored guest tick equals the saved tick, so the value
   round-trips exactly and an expired value is inert. */
void lynx__eeprom_snapshot_write(uint8_t out[LYNX__SNAPSHOT_EEPROM_LEN],
                                 const struct lynx_machine *m)
{
    memset(out, 0, LYNX__SNAPSHOT_EEPROM_LEN);
    if (m == NULL || m->eeprom.config == 0u) {
        return;
    }
    const lynx__eeprom_state *e = &m->eeprom;
    memcpy(out + LYNX__EEPROM_SNAPSHOT_DATA_OFFSET, e->data, LYNX__EEPROM_DATA_MAX);
    uint8_t *record = out + LYNX__EEPROM_SNAPSHOT_STATE_OFFSET;
    record[EE_S_CONFIG] = e->config;
    record[EE_S_PHASE] = e->phase;
    record[EE_S_BIT_COUNT] = e->bit_count;
    record[EE_S_BUSY_IGNORE] = e->busy_ignore;
    eeprom_put_le16(record + EE_S_SHIFT, e->shift);
    eeprom_put_le16(record + EE_S_ADDRESS, e->address);
    record[EE_S_EWEN] = e->ewen;
    record[EE_S_CS] = e->cs;
    record[EE_S_CLK] = e->clk;
    record[EE_S_DI] = e->di;
    eeprom_put_le64(record + EE_S_BUSY_UNTIL, e->busy_until);
}

/* The format-11 EEPROM region reader. A no-device machine requires the whole
   region zero and leaves the candidate all zero. Otherwise the data bytes and
   the 64-byte state record are decoded and validated before the caller's single
   apply step. Every state the writer produces is accepted: phase IDLE with
   bit_count 0, phase COMMAND with bit_count below the command length (a
   busy-ignore window is a COMMAND frame with bit_count 0 and CS high), phase
   READ or WRITE_DATA with bit_count at most the data width (the commit falling
   edge is still pending), and an expired raw busy_until. Unreachable states are
   refused. busy_until has no lower bound because the state machine clears an
   expired value without clearing busy_ignore. */
bool lynx__eeprom_snapshot_read(struct lynx__eeprom_state *state,
                                const uint8_t in[LYNX__SNAPSHOT_EEPROM_LEN],
                                uint8_t config,
                                const struct lynx__cart_state *cart,
                                uint64_t ticks)
{
    if (state == NULL || in == NULL || cart == NULL) {
        return false;
    }
    memset(state, 0, sizeof *state);
    if (config == 0u) {
        return eeprom_bytes_zero(in, LYNX__SNAPSHOT_EEPROM_LEN);
    }
    const uint8_t *data = in + LYNX__EEPROM_SNAPSHOT_DATA_OFFSET;
    const uint8_t *record = in + LYNX__EEPROM_SNAPSHOT_STATE_OFFSET;
    if (!eeprom_bytes_zero(record + EE_S_RESERVED_1,
                           EE_S_BUSY_UNTIL - EE_S_RESERVED_1) ||
        !eeprom_bytes_zero(record + EE_S_RESERVED_2, EE_S_END - EE_S_RESERVED_2) ||
        !eeprom_bytes_zero(in + LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET,
                           LYNX__EEPROM_SNAPSHOT_SPARE_LEN)) {
        return false;
    }
    const uint8_t state_config = record[EE_S_CONFIG];
    if (state_config != config) {
        return false;
    }
    const uint8_t phase = record[EE_S_PHASE];
    const uint8_t bit_count = record[EE_S_BIT_COUNT];
    const uint8_t busy_ignore = record[EE_S_BUSY_IGNORE];
    const uint16_t shift = eeprom_get_le16(record + EE_S_SHIFT);
    const uint16_t address = eeprom_get_le16(record + EE_S_ADDRESS);
    const uint8_t ewen = record[EE_S_EWEN];
    const uint8_t cs = record[EE_S_CS];
    const uint8_t clk = record[EE_S_CLK];
    const uint8_t di = record[EE_S_DI];
    const uint64_t busy_until = eeprom_get_le64(record + EE_S_BUSY_UNTIL);
    const uint8_t addr_bits = lynx__eeprom_addr_bits(config);
    const uint8_t data_bits = lynx__eeprom_data_bits(config);
    const uint32_t data_size = lynx__eeprom_data_size(config);

    if (phase > LYNX__EEPROM_PHASE_WRITE_DATA) {
        return false;
    }
    if (busy_ignore > 1u) {
        return false;
    }
    /* A CS rising edge while busy starts a COMMAND frame that ignores every bit
       until CS falls; the writer sets busy_ignore only on that rising edge, so
       the stored CS is high and the frame has not shifted a bit yet. */
    if (busy_ignore != 0u &&
        (phase != LYNX__EEPROM_PHASE_COMMAND || bit_count != 0u || cs != 1u)) {
        return false;
    }
    if (ewen > 1u || cs > 1u || clk > 1u || di > 1u) {
        return false;
    }
    if ((uint32_t)address >= (UINT32_C(1) << addr_bits)) {
        return false;
    }
    if (busy_until != 0u) {
        const uint64_t bound = ticks > UINT64_MAX - LYNX__EEPROM_BUSY_TICKS
                                   ? UINT64_MAX
                                   : ticks + LYNX__EEPROM_BUSY_TICKS;
        if (busy_until > bound) {
            return false;
        }
    }
    switch (phase) {
    case LYNX__EEPROM_PHASE_IDLE:
        if (bit_count != 0u) {
            return false;
        }
        break;
    case LYNX__EEPROM_PHASE_COMMAND: {
        const uint8_t command_len = (uint8_t)(1u + 2u + addr_bits);
        /* The writer decodes on the rising edge that reaches command_len, so a
           stored frame never holds that many bits. */
        if (bit_count >= command_len) {
            return false;
        }
        /* A partial frame shifts in from zero, so it cannot set a bit above its
           own count. bit_count 16 would shift past the 16-bit register. */
        if (bit_count < 16u && shift >= (uint16_t)(1u << bit_count)) {
            return false;
        }
        break;
    }
    case LYNX__EEPROM_PHASE_READ:
        if (bit_count > data_bits) {
            return false;
        }
        break;
    default: /* LYNX__EEPROM_PHASE_WRITE_DATA */
        if (bit_count > data_bits) {
            return false;
        }
        break;
    }
    /* The unused tail beyond the device size must be zero. */
    if (!eeprom_bytes_zero(data + data_size,
                           LYNX__EEPROM_DATA_MAX - data_size)) {
        return false;
    }
    /* The stored pin levels must agree with the restored cart record. */
    if (cs != (uint8_t)((cart->counter >> 7) & 1u) ||
        clk != (uint8_t)((cart->counter >> 1) & 1u) ||
        di != (uint8_t)((cart->iodat >> 4) & 1u)) {
        return false;
    }

    memcpy(state->data, data, LYNX__EEPROM_DATA_MAX);
    state->config = state_config;
    state->phase = phase;
    state->bit_count = bit_count;
    state->busy_ignore = busy_ignore;
    state->shift = shift;
    state->address = address;
    state->ewen = ewen;
    state->cs = cs;
    state->clk = clk;
    state->di = di;
    state->busy_until = busy_until;
    return true;
}

/* Public save surface. Both directions copy; no caller pointer is retained and
   no file is opened. A key mismatch is LYNX_ERR_SAVE_KEY, a wrong length or a
   key/byte span that overlaps the instance is LYNX_ERR_ARGUMENT, a machine
   without a device is LYNX_ERR_UNAVAILABLE, and a load is accepted only while
   the device is idle. */
lynx_status lynx_eeprom_key(const lynx_machine *m, uint8_t out[32])
{
    if (m == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!eeprom_machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (eeprom_ranges_overlap(out, 32u, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    if (m->eeprom.config == 0u) {
        return LYNX_ERR_UNAVAILABLE;
    }
    lynx__eeprom_key(m, out);
    return LYNX_OK;
}

lynx_status lynx_eeprom_load(lynx_machine *m, const uint8_t key[32],
                             const uint8_t *bytes, size_t len)
{
    if (m == NULL || key == NULL || bytes == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!eeprom_machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (eeprom_ranges_overlap(bytes, len, m, sizeof *m) ||
        eeprom_ranges_overlap(key, 32u, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    const uint8_t config = m->eeprom.config;
    if (config == 0u) {
        return LYNX_ERR_UNAVAILABLE;
    }
    if (len != (size_t)lynx__eeprom_data_size(config)) {
        return LYNX_ERR_ARGUMENT;
    }
    if (m->eeprom.phase != LYNX__EEPROM_PHASE_IDLE ||
        m->eeprom.busy_until > m->guest_ticks) {
        return LYNX_ERR_STATE;
    }
    uint8_t expected[32];
    lynx__eeprom_key(m, expected);
    if (memcmp(key, expected, sizeof expected) != 0) {
        return LYNX_ERR_SAVE_KEY;
    }
    memset(m->eeprom.data, 0, sizeof m->eeprom.data);
    memcpy(m->eeprom.data, bytes, len);
    m->eeprom.phase = LYNX__EEPROM_PHASE_IDLE;
    m->eeprom.bit_count = 0u;
    m->eeprom.shift = 0u;
    m->eeprom.address = 0u;
    m->eeprom.ewen = 0u;
    m->eeprom.busy_until = 0u;
    return LYNX_OK;
}

lynx_status lynx_eeprom_save(const lynx_machine *m, const uint8_t key[32],
                             uint8_t *out, size_t len)
{
    if (m == NULL || key == NULL || out == NULL) {
        return LYNX_ERR_ARGUMENT;
    }
    if (!eeprom_machine_valid(m)) {
        return LYNX_ERR_STATE;
    }
    if (eeprom_ranges_overlap(out, len, m, sizeof *m) ||
        eeprom_ranges_overlap(key, 32u, m, sizeof *m)) {
        return LYNX_ERR_ARGUMENT;
    }
    const uint8_t config = m->eeprom.config;
    if (config == 0u) {
        return LYNX_ERR_UNAVAILABLE;
    }
    if (len != (size_t)lynx__eeprom_data_size(config)) {
        return LYNX_ERR_ARGUMENT;
    }
    uint8_t expected[32];
    lynx__eeprom_key(m, expected);
    if (memcmp(key, expected, sizeof expected) != 0) {
        return LYNX_ERR_SAVE_KEY;
    }
    memcpy(out, m->eeprom.data, len);
    return LYNX_OK;
}
