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
#include "bundle.h"
#include "internal.h"
#include "lynxplosion.h"
#include "sha256.h"

/* Pinned guest-image identities. The docs.eeprom_claims gate reads these lines
   as the single source, and each eeprom-*.claim content_sha256 must equal the
   matching constant. The 16-bit constants bind to the 93c46-16/93c66-16/
   93c86-16 images, the 8-bit constant to 93c46-8, and the refusal constant to
   the synthetic byte-60 = 2 image. */
static const char EEPROM_93C46_SHA256[] = "6a7c6a80f1a7b765913d53fe58ca9de636bb36483ec4256e8558c3025d8ad1bf";
static const char EEPROM_93C66_SHA256[] = "70be34fb72b0bd292bbe24c05e73f15fd5db71cc991c67fa62cabb8f0bc5deb1";
static const char EEPROM_93C86_SHA256[] = "a90ea6d5707f62b1b4536a7ae3335488c7df2d82c32724b194196119b281741b";
static const char EEPROM_8BIT_SHA256[] = "ad637d4a35d100bd9754ade4a19b6a56a3dcb3054201fa52acee5f16762f1f80";
static const char EEPROM_REFUSAL_SHA256[] = "856d0ff0e25da8b1213df70224a634682b5089ef67febee6081810d0420ffa46";

#define CHECK_NAMED(cond, name)                                                                     \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "ASSERT %s failed\n", (name));                                         \
            check_failures++;                                                                      \
        }                                                                                          \
    } while (0)

/* Hashes one buffer and writes 64 lowercase hex digits. */
static void sha256_hex_buffer(const void *bytes, size_t len, char out[65])
{
    lynx__sha256 hash;
    uint8_t digest[32];
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, bytes, len);
    lynx__sha256_final(&hash, digest);
    lynx__sha256_hex(digest, out);
}

/* Reads one built guest image and asserts its SHA-256 equals the pinned
   constant the matching claim binds to. */
static void assert_image_sha(const char *path, const char *expected,
                             const char *name)
{
    uint8_t *bytes = NULL;
    size_t len = 0u;
    if (bundle_read_lnx(path, &bytes, &len) != 0) {
        CHECK_NAMED(0, name);
        return;
    }
    char hex[65];
    sha256_hex_buffer(bytes, len, hex);
    free(bytes);
    if (strcmp(hex, expected) != 0) {
        fprintf(stderr, "ASSERT %s failed: %s\n", name, hex);
        check_failures++;
    }
}

/* The instance owns a 512 KiB cart image and a 2,048-byte EEPROM array, so the
   machine buffers live at file scope. */
static _Alignas(max_align_t) unsigned char eeprom_storage[sizeof(struct lynx_machine)];
static _Alignas(max_align_t) unsigned char plain_storage[sizeof(struct lynx_machine)];
/* A byte-for-byte copy of a loaded instance, for whole-instance refusal checks. */
static _Alignas(max_align_t) unsigned char baseline_storage[sizeof(struct lynx_machine)];
/* One format-11 blob buffer for the snapshot cases. */
static _Alignas(max_align_t) unsigned char snapshot_blob[LYNX__SNAPSHOT_CART_TOTAL];
/* A mutated copy for the refusal controls. */
static _Alignas(max_align_t) unsigned char snapshot_bad[LYNX__SNAPSHOT_CART_TOTAL];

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

/* The pinned 52-byte cc65 stage-1 signature, repeated here so the tests pin the
   bytes rather than read back the table they are meant to pin. */
static const uint8_t shim_signature[LYNX__SHIM_SIGNATURE_LEN] = {
    0xFF, 0xB6, 0xBB, 0x82, 0xD5, 0x9F, 0x48, 0xCF,
    0x23, 0x37, 0x8E, 0x07, 0x38, 0xF5, 0xB6, 0x30,
    0xD6, 0x2F, 0x12, 0x29, 0x9F, 0x43, 0x5B, 0x2E,
    0xF5, 0x66, 0x5C, 0xDB, 0x93, 0x1A, 0x78, 0x55,
    0x5E, 0xC9, 0x0D, 0x72, 0x1B, 0xE9, 0xD8, 0x4D,
    0x2F, 0xE4, 0x95, 0xC0, 0x4F, 0x7F, 0x1B, 0x66,
    0x8B, 0xA7, 0xFC, 0x21,
};

/* The pinned-cc65 shim image shape: a 1024-byte block header and a 530-byte
   data region whose first 52 bytes are the stage-1 signature. The top of the
   declared capacity is the zero-filled tail, so the shim window is free. */
static uint8_t *make_shim_image(void)
{
    const size_t data_len = 530u;
    uint8_t *image = calloc(64u + data_len, 1u);
    if (image == NULL) {
        return NULL;
    }
    make_lnx_header(image, 1024u, 0u, 1u);
    memcpy(image + 64u, shim_signature, LYNX__SHIM_SIGNATURE_LEN);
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

/* The pinned cc65 Lynx runtime writes the Suzy control registers, DISPCTL and
   the UART SERCTL register, so a cartridge boot needs the UART feature and a
   non-legacy timing policy. lynx_advance_av is also unavailable under
   LEGACY_FLAT5, and the guest run drains A/V output each slice. The cart
   counter and the EEPROM pin seam are independent of this configuration. */
static lynx_machine *init_guest_machine(void *storage)
{
    lynx_config cfg;
    lynx_config_default(&cfg);
    cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    lynx_machine_options options;
    memset(&options, 0, sizeof options);
    options.struct_size = (uint32_t)sizeof options;
    options.flags = LYNX_MACHINE_UART;
    lynx_machine *m = NULL;
    CHECK_EQ_U64(lynx_machine_init_ex(storage, sizeof(struct lynx_machine), &cfg,
                                      &options, &m),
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

/* Sends one data bit and stops on the CLK rising edge: the two cart stores
   that move counter bit 1 from 0 to 1. The commit falling edge stays pending,
   which is the pre-commit WRITE_DATA state. */
static void send_bit_rise(lynx_machine *m, uint64_t *tick, uint8_t bit)
{
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODIR, 0x1Au));
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODAT,
                              (uint8_t)((bit != 0u ? 0x10u : 0x00u) | 0x0Bu)));
    for (int i = 0; i < 2; i++) {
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
static void advance_guest_to(lynx_machine *m, uint64_t target);

static uint64_t poll_ready(lynx_machine *m, uint64_t *tick, uint64_t busy_start)
{
    cs_high(m, tick);
    /* The guest reads DO on IODAT bit 4 only while IODIR bit 4 is an input. */
    CHECK(lynx__cart_io_write(m, LYNX__CART_IODIR, 0x0Au));
    advance_guest_to(m, *tick);
    const uint64_t limit = busy_start + LYNX__EEPROM_BUSY_TICKS + 4096u;
    while (((lynx__cart_io_peek(m, LYNX__CART_IODAT) >> 4) & 1u) == 0u) {
        if (m->guest_ticks >= limit) {
            break;
        }
        advance_guest_to(m, m->guest_ticks + 1u);
    }
    CHECK_NAMED(((lynx__cart_io_peek(m, LYNX__CART_IODAT) >> 4) & 1u) == 1u,
                "eeprom.busy.ready");
    cs_low(m);
    *tick = m->guest_ticks;
    return m->guest_ticks - busy_start;
}

/* Polls ready and reports the elapsed guest ticks measured from the tick the
   write or erase committed, which is the absolute busy start. */
static uint64_t poll_busy(lynx_machine *m, uint64_t *tick)
{
    CHECK_NAMED(m->eeprom.busy_until >= LYNX__EEPROM_BUSY_TICKS,
                "eeprom.busy.window");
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

/* ---- Snapshot helpers ---------------------------------------------------- */

static uint16_t blob_le16(const unsigned char *in)
{
    return (uint16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
}

static uint32_t blob_le32(const unsigned char *in)
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

static uint64_t blob_le64(const unsigned char *in)
{
    uint64_t value = 0u;
    for (size_t i = 0u; i < 8u; i++) {
        value |= (uint64_t)in[i] << (8u * i);
    }
    return value;
}

static bool blob_bytes_zero(const unsigned char *bytes, size_t count)
{
    for (size_t i = 0u; i < count; i++) {
        if (bytes[i] != 0u) {
            return false;
        }
    }
    return true;
}

/* Saves the instance's format-11 blob and asserts the exact size. */
static void save_snapshot(const lynx_machine *m, unsigned char *dst)
{
    size_t size = 0u;
    size_t written = 0u;
    CHECK_EQ_U64(lynx_snapshot_size(m, &size), LYNX_OK);
    CHECK_EQ_U64(size, (size_t)LYNX__SNAPSHOT_CART_TOTAL);
    CHECK_EQ_U64(lynx_snapshot_save(m, dst, (size_t)LYNX__SNAPSHOT_CART_TOTAL,
                                    &written),
                 LYNX_OK);
    CHECK_EQ_U64(written, (size_t)LYNX__SNAPSHOT_CART_TOTAL);
}

/* The snapshot test drives the device through the local test clock rather than
   lynx_advance, so guest time and cycle readiness are kept equal; a snapshot
   with ready < ticks is refused by the readiness-span rule. */
static void sync_clock(lynx_machine *m, uint64_t tick)
{
    m->guest_ticks = tick;
    m->cpu_ready_at = tick;
}

/* Advances guest time to the local test tick with the CPU grant held, so the
   audio/video/timer schedules match the saved tick without executing guest
   code. The CPU is left ready at the new tick. */
static void advance_guest_to(lynx_machine *m, uint64_t target)
{
    if (target > m->guest_ticks) {
        CHECK_EQ_U64(lynx__machine_set_bus_hold(m, 1u), LYNX_OK);
        uint64_t consumed = 0u;
        lynx_stop_reason stop = LYNX_STOP_BUDGET;
        CHECK_EQ_U64(lynx_advance(m, target - m->guest_ticks, &consumed, &stop),
                     LYNX_OK);
        CHECK_EQ_U64(m->guest_ticks, target);
        CHECK_EQ_U64(lynx__machine_set_bus_hold(m, 0u), LYNX_OK);
    }
    m->cpu_ready_at = m->guest_ticks;
}

static void blob_put16(unsigned char *out, uint16_t value)
{
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
}

static void blob_put32(unsigned char *out, uint32_t value)
{
    out[0] = (unsigned char)value;
    out[1] = (unsigned char)(value >> 8);
    out[2] = (unsigned char)(value >> 16);
    out[3] = (unsigned char)(value >> 24);
}

static void blob_put64(unsigned char *out, uint64_t value)
{
    for (size_t i = 0u; i < 8u; i++) {
        out[i] = (unsigned char)(value >> (8u * i));
    }
}

/* Recomputes the format-11 payload hash over the 80,776-byte payload at
   absolute offset 320, so a payload edit reaches the field validators. */
static void snapshot_rehash(unsigned char *blob)
{
    lynx__sha256 hash;
    lynx__sha256_init(&hash);
    lynx__sha256_update(&hash, blob + LYNX__SNAPSHOT_HEADER_LEN_CART,
                        (size_t)LYNX__SNAPSHOT_CART_PAYLOAD_LEN);
    lynx__sha256_final(&hash, blob + 220u);
}

/* Saves src, restores into dst (already loaded with the same `.lnx`), and
   compares the whole instance and both state digests. */
static void roundtrip_snapshot(lynx_machine *src, lynx_machine *dst)
{
    save_snapshot(src, snapshot_blob);
    unsigned char *ref = (unsigned char *)(void *)baseline_storage;
    memcpy(ref, src, sizeof *src);
    CHECK_EQ_U64(lynx_snapshot_restore(dst, snapshot_blob,
                                       (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                 LYNX_OK);
    CHECK_NAMED(memcmp(ref, dst, sizeof *dst) == 0, "eeprom.snapshot.identical");
    uint8_t src_digest[32];
    uint8_t dst_digest[32];
    CHECK_EQ_U64(lynx_state_digest(src, src_digest), LYNX_OK);
    CHECK_EQ_U64(lynx_state_digest(dst, dst_digest), LYNX_OK);
    CHECK(memcmp(src_digest, dst_digest, sizeof src_digest) == 0);
}

/* Copies src into snapshot_bad, writes bytes at absolute offset off, optionally
   repairs the payload hash, then expects the exact status and a byte-identical
   instance. */
static void mutate_expect(lynx_machine *m, const unsigned char *src, size_t off,
                          const unsigned char *bytes, size_t n, int rehash,
                          lynx_status want, const unsigned char *ref)
{
    memcpy(snapshot_bad, src, LYNX__SNAPSHOT_CART_TOTAL);
    memcpy(snapshot_bad + off, bytes, n);
    if (rehash) {
        snapshot_rehash(snapshot_bad);
    }
    CHECK_EQ_U64(lynx_snapshot_restore(m, snapshot_bad,
                                       (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                 want);
    CHECK_NAMED(memcmp(ref, m, sizeof *m) == 0, "eeprom.snapshot.refusal_identical");
}

/* ---- Bit-bang guest runner, independent pin decoder and transcript ------- */

/* The pinned cc65 stage-2 loader plus twelve 128-access CS frames generate
   about 232,000 records (measured), so the ring holds 524,288 (8 MiB). The
   invariant the test asserts is unchanged: overwritten is zero and every
   record is drained in order. */
#define GUEST_TRACE_CAPACITY 524288u
#define GUEST_BUDGET 2000000u
#define TRANSCRIPT_MAX 4096u

/* The caller-owned trace ring for one guest run. The instance never allocates
   it; this file-scope array is disjoint from every machine buffer. */
static _Alignas(max_align_t) lynx_trace_record guest_trace[GUEST_TRACE_CAPACITY];

struct transcript_line {
    uint8_t di;
    char dout;
};

/* Loads one built guest .lnx through the shim loader. Returns NULL on a
   refusal so the caller can assert its own named failure. */
static lynx_machine *load_guest(lynx_machine *m, const char *path)
{
    uint8_t *bytes = NULL;
    size_t len = 0u;
    if (bundle_read_lnx(path, &bytes, &len) != 0) {
        return NULL;
    }
    const lynx_status status = lynx_load_lnx_shim(m, bytes, len);
    free(bytes);
    return status == LYNX_OK ? m : NULL;
}

/* Advances one bounded AV slice, discarding the frame/PCM/event output. The
   guest's cc65 startup writes Mikey registers, so a plain lynx_advance would
   stop when the audio event ring fills; the AV entry point lets the host drain
   it each slice. */
static lynx_stop_reason advance_guest_av(lynx_machine *m, uint64_t budget,
                                         uint64_t *consumed)
{
    static _Alignas(max_align_t) uint8_t pens[LYNX_FRAME_PENS_CAPACITY];
    static _Alignas(max_align_t) uint8_t palettes[LYNX_FRAME_PALETTE_CAPACITY];
    static _Alignas(max_align_t) uint64_t line_ticks[LYNX_FRAME_LINE_TICKS_CAPACITY];
    static lynx_pcm_frame pcm[8];
    static lynx_audio_event events[LYNX_AV_MIN_EVENT_CAPACITY];
    lynx_av_buffers buffers;
    lynx_av_result result;
    memset(&buffers, 0, sizeof buffers);
    buffers.struct_size = (uint32_t)sizeof buffers;
    buffers.frame.struct_size = (uint32_t)sizeof buffers.frame;
    buffers.frame.pens = pens;
    buffers.frame.pens_capacity = sizeof pens;
    buffers.frame.palettes = palettes;
    buffers.frame.palettes_capacity = sizeof palettes;
    buffers.frame.line_ticks = line_ticks;
    buffers.frame.line_ticks_capacity =
        sizeof line_ticks / sizeof line_ticks[0];
    buffers.pcm = pcm;
    buffers.pcm_capacity = sizeof pcm / sizeof pcm[0];
    buffers.events = events;
    buffers.event_capacity = sizeof events / sizeof events[0];
    memset(&result, 0, sizeof result);
    result.struct_size = (uint32_t)sizeof result;
    *consumed = 0u;
    if (lynx_advance_av(m, budget, &buffers, &result) != LYNX_OK) {
        return LYNX_STOP_HALT;
    }
    *consumed = result.ticks_consumed;
    return result.stop;
}

/* Advances in 1000-tick slices until the guest writes the $5A marker to $8000
   or the budget is spent. Returns the consumed guest ticks. */
static uint64_t run_guest_to_marker(lynx_machine *m, const char *marker_name)
{
    uint64_t ticks = 0u;
    uint8_t marker = 0u;
    while (ticks < GUEST_BUDGET) {
        uint64_t consumed = 0u;
        const lynx_stop_reason stop = advance_guest_av(m, 1000u, &consumed);
        ticks += consumed;
        CHECK_EQ_U64(lynx_read_memory(m, 0x8000u, &marker, 1u), LYNX_OK);
        if (marker == 0x5A) {
            break;
        }
        if (consumed == 0u && stop != LYNX_STOP_OUTPUT) {
            break;
        }
    }
    CHECK_NAMED(marker == 0x5A, marker_name);
    return ticks;
}

/* Asserts the caller-owned ring kept every record and drains it. Returns a
   malloc'd array (or NULL when empty/refused) and its count. */
static lynx_trace_record *drain_guest_trace(lynx_machine *m, size_t *count)
{
    lynx_trace_state state;
    *count = 0u;
    CHECK_EQ_U64(lynx_trace_status(m, &state), LYNX_OK);
    CHECK_NAMED(state.overwritten == 0u, "eeprom.transcript.ring");
    CHECK_NAMED(state.total_written <= state.capacity, "eeprom.transcript.ring");
    if (state.queued == 0u) {
        return NULL;
    }
    lynx_trace_record *records =
        malloc((size_t)state.queued * sizeof(lynx_trace_record));
    if (records == NULL) {
        CHECK_NAMED(0, "eeprom.transcript.ring");
        return NULL;
    }
    CHECK_EQ_U64(lynx_trace_drain(m, records, (size_t)state.queued, count),
                 LYNX_OK);
    return records;
}

/* The independent decoder. It replays only the trace records and never calls
   core/eeprom.c: CS is counter bit 7, CLK is bit 1, DI/DO is the IODAT latch
   bit 4, and a $FD8B read supplies DO while IODIR bit 4 is an input. It emits
   one line per CLK falling edge while CS is high. The line for an edge is held
   until the next edge so a read-data bit can take its DO from the read that
   follows the edge. */
struct pin_decoder {
    unsigned counter; /* 11-bit cart counter */
    uint8_t sysctl1;
    uint8_t iodir;
    uint8_t iodat;
    uint8_t prev_cs;
    uint8_t prev_clk;
    int have_prev;
    unsigned frame_bit; /* falling edges since CS rose */
    uint8_t opcode;
    uint8_t is_read;
    uint8_t is_write;
    int pending_valid;
    uint8_t pending_di;
    char pending_dout;
    int pending_wants_read;
};

static void transcript_emit(const struct pin_decoder *d,
                            struct transcript_line *lines, size_t *count,
                            size_t max)
{
    if (!d->pending_valid) {
        return;
    }
    if (*count < max) {
        lines[*count].di = d->pending_di;
        lines[*count].dout = d->pending_dout;
    }
    (*count)++;
}

static void transcript_step(struct pin_decoder *d,
                            const lynx_trace_record *record,
                            unsigned addr_bits, struct transcript_line *lines,
                            size_t *count, size_t max)
{
    if (record->kind == LYNX_TRACE_KIND_BUS_WRITE) {
        if (record->addr == LYNX__CART_RCART0) {
            d->counter = (d->counter + 1u) & 0x7FFu;
        } else if (record->addr == LYNX__CART_SYSCTL1) {
            if (((record->value ^ d->sysctl1) & 1u) != 0u) {
                d->counter = 0u;
            }
            d->sysctl1 = record->value;
        } else if (record->addr == LYNX__CART_IODIR) {
            d->iodir = record->value;
        } else if (record->addr == LYNX__CART_IODAT) {
            d->iodat = record->value;
        }
    } else if (record->kind == LYNX_TRACE_KIND_BUS_READ) {
        if (record->addr == LYNX__CART_IODAT && (d->iodir & 0x10u) == 0u) {
            if (d->pending_valid && d->pending_wants_read) {
                d->pending_dout =
                    ((record->value >> 4) & 1u) != 0u ? '1' : '0';
                d->pending_wants_read = 0;
            }
        }
    }

    const uint8_t cs = (uint8_t)((d->counter >> 7) & 1u);
    const uint8_t clk = (uint8_t)((d->counter >> 1) & 1u);
    if (d->have_prev) {
        if (d->prev_cs != 0u && cs == 0u) {
            transcript_emit(d, lines, count, max);
            d->pending_valid = 0;
            d->frame_bit = 0u;
            d->opcode = 0u;
            d->is_read = 0u;
            d->is_write = 0u;
        } else if (d->prev_cs != 0u && cs != 0u && d->prev_clk != 0u &&
                   clk == 0u) {
            transcript_emit(d, lines, count, max);
            const uint8_t di = (uint8_t)((d->iodat >> 4) & 1u);
            const unsigned command_len = 3u + addr_bits;
            if (d->frame_bit == 0u) {
                /* start bit */
            } else if (d->frame_bit == 1u) {
                d->opcode = (uint8_t)(di << 1);
            } else if (d->frame_bit == 2u) {
                d->opcode |= di;
                d->is_read = (uint8_t)(d->opcode == 2u);
                d->is_write = (uint8_t)(d->opcode == 1u);
            }
            d->pending_valid = 1;
            d->pending_di = di;
            d->pending_dout = 'x';
            d->pending_wants_read =
                (int)(d->frame_bit >= command_len && d->is_read != 0u);
            d->frame_bit++;
        }
    }
    d->prev_cs = cs;
    d->prev_clk = clk;
    d->have_prev = 1;
}

/* Parses one "<di> <do>" line per non-comment, non-blank transcript line. */
static int transcript_load(const char *path, struct transcript_line *lines,
                           size_t max, size_t *count)
{
    FILE *file = fopen(path, "r");
    char line[128];
    *count = 0u;
    if (file == NULL) {
        return -1;
    }
    while (fgets(line, sizeof line, file) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0u || line[0] == '#') {
            continue;
        }
        if (len != 3u || (line[0] != '0' && line[0] != '1') || line[1] != ' ' ||
            (line[2] != '0' && line[2] != '1' && line[2] != 'x')) {
            fclose(file);
            return -1;
        }
        if (*count >= max) {
            fclose(file);
            return -1;
        }
        lines[*count].di = (uint8_t)(line[0] - '0');
        lines[*count].dout = line[2];
        (*count)++;
    }
    fclose(file);
    return 0;
}

/* Compares line for line and fails at eeprom.transcript.edge on the first
   differing or missing line. */
static void transcript_compare(const struct transcript_line *got,
                               size_t got_count,
                               const struct transcript_line *want,
                               size_t want_count)
{
    const size_t common = got_count < want_count ? got_count : want_count;
    size_t bad = common;
    for (size_t i = 0u; i < common; i++) {
        if (got[i].di != want[i].di || got[i].dout != want[i].dout) {
            bad = i;
            break;
        }
    }
    if (bad != common || got_count != want_count) {
        fprintf(stderr, "eeprom transcript: first difference at line %zu\n",
                bad);
        CHECK_NAMED(0, "eeprom.transcript.edge");
    }
}

/* The guest stores its four read results at $0400 (little-endian words for the
   16-bit organization, one byte each for the 8-bit one). */
static void assert_guest_results(lynx_machine *m, uint8_t config)
{
    uint8_t result[8] = {0};
    CHECK_EQ_U64(lynx_read_memory(m, 0x0400u, result, sizeof result), LYNX_OK);
    if (lynx__eeprom_data_bits(config) == 8u) {
        CHECK_NAMED(result[0] == 0x34u && result[1] == 0xFFu &&
                        result[2] == 0x00u && result[3] == 0x5Au,
                    "eeprom.readback");
    } else {
        CHECK_NAMED(result[0] == 0x34u && result[1] == 0x12u &&
                        result[2] == 0xFFu && result[3] == 0xFFu &&
                        result[4] == 0x00u && result[5] == 0x00u &&
                        result[6] == 0x5Au && result[7] == 0x5Au,
                    "eeprom.readback");
    }
}

/* The final save image: unit 0 written, unit 1 erased, unit 2 ignored after
   EWDS and unit 3 written after EWEN, with a zero tail. The primary 93C46
   16-bit word-0 assertion carries its own name. */
static void assert_guest_save(const lynx_machine *m, uint8_t config,
                              int primary)
{
    static const uint8_t expect8[4] = {0x34u, 0xFFu, 0x00u, 0x5Au};
    static const uint8_t expect16[8] = {0x34u, 0x12u, 0xFFu, 0xFFu,
                                        0x00u, 0x00u, 0x5Au, 0x5Au};
    uint8_t key[32];
    const uint32_t size = lynx__eeprom_data_size(config);
    if (size == 0u) {
        CHECK_NAMED(0, "eeprom.save.data");
        return;
    }
    uint8_t *out = malloc((size_t)size);
    if (out == NULL) {
        CHECK_NAMED(0, "eeprom.save.data");
        return;
    }
    CHECK_EQ_U64(lynx_eeprom_key(m, key), LYNX_OK);
    CHECK_EQ_U64(lynx_eeprom_save(m, key, out, (size_t)size), LYNX_OK);
    if (lynx__eeprom_data_bits(config) == 8u) {
        for (size_t i = 0u; i < sizeof expect8; i++) {
            CHECK_EQ_HEX(out[i], expect8[i]);
        }
        for (size_t i = sizeof expect8; i < size; i++) {
            CHECK_EQ_U64(out[i], 0u);
        }
        CHECK_NAMED(out[0] == 0x34u, "eeprom.save.data");
    } else {
        for (size_t i = 0u; i < sizeof expect16; i++) {
            CHECK_EQ_HEX(out[i], expect16[i]);
        }
        for (size_t i = sizeof expect16; i < size; i++) {
            CHECK_EQ_U64(out[i], 0u);
        }
        CHECK_NAMED(out[0] == 0x34u && out[1] == 0x12u,
                    primary ? "eeprom.save.word0" : "eeprom.save.data");
    }
    free(out);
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

/* Every refused byte-60 selector is a named refusal in both loaders, before
   hashing and power-on, and leaves the whole instance byte-identical. The
   refusal order is pinned: 1 MB wins first, then the selector, then the
   zero-vector and stage-1 checks. */
static void case_select(void)
{
    static const uint8_t refused[] = {2u, 4u, 6u, 7u, 0x40u, 0x42u, 0x80u, 0xFFu};
    uint8_t *baseline = (uint8_t *)(void *)baseline_storage;

    /* A byte 60 = 0 baseline loads with no device. */
    lynx_machine *m = init_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    uint8_t *image = make_lnx_image(0u);
    if (image == NULL) {
        CHECK(0 && "cannot allocate the synthetic .lnx");
        return;
    }
    CHECK_EQ_U64(lynx_load_lnx(m, image, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
    CHECK_EQ_U64(m->eeprom.config, 0u);
    CHECK_EQ_U64(m->cart.present, 1u);
    memcpy(baseline, m, sizeof *m);

    for (size_t i = 0u; i < sizeof refused / sizeof refused[0]; i++) {
        image[60] = refused[i];
        CHECK_EQ_U64(lynx_load_lnx(m, image, 64u + EEPROM_LNX_CAPACITY),
                     LYNX_ERR_LNX_EEPROM);
        CHECK_NAMED(memcmp(m, baseline, sizeof *m) == 0, "eeprom.select.identical");
        CHECK_EQ_U64(m->eeprom.config, 0u);
        CHECK_EQ_U64(m->cart.present, 1u);
    }
    /* The synthetic refused image (byte 60 = 2) identity is pinned; the
       eeprom-refusal claim binds to it. */
    image[60] = 2u;
    char refusal_hex[65];
    sha256_hex_buffer(image, 64u + EEPROM_LNX_CAPACITY, refusal_hex);
    if (strcmp(refusal_hex, EEPROM_REFUSAL_SHA256) != 0) {
        fprintf(stderr, "ASSERT eeprom.select.refusal_sha failed: %s\n",
                refusal_hex);
        check_failures++;
    }
    image[60] = 0u;

    /* A no-device machine refuses the save surface. */
    uint8_t key[32] = {0};
    uint8_t out[128];
    CHECK_EQ_U64(lynx_eeprom_key(m, key), LYNX_ERR_UNAVAILABLE);
    CHECK_EQ_U64(lynx_eeprom_save(m, key, out, sizeof out), LYNX_ERR_UNAVAILABLE);
    CHECK_EQ_U64(lynx_eeprom_load(m, key, out, sizeof out), LYNX_ERR_UNAVAILABLE);

    /* The same refused matrix through the shim loader. */
    lynx_machine *ms = init_machine(plain_storage);
    if (ms == NULL) {
        free(image);
        return;
    }
    uint8_t *shim = make_shim_image();
    if (shim == NULL) {
        free(image);
        CHECK(0 && "cannot allocate the synthetic shim .lnx");
        return;
    }
    CHECK_EQ_U64(lynx_load_lnx_shim(ms, shim, 64u + 530u), LYNX_OK);
    memcpy(baseline, ms, sizeof *ms);
    for (size_t i = 0u; i < sizeof refused / sizeof refused[0]; i++) {
        shim[60] = refused[i];
        CHECK_EQ_U64(lynx_load_lnx_shim(ms, shim, 64u + 530u),
                     LYNX_ERR_LNX_EEPROM);
        CHECK_NAMED(memcmp(ms, baseline, sizeof *ms) == 0,
                    "eeprom.select.shim_identical");
    }
    free(shim);

    /* The 1 MB refusal runs before the selector in both loaders. */
    uint8_t header_1mb[64];
    make_lnx_header(header_1mb, 2048u, 2048u, 1u);
    header_1mb[60] = 2u;
    CHECK_EQ_U64(lynx_load_lnx(m, header_1mb, sizeof header_1mb), LYNX_ERR_LNX_1MB);
    CHECK_EQ_U64(lynx_load_lnx_shim(ms, header_1mb, sizeof header_1mb),
                 LYNX_ERR_LNX_1MB);

    /* A zero-vector image with a refused selector is the EEPROM refusal. */
    uint8_t *zero_vector = make_lnx_image(2u);
    if (zero_vector != NULL) {
        zero_vector[64u + EEPROM_LNX_CAPACITY - 4u] = 0u;
        zero_vector[64u + EEPROM_LNX_CAPACITY - 3u] = 0u;
        CHECK_EQ_U64(lynx_load_lnx(m, zero_vector, 64u + EEPROM_LNX_CAPACITY),
                     LYNX_ERR_LNX_EEPROM);
        free(zero_vector);
    } else {
        CHECK(0 && "cannot allocate the zero-vector .lnx");
    }

    /* A stage-1-mismatch shim image with a refused selector is the EEPROM
       refusal, before the signature check. */
    uint8_t *bad_shim = make_shim_image();
    if (bad_shim != NULL) {
        bad_shim[60] = 2u;
        bad_shim[64u] = (uint8_t)(bad_shim[64u] ^ 0xFFu);
        CHECK_EQ_U64(lynx_load_lnx_shim(ms, bad_shim, 64u + 530u),
                     LYNX_ERR_LNX_EEPROM);
        free(bad_shim);
    } else {
        CHECK(0 && "cannot allocate the corrupted shim .lnx");
    }

    free(image);
}

/* The save surface: the key covers the normalized payload identity and the
   accepted config, so a header edit keeps the key and a byte-60 change moves
   it. Loads zero-fill, refusals change nothing, and a save written under one
   key is never returned under another. */
static void case_save(void)
{
    lynx_machine *m1 = init_machine(eeprom_storage);
    lynx_machine *m3 = init_machine(plain_storage);
    if (m1 == NULL || m3 == NULL) {
        return;
    }
    uint8_t *image1 = make_lnx_image(LYNX__EEPROM_93C46);
    uint8_t *image3 = make_lnx_image(LYNX__EEPROM_93C66);
    if (image1 == NULL || image3 == NULL) {
        free(image1);
        free(image3);
        CHECK(0 && "cannot allocate the synthetic .lnx");
        return;
    }
    CHECK_EQ_U64(lynx_load_lnx(m1, image1, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
    CHECK_EQ_U64(lynx_load_lnx(m3, image3, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);

    /* Same data bytes, different byte 60: the keys differ by config alone. */
    uint8_t key1[32];
    uint8_t key3[32];
    CHECK_EQ_U64(lynx_eeprom_key(m1, key1), LYNX_OK);
    CHECK_EQ_U64(lynx_eeprom_key(m3, key3), LYNX_OK);
    CHECK_NAMED(memcmp(key1, key3, sizeof key1) != 0, "eeprom.key.config");

    /* A name/manufacturer edit is outside the normalized payload identity. */
    image1[10] = 'Z';
    image1[42] = 'Q';
    CHECK_EQ_U64(lynx_load_lnx(m1, image1, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
    uint8_t key_edited[32];
    CHECK_EQ_U64(lynx_eeprom_key(m1, key_edited), LYNX_OK);
    CHECK_NAMED(memcmp(key1, key_edited, sizeof key1) == 0, "eeprom.key.header");

    /* Wrong key, wrong length and overlap refusals. The 32-byte key span is
       checked against the instance in both directions, like the byte span. */
    uint8_t wrong[32];
    memcpy(wrong, key1, sizeof wrong);
    wrong[0] = (uint8_t)(wrong[0] ^ 0xFFu);
    uint8_t out[2048];
    CHECK_EQ_U64(lynx_eeprom_save(m1, wrong, out, 128u), LYNX_ERR_SAVE_KEY);
    CHECK_EQ_U64(lynx_eeprom_load(m1, wrong, out, 128u), LYNX_ERR_SAVE_KEY);
    CHECK_EQ_U64(lynx_eeprom_save(m1, key1, out, 127u), LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_load(m1, key1, out, 127u), LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_save(m1, key1, (uint8_t *)(void *)m1, 128u),
                 LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_load(m1, key1, (const uint8_t *)(const void *)m1, 128u),
                 LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_save(m1, (const uint8_t *)(const void *)m1, out, 128u),
                 LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_load(m1, (const uint8_t *)(const void *)m1, out, 128u),
                 LYNX_ERR_ARGUMENT);
    CHECK_EQ_U64(lynx_eeprom_key(m1, (uint8_t *)(void *)m1), LYNX_ERR_ARGUMENT);

    /* A save under one config is refused under another. */
    uint8_t bytes512[512];
    memset(bytes512, 0, sizeof bytes512);
    CHECK_EQ_U64(lynx_eeprom_load(m3, key1, bytes512, sizeof bytes512),
                 LYNX_ERR_SAVE_KEY);
    CHECK_EQ_U64(lynx_eeprom_save(m3, key1, bytes512, sizeof bytes512),
                 LYNX_ERR_SAVE_KEY);
    CHECK_EQ_U64(lynx_eeprom_save(m3, key3, bytes512, sizeof bytes512), LYNX_OK);

    /* A committed write leaves the device busy: a save is still allowed, a
       load is not and changes nothing. */
    uint64_t tick = 0u;
    begin_command(m1, &tick);
    send_command(m1, &tick, 0u, 0x3Fu);
    cs_low(m1);
    begin_command(m1, &tick);
    send_command(m1, &tick, 1u, 0u);
    send_data(m1, &tick, 0x1234u);
    cs_low(m1);
    CHECK_NAMED(m1->eeprom.busy_until != 0u, "eeprom.busy.live");
    uint8_t saved[128];
    CHECK_EQ_U64(lynx_eeprom_save(m1, key1, saved, sizeof saved), LYNX_OK);
    CHECK_EQ_HEX(saved[0], 0x34u);
    uint8_t input[128];
    memset(input, 0x5A, sizeof input);
    CHECK_EQ_U64(lynx_eeprom_load(m1, key1, input, sizeof input), LYNX_ERR_STATE);
    CHECK_EQ_HEX(m1->eeprom.data[0], 0x34u);

    /* A mid-command load is refused too. */
    poll_busy(m1, &tick);
    begin_command(m1, &tick);
    send_bit(m1, &tick, 1u);
    CHECK_EQ_U64(m1->eeprom.phase, LYNX__EEPROM_PHASE_COMMAND);
    CHECK_EQ_U64(lynx_eeprom_load(m1, key1, input, sizeof input), LYNX_ERR_STATE);
    cs_low(m1);

    /* A load zero-fills the whole 2,048-byte array before copying. */
    memset(m1->eeprom.data, 0xAA, sizeof m1->eeprom.data);
    uint8_t fill[128];
    for (size_t i = 0u; i < sizeof fill; i++) {
        fill[i] = (uint8_t)i;
    }
    CHECK_EQ_U64(lynx_eeprom_load(m1, key1, fill, sizeof fill), LYNX_OK);
    for (size_t i = 0u; i < sizeof fill; i++) {
        CHECK_EQ_U64(m1->eeprom.data[i], fill[i]);
    }
    for (size_t i = sizeof fill; i < LYNX__EEPROM_DATA_MAX; i++) {
        CHECK_EQ_U64(m1->eeprom.data[i], 0u);
    }

    free(image1);
    free(image3);
}

/* The format-11 EEPROM region: a config 1 machine writes its data, a validated
   state record and zero spare bytes, the header organization field carries the
   raw selector, the v7 digest includes the region, and a no-EEPROM cart machine
   keeps the Phase 13 all-zero layout. */
static void case_snapshot(void)
{
    lynx_machine *m = init_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    load_config(m, LYNX__EEPROM_93C46);
    uint64_t tick = 0u;

    /* EWEN and two words through the pin seam, each commit waited out. */
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x3Fu);
    cs_low(m);
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 0u);
    send_data(m, &tick, 0x1234u);
    cs_low(m);
    poll_busy(m, &tick);
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 1u);
    send_data(m, &tick, 0xABCDu);
    cs_low(m);
    poll_busy(m, &tick);
    advance_guest_to(m, tick);

    save_snapshot(m, snapshot_blob);

    /* The header organization field stores the raw accepted selector. */
    CHECK_EQ_U64(blob_le32(snapshot_blob + 296u), LYNX__EEPROM_93C46);

    const size_t base = (size_t)LYNX__SNAPSHOT_HEADER_LEN_CART +
                        (size_t)LYNX__SNAPSHOT_EEPROM_OFFSET;
    /* 2,048 data bytes; the two written little-endian words lead. */
    CHECK_EQ_HEX(snapshot_blob[base + 0u], 0x34u);
    CHECK_EQ_HEX(snapshot_blob[base + 1u], 0x12u);
    CHECK_EQ_HEX(snapshot_blob[base + 2u], 0xCDu);
    CHECK_EQ_HEX(snapshot_blob[base + 3u], 0xABu);
    for (size_t i = 4u; i < LYNX__EEPROM_DATA_MAX; i++) {
        CHECK_EQ_U64(snapshot_blob[base + i], 0u);
    }

    /* The 64-byte state record. */
    const unsigned char *state = snapshot_blob + base + LYNX__EEPROM_SNAPSHOT_STATE_OFFSET;
    CHECK_EQ_U64(state[EE_S_CONFIG], LYNX__EEPROM_93C46);
    CHECK_EQ_U64(state[EE_S_PHASE], LYNX__EEPROM_PHASE_IDLE);
    CHECK_EQ_U64(state[EE_S_BIT_COUNT], 0u);
    CHECK_EQ_U64(state[EE_S_BUSY_IGNORE], 0u);
    CHECK_EQ_U64(blob_le16(state + EE_S_SHIFT), 0u);
    CHECK_EQ_U64(blob_le16(state + EE_S_ADDRESS), 1u);
    CHECK_EQ_U64(state[EE_S_EWEN], 1u);
    CHECK_EQ_U64(state[EE_S_CS], 0u);
    CHECK_EQ_U64(state[EE_S_CLK], 0u);
    CHECK_EQ_U64(state[EE_S_DI], (m->cart.iodat >> 4) & 1u);
    CHECK_EQ_U64(blob_le64(state + EE_S_BUSY_UNTIL), 0u);
    CHECK(blob_bytes_zero(state + EE_S_RESERVED_1,
                          EE_S_BUSY_UNTIL - EE_S_RESERVED_1));
    CHECK(blob_bytes_zero(state + EE_S_RESERVED_2, EE_S_END - EE_S_RESERVED_2));

    /* The 64 spare bytes stay zero. */
    CHECK(blob_bytes_zero(snapshot_blob + base + LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET,
                          LYNX__EEPROM_SNAPSHOT_SPARE_LEN));

    /* The v7 digest hashes the region: one data byte moves it. */
    uint8_t digest_before[32];
    uint8_t digest_after[32];
    CHECK_EQ_U64(lynx_state_digest(m, digest_before), LYNX_OK);
    const uint8_t saved_byte = m->eeprom.data[0];
    m->eeprom.data[0] = (uint8_t)(saved_byte ^ 0xFFu);
    CHECK_EQ_U64(lynx_state_digest(m, digest_after), LYNX_OK);
    CHECK(memcmp(digest_before, digest_after, sizeof digest_before) != 0);
    m->eeprom.data[0] = saved_byte;

    /* A no-EEPROM cart machine keeps the Phase 13 layout: organization 0 and an
       all-zero 2,176-byte region. */
    lynx_machine *plain = init_machine(plain_storage);
    if (plain != NULL) {
        uint8_t *image = make_lnx_image(0u);
        if (image == NULL) {
            CHECK(0 && "cannot allocate the synthetic .lnx");
            return;
        }
        CHECK_EQ_U64(lynx_load_lnx(plain, image, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
        free(image);
        CHECK_EQ_U64(plain->eeprom.config, 0u);
        sync_clock(plain, 0u);
        save_snapshot(plain, snapshot_blob);
        CHECK_EQ_U64(blob_le32(snapshot_blob + 296u), 0u);
        const size_t plain_base = (size_t)LYNX__SNAPSHOT_HEADER_LEN_CART +
                                  (size_t)LYNX__SNAPSHOT_EEPROM_OFFSET;
        CHECK(blob_bytes_zero(snapshot_blob + plain_base,
                              LYNX__SNAPSHOT_EEPROM_LEN));

        /* The no-device digest is stable across saves: the zero region adds no
           changing bytes and the domain stays v7. */
        uint8_t no_device_a[32];
        uint8_t no_device_b[32];
        CHECK_EQ_U64(lynx_state_digest(plain, no_device_a), LYNX_OK);
        CHECK_EQ_U64(lynx_state_digest(plain, no_device_b), LYNX_OK);
        CHECK(memcmp(no_device_a, no_device_b, sizeof no_device_a) == 0);
    }

    /* The saved EEPROM snapshot restores into a fresh instance loaded with the
       same `.lnx`; the whole instance and both digests match. */
    lynx_machine *dst = init_machine(plain_storage);
    if (dst == NULL) {
        return;
    }
    load_config(dst, LYNX__EEPROM_93C46);
    roundtrip_snapshot(m, dst);

    /* (a) A CS rising edge while busy: phase COMMAND, bit_count 0 and
       busy_ignore 1, with a live busy_until inside the named window. */
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 2u);
    send_data(m, &tick, 0x55AAu);
    cs_low(m);
    cs_high(m, &tick);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_COMMAND);
    CHECK_EQ_U64(m->eeprom.bit_count, 0u);
    CHECK_EQ_U64(m->eeprom.busy_ignore, 1u);
    CHECK_NAMED(m->eeprom.busy_until > m->guest_ticks,
                "eeprom.snapshot.busy_live");
    CHECK_NAMED(m->eeprom.busy_until <=
                    m->guest_ticks + LYNX__EEPROM_BUSY_TICKS,
                "eeprom.snapshot.busy_bound");
    roundtrip_snapshot(m, dst);

    /* (b) The raw expired busy_until round-trips byte for byte; the state
       machine clears it on the next pins call without clearing busy_ignore. */
    m->eeprom.busy_until = m->guest_ticks - 1u;
    roundtrip_snapshot(m, dst);

    /* (b2) One cart store past the expiry clears busy_until while busy_ignore
       stays set. */
    cart_store(m, &tick);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.busy_until, 0u);
    CHECK_EQ_U64(m->eeprom.busy_ignore, 1u);
    roundtrip_snapshot(m, dst);

    /* (c) The busy-spin state: an EWEN and an ERASE command have committed, CS
       stays high, and the phase is IDLE with a live busy_until. */
    cs_low(m);
    begin_command(m, &tick);
    send_command(m, &tick, 0u, 0x3Fu);
    cs_low(m);
    begin_command(m, &tick);
    send_command(m, &tick, 3u, 0u);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_IDLE);
    CHECK_EQ_U64(m->eeprom.bit_count, 0u);
    CHECK_EQ_U64(m->eeprom.shift, 0u);
    CHECK_NAMED(m->eeprom.busy_until > m->guest_ticks,
                "eeprom.snapshot.spin_busy");
    CHECK_EQ_U64((m->cart.counter >> 7) & 1u, 1u);
    roundtrip_snapshot(m, dst);

    /* (d) The pre-commit WRITE_DATA state: bit_count reaches the data width
       while the commit falling edge is still pending. */
    poll_busy(m, &tick);
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 2u);
    const uint8_t data_bits = lynx__eeprom_data_bits(m->eeprom.config);
    for (uint8_t i = data_bits; i > 1u; i--) {
        send_bit(m, &tick, (uint8_t)(i & 1u));
    }
    send_bit_rise(m, &tick, 1u);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_WRITE_DATA);
    CHECK_EQ_U64(m->eeprom.bit_count, data_bits);
    roundtrip_snapshot(m, dst);

    /* (e) A mid-READ state: the READ command has decoded and two read clocks
       have advanced the output index. */
    cs_low(m);
    begin_command(m, &tick);
    send_command(m, &tick, 2u, 0u);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_READ);
    (void)read_bit(m, &tick);
    (void)read_bit(m, &tick);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_READ);
    CHECK_EQ_U64(m->eeprom.bit_count, 2u);
    roundtrip_snapshot(m, dst);

    /* (f) A partial COMMAND frame: two bits shifted in, decode not reached. */
    cs_low(m);
    begin_command(m, &tick);
    send_bit(m, &tick, 1u);
    send_bit(m, &tick, 0u);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_COMMAND);
    CHECK_EQ_U64(m->eeprom.bit_count, 2u);
    roundtrip_snapshot(m, dst);

    /* (g) WRITE_DATA below the data width: the frame decoded and two data bits
       arrived, with the commit falling edge still pending. */
    cs_low(m);
    begin_command(m, &tick);
    send_command(m, &tick, 1u, 3u);
    send_bit(m, &tick, 1u);
    send_bit(m, &tick, 0u);
    advance_guest_to(m, tick);
    CHECK_EQ_U64(m->eeprom.phase, LYNX__EEPROM_PHASE_WRITE_DATA);
    CHECK_EQ_U64(m->eeprom.bit_count, 2u);
    roundtrip_snapshot(m, dst);
}

/* Every forged EEPROM region is refused unchanged. An organization mismatch is
   a content mismatch; a data-tail, spare, state-field, pin or busy violation is
   a malformed blob. A no-EEPROM cart machine keeps the Phase 13 zero region. */
static void case_snapshot_refusal(void)
{
    lynx_machine *m = init_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    load_config(m, LYNX__EEPROM_93C46);

    /* A known 128-byte array through the host save surface leaves an idle
       device with a valid, restorable state. */
    uint8_t key[32];
    CHECK_EQ_U64(lynx_eeprom_key(m, key), LYNX_OK);
    uint8_t bytes[128];
    for (size_t i = 0u; i < sizeof bytes; i++) {
        bytes[i] = (uint8_t)(i * 3u + 1u);
    }
    CHECK_EQ_U64(lynx_eeprom_load(m, key, bytes, sizeof bytes), LYNX_OK);
    sync_clock(m, 0u);
    save_snapshot(m, snapshot_blob);

    unsigned char *ref = (unsigned char *)(void *)baseline_storage;
    memcpy(ref, m, sizeof *m);

    /* Control: the untouched blob restores byte for byte. */
    CHECK_EQ_U64(lynx_snapshot_restore(m, snapshot_blob,
                                       (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                 LYNX_OK);
    CHECK(memcmp(ref, m, sizeof *m) == 0);
    memcpy(ref, m, sizeof *m);

    const size_t base = (size_t)LYNX__SNAPSHOT_HEADER_LEN_CART +
                        (size_t)LYNX__SNAPSHOT_EEPROM_OFFSET;
    const size_t state = base + LYNX__EEPROM_SNAPSHOT_STATE_OFFSET;
    unsigned char b = 1u;
    unsigned char v[8];

    /* A data byte beyond the 128-byte device size. */
    mutate_expect(m, snapshot_blob, base + 128u, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* A nonzero spare byte. */
    mutate_expect(m, snapshot_blob,
                  base + LYNX__EEPROM_SNAPSHOT_SPARE_OFFSET, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* A state config that differs from the instance. */
    b = LYNX__EEPROM_93C66;
    mutate_expect(m, snapshot_blob, state + EE_S_CONFIG, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* An unknown phase. */
    b = 4u;
    mutate_expect(m, snapshot_blob, state + EE_S_PHASE, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* A bit count the IDLE phase cannot hold. */
    b = 1u;
    mutate_expect(m, snapshot_blob, state + EE_S_BIT_COUNT, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* The first invalid unit address: a 93C46 in the 16-bit organization has
       1 << 6 = 64 units, so 64 is the unit count (128 is the byte count). */
    blob_put16(v, 64u);
    mutate_expect(m, snapshot_blob, state + EE_S_ADDRESS, v, 2u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* Positive control: the last valid unit address (63) restores, so an
       off-by-one in either direction is caught. */
    memcpy(snapshot_bad, snapshot_blob, LYNX__SNAPSHOT_CART_TOTAL);
    blob_put16(v, 63u);
    memcpy(snapshot_bad + state + EE_S_ADDRESS, v, 2u);
    snapshot_rehash(snapshot_bad);
    CHECK_EQ_U64(lynx_snapshot_restore(m, snapshot_bad,
                                       (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                 LYNX_OK);
    CHECK_EQ_U64(m->eeprom.address, 63u);
    /* Return to the baseline so the remaining refusals compare against ref. */
    CHECK_EQ_U64(lynx_snapshot_restore(m, snapshot_blob,
                                       (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                 LYNX_OK);
    CHECK(memcmp(ref, m, sizeof *m) == 0);
    /* EWEN outside 0/1. */
    b = 2u;
    mutate_expect(m, snapshot_blob, state + EE_S_EWEN, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* busy_ignore outside 0/1. */
    mutate_expect(m, snapshot_blob, state + EE_S_BUSY_IGNORE, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* A COMMAND frame at the full command length: the writer decodes on that
       edge, so the stored state is unreachable. */
    {
        unsigned char pb[2];
        pb[0] = LYNX__EEPROM_PHASE_COMMAND;
        pb[1] = (unsigned char)(1u + 2u + lynx__eeprom_addr_bits(m->eeprom.config));
        mutate_expect(m, snapshot_blob, state + EE_S_PHASE, pb, 2u, 1,
                      LYNX_ERR_SNAPSHOT_INVALID, ref);
    }
    /* A busy-ignore window with CS low: the writer sets busy_ignore only on a
       CS rising edge. */
    {
        unsigned char pb[3];
        pb[0] = LYNX__EEPROM_PHASE_COMMAND;
        pb[1] = 0u;
        pb[2] = 1u;
        mutate_expect(m, snapshot_blob, state + EE_S_PHASE, pb, 3u, 1,
                      LYNX_ERR_SNAPSHOT_INVALID, ref);
    }
    /* A pin level that disagrees with the restored cart record. */
    b = 1u;
    mutate_expect(m, snapshot_blob, state + EE_S_CS, &b, 1u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* busy_until one tick past the named window. */
    blob_put64(v, (uint64_t)LYNX__EEPROM_BUSY_TICKS + 1u);
    mutate_expect(m, snapshot_blob, state + EE_S_BUSY_UNTIL, v, 8u, 1,
                  LYNX_ERR_SNAPSHOT_INVALID, ref);
    /* A header organization that differs from the instance. */
    blob_put32(v, 0u);
    mutate_expect(m, snapshot_blob, 296u, v, 4u, 0,
                  LYNX_ERR_SNAPSHOT_MISMATCH, ref);

    /* Phase 13 compatibility: a no-EEPROM cart machine saves and restores with
       organization 0 and an all-zero region. */
    lynx_machine *plain = init_machine(plain_storage);
    if (plain != NULL) {
        uint8_t *image = make_lnx_image(0u);
        if (image == NULL) {
            CHECK(0 && "cannot allocate the synthetic .lnx");
            return;
        }
        CHECK_EQ_U64(lynx_load_lnx(plain, image, 64u + EEPROM_LNX_CAPACITY), LYNX_OK);
        free(image);
        sync_clock(plain, 0u);
        save_snapshot(plain, snapshot_blob);
        CHECK_EQ_U64(blob_le32(snapshot_blob + 296u), 0u);
        CHECK(blob_bytes_zero(snapshot_blob + base, LYNX__SNAPSHOT_EEPROM_LEN));
        memcpy(ref, plain, sizeof *plain);
        CHECK_EQ_U64(lynx_snapshot_restore(plain, snapshot_blob,
                                           (size_t)LYNX__SNAPSHOT_CART_TOTAL),
                     LYNX_OK);
        CHECK(memcmp(ref, plain, sizeof *plain) == 0);
    }
}

/* The independent transcript control: the 93C46 16-bit guest runs with the
   trace ring armed, the decoded pin waveform is compared line for line with the
   committed datasheet-derived transcript, and all six device/organization
   variants are checked for their RAM readback and final save image. */
static void case_transcript(int argc, char **argv)
{
    static const char *names[6] = {
        "93c46-16", "93c66-16", "93c86-16", "93c46-8", "93c66-8", "93c86-8",
    };
    static const uint8_t configs[6] = {
        LYNX__EEPROM_93C46, LYNX__EEPROM_93C66, LYNX__EEPROM_93C86,
        0x81u,              0x83u,              0x85u,
    };
    /* The pinned constants cover 93c46-16, 93c66-16, 93c86-16 and 93c46-8;
       the two remaining 8-bit variants have no separate claim. */
    static const char *const image_shas[6] = {
        EEPROM_93C46_SHA256, EEPROM_93C66_SHA256, EEPROM_93C86_SHA256,
        EEPROM_8BIT_SHA256,  NULL,                NULL,
    };
    if (argc != 5) {
        fprintf(stderr,
                "usage: lynx-test-eeprom transcript <lnx> <transcript> "
                "<guest-dir>\n");
        check_failures++;
        return;
    }
    assert_image_sha(argv[2], image_shas[0], "eeprom.transcript.image_sha");

    /* The committed transcript is the 93C46 16-bit variant. */
    lynx_machine *m = init_guest_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    if (load_guest(m, argv[2]) == NULL) {
        CHECK_NAMED(0, "eeprom.transcript.load");
        return;
    }
    CHECK_EQ_U64(lynx_trace_configure(m, guest_trace, GUEST_TRACE_CAPACITY),
                 LYNX_OK);
    const uint64_t ticks = run_guest_to_marker(m, "eeprom.transcript.marker");
    CHECK_NAMED(ticks >= LYNX__EEPROM_BUSY_TICKS, "eeprom.busy.window");

    size_t count = 0u;
    lynx_trace_record *records = drain_guest_trace(m, &count);
    struct transcript_line *got = calloc(TRANSCRIPT_MAX, sizeof *got);
    struct transcript_line *want = calloc(TRANSCRIPT_MAX, sizeof *want);
    if (records != NULL && got != NULL && want != NULL) {
        struct pin_decoder decoder;
        size_t got_count = 0u;
        size_t want_count = 0u;
        memset(&decoder, 0, sizeof decoder);
        for (size_t i = 0u; i < count; i++) {
            transcript_step(&decoder, &records[i], 6u, got, &got_count,
                            TRANSCRIPT_MAX);
        }
        transcript_emit(&decoder, got, &got_count, TRANSCRIPT_MAX);
        if (transcript_load(argv[3], want, TRANSCRIPT_MAX, &want_count) != 0) {
            CHECK_NAMED(0, "eeprom.transcript.file");
        } else {
            transcript_compare(got, got_count, want, want_count);
        }
    }
    free(records);
    free(got);
    free(want);

    /* The readback and save assertions follow the transcript comparison, so a
       DO-path mutant fails at eeprom.transcript.edge first. */
    assert_guest_results(m, LYNX__EEPROM_93C46);
    assert_guest_save(m, LYNX__EEPROM_93C46, 1);

    /* The other five device/organization variants run the same sequence. */
    for (size_t v = 1u; v < 6u; v++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s.lnx", argv[4], names[v]);
        if (image_shas[v] != NULL) {
            assert_image_sha(path, image_shas[v],
                             "eeprom.transcript.image_sha");
        }
        lynx_machine *mv = init_guest_machine(eeprom_storage);
        if (mv == NULL) {
            return;
        }
        if (load_guest(mv, path) == NULL) {
            CHECK_NAMED(0, "eeprom.transcript.load");
            continue;
        }
        CHECK_EQ_U64(
            lynx_trace_configure(mv, guest_trace, GUEST_TRACE_CAPACITY),
            LYNX_OK);
        run_guest_to_marker(mv, "eeprom.transcript.marker");
        size_t other_count = 0u;
        lynx_trace_record *other = drain_guest_trace(mv, &other_count);
        free(other);
        assert_guest_results(mv, configs[v]);
        assert_guest_save(mv, configs[v], 0);
    }
}

/* ---- Fresh-process harness ------------------------------------------------ */

/* Host-side file I/O belongs to the test executable only; the core never opens
   a file. */
static int write_bytes(const char *path, const void *data, size_t len)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return -1;
    }
    const size_t wrote = fwrite(data, 1u, len, file);
    const int close_rc = fclose(file);
    return (wrote == len && close_rc == 0) ? 0 : -1;
}

/* Reads exactly len bytes; a short read, a trailing byte or a close error is
   refused. */
static int read_exact(const char *path, uint8_t *out, size_t len)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return -1;
    }
    const size_t got = fread(out, 1u, len, file);
    const int extra = fgetc(file);
    const int close_rc = fclose(file);
    return (got == len && extra == EOF && close_rc == 0) ? 0 : -1;
}

/* fresh_save <lnx> <snapshot-out> <save-out>: boot the guest, run to the
   marker, and write the snapshot and the EEPROM save bytes. */
static void case_fresh_save(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr,
                "usage: lynx-test-eeprom fresh_save <lnx> <snapshot-out> "
                "<save-out>\n");
        check_failures++;
        return;
    }
    lynx_machine *m = init_guest_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    if (load_guest(m, argv[2]) == NULL) {
        CHECK_NAMED(0, "eeprom.fresh.load");
        return;
    }
    run_guest_to_marker(m, "eeprom.fresh.marker");

    uint8_t key[32];
    CHECK_NAMED(lynx_eeprom_key(m, key) == LYNX_OK, "eeprom.fresh.key");
    const uint32_t save_size = lynx__eeprom_data_size(m->eeprom.config);
    size_t snap_size = 0u;
    if (save_size == 0u ||
        lynx_snapshot_size(m, &snap_size) != LYNX_OK || snap_size == 0u) {
        CHECK_NAMED(0, "eeprom.fresh.snapshot");
        return;
    }
    uint8_t *save = malloc((size_t)save_size);
    uint8_t *snap = malloc(snap_size);
    if (save == NULL || snap == NULL) {
        CHECK_NAMED(0, "eeprom.fresh.file");
        free(save);
        free(snap);
        return;
    }
    size_t written = 0u;
    CHECK_NAMED(lynx_eeprom_save(m, key, save, (size_t)save_size) == LYNX_OK,
                "eeprom.fresh.save");
    CHECK_NAMED(lynx_snapshot_save(m, snap, snap_size, &written) == LYNX_OK &&
                    written == snap_size,
                "eeprom.fresh.snapshot");
    CHECK_NAMED(write_bytes(argv[3], snap, snap_size) == 0,
                "eeprom.fresh.file");
    CHECK_NAMED(write_bytes(argv[4], save, (size_t)save_size) == 0,
                "eeprom.fresh.file");
    free(save);
    free(snap);
}

/* fresh_restore <lnx> <snapshot-in> <save-out> <snapshot-out>: load the same
   .lnx, restore the snapshot, then write the EEPROM save bytes and the
   re-saved snapshot. A refused restore writes no output. */
static void case_fresh_restore(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr,
                "usage: lynx-test-eeprom fresh_restore <lnx> <snapshot-in> "
                "<save-out> <snapshot-out>\n");
        check_failures++;
        return;
    }
    lynx_machine *m = init_guest_machine(eeprom_storage);
    if (m == NULL) {
        return;
    }
    if (load_guest(m, argv[2]) == NULL) {
        CHECK_NAMED(0, "eeprom.fresh.load");
        return;
    }
    size_t snap_size = 0u;
    if (lynx_snapshot_size(m, &snap_size) != LYNX_OK || snap_size == 0u) {
        CHECK_NAMED(0, "eeprom.fresh.snapshot");
        return;
    }
    uint8_t *snap = malloc(snap_size);
    if (snap == NULL) {
        CHECK_NAMED(0, "eeprom.fresh.file");
        return;
    }
    if (read_exact(argv[3], snap, snap_size) != 0) {
        CHECK_NAMED(0, "eeprom.fresh.file");
        free(snap);
        return;
    }
    if (lynx_snapshot_restore(m, snap, snap_size) != LYNX_OK) {
        CHECK_NAMED(0, "eeprom.fresh.restore");
        free(snap);
        return;
    }

    uint8_t key[32];
    CHECK_NAMED(lynx_eeprom_key(m, key) == LYNX_OK, "eeprom.fresh.key");
    const uint32_t save_size = lynx__eeprom_data_size(m->eeprom.config);
    uint8_t *save = save_size == 0u ? NULL : malloc((size_t)save_size);
    uint8_t *resnap = malloc(snap_size);
    if (save == NULL || resnap == NULL) {
        CHECK_NAMED(0, "eeprom.fresh.file");
        free(snap);
        free(save);
        free(resnap);
        return;
    }
    size_t written = 0u;
    CHECK_NAMED(lynx_eeprom_save(m, key, save, (size_t)save_size) == LYNX_OK,
                "eeprom.fresh.save");
    CHECK_NAMED(lynx_snapshot_save(m, resnap, snap_size, &written) == LYNX_OK &&
                    written == snap_size,
                "eeprom.fresh.snapshot");
    CHECK_NAMED(write_bytes(argv[4], save, (size_t)save_size) == 0,
                "eeprom.fresh.file");
    CHECK_NAMED(write_bytes(argv[5], resnap, snap_size) == 0,
                "eeprom.fresh.file");
    free(snap);
    free(save);
    free(resnap);
}

/* ---- Dispatch ------------------------------------------------------------ */

struct eeprom_arg_case {
    const char *name;
    void (*run)(int argc, char **argv);
};

static const struct eeprom_arg_case arg_cases[] = {
    {"transcript", case_transcript},
    {"fresh_save", case_fresh_save},
    {"fresh_restore", case_fresh_restore},
};

struct eeprom_case {
    const char *name;
    void (*run)(void);
};

static const struct eeprom_case cases[] = {
    {"roundtrip", case_roundtrip},
    {"commands", case_commands},
    {"select", case_select},
    {"save", case_save},
    {"snapshot", case_snapshot},
    {"snapshot_refusal", case_snapshot_refusal},
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: lynx-test-eeprom <case>\n");
        return 2;
    }
    for (size_t i = 0; i < sizeof arg_cases / sizeof arg_cases[0]; i++) {
        if (strcmp(argv[1], arg_cases[i].name) == 0) {
            arg_cases[i].run(argc, argv);
            CHECK_DONE();
        }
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
