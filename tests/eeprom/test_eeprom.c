/* EEPROM device and save-surface tests. One executable, one case per CTest
   entry: `lynx-test-eeprom <case>`. An unknown case exits 2, so a typo in
   tests.cmake fails instead of passing.

   The cases drive the device through the real cart seam: the white-box helpers
   below perform the same RCART0/SYSCTL1/IODAT/IODIR accesses the pinned cc65
   drivers do, so the production edge model is exercised end to end. */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "internal.h"
#include "lynxplosion.h"
#include "sha256.h"

#define CHECK_NAMED(cond, name)                                                                     \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT %s failed\n", (name));                                         \
            check_failures++;                                                                      \
        }                                                                                          \
    } while (0)

/* The instance owns a 512 KiB cart image and a 2,048-byte EEPROM array, so the
   machine buffers live at file scope. */
static _Alignas(max_align_t) unsigned char eeprom_storage[sizeof(struct lynx_machine)];
static _Alignas(max_align_t) unsigned char plain_storage[sizeof(struct lynx_machine)];

/* A synthetic .lnx 64-byte header, modeled on tests/api/test_api.c. */
static void make_lnx_header(uint8_t *image, uint16_t page0, uint16_t page1,
                            uint16_t version)
{
    memset(image, 0, 64u);
    image[0] = 'L';
    image[1] = 'Y';
    image[2] = 'N';
    image[3] = 'X';
    image[4] = (uint8_t)(page0 & 0xFFu);
    image[5] = (uint8_t)(page0 >> 8);
    image[6] = (uint8_t)(page1 & 0xFFu);
    image[7] = (uint8_t)(page1 >> 8);
    image[8] = (uint8_t)(version & 0xFFu);
    image[9] = (uint8_t)(version >> 8);
}

#define EEPROM_LNX_CAPACITY (512u * 256u)

/* A full-capacity synthetic .lnx with byte 60 set to the selector. The cart
   reset vector at capacity-4 is 0xFE00 and a JMP $FE00 stub sits at the start
   of the ROM window. Returns NULL on allocation failure. */
static uint8_t *make_lnx_image(uint8_t selector)
{
    const size_t capacity = EEPROM_LNX_CAPACITY;
    uint8_t *image = calloc(64u + capacity, 1u);
    if (image == NULL) {
        return NULL;
    }
    make_lnx_header(image, 512u, 0u, 1u);
    image[60] = selector;
    image[64u + capacity - LYNX__CART_ROM_WINDOW] = 0x4Cu;     /* JMP $FE00 */
    image[64u + capacity - LYNX__CART_ROM_WINDOW + 1u] = 0x00u;
    image[64u + capacity - LYNX__CART_ROM_WINDOW + 2u] = 0xFEu;
    image[64u + capacity - 4u] = 0x00u;                        /* vector 0xFE00 */
    image[64u + capacity - 3u] = 0xFEu;
    return image;
}

static lynx_machine *init_machine(void *storage)
{
    lynx_config cfg;
    lynx_config_default(&cfg);
    lynx_machine *m = NULL;
    CHECK_EQ_U64(lynx_machine_init(storage, sizeof(struct lynx_machine), &cfg, &m),
                 LYNX_OK);
    return m;
}

/* ---- White-box pin driver -------------------------------------------------
   A cart store is one granted RCART0 access and its trailing edge: the counter
   advances by one, and the production seam hands the new CS/CLK/DI levels to
   the device. One clock bit costs four stores (two to raise CLK, two to lower
   it). */

static void cart_store(lynx_machine *m, uint64_t *tick)
{
    uint8_t result = 0u;
    const uint64_t end = *tick + 1u;
    CHECK(lynx__cart_access(m, LYNX__CART_RCART0, 0u, true, end, &result));
    lynx__cart_event(m, end);
    *tick = end;
}

static void cs_high(lynx_machine *m, uint64_t *tick)
{
    for (int i = 0; i < 128; i++) {
        cart_store(m, tick);
    }
}

static void cs_low(lynx_machine *m)
{
    CHECK(lynx__cart_io_write(m, LYNX__CART_SYSCTL1, 3u));
    CHECK(lynx__cart_io_write(m, LYNX__CART_SYSCTL1, 2u));
}

static void send_bit(lynx_machine *m, uint64_t *tick, uint8_t bit)
{
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODIR, 0x1Au));
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODAT,
                              (uint8_t)((bit != 0u ? 0x10u : 0x00u) | 0x0Bu)));
    for (int i = 0; i < 4; i++) {
        cart_store(m, tick);
    }
}

static uint8_t read_bit(lynx_machine *m, uint64_t *tick)
{
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODIR, 0x0Au));
    for (int i = 0; i < 4; i++) {
        cart_store(m, tick);
    }
    m->guest_ticks = *tick;
    return (uint8_t)((lynx__cart_io_peek(m, LYNX__CART_IODAT) >> 4) & 1u);
}

static void begin_command(lynx_machine *m, uint64_t *tick)
{
    cs_low(m);
    cs_high(m, tick);
}

static void send_frame(lynx_machine *m, uint64_t *tick, uint8_t start,
                       uint8_t opcode, uint16_t address)
{
    const uint8_t addr_bits = lynx__eeprom_addr_bits(m->eeprom.config);
    send_bit(m, tick, start);
    send_bit(m, tick, (uint8_t)((opcode >> 1) & 1u));
    send_bit(m, tick, (uint8_t)(opcode & 1u));
    for (uint8_t i = addr_bits; i > 0u; i--) {
        send_bit(m, tick, (uint8_t)(((uint32_t)address >> (uint32_t)(i - 1u)) & 1u));
    }
}

static void send_command(lynx_machine *m, uint64_t *tick, uint8_t opcode,
                         uint16_t address)
{
    send_frame(m, tick, 1u, opcode, address);
}

static void send_data(lynx_machine *m, uint64_t *tick, uint16_t value)
{
    const uint8_t data_bits = lynx__eeprom_data_bits(m->eeprom.config);
    for (uint8_t i = data_bits; i > 0u; i--) {
        send_bit(m, tick, (uint8_t)(((uint32_t)value >> (uint32_t)(i - 1u)) & 1u));
    }
}

static uint16_t read_data(lynx_machine *m, uint64_t *tick)
{
    const uint8_t data_bits = lynx__eeprom_data_bits(m->eeprom.config);
    uint16_t value = 0u;
    for (uint8_t i = 0u; i < data_bits; i++) {
        value = (uint16_t)((uint16_t)(value << 1) | read_bit(m, tick));
    }
    return value;
}

/* Raises CS while the device may still be busy (the CS-high window is ignored
   until CS falls), then advances guest time one tick at a time until the DO
   line reads high. Returns the elapsed ticks from busy_start. */
static uint64_t poll_ready(lynx_machine *m, uint64_t *tick, uint64_t busy_start)
{
    cs_high(m, tick);
    /* The guest reads DO on IODAT bit 4 only while IODIR bit 4 is an input. */
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODIR, 0x0Au));
    m->guest_ticks = *tick;
    const uint64_t limit = busy_start + LYNX__EEPROM_BUSY_TICKS + 4096u;
    while (((lynx__cart_io_peek(m, LYNX__CART_IODAT) >> 4) & 1u) == 0u) {
        if (m->guest_ticks >= limit) {
            break;
        }
        m->guest_ticks++;
        *tick = m->guest_ticks;
    }
    CHECK_NAMED(((lynx__cart_io_peek(m, LYNX__CART_IODAT) >> 4) & 1u) == 1u,
                "eeprom.busy.ready");
    cs_low(m);
    return m->guest_ticks - busy_start;
}

/* Polls ready and reports the elapsed guest ticks measured from the tick the
   write or erase committed, which is the absolute busy start. */
static uint64_t poll_busy(lynx_machine *m, uint64_t *tick)
{
    CHECK_NAMED(m->eeprom.busy_until >= LYNX__EEPROM_BUSY_TICKS,
                "eeprom.busy.set");
    const uint64_t busy_start = m->eeprom.busy_until - LYNX__EEPROM_BUSY_TICKS;
    return poll_ready(m, tick, busy_start);
}

static void expected_key(const lynx_machine *m, uint8_t out[32])
{
    static const uint8_t domain[] = "lynxplosion.save-key.v1";
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, domain, sizeof domain - 1u);
    lynx__sha256_update(&hash, m->payload_sha256, sizeof m->payload_sha256);
    const uint8_t config = m->eeprom.config;
    lynx__sha256_update(&hash, &config, 1u);
    lynx__sha256_final(&hash, out);
}

/* Loads a synthetic `.lnx` whose byte 60 is the selector and asserts the
   device came up under that config. */
static void load_config(lynx_machine *m, uint8_t selector)
{
    uint8_t *image = make_lnx_image(selector);
    if (image == NULL) {
        CHECK(0 && "cannot allocate the synthetic .lnx");
        return;
    }
    CHECK_EQ_U64(lynx_load_lnx(m, image, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
    free(image);
    CHECK_EQ_U64(m->eeprom.config, selector);
}

/* ---- Cases --------------------------------------------------------------- */

static void case_roundtrip(void)
{
    lynx_machine *m = init_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    uint8_t *image = make_lnx_image(LYNX__EEPROM_93C46);
    if (image == NULL) {
        CHECK(0 && "cannot allocate the synthetic .lnx");
        return;
    }
    CHECK_EQ_U64(lynx_load_lnx(m, image, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
    free(image);
    CHECK_EQ_U64(m->eeprom.config, LYNX__EEPROM_93C46);
    CHECK_EQ_U64(m->cart.present, 1u);

    uint64_t tick = 0u;

    /* EWEN with the pinned 93C46 110000 address field. */
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x30u);
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.ewen, 1u);

    /* One full clock bit costs four RCART0 accesses: CS is at counter 128 and
       one bit leaves it at 132. */
    begin_command(m, &tick);
    CHECK_EQ_U64(m->cart.counter, 128u);
    send_bit(m, &tick, 1u);
    CHECK_EQ_U64(m->cart.counter, 132u);
    cs_low(m);

    /* WRITE word 0 = 0x1234 (16-bit little-endian at data[0..1]). */
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 0u);
    send_data(m, &tick, 0x1234u);
    const uint64_t commit = tick;
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.busy_until, commit + LYNX__EEPROM_BUSY_TICKS);
    CHECK_EQ_HEX(m->eeprom.data[0], 0x34u);
    CHECK_EQ_HEX(m->eeprom.data[1], 0x12u);
    const uint64_t elapsed = poll_ready(m, &tick, commit);
    CHECK_NAMED(elapsed >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");

    /* READ word 0 returns the written word. */
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 0u);
    const uint16_t value = read_data(m, &tick);
    cs_low(m);
    CHECK_EQ_HEX(value, 0x1234u);

    /* The key covers the domain literal, the payload digest and config. */
    uint8_t key[32];
    uint8_t expected[32];
    CHECK_EQ_U64(lynx_eeprom_key(m, key), LYNX_OK);
    expected_key(m, expected);
    CHECK(memcmp(key, expected, sizeof key) == 0);

    uint8_t out[128];
    CHECK_EQ_U64(lynx_eeprom_save(m, key, out, sizeof out), LYNX_OK);
    CHECK_EQ_HEX(out[0], 0x34u);
    CHECK_EQ_HEX(out[1], 0x12u);
    for (size_t i = 2u; i < sizeof out; i++) {
        CHECK_EQ_U64(out[i], 0u);
    }

    /* A key mismatch and a wrong length are distinct refusals. */
    uint8_t wrong[32];
    memcpy(wrong, key, sizeof wrong);
    wrong[0] = (uint8_t)(wrong[0] ^ 0xFFu);
    CHECK_EQ_U64(lynx_eeprom_save(m, wrong, out, sizeof out), LYNX_ERR_SAVE_KEY);
    CHECK_EQ_U64(lynx_eeprom_save(m, key, out, 127u), LYNX_ERR_ARGUMENT);

    /* A machine with no EEPROM device reports the save surface unavailable. */
    lynx_machine *plain = init_machine(plain_storage);
    if (plain != NULL) {
        CHECK_EQ_U64(lynx_eeprom_key(plain, key), LYNX_ERR_UNAVAILABLE);
        CHECK_EQ_U64(lynx_eeprom_save(plain, key, out, sizeof out),
                     LYNX_ERR_UNAVAILABLE);
    }
}

/* Every device and both organizations run the full command matrix: EWEN,
   WRITE, READ, ERASE, EWDS and the write/erase-while-disabled refusals. The
   address width is 6/8/10 (16-bit) or 7/9/11 (8-bit) and the data width is 16
   or 8. */
static void case_commands(void)
{
    static const uint8_t configs[] = {
        LYNX__EEPROM_93C46,
        LYNX__EEPROM_93C66,
        LYNX__EEPROM_93C86,
        0x81u, /* 93C46, 8-bit organization */
        0x83u, /* 93C66, 8-bit organization */
        0x85u, /* 93C86, 8-bit organization */
    };

    for (size_t c = 0u; c < sizeof configs / sizeof configs[0]; c++) {
        const uint8_t config = configs[c];
        const uint8_t addr_bits = lynx__eeprom_addr_bits(config);
        const uint8_t data_bits = lynx__eeprom_data_bits(config);
        const uint16_t all_ones = (uint16_t)((1u << addr_bits) - 1u);
        const uint16_t w0 = data_bits == 8u ? 0x34u : 0x1234u;
        const uint16_t w1 = data_bits == 8u ? 0xA5u : 0xABCDu;
        const uint16_t w2 = data_bits == 8u ? 0x3Cu : 0x0F0Fu;
        const uint16_t erased = data_bits == 8u ? 0xFFu : 0xFFFFu;

        lynx_machine *m = init_machine(eeprom_storage);
        if (m == NULL) {
            return;
        }
        load_config(m, config);
        uint64_t tick = 0u;

        /* EWEN with the all-ones address field the pinned 93C66/86 drivers
           send. */
        begin_command(m, &tick);
        send_command(m, &tick, 0u, all_ones);
        cs_low(m);
        CHECK_EQ_U64(m->eeprom.ewen, 1u);

        /* WRITE unit 0; the busy window is at least the named policy. */
        begin_command(m, &tick);
        send_command(m, &tick, 1u, 0u);
        send_data(m, &tick, w0);
        cs_low(m);
        const uint64_t busy0 = poll_busy(m, &tick);
        CHECK_NAMED(busy0 >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");
        CHECK_EQ_HEX(m->eeprom.data[0], 0x34u);
        if (data_bits == 16u) {
            CHECK_EQ_HEX(m->eeprom.data[1], 0x12u);
        }

        /* READ unit 0 returns the written unit. */
        begin_command(m, &tick);
        send_command(m, &tick, 2u, 0u);
        CHECK_EQ_HEX(read_data(m, &tick), w0);
        cs_low(m);

        /* WRITE unit 1, then ERASE it and read back all ones. */
        begin_command(m, &tick);
        send_command(m, &tick, 1u, 1u);
        send_data(m, &tick, w1);
        cs_low(m);
        const uint64_t busy1 = poll_busy(m, &tick);
        CHECK_NAMED(busy1 >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");
        CHECK_EQ_HEX(m->eeprom.data[(size_t)1u * (data_bits == 16u ? 2u : 1u)],
                     (uint8_t)(w1 & 0xFFu));

        begin_command(m, &tick);
        send_command(m, &tick, 3u, 1u);
        cs_low(m);
        const uint64_t busy2 = poll_busy(m, &tick);
        CHECK_NAMED(busy2 >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");
        begin_command(m, &tick);
        send_command(m, &tick, 2u, 1u);
        CHECK_EQ_HEX(read_data(m, &tick), erased);
        cs_low(m);

        /* EWDS: a write and an erase leave the array unchanged. */
        begin_command(m, &tick);
        send_command(m, &tick, 0u, 0u);
        cs_low(m);
        CHECK_EQ_U64(m->eeprom.ewen, 0u);

        begin_command(m, &tick);
        send_command(m, &tick, 3u, 0u);
        cs_low(m);
        CHECK_EQ_U64(m->eeprom.busy_until, 0u);
        begin_command(m, &tick);
        send_command(m, &tick, 2u, 0u);
        CHECK_EQ_HEX(read_data(m, &tick), w0);
        cs_low(m);

        begin_command(m, &tick);
        send_command(m, &tick, 1u, 2u);
        send_data(m, &tick, w2);
        cs_low(m);
        CHECK_EQ_U64(m->eeprom.busy_until, 0u);
        begin_command(m, &tick);
        send_command(m, &tick, 2u, 2u);
        CHECK_EQ_HEX(read_data(m, &tick), 0u);
        cs_low(m);
    }

    lynx_machine *m = init_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    load_config(m, LYNX__EEPROM_93C46);
    uint64_t tick = 0u;

    /* A CS falling edge mid-command aborts the partial frame. */
    begin_command(m, &tick);
    send_bit(m, &tick, 1u);
    send_bit(m, &tick, 1u);
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_IDLE);

    /* The pinned 93C46 driver's 110000 EWEN field enables a write; so does the
       all-ones field. */
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x30u);
    cs_low(m);
    CHECK_NAMED(m->eeprom.ewen == 1u, "eeprom.ewen.93c46");
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 0u);
    send_data(m, &tick, 0x1234u);
    cs_low(m);
    poll_busy(m, &tick);
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 0u);
    CHECK_EQ_HEX(read_data(m, &tick), 0x1234u);
    cs_low(m);

    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0u);
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.ewen, 0u);
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x3Fu);
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.ewen, 1u);

    /* A zero start bit is ignored; the next valid command works. */
    begin_command(m, &tick);
    send_frame(m, &tick, 0u, 1u, 0u);
    send_data(m, &tick, 0x5555u);
    cs_low(m);
    CHECK_EQ_HEX(m->eeprom.data[0], 0x34u);
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 0u);
    CHECK_EQ_HEX(read_data(m, &tick), 0x1234u);
    cs_low(m);

    /* An opcode-00 address whose top two bits are 01 is neither EWEN nor
       EWDS, so the latch is unchanged and the next command works. */
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x10u);
    cs_low(m);
    CHECK_EQ_U64(m->eeprom.ewen, 1u);
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 0u);
    CHECK_EQ_HEX(read_data(m, &tick), 0x1234u);
    cs_low(m);

    /* A command raised while the device is busy is ignored until CS falls. */
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 1u);
    send_data(m, &tick, 0xABCDu);
    cs_low(m);
    CHECK_NAMED(m->eeprom.busy_until != 0u, "eeprom.busy.live");
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 2u);
    send_data(m, &tick, 0x0F0Fu);
    cs_low(m);
    CHECK_EQ_HEX(m->eeprom.data[4], 0x00u);
    CHECK_EQ_HEX(m->eeprom.data[5], 0x00u);
    const uint64_t busy3 = poll_busy(m, &tick);
    CHECK_NAMED(busy3 >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 2u);
    CHECK_EQ_HEX(read_data(m, &tick), 0x0000u);
    cs_low(m);

    /* The counter-to-clock arithmetic: CS is raised at 128 and one clock bit
       costs four RCART0 accesses. */
    lynx_machine *m4 = init_machine(eeprom_storage);
    if (m4 == NULL) {
        return;
    }
    load_config(m4, LYNX__EEPROM_93C46);
    uint64_t tick4 = 0u;
    begin_command(m4, &tick4);
    CHECK_EQ_U64(m4->cart.counter, 128u);
    send_bit(m4, &tick4, 1u);
    CHECK_EQ_U64(m4->cart.counter, 132u);
    cs_low(m4);
}

/* ---- Dispatch ------------------------------------------------------------ */

struct eeprom_case {
    const char *name;
    void (*run)(void);
};

static const struct eeprom_case cases[] = {
    {"roundtrip", case_roundtrip},
    {"commands", case_commands},
};

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: lynx-test-eeprom <case>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        if (strcmp(argv[1], cases[i].name) == 0) {
            cases[i].run();
            CHECK_DONE();
        }
    }
    fprintf(stderr, "lynx-test-eeprom: unknown case %s\n", argv[1]);
    return 2;
}
