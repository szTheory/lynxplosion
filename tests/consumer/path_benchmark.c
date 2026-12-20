/* Non-gating throughput baseline for the Phase 17 host paths.

   This executable links lynx_core_plain, the uninstrumented -O2 twin of the
   core, and measures four named workloads: the strict .lnx parser, the pinned
   cc65 shim loader, a synthetic cartridge-port read guest, and the pinned
   EEPROM bit-bang guest. It is a measurement, not a gate. The only verdicts
   are five-run structural equality of load identity or guest digest and that
   every workload completed its fixed budget. No rate floor, ratio,
   timeout-derived threshold or comparison against a previous run is asserted,
   and nothing here runs a rate assertion in pull-request CI.

   The clock is CLOCK_MONOTONIC. Host file I/O is outside the timed interval;
   the pinned fixtures are read once and the same bytes are loaded five times.
   The target is deliberately not sanitized, so the printed rate describes the
   shipped core rather than an ASan/UBSan-instrumented build. */
#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lynxplosion.h"

#define LNX_HEADER_BYTES 64u
#define LNX_PARSER_DATA_BYTES (512u * 1024u)
#define CART_PAGE0_BYTES 512u
#define CART_CAPACITY_BYTES (CART_PAGE0_BYTES * 256u)
#define CART_GUEST_BUDGET 100000u
#define EEPROM_GUEST_BUDGET 2000000u
#define EEPROM_SLICE_TICKS 1000u
#define TRACE_CAPACITY 65536u
#define RUN_COUNT 5u
#define FILE_LIMIT_BYTES (1024u * 1024u)

/* The pinned EEPROM guest's cc65 startup writes Mikey audio registers, so the
   run uses the A/V entry point and discards the captured spans. */
static _Alignas(max_align_t) uint8_t eeprom_pens[LYNX_FRAME_PENS_CAPACITY];
static _Alignas(max_align_t) uint8_t eeprom_palettes[LYNX_FRAME_PALETTE_CAPACITY];
static _Alignas(max_align_t) uint64_t eeprom_line_ticks[LYNX_FRAME_LINE_TICKS_CAPACITY];
static lynx_pcm_frame eeprom_pcm[8];
static lynx_audio_event eeprom_events[LYNX_AV_MIN_EVENT_CAPACITY];

typedef struct load_identity {
    uint8_t content_sha256[32];
    uint8_t payload_sha256[32];
    uint32_t object_len;
    uint32_t content_len;
} load_identity;

static _Noreturn void fail(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    (void)fprintf(stderr, "path_benchmark: ");
    (void)vfprintf(stderr, format, args);
    (void)fprintf(stderr, "\n");
    va_end(args);
    exit(1);
}

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        fail("CLOCK_MONOTONIC is unavailable");
    }
    if (now.tv_sec < 0 || now.tv_nsec < 0) {
        fail("CLOCK_MONOTONIC returned a negative time");
    }
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

/* Ticks, bytes or loads per second, scaled by 1000 and truncated to three
   decimals exactly as the report prints it. The largest count here is the
   2,000,000-tick EEPROM budget, so count * 10^12 stays inside uint64_t. */
static uint64_t rate_milli(uint64_t count, uint64_t elapsed_ns)
{
    /* A zero-length interval is a coarse-clock artifact, not a failure: no
       rate gates pull-request CI, so clamp the divisor and let report_rate
       label the sample unmeasurable instead of failing the run. */
    if (elapsed_ns == 0u) {
        elapsed_ns = 1u;
    }
    return (count * 1000000000000ull) / elapsed_ns;
}

static uint64_t median_u64(const uint64_t values[], unsigned count)
{
    uint64_t sorted[RUN_COUNT];
    memcpy(sorted, values, (size_t)count * sizeof sorted[0]);
    for (unsigned i = 1u; i < count; i++) {
        const uint64_t key = sorted[i];
        unsigned j = i;
        while (j > 0u && sorted[j - 1u] > key) {
            sorted[j] = sorted[j - 1u];
            j--;
        }
        sorted[j] = key;
    }
    return sorted[count / 2u];
}

/* Print one line per fresh run and the median as the required
   "<name> rate=<value> unit=<unit>" line. The per-run lines let the dated
   performance record state the observed minimum and maximum without adding a
   rate assertion. A zero-duration run prints "unmeasurable" and is excluded
   from the median rather than failing the gate. */
static void report_rate(const char *name, uint64_t count,
                        const uint64_t elapsed_ns[RUN_COUNT], const char *unit)
{
    uint64_t rates[RUN_COUNT];
    unsigned measured = 0u;
    for (unsigned run = 0u; run < RUN_COUNT; run++) {
        if (elapsed_ns[run] == 0u) {
            (void)printf("%s.run%u rate=unmeasurable unit=%s\n",
                         name, run + 1u, unit);
            continue;
        }
        const uint64_t rate = rate_milli(count, elapsed_ns[run]);
        rates[measured] = rate;
        ++measured;
        (void)printf("%s.run%u rate=%" PRIu64 ".%03" PRIu64 " unit=%s\n",
                     name, run + 1u, rate / 1000u, rate % 1000u, unit);
    }
    if (measured == 0u) {
        (void)printf("%s rate=unmeasurable unit=%s\n", name, unit);
        return;
    }
    const uint64_t median = median_u64(rates, measured);
    (void)printf("%s rate=%" PRIu64 ".%03" PRIu64 " unit=%s\n", name,
                 median / 1000u, median % 1000u, unit);
}

static void make_lnx_header(uint8_t *image, uint32_t page0, uint32_t page1,
                            uint32_t version)
{
    memset(image, 0, LNX_HEADER_BYTES);
    image[0] = 'L';
    image[1] = 'Y';
    image[2] = 'N';
    image[3] = 'X';
    image[4] = (uint8_t)(page0 & 0xFFu);
    image[5] = (uint8_t)((page0 >> 8) & 0xFFu);
    image[6] = (uint8_t)(page1 & 0xFFu);
    image[7] = (uint8_t)((page1 >> 8) & 0xFFu);
    image[8] = (uint8_t)(version & 0xFFu);
    image[9] = (uint8_t)((version >> 8) & 0xFFu);
}

/* A full-capacity 512 KiB synthetic .lnx: page0 2048 and a 0xFE00 reset vector
   at the top of bank 0. No code runs; the parser validates, hashes and copies
   the complete image. */
static uint8_t *make_parser_image(size_t *length)
{
    const size_t size = LNX_HEADER_BYTES + LNX_PARSER_DATA_BYTES;
    uint8_t *image = calloc(size, 1u);
    if (image == NULL) {
        return NULL;
    }
    make_lnx_header(image, 2048u, 0u, 1u);
    const size_t vector = LNX_HEADER_BYTES + LNX_PARSER_DATA_BYTES - 4u;
    image[vector] = 0x00u;
    image[vector + 1u] = 0xFEu;
    *length = size;
    return image;
}

/* A full-capacity 128 KiB synthetic .lnx whose top-512 program repeatedly
   reads RCART0 (LDA $FCB2), stores it to RAM (STA $0400) and jumps back to
   $FE00. The 0xFE00 reset vector starts it. */
static uint8_t *make_cart_image(size_t *length)
{
    const size_t size = LNX_HEADER_BYTES + CART_CAPACITY_BYTES;
    uint8_t *image = calloc(size, 1u);
    if (image == NULL) {
        return NULL;
    }
    make_lnx_header(image, CART_PAGE0_BYTES, 0u, 1u);
    static const uint8_t program[] = {
        0xADu, 0xB2u, 0xFCu, /* LDA $FCB2: RCART0 */
        0x8Du, 0x00u, 0x04u, /* STA $0400 */
        0x4Cu, 0x00u, 0xFEu  /* JMP $FE00 */
    };
    uint8_t *data = image + LNX_HEADER_BYTES;
    memcpy(data + CART_CAPACITY_BYTES - 512u, program, sizeof program);
    data[CART_CAPACITY_BYTES - 4u] = 0x00u;
    data[CART_CAPACITY_BYTES - 3u] = 0xFEu;
    *length = size;
    return image;
}

static uint8_t *read_bounded_file(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        (void)fclose(file);
        return NULL;
    }
    const long end = ftell(file);
    if (end < 0 || (unsigned long)end > FILE_LIMIT_BYTES ||
        fseek(file, 0, SEEK_SET) != 0) {
        (void)fclose(file);
        return NULL;
    }
    const size_t size = (size_t)end;
    uint8_t *buffer = malloc(size == 0u ? 1u : size);
    if (buffer == NULL) {
        (void)fclose(file);
        return NULL;
    }
    const size_t got = fread(buffer, 1u, size, file);
    const int close_rc = fclose(file);
    if (got != size || close_rc != 0) {
        free(buffer);
        return NULL;
    }
    *length = size;
    return buffer;
}

static void *machine_storage(void)
{
    size_t align = lynx_machine_align();
    if (align < sizeof(void *)) {
        align = sizeof(void *);
    }
    void *mem = NULL;
    if (posix_memalign(&mem, align, lynx_machine_size()) != 0) {
        return NULL;
    }
    return mem;
}

static lynx_machine *init_plain(void *mem)
{
    lynx_config cfg;
    lynx_config_default(&cfg);
    lynx_machine *machine = NULL;
    if (lynx_machine_init(mem, lynx_machine_size(), &cfg, &machine) != LYNX_OK) {
        return NULL;
    }
    return machine;
}

static lynx_machine *init_guest(void *mem)
{
    lynx_config cfg;
    lynx_config_default(&cfg);
    cfg.timing_policy = LYNX_TIMING_POLICY_SUZY1;
    lynx_machine_options options;
    memset(&options, 0, sizeof options);
    options.struct_size = (uint32_t)sizeof options;
    options.flags = (uint32_t)LYNX_MACHINE_UART;
    lynx_machine *machine = NULL;
    if (lynx_machine_init_ex(mem, lynx_machine_size(), &cfg, &options,
                             &machine) != LYNX_OK) {
        return NULL;
    }
    return machine;
}

static load_identity identity_of(const lynx_machine *machine)
{
    lynx_identity id;
    memset(&id, 0, sizeof id);
    if (lynx_get_identity(machine, &id) != LYNX_OK) {
        fail("lynx_get_identity refused a loaded machine");
    }
    load_identity out;
    memcpy(out.content_sha256, id.content_sha256, sizeof out.content_sha256);
    memcpy(out.payload_sha256, id.payload_sha256, sizeof out.payload_sha256);
    out.object_len = id.object_len;
    out.content_len = id.content_len;
    return out;
}

static void require_same_identity(const load_identity *reference,
                                  const load_identity *candidate,
                                  const char *workload, unsigned run)
{
    if (memcmp(reference->content_sha256, candidate->content_sha256,
               sizeof reference->content_sha256) != 0 ||
        memcmp(reference->payload_sha256, candidate->payload_sha256,
               sizeof reference->payload_sha256) != 0 ||
        reference->object_len != candidate->object_len ||
        reference->content_len != candidate->content_len) {
        fail("%s run %u load identity differs from run 1", workload, run);
    }
}

static void require_same_digest(const uint8_t reference[32],
                                const uint8_t candidate[32],
                                const char *workload, unsigned run)
{
    if (memcmp(reference, candidate, 32u) != 0) {
        fail("%s run %u guest digest differs from run 1", workload, run);
    }
}

static void benchmark_parser(uint8_t *image, size_t length)
{
    void *mem = machine_storage();
    if (mem == NULL) {
        fail("could not allocate machine storage");
    }
    lynx_machine *machine = init_plain(mem);
    if (machine == NULL) {
        fail("lynx_machine_init refused the benchmark machine");
    }
    uint64_t elapsed[RUN_COUNT];
    load_identity reference;
    memset(&reference, 0, sizeof reference);
    for (unsigned run = 0u; run < RUN_COUNT; run++) {
        const uint64_t start = monotonic_ns();
        if (lynx_load_lnx(machine, image, length) != LYNX_OK) {
            fail("lynx_load_lnx refused the synthetic %zu-byte image", length);
        }
        const uint64_t end = monotonic_ns();
        elapsed[run] = end - start;
        const load_identity id = identity_of(machine);
        if (run == 0u) {
            reference = id;
        } else {
            require_same_identity(&reference, &id, "lnx_parser", run + 1u);
        }
    }
    report_rate("lnx_parser_bytes", length, elapsed, "bytes/s");
    report_rate("lnx_parser_loads", 1u, elapsed, "loads/s");
    lynx_machine_deinit(machine);
    free(mem);
}

static void benchmark_shim(const uint8_t *image, size_t length)
{
    void *mem = machine_storage();
    if (mem == NULL) {
        fail("could not allocate machine storage");
    }
    lynx_machine *machine = init_plain(mem);
    if (machine == NULL) {
        fail("lynx_machine_init refused the benchmark machine");
    }
    uint64_t elapsed[RUN_COUNT];
    load_identity reference;
    memset(&reference, 0, sizeof reference);
    for (unsigned run = 0u; run < RUN_COUNT; run++) {
        const uint64_t start = monotonic_ns();
        if (lynx_load_lnx_shim(machine, image, length) != LYNX_OK) {
            fail("lynx_load_lnx_shim refused the pinned %zu-byte image", length);
        }
        const uint64_t end = monotonic_ns();
        elapsed[run] = end - start;
        const load_identity id = identity_of(machine);
        if (run == 0u) {
            reference = id;
        } else {
            require_same_identity(&reference, &id, "lnx_shim_loader", run + 1u);
        }
    }
    report_rate("lnx_shim_loader_bytes", length, elapsed, "bytes/s");
    report_rate("lnx_shim_loader_loads", 1u, elapsed, "loads/s");
    lynx_machine_deinit(machine);
    free(mem);
}

/* Count the cartridge reads with the public trace ring in one untimed
   calibration run, then time five fresh runs without tracing. The workload is
   deterministic, so the digest equality proves the timed runs made the same
   reads as the calibration run. */
static void benchmark_cart(uint8_t *image, size_t length)
{
    void *mem = machine_storage();
    if (mem == NULL) {
        fail("could not allocate machine storage");
    }
    lynx_machine *machine = init_plain(mem);
    if (machine == NULL) {
        fail("lynx_machine_init refused the benchmark machine");
    }
    if (lynx_load_lnx(machine, image, length) != LYNX_OK) {
        fail("lynx_load_lnx refused the synthetic cart guest image");
    }
    lynx_trace_record *records = calloc(TRACE_CAPACITY, sizeof *records);
    if (records == NULL) {
        fail("could not allocate the trace ring");
    }
    if (lynx_trace_configure(machine, records, TRACE_CAPACITY) != LYNX_OK) {
        fail("lynx_trace_configure refused the trace ring");
    }
    uint64_t consumed = 0u;
    lynx_stop_reason stop = LYNX_STOP_BUDGET;
    if (lynx_advance(machine, CART_GUEST_BUDGET, &consumed, &stop) != LYNX_OK ||
        consumed != CART_GUEST_BUDGET || stop != (lynx_stop_reason)LYNX_STOP_BUDGET) {
        fail("cart guest did not consume its %u-tick budget", CART_GUEST_BUDGET);
    }
    lynx_trace_state state;
    if (lynx_trace_status(machine, &state) != LYNX_OK) {
        fail("lynx_trace_status refused the configured ring");
    }
    if (state.overwritten != 0u) {
        fail("cart guest trace overflowed: %" PRIu64 " records were overwritten",
             state.overwritten);
    }
    const size_t queued = (size_t)state.queued;
    lynx_trace_record *drained =
        calloc(queued == 0u ? 1u : queued, sizeof *drained);
    if (drained == NULL) {
        fail("could not allocate the drain buffer");
    }
    size_t record_count = 0u;
    if (queued > 0u &&
        lynx_trace_drain(machine, drained, queued, &record_count) != LYNX_OK) {
        fail("lynx_trace_drain refused the configured ring");
    }
    uint64_t cart_reads = 0u;
    for (size_t i = 0u; i < record_count; i++) {
        if (drained[i].kind == (uint8_t)LYNX_TRACE_KIND_BUS_READ &&
            drained[i].addr == (uint16_t)0xFCB2u) {
            cart_reads++;
        }
    }
    if (cart_reads == 0u) {
        fail("cart guest made no cartridge reads");
    }
    uint8_t reference_digest[32];
    if (lynx_state_digest(machine, reference_digest) != LYNX_OK) {
        fail("lynx_state_digest refused the cart guest machine");
    }
    free(drained);

    uint64_t elapsed[RUN_COUNT];
    for (unsigned run = 0u; run < RUN_COUNT; run++) {
        if (lynx_load_lnx(machine, image, length) != LYNX_OK) {
            fail("lynx_load_lnx refused the synthetic cart guest image");
        }
        const uint64_t start = monotonic_ns();
        consumed = 0u;
        stop = LYNX_STOP_BUDGET;
        if (lynx_advance(machine, CART_GUEST_BUDGET, &consumed, &stop) != LYNX_OK ||
            consumed != CART_GUEST_BUDGET ||
            stop != (lynx_stop_reason)LYNX_STOP_BUDGET) {
            fail("cart guest run %u did not consume its %u-tick budget", run + 1u,
                 CART_GUEST_BUDGET);
        }
        const uint64_t end = monotonic_ns();
        elapsed[run] = end - start;
        uint8_t digest[32];
        if (lynx_state_digest(machine, digest) != LYNX_OK) {
            fail("lynx_state_digest refused the cart guest machine");
        }
        require_same_digest(reference_digest, digest, "cart_guest", run + 1u);
    }
    /* The ring still retains the caller-owned buffer until the first reload
       above clears the configuration. Keep it alive across every timed
       advance and digest, then free it once the loop is finished. */
    free(records);
    report_rate("cart_guest_ticks", CART_GUEST_BUDGET, elapsed, "ticks/s");
    report_rate("cart_port_reads", cart_reads, elapsed, "reads/s");
    lynx_machine_deinit(machine);
    free(mem);
}

static uint64_t advance_eeprom_slice(lynx_machine *machine, uint64_t budget,
                                     const lynx_av_buffers *buffers,
                                     lynx_stop_reason *stop)
{
    lynx_av_result result;
    memset(&result, 0, sizeof result);
    result.struct_size = (uint32_t)sizeof result;
    if (lynx_advance_av(machine, budget, buffers, &result) != LYNX_OK) {
        fail("lynx_advance_av refused the EEPROM guest");
    }
    if (result.ticks_consumed > budget) {
        fail("lynx_advance_av consumed more than its budget");
    }
    *stop = result.stop;
    return result.ticks_consumed;
}

static void benchmark_eeprom(const uint8_t *image, size_t length)
{
    void *mem = machine_storage();
    if (mem == NULL) {
        fail("could not allocate machine storage");
    }
    lynx_machine *machine = init_guest(mem);
    if (machine == NULL) {
        fail("lynx_machine_init_ex refused the benchmark machine");
    }
    lynx_av_buffers buffers;
    memset(&buffers, 0, sizeof buffers);
    buffers.struct_size = (uint32_t)sizeof buffers;
    buffers.frame.struct_size = (uint32_t)sizeof buffers.frame;
    buffers.frame.pens = eeprom_pens;
    buffers.frame.pens_capacity = sizeof eeprom_pens;
    buffers.frame.palettes = eeprom_palettes;
    buffers.frame.palettes_capacity = sizeof eeprom_palettes;
    buffers.frame.line_ticks = eeprom_line_ticks;
    buffers.frame.line_ticks_capacity =
        sizeof eeprom_line_ticks / sizeof eeprom_line_ticks[0];
    buffers.pcm = eeprom_pcm;
    buffers.pcm_capacity = sizeof eeprom_pcm / sizeof eeprom_pcm[0];
    buffers.events = eeprom_events;
    buffers.event_capacity = sizeof eeprom_events / sizeof eeprom_events[0];

    uint64_t elapsed[RUN_COUNT];
    uint8_t reference_digest[32];
    memset(reference_digest, 0, sizeof reference_digest);
    for (unsigned run = 0u; run < RUN_COUNT; run++) {
        if (lynx_load_lnx_shim(machine, image, length) != LYNX_OK) {
            fail("lynx_load_lnx_shim refused the pinned EEPROM guest image");
        }
        const uint64_t start = monotonic_ns();
        uint64_t total = 0u;
        unsigned slices = 0u;
        while (total < EEPROM_GUEST_BUDGET) {
            uint64_t budget = EEPROM_GUEST_BUDGET - total;
            if (budget > EEPROM_SLICE_TICKS) {
                budget = EEPROM_SLICE_TICKS;
            }
            lynx_stop_reason stop = LYNX_STOP_BUDGET;
            const uint64_t consumed =
                advance_eeprom_slice(machine, budget, &buffers, &stop);
            total += consumed;
            if (consumed == 0u && stop != (lynx_stop_reason)LYNX_STOP_OUTPUT) {
                break;
            }
            if (++slices > (EEPROM_GUEST_BUDGET / EEPROM_SLICE_TICKS) + 16u) {
                fail("EEPROM guest made no progress within its budget");
            }
        }
        const uint64_t end = monotonic_ns();
        if (total != EEPROM_GUEST_BUDGET) {
            fail("EEPROM guest run %u consumed %" PRIu64 " of %u ticks",
                 run + 1u, total, EEPROM_GUEST_BUDGET);
        }
        elapsed[run] = end - start;
        uint8_t digest[32];
        if (lynx_state_digest(machine, digest) != LYNX_OK) {
            fail("lynx_state_digest refused the EEPROM guest machine");
        }
        if (run == 0u) {
            memcpy(reference_digest, digest, sizeof reference_digest);
        } else {
            require_same_digest(reference_digest, digest, "eeprom_guest",
                                run + 1u);
        }
    }
    report_rate("eeprom_guest_ticks", EEPROM_GUEST_BUDGET, elapsed, "ticks/s");
    lynx_machine_deinit(machine);
    free(mem);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        (void)fprintf(stderr,
                      "usage: %s <shim-cart.lnx> <93c46-16.lnx>\n", argv[0]);
        return 2;
    }
    (void)printf("build_id=%s\n", lynx_build_id());
    (void)printf("clock=CLOCK_MONOTONIC\n");

    size_t parser_length = 0u;
    uint8_t *parser_image = make_parser_image(&parser_length);
    if (parser_image == NULL) {
        fail("could not build the synthetic parser image");
    }
    benchmark_parser(parser_image, parser_length);
    free(parser_image);

    size_t shim_length = 0u;
    uint8_t *shim_image = read_bounded_file(argv[1], &shim_length);
    if (shim_image == NULL || shim_length == 0u) {
        free(shim_image);
        fail("missing pinned fixture '%s'; run the check shim-fixtures step "
             "(sh scripts/check.sh shim-fixtures)", argv[1]);
    }
    benchmark_shim(shim_image, shim_length);
    free(shim_image);

    size_t cart_length = 0u;
    uint8_t *cart_image = make_cart_image(&cart_length);
    if (cart_image == NULL) {
        fail("could not build the synthetic cart guest image");
    }
    benchmark_cart(cart_image, cart_length);
    free(cart_image);

    size_t eeprom_length = 0u;
    uint8_t *eeprom_image = read_bounded_file(argv[2], &eeprom_length);
    if (eeprom_image == NULL || eeprom_length == 0u) {
        free(eeprom_image);
        fail("missing pinned fixture '%s'; run the check shim-fixtures step "
             "(sh scripts/check.sh shim-fixtures)", argv[2]);
    }
    benchmark_eeprom(eeprom_image, eeprom_length);
    free(eeprom_image);

    return 0;
}
